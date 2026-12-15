#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "quality_of_life_menu.h"
#include "battle_retarget.h"
#include "battle_speed_level.h"
#include "field_psynergy_options.h"
#include "settings_page_labels.h"
#include "gba_bus.h"
#include "developer_session.h"
#include "game_options.h"
#include "host_config_ui.h"
#include "runtime.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "view_config.h"

// The Pause menu's Sleep message is replaced before it runs. Keep the
// continuation on the guest stack, like the Retreat picker, so loading a
// state made inside this menu can safely return to the native Pause menu.
namespace gsr::qol {
struct Game {
    std::uint32_t message, sleep_return, pause_restart, frame, sound;
    std::uint32_t sleep_label, sleep_help, icon_loader;
    unsigned sleep_icon, status_icon;
    void (*font)();
    std::vector<qol_menu::Row> (*rows)();
};
inline const Game* game = nullptr;
inline const gbarecomp::GameOptionSwitch* switches = nullptr;
inline int switch_count = 0;
// A game's switch table ends with Menu on Select only, then walking through
// walls. Quality of Life lists every row but the last; F1 > Game lists the
// last two, the last in developer sessions only.
inline void set_switches(const gbarecomp::GameOptionSwitch* rows, int count) {
    switches = rows;
    switch_count = count - 1;
    gbarecomp::config_ui_set_game_switches(rows + count - 2,
                                           gbarecomp::developer_session() ? 2 : 1);
}
inline qol_menu::Widget menu;
inline std::uint32_t hold_sp = 0;
inline bool calling = false;
inline std::size_t text_pos = 0;
inline std::uint32_t text_id = 0;
using Hold = std::array<std::uint32_t, 6>;
constexpr std::uint32_t kTag = 0x514F4C4Du; // QOLM
constexpr unsigned kHoldBytes = sizeof(Hold);
inline bool stack_address(std::uint32_t sp) {
    return (sp & 3u) == 0 && sp >= 0x03000000u && sp + kHoldBytes <= 0x03008000u;
}
inline bool read_hold(gba::GbaBus& b, Hold& h) {
    const auto sp = g_cpu.R[13];
    if (!game || !stack_address(sp)) return false;
    for (unsigned i = 0; i < h.size(); ++i) h[i] = b.read32(sp + i * 4u);
    return h[0] == kTag && h[1] == ~kTag && h[2] == sp + kHoldBytes &&
        h[3] == (game->pause_restart | 1u) && h[4] == game->message && h[5] == game->sleep_return;
}
inline void reset() { menu.reset(); hold_sp = 0; text_pos = 0; text_id = 0; }
inline void install(const Game& profile) { game = &profile; reset(); }
inline bool text(std::uint32_t id, std::string& out) {
    if (!game) return false;
    if (id == game->sleep_label) out = "Quality of Life";
    else if (id == game->sleep_help) out = "Change Quality of Life settings.";
    else return false;
    return true;
}
inline bool character(std::uint32_t id, std::uint32_t* out) {
    std::string label;
    if (!text(id, label)) { text_pos = 0; text_id = 0; return false; }
    if (id != text_id) { text_id = id; text_pos = 0; }
    const auto native = native_text(label.c_str());
    *out = text_pos < native.size() ? static_cast<unsigned char>(native[text_pos++]) : 0;
    if (!*out) text_pos = 0;
    return true;
}
inline bool on_entry(std::uint32_t pc) {
    if (!game || calling) return false;
    // Both original icon paths use this loader. Only the Sleep picture's
    // identifier changes; allocation, animation and the Status artwork stay native.
    if (pc == game->icon_loader && g_cpu.R[0] == game->sleep_icon)
        g_cpu.R[0] = game->status_icon;
    if (pc != game->frame && pc != game->message) return false;
    auto* b = gbarecomp::active_bus();
    if (!b) return false;
    Hold h{};
    if (pc == game->frame && read_hold(*b, h)) {
        calling = true;
        for (const auto sound : menu.sounds) {
            std::uint32_t ignored = 0;
            gbarecomp::guest_call(game->sound | 1u, sound, 0, 0, 0, &ignored);
        }
        calling = false;
        menu.sounds.clear();
        if (hold_sp == g_cpu.R[13] && menu.showing) {
            g_cpu.R[0] = 1;
            g_cpu.R[14] = game->frame | 1u;
            return false;
        }
        for (unsigned i = 0; i < h.size(); ++i) b->write32(g_cpu.R[13] + i * 4u, 0);
        g_cpu.R[13] = h[2];
        g_cpu.R[14] = h[3];
        hold_sp = 0;
        menu.showing = false;
        gbarecomp::guest_return_now(pc, 0);
        return true;
    }
    if (pc != game->message || g_cpu.R[14] != game->sleep_return) return false;
    const auto sp = g_cpu.R[13];
    if (sp < kHoldBytes || !stack_address(sp - kHoldBytes)) return false;
    h = {kTag, ~kTag, sp, game->pause_restart | 1u, game->message, game->sleep_return};
    hold_sp = sp - kHoldBytes;
    for (unsigned i = 0; i < h.size(); ++i) b->write32(hold_sp + i * 4u, h[i]);
    game->font();
    menu.open(game->rows());
    g_cpu.R[13] = hold_sp;
    g_cpu.R[14] = game->frame | 1u;
    gbarecomp::guest_return_now(pc, 1);
    return true;
}
inline qol_menu::Row option(const char* label, const char* help, const char* key, int fallback = 0) {
    return {label, help, [=] { return gbarecomp::game_option_get(key, fallback) ? "On" : "Off"; },
        [=](int) { gbarecomp::game_option_set(key, !gbarecomp::game_option_get(key, fallback)); }};
}
inline void append_switches(std::vector<qol_menu::Row>& rows) {
    for (int i = 0; i < switch_count; ++i) {
        const auto& s = switches[i];
        rows.push_back(option(s.label, s.caption, s.key));
    }
}
inline int step(int value, int count, int direction) { return (value + count + direction) % count; }
// Aspect ratio, the F1 menu's list. It only applies to the Wide and Extra Wide
// view sizes; in Original the row says so and does nothing.
inline qol_menu::Row aspect_row() {
    return {"Aspect ratio", "Set the aspect ratio. Needs view size Wide or Extra Wide.",
        [] {
            const int count = gbarecomp::view_aspect_choices();
            if (count <= 0) return std::string("Needs Wide");
            return std::string(gbarecomp::kViewAspectLabels[
                std::clamp(gbarecomp::view_aspect(), 0, count - 1)]);
        },
        [](int direction) {
            const int count = gbarecomp::view_aspect_choices();
            if (count <= 0) return;
            gbarecomp::request_view_aspect(
                step(std::clamp(gbarecomp::view_aspect(), 0, count - 1), count, direction));
        }};
}

// Walk Speed steps in halves (2 = 1x ... 6 = 3x) and encounter words.
inline constexpr int kWalkSpeedCount = 4;
inline constexpr int kWalkSpeedHalves[kWalkSpeedCount] = {2, 3, 4, 6};
inline constexpr const char* kWalkSpeedWords[kWalkSpeedCount] = {"Normal", "1.5x", "2x", "3x"};
inline constexpr const char* kEncounterWords[4] = {"Normal", "Half", "Off", "Double"};

inline int walk_speed_index(int halves) {
    for (int i = 0; i < kWalkSpeedCount; ++i)
        if (kWalkSpeedHalves[i] == halves) return i;
    return 0;
}

// Standard Quality of Life rows shared by both games; only encounter get/set differs.
template <typename GetEncounter, typename SetEncounter>
std::vector<qol_menu::Row> build_standard_rows(GetEncounter&& get_encounter,
                                               SetEncounter&& set_encounter) {
    using gsr::settings_labels::kRows;
    using gsr::settings_labels::kHelp;
    std::vector<qol_menu::Row> rows;
    rows.push_back({kRows[0], kHelp[0],
        [] { return std::string(kWalkSpeedWords[walk_speed_index(runtime_get_mem_write_override_enabled())]); },
        [](int direction) {
            const int idx = step(walk_speed_index(runtime_get_mem_write_override_enabled()),
                                 kWalkSpeedCount, direction);
            runtime_set_mem_write_override_enabled(kWalkSpeedHalves[idx]);
        }});
    rows.push_back({kRows[1], kHelp[1],
        [get_encounter] { return std::string(kEncounterWords[get_encounter() & 3]); },
        [get_encounter, set_encounter](int direction) {
            set_encounter(gsr::settings_labels::step_encounter(get_encounter(), direction));
        }});
    rows.push_back({kRows[2], kHelp[2],
        [] { return std::string(gbarecomp::kViewModeLabels[std::clamp(runtime_get_view_mode(), 0, gbarecomp::kViewModeCount - 1)]); },
        [](int direction) { runtime_request_view_mode(step(runtime_get_view_mode(), gbarecomp::kViewModeCount, direction)); }});
    rows.push_back(aspect_row());
    rows.push_back({kRows[3], kHelp[3],
        [] { return runtime_get_no_slowdown() ? "On" : "Off"; },
        [](int) { runtime_request_no_slowdown(!runtime_get_no_slowdown()); }});
    rows.push_back(gsr::field_psy::qol_row(kRows[4], kHelp[4]));
    rows.push_back(gsr::battle_speed_level::qol_row());
    rows.push_back(gsr::battle_retarget::qol_row());
    append_switches(rows);
    return rows;
}
} // namespace gsr::qol
