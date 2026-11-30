// Walking on the world map samples a four-world-unit square in the tile's
// collision mask (Seal 08012204, Age 0802DAC0). Both games try the upper
// layer first and admit surface kinds 5 through 12 for a party on foot.
#pragma once
#include "companion_field_map.h"
#include "../engine/src/runtime/world_map_source.h"
#include <limits>
#include <queue>
#include <unordered_map>

namespace gsr::companion_map {
struct WorldFootpath {
    const gbarecomp::WorldMapSource& map;
    const std::uint8_t* masks;
    bool event_walls;
    int (*mask_set)(std::uint8_t) = nullptr;

    int surface(int x, int z) const {
        const int side = map.side_tiles();
        if (x < 0 || z < 0 || x >= side * 16 || z >= side * 16) return -1;
        const int cell = z / 32 * (side / 2) + x / 32;
        if (event_walls && map.cell_events()[cell] == 255) return -1;
        const int at = (z / 16) * side + x / 16;
        const auto* local_masks = masks + (mask_set ? mask_set(map.cell_attributes()[cell]) * 4096 : 0);
        for (int layer : {1, 0}) {
            const unsigned tile = map.tiles()[layer * side * side + at];
            const unsigned byte = local_masks[layer * 2048 + tile * 8 + ((z / 4) & 3) * 2 + ((x / 8) & 1)];
            const unsigned surface = (byte >> (x & 4 ? 4 : 0)) & 15;
            if (surface) return surface;
        }
        return 7;
    }
    bool passable(int x, int z) const {
        const int kind = surface(x, z);
        return kind >= 5 && kind <= 12;
    }
    bool step(Point from, Point to) const {
        return passable(to.x, to.y) && passable((from.x + to.x) / 2, (from.y + to.y) / 2) &&
            (from.x == to.x || from.y == to.y || (passable(to.x, from.y) && passable(from.x, to.y)));
    }
};

// Incremental A* on cell centers, with diagonal corner checks. The endpoint
// is the entrance actor's contact area, which can border impassable scenery.
struct WorldSearch {
    struct Node { int cell, distance, estimate; };
    struct Nearer {
        bool operator()(Node a, Node b) const {
            return a.estimate == b.estimate ? a.distance < b.distance : a.estimate > b.estimate;
        }
    };
    struct Back { int cell, distance, exit; };
    // A world cell is nonnegative. The complement of a room/landing key is
    // an indoor node. Keep each transition in the predecessor chain so the
    // field guide knows which side of a mountain pass to aim for.
    std::unordered_multimap<int, int> entrances;
    std::array<int, 256> terrain_exits{};
    int through = -1, leave_at = -1;
    std::priority_queue<Node, std::vector<Node>, Nearer> frontier;
    std::unordered_map<int, Back> visited;
    std::vector<Point> path;
    int side = 0;
    Point end, origin, alternate;
    int start_cell = -1;
    bool finished = false, explore = false;

