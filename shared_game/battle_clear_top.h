// Android: while the player chooses in battle with the companion on screen, the
// top screen shows only the arena and the fighters. The party's HP and PP strip
// stays off for the whole battle, as the companion shows the heroes. While the
// Town tab shows a shop's, inn's or Sanctum's choice, the top screen keeps the
// room and the keeper's portrait and message. Both games.
#pragma once

#include <atomic>
#include <optional>

namespace gsr::battle_clear_top {

// What stays of the menus in one captured frame.
struct Cut {
    unsigned gem = ~0u;   // the target cursors' tile
    bool refusal = false; // the "No effect" box
    bool strip = false;   // only the party's HP and PP strip leaves; the menus stay
    int keep = 0;         // a shop's: the rows kept at the top; its windows below them leave
    // A shop's windows that open below tile row 0 but reach into the kept rows (the quantity bar beside the
    // portrait): their parts within them, in pixels, masked from BG0. -1: none can be masked, keep_all instead.
    struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    Box masks[4]{};
    int mask_count = 0;
    int keep_all = 0;     // the kept rows with those windows whole: the fallback
};

// The last captured frame leaves its menus off the top; host overlays over them stay off too.
inline std::atomic<bool> menus_cut{false};

} // namespace gsr::battle_clear_top

#ifdef __ANDROID__
#include "android_companion.h"
#include "battle_view.h"
#include "companion_battle.h"
#include "companion_town.h"
#include "field_scene.h"
#include "game_options.h"
#include "runtime_arm.h"
#include <algorithm>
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

// The open target pick's gem, read in this attachment and loaded state, and a unit under its cursor this
// frame (enemy_hp_bar's). Not companion_battle_opening::current: on The Lost Age this one reads no unit on
// the frame the cursor moves while the opening still names one, and that frame's picture stays as it was (T18.c1).
struct Target {
    bool read = false, cursor = false;
};
inline Target target(const CompanionStamp& now = CompanionStamp::now()) {
    const bool read = companion_battle::gem.at == now;
    return {read, read && enemy_hp_bar::cursor_unit() != enemy_hp_bar::kNoUnit};
}

// Both screens hold a picker's picture until the next one opens or the round starts.
struct Hold {
    bool choosing = false; // also while the Status page closes
    bool panel = false;    // a picker, the black panel between two, or the closing Status page
    bool battle = false;   // a battle the companion follows, no picker left to the stock game
};

inline Hold hold(std::uint16_t dispcnt, std::uint16_t bg0cnt, const std::uint8_t* vram) {
    using companion_battle_list::Kind;
    static bool choosing = false, status = false;
    static CompanionStamp seen;
    if (!seen.current()) choosing = status = false;
    seen = CompanionStamp::now();
    const unsigned view = seen.view;
    if (!view || !battle::is_battle_frame(dispcnt)) {
        choosing = status = false;
        return {};
    }
    // The picker is read in the game's frame routine, which a new view or a loaded state has yet to reach.
    namespace list = companion_battle_list;
    const auto kind = list::read == seen ? list::current.list.kind : Kind::Closed;
    // The lower screen shows Status. The Lost Age hides the other fighters with it: a bare arena.
    if (kind == Kind::Status) {
        choosing = status = true;
        return {true, true, true};
    }
    // The target routine's stack still holds its return address while it waits elsewhere,
    // as when the cursor moves. The next list overwrites it.
    auto& gem = companion_battle::gem;
    auto& stock = companion_battle::stock;
    if (kind != Kind::Closed) gem.at.view = stock.view = 0;
    // A picker left to the stock game shows its own HUD, not the list before it.
    if (stock == seen) {
        choosing = status = false;
        return {};
    }
    const bool picker = kind != Kind::Closed || target(seen).cursor;
    if (picker) status = false;
    // The Status page draws before its picker is read: the opening menu's cursor on Status holds through it.
    const auto& open = list::current;
    if (list::on_status(kind == Kind::Command && open.list.actor < 0, open.cursor, open.list.commands)) status = true;
    // Pickers close and open over a black panel that fills the menu layer's bottom
    // rows. The battle message window replaces it, so the panel's bottom left cell
    // tells a change of picker from the first frame of a message.
    constexpr unsigned kPanelRow = 19, kPanelCell = 0xf07f;
    std::uint16_t cell = 0;
    std::memcpy(&cell, vram + (bg0cnt >> 8 & 31u) * 0x800u + kPanelRow * 64, sizeof cell);
    if (!picker && !(choosing && cell == kPanelCell)) {
        // The closing Status page returns to the panel.
        choosing = choosing && status;
        return {choosing, choosing, true};
    }
    choosing = true;
    return {true, true, true};
}

