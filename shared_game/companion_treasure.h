// Called on the game thread with the Map's field context and this frame's
// sampled tracker flags and rewards. The stock page owns its own fold state.
#pragma once
#include "android_display.h"
#include "treasure_tracker.h"

namespace gsr::companion_treasure {
inline void publish(bool located) {
    namespace tt = treasure_tracker;
    const auto& game = *tt::game;
    const int place = located ? tt::current_place.load(std::memory_order_relaxed) : -1;
    const bool chests = gbarecomp::game_option_get(tt::kChestsOnlyKey, 0) != 0;
    const bool contents = gbarecomp::game_option_get(tt::kContentsKey, 0) != 0;

    static std::vector<tt::Entry> rows, last_rows;
    rows.clear();
    if (place >= 0) {
        for (std::size_t i = 0; i < tt::all.size(); ++i) {
            const auto& t = tt::all[i];
            if (t.place == unsigned(place) && (!chests || t.sub == tt::kChest))
                rows.push_back(tt::entry(i, contents));
        }
    }
    static int last_place = -2;
    static bool last_chests, last_contents;
    if (place == last_place && chests == last_chests && contents == last_contents && rows == last_rows) return;

    const std::string name = place >= 0 ? tracker_text::name(game.places[place])
                                        : gbarecomp::ui_text("No tracked treasure here");
    std::vector<std::string> labels;
    int done = 0;
    for (const auto& row : rows) {
        labels.push_back(tt::entry_label(game, row, contents));
        if (row.taken) ++done;
    }
    const auto progress = place >= 0 ? tracker_text::format("%s  %d/%zu",
        gbarecomp::ui_text(chests ? "Chests" : "Treasures"), done, rows.size()) : "";
    if (android_set_treasure(name, progress, labels)) {
        last_rows.swap(rows);
        last_place = place;
        last_chests = chests;
        last_contents = contents;
    }
}
} // namespace gsr::companion_treasure
