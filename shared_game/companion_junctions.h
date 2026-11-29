// Locate visited junctions through the current field exits and the party's
// saved marks. Advance the breadth-first search one preview per Map tick.
#pragma once
#include "companion_chamber_preview.h"
#include "companion_door_trail.h"
#include <set>

namespace gsr::companion_map {
inline int junction_number(unsigned room, const std::vector<Doorway>& doors, const DoorTrail& trail) {
    if (doors.size() < 3) return 0;
    int first = trail.next_number();
    for (const auto& d : doors) {
        int number = trail.number({room, d.route, d.first_cell});
        if (number) first = std::min(first, number);
    }
    return first;
}

struct Junction {
    int number, location, distance;
    Threshold first_door;
};

class JunctionRoutes {
    struct Step {
        int location, distance;
        Threshold first_door, departure;
    };
    std::vector<Step> frontier;
    std::size_t head = 0;
    std::set<int> expanded, found;
    int origin = 0;

    void exits(ChamberReader& reader, const DoorTrail& trail, const std::vector<Doorway>& doors,
               int key, int distance, Threshold first) {
        const unsigned room = unsigned(key) >> 16;
        for (const auto& d : doors) {
            Threshold door{room, d.route, d.first_cell};
            if (!trail.contains(door)) continue;
            const int to = reader.destination(room, key & 0xffff, d.route);
            if (to < (3 << 16) || expanded.contains(to)) continue;
            frontier.push_back({to, distance + 1, distance ? first : door, door});
        }
    }

    void add_picture(const MapImage& image) {
        constexpr int w = 64, h = 48;
        const int width = std::clamp(image.width * h / image.height, 1, w);
        const int height = std::clamp(image.height * w / image.width, 1, h);
        auto start = pictures.size();
        pictures.resize(start + w * h, 0);
        for (int y = 0; y < height; ++y) {
            auto dst = start + (y + (h - height) / 2) * w + (w - width) / 2;
            for (int x = 0; x < width; ++x)
                pictures[dst + x] = image.pixels[(y * image.height / height) * image.width + x * image.width / width];
        }
    }

public:
    std::vector<Junction> choices;
    std::vector<std::uint16_t> pictures; // one 64 × 48 tile per destination row

    bool searching(int goal = 0) const { return head < frontier.size() && !found.contains(goal); }

    void start(ChamberReader& reader, const DoorTrail& trail, int key, const std::vector<Doorway>& doors) {
        *this = {};
        origin = junction_number(unsigned(key) >> 16, doors, trail);
        expanded.insert(key);
        exits(reader, trail, doors, key, 0, {});
    }

    void advance(ChamberReader& reader, const DoorTrail& trail) {
        while (searching()) {
            const auto step = frontier[head++];
            if (expanded.contains(step.location)) continue;
            const unsigned room = unsigned(step.location) >> 16, entry = step.location & 0xffff;
            ChamberPreview chart;
            if (!reader.draw(room, entry, chart)) return;
            const auto [back, ambiguous] = return_door(chart.doors, entry);
            if (!back || ambiguous || !trail.contains({room, entry, back->first_cell}) ||
                reader.destination(room, entry, entry) != int((step.departure.room << 16) | step.departure.route))
                return;
            expanded.insert(step.location);
            const int number = junction_number(room, chart.doors, trail);
            if (number && number != origin && found.insert(number).second) {
                choices.push_back({number, step.location, step.distance, step.first_door});
                add_picture(chart.image);
            }
            exits(reader, trail, chart.doors, step.location, step.distance, step.first_door);
            return;
        }
    }
};
} // namespace gsr::companion_map
