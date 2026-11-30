// Surface sailing and the shore-to-destination walk on The Lost Age's world chart.
#pragma once
#include "companion_world_walk.h"
#include <cmath>

namespace gsr::companion_map {
// The Lost Age uses the same climate masks for the hull and for Felix.
// Angles use the cartridge's 1024-entry signed Q14 sine table (08002096).
struct ShipCourse {
    const WorldFootpath& ground;
    const std::uint8_t* sine;
    int component(int angle) const {
        const auto* p = sine + 2 * (((unsigned(angle) + 32) >> 6) & 1023);
        return std::int16_t(p[0] | p[1] << 8);
    }
    Point ahead(Point fixed, int angle, int units) const {
        return {(fixed.x + units * 4 * component(angle + 0x4000)) >> 16,
                (fixed.y + units * 4 * component(angle)) >> 16};
    }
    static Point fixed(Point p) { return {p.x * 65536, p.y * 65536}; }
    bool water(Point p) const {
        const int kind = ground.surface(p.x, p.y);
        return (kind >= 1 && kind <= 4) || kind == 6;
    }
    // The surface helm at 08028534 probes eight units forward, both 1/16
    // turns and both 1/8 turns. Only plot headings the hull can hold.
    bool clear(Point from, int angle) const {
        for (int offset : {0, -0x1000, 0x1000, -0x2000, 0x2000})
            if (!water(ahead(fixed(from), angle + offset, 8))) return false;
        return true;
    }
    // World event FC (020086D0) tests 24 units along the ship's facing.
    // Its two adjustments at +4 affect height, which foot collision ignores.
    Point landing(Point ship_fixed, int angle) const {
        const int kind = ground.surface(ship_fixed.x >> 16, ship_fixed.y >> 16);
        if (kind < 1 || kind > 12) return {};
        const Point shore = ahead(ship_fixed, angle, 24);
        if (!ground.passable(shore.x, shore.y) || !ground.passable(shore.x + 6, shore.y) ||
            !ground.passable(shore.x - 6, shore.y)) return {};
        const int cell = shore.y / 32 * (ground.map.side_tiles() / 2) + shore.x / 32;
        if (kind <= 3 && !(ground.map.cell_attributes()[cell] & 0x40)) return {};
        return shore;
    }
};

// Search back from the destination. A water node can join the foot search
// only by landing towards a known walk to the goal. This avoids speculative
// dungeon loads at every port passed by the ship.
struct CoastalSearch {
    struct Back { int next, distance, heading; bool settled = false; };
    std::priority_queue<WorldSearch::Node, std::vector<WorldSearch::Node>, WorldSearch::Nearer> frontier;
    std::unordered_map<int, Back> visited;
    std::vector<Point> path;
    Point origin, shore;
    std::vector<Point> inland;
    int heading = -1, distance = 0;
    int side = 0;
    bool finished = false;
    // Four-by-four blocks of search nodes, with a whole block of clearance.
    // In open sea their centers connect directly. Keep the full eight-unit
    // grid wherever the hull might hit an obstacle or make a landing.
    std::vector<std::uint8_t> water_blocks, open_blocks;

