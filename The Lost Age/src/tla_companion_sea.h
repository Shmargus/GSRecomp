#pragma once
#include "../../shared_game/companion_sea_passage.h"
#include <climits>
#include <queue>

namespace gsr::companion_map::tla::sea {
inline bool contains(unsigned room) { return room == 197 || room == 198; }

// The two native whirlpool patterns share their eight surrounding sectors
// with the rock puzzle. The central tile selects the sense of rotation.
constexpr Point sectors[] = {{0,1},{1,1},{1,0},{1,-1},{0,-1},{-1,-1},{-1,0},{-1,1}};
inline Point hub(Point p, Point sector) {
    return {p.x / 32 * 32 + 16 - 32 * sector.x,
            p.y / 32 * 32 + 16 - 32 * sector.y};
}
inline bool whirlpool(int event) { return (event >= 30 && event <= 37) || event == 40 || event == 41; }

struct Drift { double x = 0, y = 0; };
template<class Event>
Drift drift(Point p, int e, Event event) {
    if (!whirlpool(e)) return {};
    const bool rim = e < 40;
    const auto origin = hub(p, rim ? sectors[e - 30] : Point{0, 0});
    const int x = p.x - origin.x, y = p.y - origin.y;
    // The field handler turns the hull position by 1/128 revolution per
    // frame. It also draws the outer rim and the core toward the centre.
    const double sine = (event(origin) == 40 ? -803. : 803.) / 16384;
    const double pull = rim ? (x * x + y * y > 46 * 46 ? .5 : 0) : (x * x + y * y > 16 ? .2 : 0);
    const auto inward = [&](int v) { return v < 0 ? pull : -pull; };
    return {-y * sine - x * 20 / 16384. + inward(x), x * sine - y * 20 / 16384. + inward(y)};
}
inline bool load(gba::GbaBus& bus, ChamberReader& reader, int key, SeaFloor& floor) {
    const int room = key >> 16, entry = key & 65535;
    // These callbacks pass a route number to the loader. The exit table
    // supplies the actual next room and spawn for this cartridge.
    if (!reader.sea_floor(room, entry, [&](unsigned event) {
        if (room == 197 && event == 49) return read_flag(bus.ewram_ptr(), 0x8dd) ? 1 : 4;
        if (room == 198 && entry > 4 && (event == 1 || event == 2)) return int(event + 3);
        return -1;
    }, floor)) return false;
    if (room == 198) {
        // The room initializer (02009DD2..02009E9A) places intact Grind
        // rocks and stamps their four cells after loading the sheet. Their
        // positions and flags are immediate operands, absent from the grid.
        auto rock = [&](int x, int z, unsigned flag) {
            if (read_flag(bus.ewram_ptr(), flag)) return;
            const int width = (floor.bounds.right + 15) / 16;
            for (int j = z / 2; j <= z / 2 + 1; ++j)
                for (int i = x / 2; i <= x / 2 + 1; ++i)
                    if (floor.bounds.contains(i * 16 + 8, j * 16 + 8)) floor.cells[j * width + i] = 255;
        };
        if (entry > 4) rock(0x59, 0x55, 0xa95);
        else if (read_flag(bus.ewram_ptr(), 0x940)) {
            rock(0x15, 0x17, 0xa90);
            rock(0x25, 0x11, 0xa91);
            rock(0x2f, 0x1b, 0xa93);
            rock(0x3b, 0x13, 0xa94);
        }
    }
    return true;
}

inline std::vector<SeaExit> routes(gba::GbaBus& bus, const SeaFloor& chart, Point from, bool live) {
    const auto rect = chart.bounds;
    const int width = (rect.right + 15) / 16, cells = int(chart.cells.size());
    if (!cells || !rect.contains(from.x, from.y)) return {};
    const auto* grid = chart.cells.data();
    const std::uint8_t* layer = nullptr;
    if (live) {
        const auto& profile = field_game_profile();
        const auto addr = bus.read32(profile.layer_record_addr + profile.layer_record_bytes + 0x30);
        if (!ram_block(addr, 4 * (128 * ((rect.bottom - 1) / 16) + width), 4)) return {};
        layer = bus.ewram_ptr() + (addr - 0x02000000u);
    }
    auto event = [&](int cell) {
        return layer ? layer[4 * (128 * (cell / width) + cell % width) + 2] : grid[cell];
    };
    auto center = [&](int cell) { return Point{cell % width * 16 + 8, cell / width * 16 + 8}; };
    // While the clock is stopped the ship has 120 frames at one pixel per
    // frame. Allow seven full tiles, and re-read the saved clock on each tick.
    constexpr int calm_range = 7;
    int calm = 0;
    if (live && read_flag(bus.ewram_ptr(), 0x200)) {
        const unsigned elapsed = bus.read32(0x02002354u) - bus.read32(0x0200234cu);
        calm = elapsed < 120 ? int(120 - elapsed + 15) / 16 : 0;
        calm = std::min(calm, calm_range);
    }
    auto event_at = [&](Point p) {
        return rect.contains(p.x, p.y) ? int(event(p.y / 16 * width + p.x / 16)) : 255;
    };
    const int first = from.y / 16 * width + from.x / 16;
    const int start = calm * cells + first;
    struct Back { int cost = INT_MAX, parent = -1; };
    std::vector<Back> reached((1 + calm_range) * cells);
    using Node = std::pair<int, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> queue;
    reached[start].cost = 0;
    queue.emplace(0, start);
    const bool puzzle_hints = live && gbarecomp::game_option_get(gbarecomp::kOptionFieldPuzzleHints, 0);
    std::set<int> found;
    std::vector<SeaExit> result;
    constexpr Point directions[] = {{1,0},{0,1},{-1,0},{0,-1},{1,1},{-1,1},{-1,-1},{1,-1}};
    while (!queue.empty()) {
        auto [cost, id] = queue.top();
        queue.pop();
        if (cost != reached[id].cost) continue;
        const int cell = id % cells, left = id / cells, e = event(cell);
        const auto target = chart.exits[e];
        if (target && (cell != first || id == start)) {
            if (found.insert(target).second) {
                SeaExit exit{target, cost, "Sail through the passage", {}, {}};
                for (int k = live ? id : -1; k >= 0; k = reached[k].parent) {
                    const int prev = reached[k].parent, at = k % cells;
                    if (puzzle_hints && prev >= 0 && at == prev % cells) {
                        exit.path.clear();
                        // The eight 32-unit sectors share one central rock.
                        exit.path.push_back(hub(center(at), sectors[event(at) - 50]));
                        exit.cue = "Circle the marked rock until the current stops";
                    } else if (puzzle_hints && event(at) == 5 && chart.scripts[5] && !read_flag(bus.ewram_ptr(), 0x940)) {
                        exit.path.clear();
                        exit.cue = "Use the {Trident} against {Poseidon}"; // names from the cartridge
                    }
                    exit.path.push_back(center(at));
                }
                std::reverse(exit.path.begin(), exit.path.end());
                if (calm) exit.cue = "Cross the current";
                if (live && chart.scripts[event(first)] && whirlpool(event(first)) && exit.path.size() > 1) {
                    // Show the way out on the chart. The arrow indicates
                    // where to steer while the water moves the hull sideways.
                    const auto water = drift(from, event(first), event_at);
                    auto ahead = std::find_if(exit.path.begin() + 1, exit.path.end(), [&](Point p) {
                        return std::hypot(p.x - from.x, p.y - from.y) > 12;
                    });
                    if (ahead != exit.path.end()) {
                        const double x = ahead->x - from.x, y = ahead->y - from.y, length = std::hypot(x, y);
                        const double dx = x / length, dy = y / length;
                        const double cross = std::clamp(water.y * dx - water.x * dy, -.95, .95);
                        const double forward = std::sqrt(1 - cross * cross);
                        exit.helm = {from.x + int(std::lround(24 * (dx * forward + dy * cross))),
                                     from.y + int(std::lround(24 * (dy * forward - dx * cross)))};
                        exit.cue = "Steer with the whirlpool";
                    }
                }
                result.push_back(std::move(exit));
            }
            if (cell != first) continue;
        }
        auto relax = [&](int next, int power, int step) {
            const int k = power * cells + next;
            if (cost + step >= reached[k].cost) return;
            reached[k] = {cost + step, id};
            queue.emplace(cost + step, k);
        };
        if (!left && e >= 50 && e <= 57 && chart.scripts[e])
            relax(cell, calm_range, 320);
        const auto p = center(cell);
        const auto water = chart.scripts[e] ? drift(p, e, event_at) : Drift{};
        const bool spinning = whirlpool(e) && chart.scripts[e];
        for (int d = 0; d < (spinning ? 8 : 4); ++d) {
            if (e >= 45 && e <= 48 && chart.scripts[e] && (!left || chart.scripts[e] != 0x200) && d != e - 45) continue;
            const auto dir = directions[d];
            if (!rect.contains(p.x + dir.x * 16, p.y + dir.y * 16)) continue;
            const int next = cell + dir.x + dir.y * width;
            const int v = event(next);
            if (v == 255 || (v == 44 && chart.scripts[v])) continue;
            if (d >= 4 && (event(cell + dir.x) == 255 || event(cell + dir.y * width) == 255)) continue;
            const double unit = d >= 4 ? .70710678 : 1;
            const double side = (water.y * dir.x - water.x * dir.y) * unit;
            // A one-pixel helm cannot hold a course straight across faster
            // water. Ride the rotation to the side that opens onto the exit.
            const double along = (water.x * dir.x + water.y * dir.y) * unit;
            const double speed = std::sqrt(std::max(0., 1 - side * side)) + along;
            // The hull can approach a tile boundary nearer the vortex core
            // than its sampled centre. Price these edges as a slower arc.
            const int step = int(std::ceil(16 / (unit * std::max(.16, speed)) +
                                           40 * std::max(0., std::abs(side) - 1)));
            relax(next, std::max(0, left - (d >= 4 ? 2 : 1)), step);
        }
    }
    return result;
}

inline const SeaPassage passage{contains, load, routes};
}
