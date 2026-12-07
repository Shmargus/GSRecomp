// Walk-on transitions in the active field. Both games dispatch event kind 1
// by the interaction byte in the ground grid (Seal 0808D48C, Age 080CCD78).
#pragma once
#include "companion_field_map.h"
#include "flag_bank.h"
#include <bitset>
#include <cstdlib>
#include <span>

namespace gsr::companion_map {
enum class DoorGrid { PackedHeight, SeparateHeight };
// `unreached`: a live-room doorway the party's floor does not reach (searches skip it, its pin stays).
// `walked`: kept only as an observed (walked) exit; the planner's live floor does not count it.
struct Doorway { Point pin; bool entrance; unsigned route; int first_cell; bool puzzle = false; bool unreached = false;
                 bool walked = false; };

// Prefer the component at the stock spawn. A raised floor or long walk-in
// can leave only the route number to identify the return threshold.
inline std::pair<const Doorway*, bool> return_door(const std::vector<Doorway>& doors, unsigned route) {
    const Doorway* back = nullptr;
    bool ambiguous = false;
    for (const auto& d : doors) {
        if (d.route != route) continue;
        if (!back || (d.entrance && !back->entrance)) {
            back = &d;
            ambiguous = false;
        } else if (d.entrance == back->entrance) ambiguous = true;
    }
    return {back, ambiguous};
}

// Evaluate the ground at the tile center, where the stock slope/step shapes
// reduce to these heights (Seal 08011F54, Age 0802D45C). For the diagonal
// three-height ramp use (8,7), exactly on its middle contour.
inline Point doorway_position(int cell, const std::uint8_t* terrain, DoorGrid layout) {
    const int shape = terrain[0] & 15;
    const int a = std::int8_t(terrain[1]) * 8, b = std::int8_t(terrain[2]) * 8;
    int height = b;
    switch (shape) {
    case 0: height = a; break;
    case 1: case 2: height = (a + b) / 2; break;
    case 4: height = std::max(a, b); break;
    case 11: if (layout == DoorGrid::PackedHeight) height = terrain[2] * 8; break;
    case 14: case 15: height = layout == DoorGrid::PackedHeight ? a : std::int8_t(terrain[3]) * 8; break;
    }
    return {(cell % 128) * 16 + 8, (cell / 128) * 16 + (shape == 5 ? 7 : 8) - height};
}

// The camera clamp or cave crop can end one tile before the walk-on
// trigger. Keep that threshold on the edge of the chart.
inline Point doorway_pin(const Chamber& chamber, const MapImage& image, Point world) {
    if (chamber.excluded(world.x, world.y)) return {};
    const Point edge{
        std::clamp(world.x, chamber.origin.x, std::min(chamber.rect.right, chamber.origin.x + image.width * chamber.scale) - 1),
        std::clamp(world.y, chamber.origin.y, std::min(chamber.rect.bottom, chamber.origin.y + image.height * chamber.scale) - 1)};
    if (std::abs(world.x - edge.x) > 16 || std::abs(world.y - edge.y) > 16) return {};
    return chamber.chart_point(edge, image);
}

// Row-major cell numbers identify the same threshold on live and preview
// charts regardless of the camera crop, entry point or pin order.
inline void threshold_cells(const std::uint8_t* grid, int start, std::bitset<128 * 128>& seen,
                            std::vector<int>& connected) {
    const unsigned id = grid[start * 4 + 2];
    connected.assign(1, start);
    seen.set(start);
    for (std::size_t i = 0; i < connected.size(); ++i) {
        const int cell = connected[i];
        auto visit = [&](int next) {
            if (next >= 0 && next < 128 * 128 && !seen[next] && grid[next * 4 + 2] == id) {
                seen.set(next);
                connected.push_back(next);
            }
        };
        if (cell % 128) visit(cell - 1);
        if (cell % 128 != 127) visit(cell + 1);
        visit(cell - 128);
        visit(cell + 128);
    }
}

// Compare both sides of a terrain seam. A ramp can span a full storey
// even when its lip is level with the platform next to it.
inline int floor_height(const std::uint8_t* surface, int x, int z, DoorGrid layout) {
    const int a = std::int8_t(surface[1]) * 8, b = std::int8_t(surface[2]) * 8;
    const int c = std::int8_t(surface[3]) * 8;
    switch (surface[0] & 15) {
    case 0: return a;
    case 1: return a + (b - a) * x / 16;
    case 2: return a + (b - a) * z / 16;
    case 3: return x + z == 15 ? std::max(a, b) : x + z < 15 ? a : b;
    case 4: return z == x ? std::max(a, b) : z < x ? a : b;
    case 5: return x + z <= 15 ? a + (b - a) * (x + z) / 15 : b + (c - b) * (x + z - 15) / 15;
    case 6: return z <= x ? a + (b - a) * (15 + z - x) / 15 : b + (c - b) * (z - x) / 16;
    case 8: return x < 8 ? a : b;
    case 9: return z < 8 ? a : b;
    default: return 8 - doorway_position(0, surface, layout).y;
    }
}

inline int ground_level(const std::uint8_t* grid, const std::uint8_t* heights, const std::uint8_t* terrain,
                        DoorGrid layout, int x, int z) {
    const int cell = z / 16 * 128 + x / 16;
    const unsigned index = heights ? heights[cell] : grid[4 * cell + 3];
    return floor_height(terrain + 4 * index, x % 16, z % 16, layout);
}

// Ground a room script changes without the ground grid saying so (`FieldPuzzle` builds it from the
// script's actors and flags). `solid`: tiles a step must not enter (scripted obstacles, broken cracks).
// `platforms`: tiles whose ground stands at `platform_level` (raised pillars). `hop`: the party may hop
// one empty tile (a drop or a wall) between jump-marked lips (ground grid bit 0x80) or between a
// platform and its bank. `marks`: tiles where a walk ends on entering one (a fresh crack is its own step).
struct PuzzleWalk {
    const std::bitset<128 * 128> *solid = nullptr, *platforms = nullptr, *marks = nullptr;
    int platform_level = 0;
    bool hop = false;
};

// Follow the party's ground, in raw x/z. A 16px tile can contain two
// separate ledges. Sampling its four quadrants keeps those sides distinct.
// 8px cells, 256 to a side; `parents`, when given, receives each reached cell's predecessor;
// `blocked`, when given, names 16px tiles the walk must not enter; `sliding`, when given, names ice
// tiles (`sliding_tiles`): a step onto one, or any press on one, slides the party (`slide`), so the
// walk reaches only the cells where a slide stops. `heading`, a unit step, is the way the party is
// already sliding: from a start on ice it slides on to that slide's stop before it can turn.
// `standing`, when given, names tiles a step must not enter but a slide runs through (the pack's slide is
// no field step: actors do not stop it).
// `puzzle`, when given, adds a room script's ground (`PuzzleWalk`; its `solid` tiles come in `blocked`);
// `hopped`, when given, receives the cells reached by a hop.
inline std::bitset<256 * 256> walk_floor(const std::uint8_t* grid, const std::uint8_t* heights,
                                         const std::uint8_t* terrain, DoorGrid layout, Point party,
                                         Chamber::Rect bounds, std::vector<int>* parents = nullptr,
                                         const std::bitset<128 * 128>* blocked = nullptr,
                                         const std::bitset<128 * 128>* sliding = nullptr,
                                         Point heading = {0, 0},
                                         const std::bitset<128 * 128>* standing = nullptr,
                                         const PuzzleWalk* puzzle = nullptr,
                                         std::bitset<256 * 256>* hopped = nullptr) {
    constexpr int side = 256, count = side * side;
    std::bitset<count> reached;
    if (party.x < 0 || party.y < 0 || party.x >= 2048 || party.y >= 2048) return reached;
    const int start = party.y / 8 * side + party.x / 8;
    std::vector<int> open{start};
    reached.set(start);
    if (parents) parents->assign(count, -1);
    auto tile = [](int x, int z) { return z / 16 * 128 + x / 16; };
    auto platform = [&](int t) { return puzzle && puzzle->platforms && (*puzzle->platforms)[t]; };
    auto height = [&](int x, int z) {
        return platform(tile(x, z)) ? puzzle->platform_level : ground_level(grid, heights, terrain, layout, x, z);
    };
    auto outside = [&](int x, int z, int h) {
        return x < bounds.left - 16 || x >= bounds.right + 16 || z - h < bounds.top - 16 || z - h >= bounds.bottom + 16;
    };
    auto ice = [&](int x, int z) { return sliding && (*sliding)[tile(x, z)]; };
    // The pack's slide (F9; Seal Imil 02009FA4): from the centre of the ice tile at x/z the party moves
    // 16px tiles along `d` until the next is a wall (id 255) or more than a step above `level`, or until
    // it enters a tile off the ice; it stops at that tile's centre. Returns the 8px cell holding it.
    // A threshold on the way counts as a wall here.
    auto slide = [&](int x, int z, Point d, int level) {
        int tx = x / 16, tz = z / 16;
        for (;;) {
            const int nx = tx + (d.x > 0) - (d.x < 0), nz = tz + (d.y > 0) - (d.y < 0);
            if (nx < 0 || nz < 0 || nx >= 128 || nz >= 128) break;
            const int at = nz * 128 + nx, h = height(nx * 16 + 8, nz * 16 + 8);
            if (grid[4 * at + 2] == 255 || (blocked && (*blocked)[at]) || h - level > 8 ||
                outside(nx * 16 + 8, nz * 16 + 8, h)) break;
            tx = nx;
            tz = nz;
            if (!(*sliding)[at]) break;
        }
        return (tz * 2 + 1) * side + tx * 2 + 1;
    };
    // A hop from x/z along `d` (an 8px step refused by a wall or a drop into the next tile) clears that
    // one tile and lands 32px on, on ground a step from `level`. Returns the 8px cell or -1.
    auto hop = [&](int x, int z, Point d, int level) {
        const int hx = x + 4 * d.x, hz = z + 4 * d.y;
        if (hx < 0 || hz < 0 || hx >= 2048 || hz >= 2048) return -1;
        const int lip = tile(x, z), at = tile(hx, hz);
        auto marked = [&](int t) { return (grid[4 * t + (heights ? 3 : 1)] & 0x80) != 0; };
        if (!(marked(lip) && marked(at)) && !platform(lip) && !platform(at)) return -1;
        const int h = height(hx, hz);
        if (grid[4 * at + 2] == 255 || (blocked && (*blocked)[at]) || (standing && (*standing)[at]) ||
            ice(hx, hz) || std::abs(h - level) > 8 || outside(hx, hz, h))
            return -1;
        return hz / 8 * side + hx / 8;
    };
    for (std::size_t i = 0; i < open.size(); ++i) {
        const int from = open[i];
        const int x = from % side * 8 + 4, z = from / side * 8 + 4;
        const int level = height(x, z);
        const bool on_ice = ice(x, z);
        const bool gliding = !i && on_ice && (heading.x || heading.y) && slide(x, z, heading, level) != from;
        for (Point d : {Point{-8, 0}, {8, 0}, {0, -8}, {0, 8}}) {
            if (gliding && ((d.x > 0) - (d.x < 0) != heading.x || (d.y > 0) - (d.y < 0) != heading.y)) continue;
            const int nx = x + d.x, nz = z + d.y;
            if (nx < 0 || nz < 0 || nx >= 2048 || nz >= 2048) continue;
            int next = nz / 8 * side + nx / 8;
            bool hopping = false;
            if (on_ice) next = slide(x, z, d, level);
            else {
                if ((blocked && (*blocked)[tile(nx, nz)]) || (standing && (*standing)[tile(nx, nz)])) continue;
                const int h = height(nx, nz);
                const bool wall = grid[4 * tile(nx, nz) + 2] == 255;
                // A hop is judged by its landing: the ground it clears may be reached another way.
                if (puzzle && puzzle->hop && (wall || h < level - 8) && tile(nx, nz) != tile(x, z)) {
                    if ((next = hop(x, z, d, level)) < 0) continue;
                    hopping = true;
                } else {
                    if ((reached[next] && !ice(nx, nz)) || wall || outside(nx, nz, h)) continue;
                    const int middle = height(x + d.x / 2, z + d.y / 2);
                    if (std::abs(level - middle) > 8 || std::abs(middle - h) > 8) continue;
                    if (ice(nx, nz)) next = slide(nx, nz, d, level);
                }
            }
            if (reached[next]) continue;
            if (hopped && hopping) hopped->set(next);
            reached.set(next);
            if (parents) (*parents)[next] = from;
            open.push_back(next);
        }
    }
    return reached;
}

// The reached 8px cells (256 to a side) from which a walk-on in threshold `group` fires.
// Walk-ons probe just ahead of the actor, including stairs whose event tile is part of
// the wall beyond the landing, so a cell below the threshold's ground counts. A cell more
// than a step above it is a ledge over the threshold: the party cannot step down onto it.
template<class Visit>
inline void threshold_approaches(const std::uint8_t* grid, const std::uint8_t* heights, const std::uint8_t* terrain,
                                 DoorGrid layout, const std::vector<int>& group,
                                 const std::bitset<256 * 256>& reached, Visit visit) {
    constexpr int side = 256;
    auto height = [&](int x, int z) { return ground_level(grid, heights, terrain, layout, x * 8 + 4, z * 8 + 4); };
    for (int cell : group) {
        const int x = (cell % 128) * 2, z = (cell / 128) * 2;
        for (int j = -1; j <= 2; ++j) for (int i = -1; i <= 2; ++i) {
            if ((i < 0 || i > 1) && (j < 0 || j > 1)) continue;
            const int cx = x + i, cz = z + j;
            if (cx < 0 || cx >= side || cz < 0 || cz >= side || !reached[cz * side + cx]) continue;
            if (height(cx, cz) > height(x + std::clamp(i, 0, 1), z + std::clamp(j, 0, 1)) + 8) continue;
            visit(cz * side + cx);
        }
    }
}

// Of the threshold group holding `door_cell`, the reached cell where its walk-on fires that the walk
// (`parents`) reaches in the fewest steps, and those steps; {-1, -1} when none.
inline std::pair<int, int> door_steps(const std::uint8_t* grid, const std::uint8_t* heights, const std::uint8_t* terrain,
                                      DoorGrid layout, int door_cell, const std::bitset<256 * 256>& reached,
                                      const std::vector<int>& parents) {
    std::vector<int> group;
    std::bitset<128 * 128> checked;
    threshold_cells(grid, door_cell, checked, group);
    int end = -1, best = -1;
    threshold_approaches(grid, heights, terrain, layout, group, reached, [&](int cell) {
        int steps = 0;
        for (int at = cell; at >= 0 && (best < 0 || steps < best); at = parents[at]) ++steps;
        if (best < 0 || steps < best) {
            best = steps;
            end = cell;
        }
    });
    return {end, best};
}

// Where a walk stops in an 8px cell: its centre, or on `sliding` ice its tile's centre, where a slide stops.
inline Point walk_centre(int cell, const std::bitset<128 * 128>* sliding) {
    const Point at{cell % 256 * 8 + 4, cell / 256 * 8 + 4};
    return sliding && (*sliding)[at.y / 16 * 128 + at.x / 16] ? Point{at.x / 16 * 16 + 8, at.y / 16 * 16 + 8} : at;
}

// A stop seen on the art (projected: x, z - height): the reached cell whose ground projects nearest to
// it, within 24px; -1 for none.
inline int nearest_reached(const std::uint8_t* grid, const std::uint8_t* heights, const std::uint8_t* terrain,
                           DoorGrid layout, const std::bitset<256 * 256>& reached, Point stop,
                           const std::bitset<128 * 128>* sliding) {
    constexpr int side = 256;
    int end = -1, best = 24 * 24 + 1;
    for (int z = 0; z < side; ++z)
        for (int x = std::max(0, stop.x / 8 - 3); x <= std::min(side - 1, stop.x / 8 + 3); ++x) {
            const int cell = z * side + x;
            if (!reached[cell]) continue;
            const Point at = walk_centre(cell, sliding);
            const int dy = at.y - ground_level(grid, heights, terrain, layout, at.x, at.y) - stop.y;
            const int distance = (at.x - stop.x) * (at.x - stop.x) + dy * dy;
            if (distance < best) {
                best = distance;
                end = cell;
            }
        }
    return end;
}

// The live chamber's ground grid, height plane (Age) and terrain shapes; `grid` is null while unloaded.
struct FloorPlanes { const std::uint8_t *grid = nullptr, *heights = nullptr, *terrain = nullptr; };
inline FloorPlanes floor_planes(const Chamber& chamber, DoorGrid layout) {
    const auto* layer = chamber.record(chamber.profile.layer_record_addr);
    const bool separate = layout == DoorGrid::SeparateHeight;
    const unsigned grid_at = Chamber::word(layer + (separate ? 0x30 : 0x2c));
    const unsigned heights_at = separate ? Chamber::word(layer + 0x34) : 0;
    if (!ram_block(grid_at, 128 * 128 * 4, 4) || (separate && !ram_block(heights_at, 128 * 128, 4))) return {};
    return {chamber.record(grid_at), separate ? chamber.record(heights_at) : nullptr, chamber.record(0x0202c000u)};
}

// Whether a scripted event's `handler` is the room pack's slide (F9). The cartridge marks no ground as
// ice: the frozen tiles carry a scripted event (type 2) whose handler, or the routine its `push {lr}; bl`
// stub calls, is a loop that turns the held D-pad into a direction (a table read, 0xFFFF for none),
// snaps the party to its 16px tile (mask 0xFFF00000) and stops at a wall tile (cmp #0xFF). Seal Imil
// 02009FA4, Age room 213 02009770. Over the static event rows of every room pack this matches only
// those slides, in the packs of Seal rooms 50-52, 62-67 and Age 206-222, 269-274, 279-285, 292-295.
inline bool slide_handler(const Chamber& chamber, unsigned handler) {
    const unsigned stub = handler & ~1u;
    if (stub < 0x02000000u || !ram_block(stub, 8, 4)) return false;
    const auto* code = chamber.record(stub);
    const unsigned hi = Chamber::half(code + 2), lo = Chamber::half(code + 4);
    unsigned routine = stub;
    if ((Chamber::half(code) & 0xff00) == 0xb500 && hi >> 11 == 30 && lo >> 11 == 31) {
        int offset = int((hi & 2047) << 12 | (lo & 2047) << 1);
        if (offset & 0x400000) offset -= 0x800000;
        routine = stub + 6 + unsigned(offset);
    }
    constexpr unsigned span = 0x180; // the loop's head; its literals lie within 1 KiB after it
    if (routine < 0x02000000u || !ram_block(routine & ~3u, span + 1024, 4)) return false;
    bool held = false, snap = false, wall = false;
    int shift = -16, table = -16;
    for (unsigned at = 0; at < span; at += 2) {
        const unsigned op = Chamber::half(chamber.record(routine + at));
        const int i = int(at / 2);
        if ((op & 0xffc0) == 0x0900) shift = i;                          // lsr rd, rm, #4
        if ((op & 0xfe00) == 0x5e00 && i - shift <= 6) table = i;        // ldrsh rd, [rn, rm]
        if ((op & 0xf8ff) == 0x28ff) wall = true;                        // cmp rn, #0xff
        if ((op & 0xf800) != 0x4800) continue;                           // ldr rd, [pc, #]
        const unsigned value = Chamber::word(chamber.record(((routine + at + 4) & ~3u) + (op & 255) * 4));
        if (value == 0xfff00000u) snap = true;
        if (value == 0xffff0000u && i - table <= 6) held = true;
    }
    return held && snap && wall;
}

// The 16px tiles where the party slides: those whose interaction byte is an active scripted event's
// that runs the slide (`slide_handler`). `events` is the room's event table (field + 0x10).
inline std::bitset<128 * 128> sliding_tiles(const Chamber& chamber, const std::uint8_t* grid, unsigned events) {
    std::bitset<128 * 128> tiles;
    std::bitset<256> ice;
    for (unsigned at = events; grid && ram_block(at, 12, 4); at += 12) {
        const auto* event = chamber.record(at);
        const unsigned type = Chamber::word(event);
        if (type == 0xffffffffu) break;
        if ((type & 15) != 2 || ice[event[4]]) continue;
        const int flag = Chamber::half(event + 6);
        if (flag != 0xffff && read_flag(chamber.ram, flag) != bool(flag & 0x1000)) continue;
        if (slide_handler(chamber, Chamber::word(event + 8))) ice.set(event[4]);
    }
    ice.reset(0);
    ice.reset(255);
    if (ice.any())
        for (int cell = 0; cell < 128 * 128; ++cell)
            if (ice[grid[4 * cell + 2]]) tiles.set(cell);
    return tiles;
}

// The 16px tiles of `doors`' thresholds, which a walk keeps off, except one the party stands on:
// stepping on one leaves the room.
inline std::bitset<128 * 128> door_thresholds(const std::uint8_t* grid, const std::vector<Doorway>& doors, Point party) {
    std::bitset<128 * 128> thresholds, seen;
    for (const auto& door : doors) {
        std::vector<int> group;
        threshold_cells(grid, door.first_cell, seen, group);
        if (std::find(group.begin(), group.end(), party.y / 16 * 128 + party.x / 16) != group.end()) continue;
        for (int cell : group) thresholds.set(cell);
    }
    return thresholds;
}

// Keeps the doorways whose walk-on the party reaches on the walk `floor_walk` takes, past no
// other threshold, and the puzzle or observed exits.
inline void retain_walkable(std::vector<Doorway>& doors, const std::uint8_t* grid, const std::uint8_t* heights,
                            const std::uint8_t* terrain, DoorGrid layout, Point party, Chamber::Rect bounds,
                            unsigned puzzle_route, std::span<const std::pair<unsigned, int>> observed = {},
                            const std::bitset<128 * 128>* sliding = nullptr) {
    if (party.x < 0 || party.y < 0 || party.x >= 2048 || party.y >= 2048) {
        doors.clear();
        return;
    }
    const auto blocked = door_thresholds(grid, doors, party);
    const auto reached = walk_floor(grid, heights, terrain, layout, party, bounds, nullptr, &blocked, sliding);
    std::erase_if(doors, [&](Doorway& door) {
        std::vector<int> group;
        std::bitset<128 * 128> checked;
        threshold_cells(grid, door.first_cell, checked, group);
        bool beside = false;
        threshold_approaches(grid, heights, terrain, layout, group, reached, [&](int) { beside = true; });
        if (beside) return false;
        const auto edge = std::pair{door.route, door.first_cell};
        door.puzzle = puzzle_route && door.route == puzzle_route; // only the puzzle exit reads as one
        door.walked = std::find(observed.begin(), observed.end(), edge) != observed.end();
        return !door.puzzle && !door.walked;
    });
}

// Where a floor walk ends: beside a chest at raw x/z `at` on its live `height`; at a stop given
// projected (`projected`: x, z - height), such as a shop counter; or beside the threshold group
// that holds `door_cell`, where its walk-on fires.
struct FloorGoal { Point at{-1, -1}; int height = 0; bool projected = false; int door_cell = -1; };
// `walk` is empty when the floor has no walk to the goal; `off_floor` says why: the party's live
// height is not the sampled floor (a bridge or ledge over it), or the floor is not loaded.
// `press`, when not zero, is the diagonal (raw x/z signs) to hold where the walk crosses a slope that
// refuses the straight press its line suggests (`press_moves`).
// `stop`: with a `PuzzleWalk`, the walk ends short of the goal at its first hop or marked tile, the
// next decision, which needs a different input from following the ground.
enum class WalkStop { Goal, Hop, Mark };
struct FloorWalk { std::vector<Point> walk; bool off_floor = false; Point press{0, 0}; WalkStop stop = WalkStop::Goal; };

// Whether the stock field step moves a party standing at raw x/z `at` that holds heading `eighth`
// (eighths of a turn clockwise from east: 0 right, 2 down). It takes a heading only when the ground 8px
// ahead along it and at 22.5 and 45 degrees to either side is no wall (event 255) and lies at most 8
// above and 12 below the party's ground (Seal 0800ED18-0800EDE2 with 080120DC, Age 08027064 with
// 0802D87C); a refused heading tries 22.5, 45 and 67.5 degrees either side of it in turn.
// `sub` is the party's fraction of a px (256ths) beyond `at`.
// Eight px along each sixteenth of a turn (y down), in 256ths of a px: a probe a pixel short lands
// on the near side of a ledge (Imil's ramp foot).
inline constexpr Point press_probe[16] = {{2048, 0}, {1892, 784}, {1448, 1448}, {784, 1892}, {0, 2048},
                                          {-784, 1892}, {-1448, 1448}, {-1892, 784}, {-2048, 0}, {-1892, -784},
                                          {-1448, -1448}, {-784, -1892}, {0, -2048}, {784, -1892}, {1448, -1448},
                                          {1892, -784}};
inline bool press_moves(const std::uint8_t* grid, const std::uint8_t* heights, const std::uint8_t* terrain,
                        DoorGrid layout, Point at, int eighth, Point sub = {128, 128}) {
    const int level = ground_level(grid, heights, terrain, layout, at.x, at.y);
    auto open = [&](int sixteenth) {
        for (int side : {0, 1, -1, 2, -2}) {
            const Point d = press_probe[(sixteenth + side) & 15];
            const int x = (at.x * 256 + sub.x + d.x) >> 8, z = (at.y * 256 + sub.y + d.y) >> 8;
            if (x < 0 || z < 0 || x >= 2048 || z >= 2048 || grid[4 * (z / 16 * 128 + x / 16) + 2] == 255) return false;
            const int h = ground_level(grid, heights, terrain, layout, x, z) - level;
            if (h > 8 || h < -12) return false;
        }
        return true;
    };
    for (int turn : {0, 1, -1, 2, -2, 3, -3})
        if (open(eighth * 2 + turn)) return true;
    return false;
}

// The party's walk on its own ground (raw x/z, live `height`) to the reachable spot at `goal`, as
// projected points (x, z - height) from the party to that spot.
// The walk keeps off `doors`' thresholds, except one the party stands on: stepping on one leaves the room.
// It keeps off the tiles of standing actors (`Chamber::standing`) unless they cut the way to the goal.
// On `sliding` tiles (ice) it turns only where a slide stops; a slide under way (`Chamber::heading`) runs to its stop.
// A `puzzle` adds a room script's ground (`PuzzleWalk`) and ends the walk at its first hop or marked tile.
inline FloorWalk floor_walk(const Chamber& chamber, DoorGrid layout, Point party, int height, const FloorGoal& goal,
                            const std::vector<Doorway>& doors, const std::bitset<128 * 128>* sliding = nullptr,
                            const PuzzleWalk* puzzle = nullptr) {
    if (!sliding) sliding = chamber.sliding; // the live room's ice, for the search and the corners alike
    const auto [grid, heights, terrain] = floor_planes(chamber, layout);
    if (!grid) return {{}, true};
    if (goal.door_cell < 0 && (goal.at.x < 0 || goal.at.x >= 2048 ||
                               (!goal.projected && (goal.at.y < 0 || goal.at.y >= 2048))))
        return {};
    auto level = [&](Point p) {
        return puzzle && puzzle->platforms && (*puzzle->platforms)[p.y / 16 * 128 + p.x / 16]
                   ? puzzle->platform_level : ground_level(grid, heights, terrain, layout, p.x, p.y);
    };
    if (party.x < 0 || party.y < 0 || party.x >= 2048 || party.y >= 2048 || std::abs(level(party) - height) > 8)
        return {{}, true};
    auto thresholds = door_thresholds(grid, doors, party);
    if (puzzle && puzzle->solid) thresholds |= *puzzle->solid;
    std::vector<int> parents;
    std::bitset<256 * 256> hopped;
    const auto reached = walk_floor(grid, heights, terrain, layout, party, chamber.rect, &parents, &thresholds, sliding,
                                    chamber.heading, chamber.standing, puzzle, &hopped);
    constexpr int side = 256;
    auto ice = [&](Point p) { return sliding && (*sliding)[p.y / 16 * 128 + p.x / 16]; };
    // A slide stops at its tile's centre.
    auto centre = [&](int cell) { return walk_centre(cell, sliding); };
    int end = -1, best = 24 * 24 + 1;
    if (goal.door_cell >= 0) {
        // A doorway: the reached cell where its walk-on fires that the party reaches in the fewest steps.
        end = door_steps(grid, heights, terrain, layout, goal.door_cell, reached, parents).first;
    } else if (goal.projected) {
        // A stop seen on the art: the reached cell whose ground projects nearest to it.
        end = nearest_reached(grid, heights, terrain, layout, reached, goal.at, sliding);
    } else {
        // A chest opens from beside it: the nearest reached cell on its own level, a step away.
        const Point g = goal.at;
        for (int z = std::max(0, g.y / 8 - 3); z <= std::min(side - 1, g.y / 8 + 3); ++z)
            for (int x = std::max(0, g.x / 8 - 3); x <= std::min(side - 1, g.x / 8 + 3); ++x) {
                const int cell = z * side + x;
                const Point at = centre(cell);
                const int distance = (at.x - g.x) * (at.x - g.x) + (at.y - g.y) * (at.y - g.y);
                if (reached[cell] && distance < best && std::abs(level(at) - goal.height) <= 8) {
                    best = distance;
                    end = cell;
                }
            }
    }
    if (end < 0 && chamber.standing && chamber.standing->any()) {
        // Standing actors cut the way: the walk the floor itself allows (the party can wait or push past).
        Chamber open = chamber;
        open.standing = nullptr;
        return floor_walk(open, layout, party, height, goal, doors, sliding, puzzle);
    }
    if (end < 0) return {};
    std::vector<int> cells;
    for (int cell = end; cell >= 0; cell = parents[cell]) cells.push_back(cell);
    std::reverse(cells.begin(), cells.end());
    // A puzzle walk ends at its first hop, or on entering a marked tile from another tile.
    WalkStop stop = WalkStop::Goal;
    auto tile16 = [](int cell) { return cell / side / 2 * 128 + cell % side / 2; };
    for (std::size_t i = 1; puzzle && i < cells.size(); ++i) {
        const int at = tile16(cells[i]);
        if (hopped[cells[i]]) stop = WalkStop::Hop;
        else if (puzzle->marks && (*puzzle->marks)[at] && at != tile16(cells[i - 1])) stop = WalkStop::Mark;
        else continue;
        cells.resize(i + 1);
        break;
    }
    // Keep only the corners: the straight run between two kept points stays on reached ground
    // and climbs no step the flood fill would refuse (8 per sample, as in `walk_floor`). A run over
    // ice keeps its ends: the party slides between the stops the walk passed. A puzzle run enters
    // no marked tile the walk did not (only the end's own), nor cuts a marked tile's corner.
    auto marked = [&](int at) { return puzzle && puzzle->marks && (*puzzle->marks)[at]; };
    auto clear = [&](Point a, Point b) {
        const int steps = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y)) / 4 + 1;
        int last = level(a), was = a.y / 16 * 128 + a.x / 16;
        for (int i = 1; i <= steps; ++i) {
            const Point p{a.x + (b.x - a.x) * i / steps, a.y + (b.y - a.y) * i / steps};
            const int h = level(p), at = p.y / 16 * 128 + p.x / 16;
            if (!reached[p.y / 8 * side + p.x / 8] || std::abs(h - last) > 8 || ice(p)) return false;
            const int end = b.y / 16 * 128 + b.x / 16;
            if (at != was && ((marked(at) && at != end) ||
                              // a diagonal tile step passes one of the two tiles beside both
                              (at % 128 != was % 128 && at / 128 != was / 128 &&
                               (marked(was / 128 * 128 + at % 128) || marked(at / 128 * 128 + was % 128)))))
                return false;
            last = h;
            was = at;
        }
        return true;
    };
    std::vector<Point> walk, corners;
    auto add = [&](Point p) {
        walk.push_back({p.x, p.y - level(p)});
        corners.push_back(p);
    };
    add(party);
    Point anchor = party;
    for (std::size_t i = 1; i < cells.size(); ++i) {
        // A hop's takeoff stays a corner: the party jumps from it.
        if (i + 1 < cells.size() && !hopped[cells[i + 1]] && clear(anchor, centre(cells[i + 1]))) continue;
        anchor = centre(cells[i]);
        add(anchor);
    }
    // A run where the press along its line (a straight run's own; a diagonal's larger projected step)
    // does not move the party on a slope but a diagonal does: name the diagonal, at the first such spot
    // before the run's end, sampled every 4px. A slope: a probe of the press's fan lands on ground, not
    // wall, that is not the party's level (a wall alone is no slope), on a run whose own ground changes
    // level (a level run beside a ledge is no slope). At the party the fraction of a px is unknown: any of
    // nine fractions counts.
    auto slope = [&](Point p, int eighth, Point sub) {
        for (int side : {0, 1, -1, 2, -2}) {
            const Point d = press_probe[(eighth * 2 + side) & 15];
            const int x = (p.x * 256 + sub.x + d.x) >> 8, z = (p.y * 256 + sub.y + d.y) >> 8;
            if (x >= 0 && z >= 0 && x < 2048 && z < 2048 && grid[4 * (z / 16 * 128 + x / 16) + 2] != 255 &&
                level({x, z}) != level(p))
                return true;
        }
        return false;
    };
    Point press{0, 0};
    for (std::size_t i = 1; i < corners.size() && !press.x; ++i) {
        const Point a = corners[i - 1], b = corners[i];
        const int sx = (b.x > a.x) - (b.x < a.x), sz = (b.y > a.y) - (b.y < a.y);
        if (!sx && !sz) continue;
        const bool across = sx && sz ? std::abs(walk[i].x - walk[i - 1].x) >= std::abs(walk[i].y - walk[i - 1].y) : sx;
        const int straight = across ? (sx > 0 ? 0 : 4) : (sz > 0 ? 2 : 6);
        // A diagonal run names its own diagonal; a straight one either diagonal beside it.
        const int diagonals[2] = {sx && sz ? (sx > 0 ? (sz > 0 ? 1 : 7) : (sz > 0 ? 3 : 5)) : (straight + 1) & 7,
                                  sx && sz ? -1 : (straight + 7) & 7};
        const int length = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
        bool climbs = level(b) != level(a);
        for (int along = 4; along < length && !climbs; along += 4)
            climbs = level({a.x + (b.x - a.x) * along / length, a.y + (b.y - a.y) * along / length}) != level(a);
        if (!climbs) continue;
        for (int along = 0; along < length && !press.x; along += 4) {
            const Point p{a.x + (b.x - a.x) * along / length, a.y + (b.y - a.y) * along / length};
            if (ice(p)) continue;
            const bool party_spot = i == 1 && along == 0;
            for (int f = 0; f < (party_spot ? 9 : 1) && !press.x; ++f) {
                const Point sub = party_spot ? Point{f % 3 * 127 + 1, f / 3 * 127 + 1} : Point{128, 128};
                if (!slope(p, straight, sub) || press_moves(grid, heights, terrain, layout, p, straight, sub)) continue;
                for (int diagonal : diagonals)
                    if (diagonal >= 0 && !press.x && press_moves(grid, heights, terrain, layout, p, diagonal, sub))
                        press = {diagonal == 1 || diagonal == 7 ? 1 : -1, diagonal == 1 || diagonal == 3 ? 1 : -1};
            }
        }
    }
    return {std::move(walk), false, press, stop};
}