inline bool enabled() {
    return android_companion_view() && gbarecomp::game_option_get(gbarecomp::kOptionClearTopInBattle, 1);
}

// The rows of the keeper's portrait and message, which open at the top of BG0 (screen base 4 in
// both games): cut.keep, 0 for none. A window whose top corner lies lower within them, as the
// quantity bar beside the portrait, leaves: its part within them goes to cut.masks. cut.keep_all
// keeps such windows whole (the fallback). Every window's frame uses the same corner tiles.
inline void message_rows(const std::uint8_t* io, const std::uint8_t* vram, Cut& cut) {
    const unsigned map = (io[9] & 31u) * 0x800u;
    const auto id = [&](unsigned row, unsigned column) {
        std::uint16_t cell = 0;
        std::memcpy(&cell, vram + map + row * 64 + column * 2, sizeof cell);
        return cell & 0x3ffu;
    };
    constexpr unsigned kTopLeft = 0x10, kTopRight = 0x12, kBottomLeft = 0x13, kRows = 20, kColumns = 30;
    const auto bottom_of = [&](unsigned row, unsigned column) {
        for (unsigned below = row + 1; below < kRows; ++below)
            if (id(below, column) == kBottomLeft) return below + 1;
        return 0u;
    };
    unsigned band = 0, bottom = 0;
    for (unsigned column = 0; column < kColumns; ++column)
        if (id(0, column) == kTopLeft) band = std::max(band, bottom_of(0, column));
    bottom = band;
    for (unsigned row = 1; row < kRows && row < bottom; ++row)
        for (unsigned column = 0; column < kColumns; ++column) {
            if (id(row, column) != kTopLeft) continue;
            const unsigned below = bottom_of(row, column);
            bottom = std::max(bottom, below);
            if (row >= band || cut.mask_count < 0) continue;
            unsigned right = column + 1;
            while (right < kColumns && id(row, right) != kTopRight) ++right;
            if (right == kColumns || !below || cut.mask_count == int(std::size(cut.masks))) {
                cut.mask_count = -1;
                continue;
            }
            cut.masks[cut.mask_count++] = {int(column * 8), int(row * 8), int((right + 1) * 8),
                                           int(std::min(below, band) * 8)};
        }
    cut.keep = int(band * 8);
    cut.keep_all = int(bottom * 8);
}

// A shop's, inn's or Sanctum's choice the Town tab shows: its windows leave the top screen, and stay
// off through the keeper's messages after it. The messages stay on the top screen.
inline std::optional<Cut> shop(const std::uint8_t* io, const std::uint8_t* vram) {
    if (!companion_town::choice || android_companion_showing() != kCompanionShowsTown || !enabled()) return {};
    Cut cut;
    message_rows(io, vram, cut);
    if (!cut.keep) return {}; // no message window: stock, as a cut with nothing kept would be battle's
    return cut;
}

// At capture: empty for the stock picture.
inline std::optional<Cut> sample(const FieldScene& scene, const std::uint8_t* vram) {
    const auto* io = scene.registers_for_row(FieldScene::kRows - 1);
    const auto held = hold(scene.dispcnt, io[8] | io[9] << 8, vram);
    menus_cut = held.panel && enabled();
    if (!held.panel) {
        // The panel shows the heroes for the whole battle, messages included.
        if (!held.battle) return shop(io, vram);
        Cut cut;
        cut.strip = true;
        return cut;
    }
    const auto& gem = companion_battle::gem;
    const auto pick = target();
    Cut cut;
    if (pick.cursor || (pick.read && bus_read_u32(gem.caller_slot) == gem.caller)) {
        cut.gem = gem.tile;
        cut.refusal = gem.ally && red_box_text(io, vram);
    }
    return cut;
}

