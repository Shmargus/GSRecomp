// Called on the game thread with the current area's stock tracker sample.
#pragma once
#include "android_display.h"
#include "companion_junctions.h"
#include "treasure_tracker.h"
#include <tuple>

namespace gsr::companion_treasure {
// A chest's one key on the Map (pin, Chests row) and the Journal: above the live Map's 16-bit
// doorways and below its service and place actions. `number` is 1-based in treasure_tracker::all.
inline int key(int number) { return (2 << 16) + number; }
inline int number(int key) {
    const int n = key - (2 << 16);
    return n > 0 && std::size_t(n) <= treasure_tracker::all.size() ? n : 0;
}
inline std::string label(int number, bool contents) {
    namespace tt = treasure_tracker;
    return tt::entry_description(*tt::game, tt::entry(number - 1, contents), contents);
}

struct Row {
    treasure_tracker::Entry entry;
    int key, ordinal;
    int picture = -1, distance = 0, junction = 0;
    bool operator==(const Row&) const = default;
};

inline bool publish(bool located, int location, std::span<const companion_map::RouteDestination> destinations,
                    const companion_map::RouteDestination& selected, bool open_map) {
    namespace tt = treasure_tracker;
    const auto& game = *tt::game;
    const int place = located ? tt::current_place.load(std::memory_order_relaxed) : -1;
    const bool chests = gbarecomp::game_option_get(tt::kChestsOnlyKey, 0) != 0;
    const bool contents = gbarecomp::game_option_get(tt::kContentsKey, 0) != 0;

    static std::vector<Row> rows, last_rows;
    rows.clear();
    if (place >= 0) {
        for (std::size_t i = 0; i < tt::all.size(); ++i) {
            const auto& t = tt::all[i];
            if (t.place != unsigned(place) || !tt::listed(t, chests)) continue;
            const int number = int(i + 1);
            Row row{tt::entry(i, contents), -key(number), number == selected.number ? selected.ordinal : 0};
            for (const auto& dest : destinations) {
                if (dest.number != number || row.entry.taken) continue;
                row.key = key(number);
                row.ordinal = dest.ordinal;
                row.picture = dest.picture;
                row.distance = dest.distance;
                row.junction = dest.junction;
                break;
            }
            rows.push_back(row);
        }
    }
    static int last_place = -2, last_location = 0, last_selection = 0;
    static bool last_chests, last_contents;
    static unsigned shown = 0;
    const unsigned view = android_companion_view();
    if (!open_map && shown == view && place == last_place && location == last_location && selected.number == last_selection &&
        chests == last_chests && contents == last_contents && rows == last_rows) return true;

    const std::string name = place >= 0 ? tracker_text::name(game.places[place])
                                        : gbarecomp::ui_text("No tracked treasure here");
    // Pin the chosen entry (and its chamber) first. Keep other mapped
    // chests in pin order, then the passive entries in stock tracker order.
    const int chosen = selected.number ? key(selected.number) : 0;
    int chosen_room = -1;
    std::set<int> rooms;
    for (const auto& row : rows) {
        if (row.picture >= 0) rooms.insert(row.picture);
        if (row.key == chosen) chosen_room = row.picture;
    }
    auto order = [&](const Row& row) {
        const bool picked = std::abs(row.key) == chosen;
        return std::tuple{row.key < 0 && !picked, row.picture == chosen_room ? -1 : row.picture, !picked, row.ordinal};
    };
    auto ordered = rows;
    std::stable_sort(ordered.begin(), ordered.end(), [&](const Row& a, const Row& b) { return order(a) < order(b); });
    std::vector<std::string> labels;
    std::vector<int> keys;
    int done = 0, previous_room = -1;
    for (const auto& row : ordered) {
        if (rooms.size() > 1 && row.picture >= 0 && row.picture != previous_room) {
            std::string heading;
            if (row.junction) heading = tracker_text::format("%s %d, ", gbarecomp::ui_text("Junction"), row.junction);
            labels.push_back(heading + tracker_text::format("%s %d", gbarecomp::ui_text("Doorways left"), row.distance));
            keys.push_back(0);
            previous_room = row.picture;
        }
        std::string label = row.entry.taken ? "✓ " : "";
        if (row.ordinal) label += std::to_string(row.ordinal) + ". ";
        labels.push_back(label + tt::entry_description(game, row.entry, contents));
        keys.push_back(row.key);
        if (row.entry.taken) ++done;
    }
    const auto progress = place >= 0 ? tracker_text::format("%s  %d/%zu",
        gbarecomp::ui_text(chests ? "Chests" : "Treasures"), done, rows.size()) : "";
    if (!android_set_treasure(location, name, progress, labels, keys, chosen, open_map))
        return false;
    shown = view;
    last_rows.swap(rows);
    last_place = place;
    last_location = location;
    last_selection = selected.number;
    last_chests = chests;
    last_contents = contents;
    return true;
}
} // namespace gsr::companion_treasure
