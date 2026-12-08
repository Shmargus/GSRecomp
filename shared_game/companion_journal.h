// The companion's Journal: the Djinn page and the Treasure page in one snapshot (android_companion.h
// CompanionJournal), published by companion_map's sample on the game thread with its area's chests.
// Both pages read the stock trackers (djinn_tracker.h, treasure_tracker.h) and their settings; the
// Journal's toggles set those same settings, so the stock Trackers page shows the same choice.
#pragma once
#include "android_companion.h"
#include "companion_treasure.h"
#include "djinn_tracker.h"
#include "game_options.h"
#include "tracker_text.h"
#include <span>
#include <string>
#include <utility>

namespace gsr::companion_journal {

// One word per slot, element-major: the element whose picture stock draws there (the reward's, as
// draw_contents), plus kFound when the save has it and kNamed when the page may name it.
enum { kFound = 4, kNamed = 8 };

inline void djinn_page(CompanionJournal& out) {
    namespace dt = djinn_tracker;
    const auto& game = *dt::game;
    const auto found = dt::found_now(game);
    const bool show_all = (out.flags & kCompanionJournalShowAll) != 0;
    out.per_element = game.per_element;
    for (int e = 0; e < dt::kElements; ++e) out.elements.push_back(gbarecomp::ui_text(dt::kElementNames[e]));
    for (int e = 0; e < dt::kElements; ++e) {
        for (int i = 0; i < game.per_element; ++i) {
            const int slot = e * game.per_element + i;
            const int reward = found.shows[slot];
            const bool have = dt::has(game, found, slot);
            const bool named = dt::named(game, found, slot, show_all);
            std::string detail = dt::entry_name(game, found, slot, show_all);
            if (have) detail = "✓ " + detail;
            // A shuffled spot stays in its original element and keeps its route.
            // Explain the reward's element only when the tracker reveals its name.
            if (named && reward / game.per_element != e) {
                detail += ", ";
                detail += gbarecomp::ui_text(dt::kElementNames[reward / game.per_element]);
            }
            out.djinn.push_back(reward / game.per_element | (have ? kFound : 0) | (named ? kNamed : 0));
            out.names.push_back(std::move(detail));
            out.labels.push_back(tracker_text::name(game.djinn[reward].name)); // drawn only when named
            out.locations.push_back(dt::entry_location(game, slot));
        }
    }
}

// The four element pictures (djinn_tracker::pictures), once per view once they are decoded. A failed
// decode is not retried, as stock's, and sends nothing.
inline void publish_art() {
    namespace dt = djinn_tracker;
    static CompanionSent<> shown;
    const unsigned view = android_companion_view();
    if (shown.served(view) || !dt::pictures_ready.load(std::memory_order_acquire)) return;
    CompanionBattleArt art;
    for (int e = 0; e < dt::kElements; ++e) {
        const auto& picture = dt::pictures[e];
        if (picture.width != 32 || picture.height != 32) continue;
        art.ids.push_back(e);
        for (const std::uint32_t c : picture.pixels) {
            const unsigned r = (c >> 19) & 31u, g = (c >> 11) & 31u, b = (c >> 3) & 31u;
            art.pixels.push_back(c >> 24 ? std::uint16_t(0x8000u | b << 10 | g << 5 | r) : std::uint16_t(0));
        }
    }
    if (android_set_journal_art(art)) shown.sent({}, view);
}

// The last Journal published and the view it went to.
inline CompanionSent<CompanionJournal>& published() {
    static CompanionSent<CompanionJournal> p;
    return p;
}

// Called at the start of each Map sample, before its chest catalog reads Chests only, so the rows and the
// Map's destinations come from one setting. A toggle acts only on the snapshot it was made on.
inline void take_request() {
    const auto& published = companion_journal::published();
    if (const auto request = android_take_request(CompanionRequest::Journal);
        request.opening && request.opening == published.last.snapshot && published.served() &&
        request.action == CompanionRequest::Tap) {
        const int wanted = (request.value & kCompanionJournalWanted) ? 1 : 0;
        switch (request.value & ~kCompanionJournalWanted) {
            case kCompanionJournalShowAll: gbarecomp::game_option_set(djinn_tracker::kShowAllKey, wanted); break;
            case kCompanionJournalChestsOnly: gbarecomp::game_option_set(treasure_tracker::kChestsOnlyKey, wanted); break;
            default: break;
        }
    }
}

// Called with each Map sample of an attached view, after take_request, with the sample's Chests only.
inline bool publish(bool located, int location, std::span<const companion_map::RouteDestination> destinations,
                    const companion_map::RouteDestination& selected, bool open_map, bool chests) {
    auto& published = companion_journal::published();
    const auto& last = published.last;
    const unsigned view = android_companion_view();
    if (!djinn_tracker::game || !treasure_tracker::game) return true;
    publish_art();

    CompanionJournal next;
    if (gbarecomp::game_option_get(djinn_tracker::kShowAllKey, 0)) next.flags |= kCompanionJournalShowAll;
    if (chests) next.flags |= kCompanionJournalChestsOnly;
    djinn_page(next);
    companion_treasure::page(next, located, location, destinations, selected, chests);
    std::string chests_only = gbarecomp::ui_text("Chests only###ChestsOnly");
    next.chests_only = chests_only.substr(0, chests_only.find("###"));
    // A new id comes with a new view or a toggled setting, never with rows, found Djinn or a loaded state.
    next.snapshot = last.snapshot;
    if (!published.served(view) || next.flags != last.flags) next.snapshot = companion_next_id(last.snapshot);
    if (!open_map && !published.due(next, view)) return true;
    if (!android_set_journal(next, open_map)) return false;
    published.sent(std::move(next), view);
    return true;
}

} // namespace gsr::companion_journal