    int cell_at(Point p) const { return p.y / 8 * side + p.x / 8; }
    Point center(int cell) const { return {(cell % side) * 8 + 4, (cell / side) * 8 + 4}; }
    // A confirmed onward voyage offers a second way to finish the trip.
    // Queue its full cost so a short walk along the same coast still wins.
    static constexpr int voyage_end = std::numeric_limits<int>::min();
    Point ship;
    int voyage_cost = 0;
    bool board = false;
    static int distance_to(Point p, Point to) {
        const int x = std::abs(p.x - to.x) / 8, z = std::abs(p.y - to.y) / 8;
        return 10 * std::max(x, z) + 4 * std::min(x, z);
    }
    int estimate(Point p) const {
        const int direct = distance_to(p, end);
        return ship.x < 0 ? direct : std::min(direct, std::max(0, distance_to(p, ship) - 56) + voyage_cost);
    }
    void start(int tiles, Point from, Point target, Point other = {}, Point moored = {}, int sailing_cost = 0) {
        *this = {};
        side = tiles * 2;
        end = target;
        origin = from;
        alternate = other;
        ship = moored;
        voyage_cost = sailing_cost;
        seed();
    }
    void seed() {
        for (Point p : {origin, alternate}) {
            if (p.x < 0 || p.y < 0 || p.x >= side * 8 || p.y >= side * 8) continue;
            const int cell = cell_at(p);
            visited.emplace(cell, Back{-1, 0, -1});
            frontier.push({cell, 0, estimate(p)});
        }
    }
    void entrance(Point point, int landing, int radius = 12) {
        if (point.x < 0 || point.y < 0) return;
        const int x = point.x / 8, z = point.y / 8;
        const int cells = (radius + 7) / 8;
        for (int row = std::max(0, z - cells); row <= std::min(side - 1, z + cells); ++row)
            for (int col = std::max(0, x - cells); col <= std::min(side - 1, x + cells); ++col) {
                const int cell = row * side + col;
                const auto p = center(cell);
                if (std::abs(p.x - point.x) + std::abs(p.y - point.y) <= radius)
                    entrances.emplace(cell, landing);
            }
    }
    void finish(int cell) {
        // Unwind from the goal. At each passage keep the walk before it.
        int after = -1;
        for (int at = cell; at != -1; at = visited.at(at).cell) {
            if (at < 0) {
                if (after >= 0) leave_at = visited.at(after).exit;
                through = ~at;
                path.clear();
            } else path.push_back(center(at));
            after = at;
        }
        start_cell = after;
        std::reverse(path.begin(), path.end());
        if (through < 0 && !board) path.push_back(end);
        finished = true;
    }
    template<class ExpandRoom, class CanBoard>
    void advance(const WorldFootpath& ground, ExpandRoom expand_room, CanBoard can_board) {
        auto relax = [&](int from, int cell, int distance, int remaining, int exit = -1) {
            auto [it, fresh] = visited.try_emplace(cell, Back{from, distance, exit});
            if (!fresh && distance >= it->second.distance) return;
            it->second = {from, distance, exit};
            frontier.push({cell, distance, distance + remaining});
        };
        for (int budget = 1400; budget && !frontier.empty(); --budget) {
            const auto n = frontier.top();
            frontier.pop();
            if (visited.at(n.cell).distance != n.distance) continue;
            if (n.cell == voyage_end) {
                board = true;
                finish(visited.at(n.cell).cell);
                return;
            }
            if (n.cell < 0) {
                expand_room(~n.cell, [&](int key, Point arrival) {
                    if ((key >> 16) == 2) {
                        if (arrival.x >= 0 && arrival.y >= 0 && arrival.x < side * 8 && arrival.y < side * 8)
                            relax(n.cell, cell_at(arrival), n.distance + 40, estimate(arrival), key);
                    } else {
                        relax(n.cell, ~key, n.distance + 40, n.estimate - n.distance);
                    }
                });
                break; // At most one speculative chamber per map sample.
            }
            const Point p = center(n.cell);
            if (std::abs(p.x - end.x) + std::abs(p.y - end.y) <= 12) {
                finish(n.cell);
                return;
            }
            const int tile = p.y / 32 * (ground.map.side_tiles() / 2) + p.x / 32;
            const int crossing = terrain_exits[ground.map.cell_events()[tile]];
            if (crossing) relax(n.cell, ~crossing, n.distance + 40, estimate(p));
            const auto [first, last] = entrances.equal_range(n.cell);
            for (auto it = first; it != last; ++it) {
                if (it->second >= 0) relax(n.cell, ~it->second, n.distance + 40, estimate(p));
            }
            // Stepping onto an active walk-on takes the party off the road.
            // A placement can be right beside its own trigger on departure.
            if ((crossing || first != last) && visited.at(n.cell).exit < 0 &&
                (std::abs(p.x - origin.x) + std::abs(p.y - origin.y) > 12) &&
                (alternate.x < 0 || std::abs(p.x - alternate.x) + std::abs(p.y - alternate.y) > 12)) continue;
            if (ship.x >= 0 && std::abs(p.x - ship.x) <= 44 && std::abs(p.y - ship.y) <= 44 &&
                ground.passable(p.x, p.y) && can_board(p))
                relax(n.cell, voyage_end, n.distance + voyage_cost, 0);
            for (int dz : {-8, 0, 8}) for (int dx : {-8, 0, 8}) {
                if (!dx && !dz) continue;
                const Point next{p.x + dx, p.y + dz};
                if (!ground.step(p, next)) continue;
                const int cell = n.cell + dx / 8 + side * (dz / 8);
                const int distance = n.distance + (dx && dz ? 14 : 10);
                relax(n.cell, cell, distance, estimate(next));
            }
        }
        if (!frontier.empty()) return;
        if (!explore && !entrances.empty()) {
            // A place may connect two stretches of road through a puzzle.
            // Offer the walk to that place separately from an established
            // footpath. Its live floor decides when a doorway is reachable.
            explore = true;
            visited.clear();
            seed();
        } else finished = true;
    }
};
}
