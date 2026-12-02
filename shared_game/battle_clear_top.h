// Android: while the player chooses in battle with the companion on screen, the
// top screen shows only the arena and the fighters. Both games.
#pragma once

#include <optional>

namespace gsr::battle_clear_top {

// What stays of the menus in one captured frame.
struct Cut {
    unsigned gem = ~0u;   // the target cursors' tile
    bool refusal = false; // the "No effect" box
};

} // namespace gsr::battle_clear_top

#ifdef __ANDROID__
#include "android_display.h"
#include "battle_view.h"
#include "companion_battle.h"
#include "field_scene.h"
#include "game_options.h"
#include "runtime_arm.h"
#include <cstring>

namespace gsr::battle_clear_top {

// The box over an ally writes its one line in window row 9. Both games draw only a
// refusal in red there, colour 13 of the window palette. While the cursor moves, the
// old box's white text shares a frame with the new line.
inline bool red_box_text(const std::uint8_t* io, const std::uint8_t* vram) {
    const unsigned map = (io[9] & 31u) * 0x800u, tiles = (io[8] >> 2 & 3u) * 0x4000u;
    constexpr unsigned kFrameFirst = 0x10, kFrameLast = 0x20, kWhite = 1, kRed = 13;
    bool red = false;
    for (unsigned x = 0; x < 30; ++x) {
        std::uint16_t cell = 0;
        std::memcpy(&cell, vram + map + 9 * 64 + x * 2, sizeof cell);
        const unsigned id = cell & 0x3ffu;
        if (id >= kFrameFirst && id <= kFrameLast) continue; // the box's own border and fill
        for (unsigned i = 0; i < 32; ++i) {
            const unsigned pair = vram[tiles + id * 32 + i];
            for (const unsigned colour : {pair & 15u, pair >> 4}) {
                if (colour == kWhite) return false;
                red |= colour == kRed;
            }
        }
    }
    return red;
}

// Both screens hold a picker's picture until the next one opens or the round starts.
struct Hold {
    bool choosing = false; // also while the Status page closes
    bool panel = false;    // a picker other than Status, or the black panel between two
};

inline Hold hold(std::uint16_t dispcnt, std::uint16_t bg0cnt, const std::uint8_t* vram) {
    using companion_battle_list::Kind;
    static bool choosing = false, status = false;
    static unsigned view = 0;
    static unsigned long long epoch = 0;
    if (view != android_companion_view() || epoch != g_runtime_state_epoch) choosing = status = false;
    view = android_companion_view();
    epoch = g_runtime_state_epoch;
    if (!view || !battle::is_battle_frame(dispcnt)) {
        choosing = status = false;
        return {};
    }
    // The picker is read in the game's frame routine, which a new view or a loaded state has yet to reach.
    namespace list = companion_battle_list;
    const auto kind = list::read_view == view && list::read_epoch == epoch ? list::current.list.kind : Kind::Closed;
    // Status hides the other fighters in The Lost Age and has no lower-screen page.
    if (kind == Kind::Status) {
        choosing = status = true;
        return {true, false};
    }
    // The target routine's stack still holds its return address while it waits elsewhere,
    // as when the cursor moves. The next list overwrites it.
    auto& gem = companion_battle::gem;
    auto& stock = companion_battle::stock;
    if (kind != Kind::Closed) gem.view = stock.view = 0;
    // A picker left to the stock game shows its own HUD, not the list before it.
    if (stock.view == view && stock.epoch == epoch) {
        choosing = status = false;
        return {};
    }
    const bool read = gem.view == view && gem.epoch == epoch;
    const bool cursor = read && enemy_hp_bar::cursor_unit() != enemy_hp_bar::kNoUnit;
    const bool picker = kind != Kind::Closed || cursor;
    if (picker) status = false;
    // Pickers close and open over a black panel that fills the menu layer's bottom
    // rows. The battle message window replaces it, so the panel's bottom left cell
    // tells a change of picker from the first frame of a message.
    constexpr unsigned kPanelRow = 19, kPanelCell = 0xf07f;
    std::uint16_t cell = 0;
    std::memcpy(&cell, vram + (bg0cnt >> 8 & 31u) * 0x800u + kPanelRow * 64, sizeof cell);
    if (!picker && !(choosing && cell == kPanelCell)) {
        // The closing Status page returns to the panel.
        choosing = choosing && status;
        return {choosing, false};
    }
    choosing = true;
    return {true, true};
}

// At capture: empty for the stock picture.
inline std::optional<Cut> sample(const FieldScene& scene, const std::uint8_t* vram) {
    const auto* io = scene.registers_for_row(FieldScene::kRows - 1);
    if (!hold(scene.dispcnt, io[8] | io[9] << 8, vram).panel) return {};
    const auto& gem = companion_battle::gem;
    const bool read = gem.view == android_companion_view() && gem.epoch == g_runtime_state_epoch;
    const bool cursor = read && enemy_hp_bar::cursor_unit() != enemy_hp_bar::kNoUnit;
    Cut cut;
    if (cursor || (read && bus_read_u32(gem.caller_slot) == gem.caller)) {
        cut.gem = gem.tile;
        cut.refusal = gem.ally && red_box_text(io, vram);
    }
    return cut;
}

// At drawing, on a copy: the capture keeps the stock scene for F12.
inline void apply(FieldScene& scene, const std::optional<Cut>& cut) {
    if (!cut || !android_companion_view() ||
        !gbarecomp::game_option_get(gbarecomp::kOptionClearTopInBattle, 1)) return;
    constexpr int kPanelTop = 136, kBoxTop = 64, kBoxBottom = 88;
    for (int y = 0; y < FieldScene::kRows; ++y) {
        if (!scene.row_io_valid[y]) {
            scene.row_io[y] = scene.io_bytes;
            scene.row_io_valid[y] = true;
        }
        // BG0 carries every window. BG1 carries the command icons in the panel
        // and the arena above it.
        if (!cut->refusal || y < kBoxTop || y >= kBoxBottom) scene.row_io[y][1] &= 0xfeu;
        if (y >= kPanelTop) scene.row_io[y][1] &= 0xfdu;
    }
    // Menus draw at priority 0, the fighters behind them. The target pick's own
    // gem sprites stay.
    for (auto& object : scene.objects)
        if (object.priority == 0 && !(object.tile == cut->gem && object.width == 16 && object.height == 16))
            object.present = false;
}

} // namespace gsr::battle_clear_top
#endif
