// Surveyed town lanes and aisles. Coordinates are projected onto the ground
// art (x, z - height). Walks meet at shared points, including forks and loops.
#pragma once
#include "companion_field_map.h"
#include <cmath>
#include <limits>
#include <span>

namespace gsr::companion_map {
struct TownMap {
    using Walk = std::span<const Point>;
    struct Service {
        int interior; // packed room and entrance, or -1 for an outdoor stop
        unsigned street_route;
        Walk street, aisle; // street ends at the stop or door; aisle starts at the door
    };
    unsigned room;
    Service services[6]; // Sanctum, inn, weapons, armor, items, town gate
    Walk cross_street{}; // an additional connection between streets

    bool outside(int key) const { return (unsigned(key) >> 16) == room; }
    bool contains(int key) const {
        return outside(key) || std::any_of(std::begin(services), std::end(services),
            [key](const Service& s) { return s.interior >= 0 && s.interior == key; });
    }
};

struct WalkNetwork {
    struct Corner {
        Point point;
        double remaining = std::numeric_limits<double>::infinity();
        int next = -1;
    };
    struct Lane { int a, b; double length; };
    std::vector<Corner> corners;
    std::vector<Lane> lanes;

    int corner(Point p) {
        for (int i = 0; i < int(corners.size()); ++i)
            if (corners[i].point.x == p.x && corners[i].point.y == p.y) return i;
        corners.push_back({p});
        return int(corners.size()) - 1;
    }
    void add(std::span<const Point> walk) {
        if (walk.empty()) return;
        int a = corner(walk.front());
        for (Point p : walk.subspan(1)) {
            const int b = corner(p);
            const Point from = corners[a].point;
            if (a != b) lanes.push_back({a, b, std::hypot(p.x - from.x, p.y - from.y)});
            a = b;
        }
    }

    void lead_to(Point end) {
        if (end.x < 0) return;
        corners[corner(end)].remaining = 0;
        // Propagate the shortest remaining distance from each fork to the stop.
        bool changed;
        do {
            changed = false;
            for (const auto& lane : lanes) {
                int near = lane.a, far = lane.b;
                if (corners[near].remaining > corners[far].remaining) std::swap(near, far);
                const double distance = corners[near].remaining + lane.length;
                if (distance < corners[far].remaining) {
                    corners[far].remaining = distance;
                    corners[far].next = near;
                    changed = true;
                }
            }
        } while (changed);
    }

    template<class Visit>
    bool trace(Point party, Visit visit, double max_join = std::numeric_limits<double>::infinity()) const {
        if (party.x < 0 || lanes.empty()) return false;
        Point join;
        int next = -1;
        double nearest = std::numeric_limits<double>::infinity(), remaining = nearest;
        for (const auto& lane : lanes) {
            const Point a = corners[lane.a].point, b = corners[lane.b].point;
            const int dx = b.x - a.x, dy = b.y - a.y;
            const double t = std::clamp(double((party.x - a.x) * dx + (party.y - a.y) * dy) /
                                        (dx * dx + dy * dy), 0., 1.);
            const Point spot{a.x + int(std::lround(t * dx)), a.y + int(std::lround(t * dy))};
            const int x = party.x - spot.x, y = party.y - spot.y;
            const int distance = x * x + y * y;
            const double via_a = corners[lane.a].remaining + t * lane.length;
            const double via_b = corners[lane.b].remaining + (1 - t) * lane.length;
            const double walk = std::min(via_a, via_b);
            if (distance < nearest || (distance == nearest && walk < remaining)) {
                nearest = distance;
                remaining = walk;
                next = via_a < via_b ? lane.a : lane.b;
                join = spot;
            }
        }
        if (nearest > max_join * max_join) return false;
        visit(join);
        for (; next >= 0; next = corners[next].next) visit(corners[next].point);
        return true;
    }
};

inline void append_walk_point(std::vector<int>& line, Point pin) {
    if (pin.x >= 0 && (line.empty() || line[line.size() - 2] != pin.x || line.back() != pin.y))
        line.insert(line.end(), {pin.x, pin.y});
}

struct TownWalk : WalkNetwork {
    int room_key = -1;

    // A new destination gets a fresh TownWalk. Rebuild its directions at a
    // doorway, then reuse them while the party moves or steps off the line.
    void enter(const TownMap& town, int key, const TownMap::Service& target) {
        if (room_key == key) return;
        room_key = key;
        lanes.clear();
        corners.clear();
        Point end;
        if (town.outside(key)) {
            for (const auto& service : town.services) add(service.street);
            add(town.cross_street);
            end = target.street.back();
        } else {
            for (const auto& service : town.services) {
                if (service.interior != key) continue;
                add(service.aisle);
                end = service.aisle.front();
            }
            if (target.interior == key) end = target.aisle.back();
        }
        lead_to(end);
    }

    void draw(Point party, Point door_pin, const Chamber& chamber, const MapImage& image, std::vector<int>& line) const {
        if (trace(party, [&](Point p) { append_walk_point(line, chamber.chart_point(p, image)); }))
            append_walk_point(line, door_pin);
    }
};
} // namespace gsr::companion_map
