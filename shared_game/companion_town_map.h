// Walking routes between the town gate and the two recovery counters.
// Street arms start at a common intersection and run to their respective doors.
// Positions are field coordinates projected onto the ground art (x, z - height).
#pragma once
#include "companion_field_map.h"
#include <cmath>
#include <limits>
#include <span>

namespace gsr::companion_map {
struct TownMap {
    struct Service {
        int interior; // packed room and entrance; both titles share interior sheets
        unsigned street_route;
        std::span<const Point> street, counter_to_exit;
    };
    unsigned room;
    std::span<const Point> gate;
    Service services[2]; // Sanctum, inn

    int interior_service(int key) const {
        for (int i = 0; i < 2; ++i)
            if (services[i].interior == key) return i;
        return -1;
    }
    bool contains(int key) const { return (unsigned(key) >> 16) == room || interior_service(key) >= 0; }

    // Start the visible line at the nearest point on the street. A player who
    // leaves it can rejoin, turn back or change destinations from either arm.
    void walking_line(int key, int goal, Point party, Point door_pin, const Chamber& chamber,
                      const MapImage& image, std::vector<int>& line) const {
        if (party.x < 0) return;
        const auto& target = services[goal];
        const bool outside = (unsigned(key) >> 16) == room;
        const int inside = interior_service(key);
        if (!outside && inside < 0) return;
        const auto onward = outside ? target.street : services[inside].counter_to_exit;
        std::span<const Point> approach = onward;
        unsigned segment = 0;
        Point join;
        int nearest = std::numeric_limits<int>::max();
        auto consider = [&](std::span<const Point> arm) {
            for (unsigned i = 1; i < arm.size(); ++i) {
                const Point a = arm[i - 1], b = arm[i];
                const int dx = b.x - a.x, dy = b.y - a.y;
                const double t = std::clamp(double((party.x - a.x) * dx + (party.y - a.y) * dy) /
                                            (dx * dx + dy * dy), 0., 1.);
                const Point spot{a.x + int(std::lround(t * dx)), a.y + int(std::lround(t * dy))};
                const int x = spot.x - party.x, y = spot.y - party.y;
                const int distance = x * x + y * y;
                if (distance < nearest) {
                    nearest = distance;
                    approach = arm;
                    segment = i;
                    join = spot;
                }
            }
        };
        consider(onward);
        if (outside) {
            consider(gate);
            consider(services[1 - goal].street);
        }
        auto append = [&](Point pin) {
            if (pin.x >= 0 && (line.empty() || line[line.size() - 2] != pin.x || line.back() != pin.y))
                line.insert(line.end(), {pin.x, pin.y});
        };
        auto plot = [&](Point p) { append(chamber.chart_point(p, image)); };
        plot(join);
        // Inside the selected building the same aisle leads from the entrance
        // to the counter. Selecting the other service reverses that walk.
        if (inside == goal || approach.data() != onward.data()) {
            while (segment) plot(approach[--segment]);
        }
        if (inside == goal) return;
        for (; segment < onward.size(); ++segment) plot(onward[segment]);
        append(door_pin);
    }
};
} // namespace gsr::companion_map