// At drawing, on a copy: the capture keeps the stock scene for F12.
inline void apply(FieldScene& scene, const std::optional<Cut>& cut) {
    if (!cut || !enabled()) return;
    if (cut->keep) {
        // A masked row takes WIN0 over the window's columns. A row the game already windows, or two masks
        // on one row, keep the lower windows whole instead.
        bool masked = cut->mask_count > 0;
        std::array<bool, FieldScene::kRows> taken{};
        for (int i = 0; masked && i < cut->mask_count; ++i)
            for (int y = cut->masks[i].y0; y < cut->masks[i].y1; ++y) {
                if ((scene.registers_for_row(y)[1] & 0xe0u) || taken[y]) masked = false;
                taken[y] = true;
            }
        const int keep = masked || cut->mask_count == 0 ? cut->keep : cut->keep_all;
        const auto row = [&](int y) -> std::array<std::uint8_t, FieldScene::kLineIoBytes>& {
            if (!scene.row_io_valid[y]) {
                scene.row_io[y] = scene.io_bytes;
                scene.row_io_valid[y] = true;
            }
            return scene.row_io[y];
        };
        // Every shop window is on BG0 at priority 0, with its sprites; the room is BG1-3 and sprites behind.
        for (int y = keep; y < FieldScene::kRows; ++y) row(y)[1] &= 0xfeu;
        // WIN0H/WIN0V the box; WININ every layer but BG0; WINOUT every layer.
        for (int i = 0; masked && i < cut->mask_count; ++i) {
            const auto& box = cut->masks[i];
            for (int y = box.y0; y < box.y1; ++y) {
                auto& io = row(y);
                io[0x01] |= 0x20u;
                io[0x40] = std::uint8_t(box.x1), io[0x41] = std::uint8_t(box.x0);
                io[0x44] = std::uint8_t(box.y1), io[0x45] = std::uint8_t(box.y0);
                io[0x48] = 0x3eu;
                io[0x4a] = 0x3fu;
            }
        }
        // The portrait and the message's letters lie wholly within the kept rows, clear of the masks. The
        // press-A arrow, the one 8 x 16 sprite at priority 0 (both games), hangs over a three-line message's
        // bottom edge. A masked window's sprites (the quantity bar's gauge) lie on it.
        for (auto& object : scene.objects) {
            if (object.priority != 0) continue;
            const int scale = object.double_size ? 2 : 1, right = object.x + object.width * scale,
                      bottom = object.y + object.height * scale;
            bool hide = bottom > keep && !(object.width == 8 && object.height == 16 && object.y < keep);
            for (int i = 0; masked && i < cut->mask_count; ++i) {
                const auto& box = cut->masks[i];
                hide |= object.x < box.x1 && right > box.x0 && object.y < box.y1 && bottom > box.y0;
            }
            if (hide) object.present = false;
        }
        return;
    }
    constexpr int kStripBottom = 27, kPanelTop = 136, kBoxTop = 64, kBoxBottom = 88;
    for (int y = 0; y < FieldScene::kRows; ++y) {
        if (!scene.row_io_valid[y]) {
            scene.row_io[y] = scene.io_bytes;
            scene.row_io_valid[y] = true;
        }
        // The party's HP and PP strip on BG0; messages, effects and boxes draw below it.
        if (cut->strip) {
            if (y < kStripBottom) scene.row_io[y][1] &= 0xfeu;
            continue;
        }
        // BG0 carries every window. BG1 carries the command icons in the panel
        // and the arena above it.
        if (!cut->refusal || y < kBoxTop || y >= kBoxBottom) scene.row_io[y][1] &= 0xfeu;
        if (y >= kPanelTop) scene.row_io[y][1] &= 0xfdu;
    }
    if (cut->strip) return;
    // Menus draw at priority 0, the fighters behind them. The target pick's own
    // gem sprites stay.
    for (auto& object : scene.objects)
        if (object.priority == 0 && !(object.tile == cut->gem && object.width == 16 && object.height == 16))
            object.present = false;
}

} // namespace gsr::battle_clear_top
#endif