    // Turning the bow moves the hull. Accept a different jump along the
    // beach when its actual footprint connects to the planned inland walk.
    bool joins_walk(const WorldFootpath& ground, Point land) const {
        if (land.x < 0 || std::hypot(land.x - shore.x, land.y - shore.y) > 48) return false;
        for (auto p : inland) {
            const int dx = p.x - land.x, dz = p.y - land.y;
            const int steps = std::max(std::abs(dx), std::abs(dz));
            if (steps > 32) continue;
            Point prev = land;
            bool clear = true;
            for (int i = 1; i <= steps && clear; ++i) {
                const Point next{land.x + dx * i / steps, land.y + dz * i / steps};
                clear = ground.step(prev, next);
                prev = next;
            }
            if (clear) return true;
        }
        return false;
    }
    int cell(Point p) const { return p.y / 8 * side + p.x / 8; }
    Point center(int id) const { return {id % side * 8 + 4, id / side * 8 + 4}; }
    bool open_sea(const WorldFootpath& ground, Point p) {
        const int width = side / 4, x = p.x / 32, z = p.y / 32;
        if (x <= 0 || z <= 0 || x >= width - 1 || z >= width - 1) return false;
        auto& open = open_blocks[z * width + x];
        if (!open) {
            open = 2;
            for (int row = z - 1; row <= z + 1; ++row) for (int col = x - 1; col <= x + 1; ++col) {
                auto& water = water_blocks[row * width + col];
                if (!water) {
                    water = 2;
                    for (int j = 0; j < 32 && water == 2; j += 4) for (int i = 0; i < 32; i += 4) {
                        const int kind = ground.surface(col * 32 + i, row * 32 + j);
                        if (kind < 1 || kind > 4) { water = 1; break; }
                    }
                }
                if (water == 1) { open = 1; return false; }
            }
        }
        return open == 2;
    }
    Point water_node(const WorldFootpath& ground, Point p) {
        return open_sea(ground, p) ? Point{p.x / 32 * 32 + 12, p.y / 32 * 32 + 12} : p;
    }
    static int cost(Point a, Point b) {
        const int dx = std::abs(a.x - b.x), dz = std::abs(a.y - b.y);
        return (10 * std::max(dx, dz) + 4 * std::min(dx, dz)) / 8;
    }
    void push(Point at, bool water, int next, int distance, int heading = -1) {
        const int id = cell(at) + (water ? side * side : 0);
        auto [it, fresh] = visited.try_emplace(id, Back{next, distance, heading});
        if (!fresh && (it->second.settled || distance >= it->second.distance)) return;
        it->second = {next, distance, heading};
        frontier.push({id, distance, distance + 2 * cost(at, origin)});
    }
    void start(const WorldFootpath& ground, Point from, Point end) {
        *this = {};
        origin = from;
        side = ground.map.side_tiles() * 2;
        water_blocks.resize(side / 4 * (side / 4));
        open_blocks.resize(water_blocks.size());
        const Point middle = center(cell(end));
        for (int dz : {-8, 0, 8}) for (int dx : {-8, 0, 8}) {
            const Point p{middle.x + dx, middle.y + dz};
            if (std::abs(p.x - end.x) + std::abs(p.y - end.y) <= 12 && ground.passable(p.x, p.y))
                push(p, false, -1, 0);
        }
    }
    void advance(const ShipCourse& ship, const WorldSearch& road, Point end) {
        const int water = side * side;
        static constexpr Point directions[] = {{8, 0}, {8, 8}, {0, 8}, {-8, 8},
                                                {-8, 0}, {-8, -8}, {0, -8}, {8, -8}};
        const int goal = cell(water_node(ship.ground, origin));
        for (int budget = 900; budget && !frontier.empty(); --budget) {
            const auto n = frontier.top();
            frontier.pop();
            auto& trace = visited.at(n.cell);
            if (trace.distance != n.distance || trace.settled) continue;
            trace.settled = true;
            const bool afloat = n.cell >= water;
            const Point p = center(afloat ? n.cell - water : n.cell);
            if (afloat && goal == n.cell - water) {
                distance = n.distance;
                int id = n.cell;
                for (; id >= water; id = visited.at(id).next) {
                    const auto helm = center(id - water);
                    if (!path.empty()) {
                        const Point from = path.back();
                        const int dx = helm.x - from.x, dz = helm.y - from.y;
                        const int steps = (std::max(std::abs(dx), std::abs(dz)) + 7) / 8;
                        for (int i = 1; i < steps; ++i) path.push_back({from.x + dx * i / steps, from.y + dz * i / steps});
                    }
                    path.push_back(helm);
                    const int angle = visited.at(id).heading;
                    if (angle >= 0) {
                        heading = angle;
                        shore = ship.landing(ShipCourse::fixed(helm), angle);
                    }
                }
                for (; id >= 0; id = visited.at(id).next) inland.push_back(center(id));
                visited.clear();
                frontier = {};
                finished = true;
                return;
            }
            if (afloat && open_sea(ship.ground, p)) {
                // Each member of the surrounding ring can reach this block
                // on a clear heading, including the approaches from a coast.
                const Point corner{p.x - 12, p.y - 12};
                for (int z = -4; z <= 36; z += 8) for (int x = -4; x <= 36; x += 8) {
                    if (x > -4 && x < 36 && z > -4 && z < 36) continue;
                    const Point prev = water_node(ship.ground, {corner.x + x, corner.y + z});
                    push(prev, true, n.cell, n.distance + cost(prev, p));
                }
                continue;
            }
            if (!afloat && std::abs(p.x - end.x) + std::abs(p.y - end.y) > 12) {
                const int tile = p.y / 32 * (side / 4) + p.x / 32;
                if (road.terrain_exits[ship.ground.map.cell_events()[tile]] || road.entrances.contains(n.cell)) continue;
            }
            for (int i = 0; i < 8; ++i) {
                const auto d = directions[i];
                const int angle = i * 0x2000;
                const Point prev{p.x - d.x, p.y - d.y};
                const int distance = n.distance + (i % 2 ? 14 : 10);
                if (afloat) {
                    const Point mid{(prev.x + p.x) / 2, (prev.y + p.y) / 2};
                    if (ship.water(prev) && ship.clear(prev, angle) && ship.clear(mid, angle) && ship.clear(p, angle)) {
                        const auto node = water_node(ship.ground, prev);
                        push(node, true, n.cell, n.distance + cost(node, p));
                    }
                } else {
                    if (ship.ground.passable(prev.x, prev.y) && ship.ground.step(prev, p))
                        push(prev, false, n.cell, distance);
                    // Invert the 24-unit disembark, then snap the hull to its
                    // grid center and recheck the game's exact landing there.
                    const Point behind = ship.ahead(ShipCourse::fixed(p), angle + 0x8000, 24);
                    if (behind.x < 0 || behind.y < 0 || behind.x >= side * 8 || behind.y >= side * 8) continue;
                    const Point helm = center(cell(behind));
                    if (!ship.water(helm)) continue;
                    const Point land = ship.landing(ShipCourse::fixed(helm), angle);
                    if (land.x >= 0 && cell(land) == n.cell && ship.ground.step(land, p))
                        push(helm, true, n.cell, n.distance + 40, angle);
                }
            }
        }
        finished = frontier.empty();
        if (finished) visited.clear();
    }
};
} // namespace gsr::companion_map
