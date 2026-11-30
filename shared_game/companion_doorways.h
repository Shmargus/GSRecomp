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
struct Doorway { Point pin; bool entrance; unsigned route; int first_cell; bool puzzle = false; };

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

// Follow the party's ground, in raw x/z. A 16px tile can contain two
// separate ledges. Sampling its four quadrants keeps those sides distinct.
inline void retain_walkable(std::vector<Doorway>& doors, const std::uint8_t* grid, const std::uint8_t* heights,
                            const std::uint8_t* terrain, DoorGrid layout, Point party, Chamber::Rect bounds,
                            unsigned puzzle_route, std::span<const std::pair<unsigned, int>> observed = {}) {
    if (party.x < 0 || party.y < 0 || party.x >= 2048 || party.y >= 2048) {
        doors.clear();
        return;
    }
    constexpr int side = 256, count = side * side;
    const int start = party.y / 8 * side + party.x / 8;
    std::bitset<count> reached;
    std::vector<int> open{start};
    reached.set(start);
    auto tile = [](int x, int z) { return z / 16 * 128 + x / 16; };
    auto height = [&](int x, int z) {
        const int cell = tile(x, z);
        const unsigned index = heights ? heights[cell] : grid[4 * cell + 3];
        return floor_height(terrain + 4 * index, x % 16, z % 16, layout);
    };
    for (std::size_t i = 0; i < open.size(); ++i) {
        const int from = open[i];
        const int x = from % side * 8 + 4, z = from / side * 8 + 4;
        const int level = height(x, z);
        for (Point d : {Point{-8, 0}, {8, 0}, {0, -8}, {0, 8}}) {
            const int nx = x + d.x, nz = z + d.y;
            if (nx < 0 || nz < 0 || nx >= 2048 || nz >= 2048) continue;
            const int next = nz / 8 * side + nx / 8;
            if (reached[next] || grid[4 * tile(nx, nz) + 2] == 255) continue;
            const int h = height(nx, nz);
            if (nx < bounds.left - 16 || nx >= bounds.right + 16 ||
                nz - h < bounds.top - 16 || nz - h >= bounds.bottom + 16) continue;
            const int middle = height(x + d.x / 2, z + d.y / 2);
            if (std::abs(level - middle) > 8 || std::abs(middle - h) > 8) continue;
            reached.set(next);
            open.push_back(next);
        }
    }
    std::erase_if(doors, [&](Doorway& door) {
        std::vector<int> group;
        std::bitset<128 * 128> checked;
        threshold_cells(grid, door.first_cell, checked, group);
        for (int cell : group) {
            const int x = (cell % 128) * 2, z = (cell / 128) * 2;
            // Walk-ons probe just ahead of the actor, including stairs
            // whose event tile is part of the wall beyond the landing.
            for (int j = -1; j <= 2; ++j) for (int i = -1; i <= 2; ++i) {
                if ((i < 0 || i > 1) && (j < 0 || j > 1)) continue;
                if (x + i >= 0 && x + i < side && z + j >= 0 && z + j < side && reached[(z + j) * side + x + i])
                    return false;
            }
        }
        const auto edge = std::pair{door.route, door.first_cell};
        door.puzzle = (puzzle_route && door.route == puzzle_route) ||
                      std::find(observed.begin(), observed.end(), edge) != observed.end();
        return !door.puzzle;
    });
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
                                     Point arrival, unsigned entrance, unsigned scripted_route = 0) {
    std::array<unsigned, 256> transitions{};
    bool any = false;
    for (unsigned at = events; ; at += 12) {
        if (!ram_record(at, 4)) return {};
        const auto* event = chamber.record(at);
        const unsigned type = Chamber::word(event);
        if (type == 0xffffffffu) break;
        if (!ram_record(at, 12)) return {};
        // Some town doors run an opening script. Only the named town threshold
        // supplied by its profile has a known transition for that script.
        const bool scripted = scripted_route && (type & 15) == 2 && event[4] == scripted_route;
        if (((type & 15) == 1 || scripted) && !transitions[event[4]]) {
            const int flag = Chamber::half(event + 6);
            if (flag == 0xffff || read_flag(chamber.ram, flag) == bool(flag & 0x1000)) {
                transitions[event[4]] = scripted ? scripted_route : Chamber::half(event + 8);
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
inline std::vector<Doorway> doorways(const Chamber& chamber, const MapImage& image, DoorGrid layout,
                                     unsigned field, unsigned actor_slot, unsigned entrance, unsigned scripted_route = 0) {
    const auto* state = chamber.record(field);
    const auto* layer = chamber.record(chamber.profile.layer_record_addr);
    const bool separate = layout == DoorGrid::SeparateHeight;
    const unsigned grid = Chamber::word(layer + (separate ? 0x30 : 0x2c));
    const unsigned heights = separate ? Chamber::word(layer + 0x34) : 0;
    if (!ram_record(grid, 128 * 128 * 4) || (separate && !ram_record(heights, 128 * 128))) return {};
    Point arrival;
    const unsigned spawn = Chamber::word(state);
    if (ram_record(spawn, 24)) {
        const auto* rec = chamber.record(spawn);
        if (Chamber::half(rec) == actor_slot)
            arrival = {Chamber::integer(rec + 8), Chamber::integer(rec + 16) - Chamber::integer(rec + 12)};
    }
    return doorways(chamber, image, layout, Chamber::word(state + 0x10), chamber.record(grid),
                    separate ? chamber.record(heights) : nullptr, arrival, entrance, scripted_route);
}
} // namespace gsr::companion_map
