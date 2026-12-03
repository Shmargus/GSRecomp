// The trackers both games show (djinn_tracker.h, treasure_tracker.h): one
// install and one per-frame sample for each runner, which passes its game's
// tables (trackers_tbs.h; The Lost Age's src/tla_trackers.cpp).
#pragma once
#include "djinn_tracker.h"
#include "treasure_tracker.h"
#include "tracker_text.h"
#include <cstddef>
#include <cstdint>
#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_IMGUI)
#include "android_display.h"
#include <chrono>
#include <cstdlib>
#include <utility>
#endif

namespace gsr::trackers {

#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_IMGUI)
inline void (*previous_draw)() = nullptr;

// The host draws during play and in the menu, after the guest has sampled
// ownership. Use the same spot/ownership interpretation as the Trackers page.
inline void update_companion() {
    if (previous_draw) previous_draw();
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next_check{};
    const auto now = Clock::now();
    const unsigned view = android_companion_view();
    static unsigned polled = 0, shown = 0;
    if (now < next_check && view == polled) return;
    polled = view;
    next_check = now + std::chrono::milliseconds(250);
    const int requested = android_take_djinn_show_all();
    if (requested >= 0) gbarecomp::game_option_set(djinn_tracker::kShowAllKey, requested);
    if (!view) return;
    const auto& game = *djinn_tracker::game;
    auto found = djinn_tracker::found_now(game);
    const bool show_all = gbarecomp::game_option_get(djinn_tracker::kShowAllKey, 0) != 0;
    const bool localized = tracker_text::ready.load(std::memory_order_acquire);
    static djinn_tracker::Found last;
    static bool last_show_all = false, last_localized = false;
    if (found.have == last.have && found.shows == last.shows &&
        show_all == last_show_all && localized == last_localized && shown == view) return;

    std::vector<std::string> elements, choices, details, locations;
    for (int e = 0; e < djinn_tracker::kElements; ++e) {
        elements.push_back(tracker_text::format("%s  %d/%d",
            gbarecomp::ui_text(djinn_tracker::kElementNames[e]), found.found[e], game.per_element));
        for (int i = 0; i < game.per_element; ++i) {
            const int slot = e * game.per_element + i;
            const int reward = found.shows[slot];
            const bool have = (found.have[e] & (1u << i)) != 0;
            std::string detail = djinn_tracker::entry_name(game, found, slot, show_all);
            if (have) detail = "✓ " + detail;
            choices.push_back(have ? detail : show_all ? tracker_text::name(game.djinn[reward].name) : "?");
            // A shuffled spot stays in its original element and keeps its route.
            // Explain the reward's element only when the tracker reveals its name.
            if ((have || show_all) && reward / game.per_element != e) {
                detail += ", ";
                detail += gbarecomp::ui_text(djinn_tracker::kElementNames[reward / game.per_element]);
            }
            details.push_back(std::move(detail));
            locations.push_back(djinn_tracker::entry_location(game, slot));
        }
    }
    if (android_set_djinn_tracker(djinn_tracker::title(game, found), elements, choices, details, locations, show_all)) {
        shown = view;
        last = std::move(found);
        last_show_all = show_all;
        last_localized = localized;
    }
}
#endif

#ifdef GBARECOMP_HAVE_IMGUI
// The phone's Trackers page: both trackers at once, the Djinn beside the
// treasure list (above it when the phone is upright). The list scrolls with
// the finger; the Djinn fill their half.
inline void draw_page() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool wide = avail.x >= avail.y;
    const float gap = style.ItemSpacing.x * 2;
    const ImVec2 djinn(wide ? (avail.x - gap) * 0.5f : avail.x, wide ? avail.y : (avail.y - gap) * 0.5f);
    ImGui::BeginChild("##DjinnPage", djinn, ImGuiChildFlags_None,
                      gbarecomp::touch_ui::destination_density ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    djinn_tracker::draw_page();
    ImGui::EndChild();
    if (wide) ImGui::SameLine(0, gap);
    else ImGui::Dummy(ImVec2(0, gap - style.ItemSpacing.y * 2));
    ImGui::BeginChild("##TreasurePage", ImVec2(0, 0));
    treasure_tracker::draw_page();
    ImGui::EndChild();
}
#endif

// Once at startup, after anything else that installs extra ImGui drawing.
// A computer shows each tracker in its own window, switched on under F1 >
// Game. A phone's screen is the game and its buttons, so there both are one
// page of the menu, always there: menu button, then Trackers.
inline void install(const djinn_tracker::Game& djinn, const treasure_tracker::Game& treasure,
                    const tracker_text::Config& text) {
    tracker_text::config = &text;
    djinn_tracker::install(djinn);
    treasure_tracker::install(treasure);
#ifdef GBARECOMP_HAVE_IMGUI
#if defined(__ANDROID__)
    gbarecomp::config_ui_set_trackers_page(draw_page);
    if (std::getenv("GSR_COMPANION_PICKER")) {
        previous_draw = gbarecomp::g_config_ui_extra_draw;
        gbarecomp::g_config_ui_extra_draw = update_companion;
    }
#else
    tracker_window::chain(djinn_tracker::window, djinn_tracker::draw);
    tracker_window::chain(treasure_tracker::window, treasure_tracker::draw);
#endif
#endif
}

// Emulation thread, once per frame.
inline void sample(const std::uint8_t* ewram, const std::uint8_t* rom, std::size_t rom_size,
                   unsigned (*planned_reward)(unsigned), unsigned (*planned_gift)(unsigned, unsigned)) {
    if (rom && tracker_text::config && !tracker_text::ready.load(std::memory_order_relaxed)) {
        const auto& text = *tracker_text::config;
        const auto* djinn = djinn_tracker::game;
        const auto* treasure = treasure_tracker::game;
        if (djinn && treasure && text.language < 5 &&
            text.names.djinn.size() == std::size_t(djinn_tracker::kElements * djinn->per_element) &&
            text.names.places.size() == treasure->places.size()) {
            mods::TextEncoder decoder({rom, rom_size}, text.text_table, text.tree_table);
            for (std::size_t i = 0; i < text.names.djinn.size(); ++i)
                tracker_text::add(decoder, djinn->djinn[i].name, text.names.djinn[i]);
            for (std::size_t i = 0; i < text.names.places.size(); ++i)
                tracker_text::add(decoder, treasure->places[i], text.names.places[i]);
            for (const auto& token : text.names.tokens)
                tracker_text::add(decoder, token.english, token.ids);
            for (const auto& line : text.lines)
                tracker_text::add(decoder, line.english, line.text);
            for (unsigned item = 1; item < text.item_count; ++item)
                tracker_text::add_reward(decoder, text.item_text + item);
            for (const auto& t : treasure->treasures)
                if (t.sub == treasure_tracker::kTablet)
                    tracker_text::add_reward(decoder, text.ability_text + t.reward);
        } else std::fprintf(stderr, "[trackers] invalid localized-name table\n");
        tracker_text::ready.store(true, std::memory_order_release);
    }
    djinn_tracker::sample(ewram, rom, rom_size);
    treasure_tracker::sample(ewram, rom, rom_size, planned_reward, planned_gift);
}

} // namespace gsr::trackers
