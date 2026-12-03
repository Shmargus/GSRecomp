// Find destinations in visited chambers through the current field exits and the party's
// saved marks. Advance the breadth-first search one preview per Map tick.
#pragma once
#include "companion_chamber_preview.h"
#include "companion_door_trail.h"
#include "treasure_tracker.h"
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

struct ChartChest { int number; Point pin, at{}; int height = 0; }; // `at`, `height`: the live chest's raw x/z and height

struct ChestCatalog {
    std::span<const treasure_tracker::Treasure> treasures;
    const std::uint8_t* ram;
    bool chests_only = false; // the Journal's option: the Map lists the same rewards

    int number(unsigned flag) const {
        if (read_flag(ram, flag)) return 0;
        for (std::size_t i = 0; i < treasures.size(); ++i)
            if (treasures[i].flag == flag && treasure_tracker::listed(treasures[i], chests_only)) return int(i + 1);
        return 0;
    }
};

enum class RouteKind { Junction, Chest, Doorway };

struct RouteDestination {
    int number, location, distance;
    Threshold first_door;
    int ordinal = 0; // label on the chamber chart
    Threshold target_door{};
    int junction = 0;
    int picture = -1;
    Point picture_pin{};
};

class DungeonRoutes {
    struct Step {
        int location, distance;
        Threshold first_door, departure;
    };
    std::vector<Step> frontier;
    std::size_t head = 0;
    std::set<int> expanded, found;
    int origin = 0;
    std::set<int> origin_doors;

    void exits(ChamberReader& reader, const DoorTrail& trail, const std::vector<Doorway>& doors,
               int key, int distance, Threshold first) {
        const unsigned room = unsigned(key) >> 16;
        for (const auto& d : doors) {
            Threshold door{room, d.route, d.first_cell};
            if (!trail.contains(door) || d.unreached) continue;
            const int to = reader.destination(room, key & 0xffff, d.route);
            if (to < (3 << 16) || expanded.contains(to)) continue;
            frontier.push_back({to, distance + 1, distance ? first : door, door});
        }
    }

    struct Thumbnail {
        int w, h, width, height;
        Thumbnail(const MapImage& image, int w, int h) : w(w), h(h),
            width(std::clamp(image.width * h / image.height, 1, w)),
            height(std::clamp(image.height * w / image.width, 1, h)) {}

        Point project(const MapImage& image, Point pin) const {
            return {(w - width) / 2 + pin.x * width / image.width,
                    (h - height) / 2 + pin.y * height / image.height};
        }
    };

    void add_picture(const MapImage& image, const Thumbnail& tile) {
        const auto [w, h, width, height] = tile;
        auto start = pictures.size();
        pictures.resize(start + w * h, 0);
        for (int y = 0; y < height; ++y) {
            auto dst = start + (y + (h - height) / 2) * w + (w - width) / 2;
            for (int x = 0; x < width; ++x)
                pictures[dst + x] = image.pixels[(y * image.height / height) * image.width + x * image.width / width];
        }
    }


    void add_sightings(const ChamberPreview& chart, const DoorTrail& trail, const ChestCatalog& catalog,
                       const Step& step, int junction) {
        const unsigned room = unsigned(step.location) >> 16;
        std::vector<ChartChest> spotted;
        for (const auto& d : chart.doors) {
            const int anchor = trail.number({room, d.route, d.first_cell});
            for (const auto& mark : trail.chests(anchor)) {
                const int id = catalog.number(mark.flag);
                if (id && std::none_of(spotted.begin(), spotted.end(), [id](const auto& c) { return c.number == id; }))
                    spotted.push_back({id, {mark.x * chart.image.width / 256, mark.y * chart.image.height / 256}});
            }
        }
        add_chests(spotted, chart.image, step.location, step.distance, step.first_door, junction);
    }

public:
    std::vector<RouteDestination> choices;
    std::vector<std::uint16_t> pictures; // 128 × 96 per chamber with pins, 64 × 48 per junction row