// The field probes just ahead of the party. Prefer the occupied tile. If
// only nearby tiles match the accepted event, require one connected opening.
inline int crossed_threshold(const std::uint8_t* grid, Point party, unsigned id) {
    if (!id || party.x < 0 || party.y < 0 || party.x >= 2048 || party.y >= 2048) return -1;
    std::bitset<128 * 128> seen;
    std::vector<int> tiles;
    auto first = [&](int cell) {
        threshold_cells(grid, cell, seen, tiles);
        return *std::min_element(tiles.begin(), tiles.end());
    };
    const int x = party.x / 16, y = party.y / 16, at = y * 128 + x;
    if (grid[4 * at + 2] == id) return first(at);
    int found = -1;
    for (int row = std::max(0, y - 2); row <= std::min(127, y + 2); ++row) {
        for (int col = std::max(0, x - 2); col <= std::min(127, x + 2); ++col) {
            const int cell = row * 128 + col;
            const int dx = col * 16 + 8 - party.x, dy = row * 16 + 8 - party.y;
            if (dx * dx + dy * dy > 32 * 32 || seen[cell] || grid[4 * cell + 2] != id) continue;
            if (found >= 0) return -1;
            found = first(cell);
        }
    }
    return found;
}

inline std::vector<Doorway> doorways(const Chamber& chamber, const MapImage& image, DoorGrid layout,
                                     unsigned events, const std::uint8_t* grid, const std::uint8_t* heights,
                                     Point arrival, unsigned entrance,
                                     std::span<const std::pair<unsigned, unsigned>> scripted = {}) {
    std::array<unsigned, 256> transitions{};
    bool any = false;
    for (unsigned at = events; ; at += 12) {
        if (!ram_block(at, 4, 4)) return {};
        const auto* event = chamber.record(at);
        const unsigned type = Chamber::word(event);
        if (type == 0xffffffffu) break;
        if (!ram_block(at, 12, 4)) return {};
        // Some doors run an opening script (type 2): the cartridge's handler names the route it
        // takes (`scripted`, read by ChamberReader).
        const auto script = (type & 15) == 2 ? std::find_if(scripted.begin(), scripted.end(),
            [&](const auto& s) { return s.first == event[4]; }) : scripted.end();
        if (((type & 15) == 1 || script != scripted.end()) && !transitions[event[4]]) {
            const int flag = Chamber::half(event + 6);
            if (flag == 0xffff || read_flag(chamber.ram, flag) == bool(flag & 0x1000)) {
                transitions[event[4]] = script != scripted.end() ? script->second : Chamber::half(event + 8);
                any = true;
            }
        }
    }
    if (!any) return {};

    constexpr int cells = 128 * 128;
    const auto* terrain = chamber.record(0x0202c000u);
    std::vector<Doorway> pins;
    std::bitset<cells> seen;
    std::vector<int> connected;
    std::vector<Point> visible;
    for (int start = 0; start < cells; ++start) {
        const unsigned id = grid[start * 4 + 2];
        if (!id || !transitions[id] || seen[start]) continue;
        // One wide threshold can occupy several tiles. Disconnected doors
        // can reuse the same interaction ID on a shared sheet.
        threshold_cells(grid, start, seen, connected);
        visible.clear();
        Point sum{0, 0};
        bool entered = false;
        for (const int cell : connected) {
            const unsigned surface = heights ? heights[cell] : grid[cell * 4 + 3];
            const Point world = doorway_position(cell, terrain + surface * 4, layout);
            const Point pin = doorway_pin(chamber, image, world);
            if (pin.x < 0) continue;
            visible.push_back(pin);
            sum.x += pin.x;
            sum.y += pin.y;
            if (transitions[id] == entrance && arrival.x >= 0 &&
                std::abs(world.x - arrival.x) <= 32 && std::abs(world.y - arrival.y) <= 32) entered = true;
        }
        if (visible.empty()) continue;
        const int count = static_cast<int>(visible.size());
        auto distance = [&](Point p) {
            const int dx = p.x - sum.x / count, dy = p.y - sum.y / count;
            return dx * dx + dy * dy;
        };
        const auto middle = std::min_element(visible.begin(), visible.end(),
                                             [&](Point a, Point b) { return distance(a) < distance(b); });
        pins.push_back({*middle, entered, transitions[id], start});
    }
    return pins;
}
// `arrival`: where the party entered the room (`DoorHistory::track_arrival`), judging which
// threshold is its entrance.
inline std::vector<Doorway> doorways(const Chamber& chamber, const MapImage& image, DoorGrid layout,
                                     unsigned field, Point arrival, unsigned entrance,
                                     std::span<const std::pair<unsigned, unsigned>> scripted = {}) {
    const auto* state = chamber.record(field);
    const auto* layer = chamber.record(chamber.profile.layer_record_addr);
    const bool separate = layout == DoorGrid::SeparateHeight;
    const unsigned grid = Chamber::word(layer + (separate ? 0x30 : 0x2c));
    const unsigned heights = separate ? Chamber::word(layer + 0x34) : 0;
    if (!ram_block(grid, 128 * 128 * 4, 4) || (separate && !ram_block(heights, 128 * 128, 4))) return {};
    return doorways(chamber, image, layout, Chamber::word(state + 0x10), chamber.record(grid),
                    separate ? chamber.record(heights) : nullptr, arrival, entrance, scripted);
}
} // namespace gsr::companion_map