    void add_unexplored(const DoorTrail& trail, const std::vector<Doorway>& doors, const MapImage& image,
                        int key, int distance, Threshold first, std::map<Threshold, int>& numbers, bool live = false) {
        const unsigned room = unsigned(key) >> 16;
        const int junction = junction_number(room, doors, trail);
        const Thumbnail tile(image, 128, 96);
        const int picture = int(pictures.size()) / (tile.w * tile.h);
        const auto begin = choices.size();
        for (std::size_t i = 0; i < doors.size(); ++i) {
            const auto& d = doors[i];
            Threshold target{room, d.route, d.first_cell};
            // The live room's entrance is where the party came from, crossed or not (a load, a new game).
            if (trail.contains(target) || (live && d.entrance) || d.unreached) continue;
            const int number = numbers.try_emplace(target, int(numbers.size()) + 1).first->second;
            if (!found.insert(number).second) continue;
            // The final step crosses the chosen threshold itself.
            choices.push_back({number, key, distance + 1, distance ? first : target,
                               doors.size() > 1 ? int(i + 1) : 0, target, junction, picture, tile.project(image, d.pin)});
        }
        if (choices.size() != begin) add_picture(image, tile);
    }

    void add_chests(const std::vector<ChartChest>& chests, const MapImage& image, int key,
                    int distance, Threshold first, int junction) {
        const Thumbnail tile(image, 128, 96);
        const int picture = int(pictures.size()) / (tile.w * tile.h);
        const auto begin = choices.size();
        for (std::size_t i = 0; i < chests.size(); ++i) {
            const auto& chest = chests[i];
            if (!found.insert(chest.number).second) continue;
            choices.push_back({chest.number, key, distance, first, chests.size() > 1 ? int(i + 1) : 0,
                               {}, junction, picture, tile.project(image, chest.pin)});
        }
        if (choices.size() != begin) add_picture(image, tile);
    }

    bool searching(int goal = 0) const { return head < frontier.size() && !found.contains(goal); }

    void start(ChamberReader& reader, const DoorTrail& trail, int key, const std::vector<Doorway>& doors) {
        *this = {};
        origin = junction_number(unsigned(key) >> 16, doors, trail);
        for (const auto& d : doors) {
            int anchor = trail.number({unsigned(key) >> 16, d.route, d.first_cell});
            if (anchor) origin_doors.insert(anchor);
        }
        expanded.insert(key);
        exits(reader, trail, doors, key, 0, {});
    }

    // Steps through cached chambers in one call; stops after the first chamber drawn.
    void advance(ChamberReader& reader, ChamberCache& cache, const DoorTrail& trail, RouteKind kind,
                 const ChestCatalog& chests, std::map<Threshold, int>& door_numbers) {
        while (searching()) {
            const auto step = frontier[head++];
            if (expanded.contains(step.location)) continue;
            const unsigned room = unsigned(step.location) >> 16, entry = step.location & 0xffff;
            bool drew = false;
            const auto* drawn = cache.draw(reader, drew, room, entry);
            if (!drawn) {
                if (drew) return;
                continue;
            }
            const auto& chart = *drawn;
            const auto [back, ambiguous] = return_door(chart.doors, entry);
            if (!back || ambiguous || !trail.contains({room, entry, back->first_cell}) ||
                reader.destination(room, entry, entry) != int((step.departure.room << 16) | step.departure.route)) {
                if (drew) return;
                continue;
            }
            expanded.insert(step.location);
            const int number = junction_number(room, chart.doors, trail);
            if (kind != RouteKind::Junction) {
                // Another entrance can lead back to the live chamber. Its live pins take precedence.
                const bool live = std::any_of(chart.doors.begin(), chart.doors.end(), [&](const auto& d) {
                    return origin_doors.contains(trail.number({room, d.route, d.first_cell}));
                });
                if (!live && kind == RouteKind::Chest) add_sightings(chart, trail, chests, step, number);
                if (!live && kind == RouteKind::Doorway)
                    add_unexplored(trail, chart.doors, chart.image, step.location, step.distance, step.first_door, door_numbers);
            } else if (number && number != origin && found.insert(number).second) {
                choices.push_back({number, step.location, step.distance, step.first_door});
                add_picture(chart.image, {chart.image, 64, 48});
            }
            exits(reader, trail, chart.doors, step.location, step.distance, step.first_door);
            if (drew) return;
        }
    }
};
} // namespace gsr::companion_map
