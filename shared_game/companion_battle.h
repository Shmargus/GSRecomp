// Android battle companion. Read the formation used by the move resolver so
// the rows stay in battle order even between commands or when a monster flees.
#pragma once
#include "android_display.h"
#include "gba_bus.h"
#include "battle_retarget.h"
#include "companion_battle_list.h"
#include "companion_battle_opening.h"
#include "companion_battle_rows.h"
#include "challenge_mode.h"
#include "companion_party_actions.h"
#include "enemy_hp_bar.h"
#include "tracker_text.h"
#include <array>
#include <chrono>

namespace gsr::companion_battle {
namespace hp = enemy_hp_bar;
namespace opening = companion_battle_opening;
constexpr unsigned kSlots = hp::kLastEnemy - hp::kFirstEnemy + 1;

struct Enemy {
    std::array<char, 16> name{}; // the level byte follows the 15-byte name field
    int unit = 0, target = 0; // the target is zero for a unit outside the open pick's candidates
    int current = 0, maximum = -1;
    bool operator==(const Enemy&) const = default;
};

// Single-target recovery modes from the game's picker, shared with CompanionPartyView.
enum class Recovery { None, CurePoison = 3, Revive = 5 };

struct Battle {
    int opening = 0; // the open target pick
    std::array<Enemy, battle_retarget::kListMax> enemies{};
    unsigned count = 0;
    int selected = -1;
    int affected_rows = 0;
    int ally_cursor = -1;
    unsigned ally_targets = 0;
    unsigned heal_targets = 0;
    Recovery recovery = Recovery::None;
    bool active = false;
    bool operator==(const Battle&) const = default;
};

inline bool battle_block(std::uint32_t address, unsigned bytes) {
    return (address & 3u) == 0 && address >= 0x02000000u && address <= 0x02040000u - bytes;
}

// Units that can be chosen in the open pick. Bits count from the first unit ID
// on the cursor's side. The frame hook and VBlank sampler share a thread.
inline unsigned candidates = 0;
// The open picker's gem cursors share this tile. Both games build them in the same picker locals.
struct Gem {
    unsigned tile = 0;
    bool ally = false;
    std::uint32_t caller_slot = 0, caller = 0; // the picker's saved return address
    unsigned view = 0; // the attachment and loaded state it was read in
    unsigned long long epoch = 0;
};
inline Gem gem;
using companion_battle_list::stock;

// Both games draw their range markers from the same picker locals. The list
// starts with the center, followed by the other units in reach. Input can
// already have moved the cursor at the frame hook, so keep the displayed
// center and its markers together until the game redraws them.
struct Preview {
    unsigned units = 0;
    std::uint16_t center = hp::kNoUnit;
    Recovery recovery = Recovery::None;
    bool group = false; // range 0xFF: the pick takes the whole side
    bool healing = false; // group HP recovery: `units` are the heroes it marks
};
inline Preview preview;

inline Preview read_preview(std::uint32_t sp, unsigned range, bool ally) {
    constexpr unsigned kMarkerCountSp = 0x40, kMarkerListSp = 0xac;
    Preview result;
    // The single-target cursor can rest on an ally who would gain nothing.
    // Group HP recovery only draws markers.
    if (ally) {
        const auto mode = bus_read_u32(sp + 0x50);
        if (range == 1 && (mode == unsigned(Recovery::CurePoison) || mode == unsigned(Recovery::Revive)))
            result.recovery = static_cast<Recovery>(mode);
        if (range != 0xff || mode != 1) return result;
        result.healing = true;
    }
    const auto count = bus_read_u32(sp + kMarkerCountSp);
    if (range <= 1 || count > kSlots) return result;
    const unsigned first = ally ? 0 : hp::kFirstEnemy;
    const unsigned last = ally ? hp::kPartyUnits - 1 : hp::kLastEnemy;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(sp + kMarkerListSp + 2 * i);
        if (id < first || id > last) continue;
        result.units |= 1u << (id - first);
        if (i == 0 && range != 0xff) result.center = id;
    }
    return result;
}

inline bool can_recover(unsigned id, Recovery recovery) {
    if (recovery == Recovery::None) return true;
    if (!challenge::game || id >= static_cast<unsigned>(challenge::game->heroes)) return false;
    const auto record = challenge::record(id);
    const auto hp = bus_read_u16(record + challenge::game->hp_offset);
    if (recovery == Recovery::Revive) return hp == 0 && !challenge::excluded(id);
    return hp != 0 && bus_read_u8(record + companion_party::kPoisonOffset) != 0;
}

inline void target_frame() {
    const auto& game = hp::game();
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    if (!game.target_loop_return || lr != game.target_loop_return) return;
    constexpr unsigned kGemAttributeSp = 0xf4, kCallerSp = 0x160;
    // A scripted picker keeps the stock top screen and Back.
    if (companion_battle_list::refuse_scripted()) {
        gem = {};
        preview = {};
        candidates = 0;
        return;
    }
    stock = {};
    const auto unit = hp::hovered(sp);
    gem = {bus_read_u16(sp + kGemAttributeSp) & 0x3ffu, unit < hp::kPartyUnits, sp + kCallerSp,
           bus_read_u32(sp + kCallerSp), android_companion_view(), g_runtime_state_epoch};
    // Range 0xff (all targets) bypasses the game's directional-input handler.
    constexpr unsigned kRangeSp = 0x54, kFlagsSp = 0x38;
    const auto range = bus_read_u32(sp + kRangeSp);
    const bool ally = unit < hp::kPartyUnits;
    preview = unit != hp::kNoUnit ? read_preview(sp, range, ally) : Preview{};
    preview.group = unit != hp::kNoUnit && range == 0xff;
    candidates = 0;
    // A clears the flags and leaves its result in the cursor index, then waits here once more.
    if (!bus_read_u32(sp + kFlagsSp)) return;
    // A picker without a cursor, a well-formed list or a living enemy to pick is left to the stock game.
    const auto count = bus_read_u32(sp + hp::kCandidateCountSp);
    const bool single = range != 0xff;
    const auto list = bus_read_u32(sp + game.candidate_list_sp);
    const unsigned first = ally ? 0 : hp::kFirstEnemy;
    const unsigned last = ally ? hp::kPartyUnits - 1 : hp::kLastEnemy;
    if (single && count <= (ally ? hp::kPartyUnits : kSlots)) {
        for (unsigned i = 0; i < count; ++i) {
            const auto id = bus_read_u16(list + 2 * i);
            if (id < first || id > last || !can_recover(id, preview.recovery)) continue;
            if (!ally) {
                const auto base = bus_read_u32(game.enemy_base_slot);
                if (!battle_block(base, kSlots * hp::kUnitStride) ||
                    !bus_read_u16(base + (id - first) * hp::kUnitStride + hp::kCurrentHpOffset)) continue;
            }
            candidates |= 1u << (id - first);
        }
    }
    // An ally pick keeps its roster when nobody can recover (Revive with everyone standing).
    const bool malformed = !count || count > (ally ? hp::kPartyUnits : kSlots);
    if (unit == hp::kNoUnit || malformed || (single && !ally && !candidates)) {
        candidates = 0;
        gem = {};
        preview = {};
        companion_battle_list::leave_to_stock();
        return;
    }
    opening::wait(opening::Kind::Target, sp + kCallerSp, bus_read_u32(sp + kCallerSp), true);
    auto& open = opening::current;
    if (open.cursor != unit) {
        open.cursor = unit;
        open.aimed = opening::kNoAim;
    }
    const auto request = opening::pending();
    const bool tap = request.action == CompanionBattleRequest::Tap;
    const bool asked = tap || request.action == CompanionBattleRequest::Aim;
    if (range == 0xff) {
        if (tap && open.aimed == opening::kWholeGroup && !opening::press(opening::kA)) return;
        if (tap) open.aimed = opening::kWholeGroup;
        if (asked) android_take_battle_request();
        return;
    }
    if (!asked) return;
    unsigned index = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(list + 2 * i);
        if (id == request.value && id >= first && id <= last && (candidates >> (id - first) & 1u)) index = i;
    }
    if (index < count) {
        if (tap && open.aimed == request.value && !opening::press(opening::kA)) return;
        if (request.value != unit) {
            bus_write_u32(sp + hp::kCursorIndexSp, index);
            // Directional input sets bit 0 to redraw the name on the next iteration.
            bus_write_u32(sp + kFlagsSp, bus_read_u32(sp + kFlagsSp) | 1u);
        }
        open.cursor = open.aimed = request.value;
    }
    android_take_battle_request();
}

// The frame hook of both games. `held_word` is the game's held-key word.
// Openings are followed without a companion too, so one that is open when it
// attaches keeps its id; without a touch to answer they only read.
inline void frame(companion_battle_list::Layout layout, std::uint32_t spell_draw, std::uint32_t command_check,
                  std::uint32_t held_word) {
    static bool searched = false;
    if (!searched && hp::game().target_loop_return) {
        companion_battle_list::find_scripted_slot(hp::game().target_loop_return);
        searched = true;
    }
    opening::begin(held_word);
    target_frame();
    companion_battle_list::frame(layout, spell_draw, command_check);
    companion_battle_rows::frame();
    opening::message_frame();
    if (!android_companion_view()) preview = {};
    opening::end();
    if (companion_battle_list::current.opening != opening::current.id) companion_battle_list::current = {};
}

inline Battle read(gba::GbaBus& bus, std::uint32_t context_slot, std::uint32_t enemy_slot) {
    Battle battle;
    const auto context = bus.read32(context_slot);
    battle.active = battle_block(context, battle_retarget::kEnemyList + 2 * battle_retarget::kListMax);
    const auto base = battle.active ? bus.read32(enemy_slot) : 0;
    if (battle_block(base, kSlots * hp::kUnitStride)) {
        const bool show_hp = gbarecomp::game_option_get(hp::kOptionKey, 0) != 0;
        const auto cursor = opening::current.kind == opening::Kind::Target ? opening::current.cursor : hp::kNoUnit;
        if (cursor != hp::kNoUnit) battle.opening = opening::current.id;
        const bool enemy_picker = cursor >= hp::kFirstEnemy && cursor <= hp::kLastEnemy;
        const auto center = enemy_picker && preview.units ? preview.center : cursor;
        if (cursor < hp::kPartyUnits) battle.heal_targets = preview.units;
        if (cursor < hp::kPartyUnits && ((candidates & (1u << cursor)) || preview.recovery != Recovery::None)) {
            battle.recovery = preview.recovery;
            battle.ally_cursor = cursor;
            battle.ally_targets = candidates;
        }
        for (int i = 0; i < battle_retarget::kListMax; ++i) {
            const auto unit = bus.read16(context + battle_retarget::kEnemyList + 2 * i);
            if (unit == 0xFF) break;
            // Range counts formation positions, including the 0xFE left by a fallen enemy.
            // Keep an empty name and an untappable slot until the game's end marker.
            auto& enemy = battle.enemies[battle.count++];
            if (show_hp) enemy.maximum = 0;
            if (unit < hp::kFirstEnemy || unit > hp::kLastEnemy) continue;
            const auto record = base + (unit - hp::kFirstEnemy) * hp::kUnitStride;
            const auto current = bus.read16(record + hp::kCurrentHpOffset);
            if (!current) continue;
            enemy.unit = unit;
            if (enemy_picker && (candidates & (1u << (unit - hp::kFirstEnemy)))) enemy.target = unit;
            for (unsigned j = 0; j + 1 < enemy.name.size(); ++j) {
                enemy.name[j] = static_cast<char>(bus.read8(record + j));
                if (!enemy.name[j]) break;
            }
            if (show_hp) {
                enemy.maximum = bus.read16(record + hp::kMaxHpOffset);
                enemy.current = std::min<int>(current, enemy.maximum);
            }
            if (unit == center) battle.selected = i;
            if (enemy_picker && (preview.units & (1u << (unit - hp::kFirstEnemy))))
                battle.affected_rows |= 1 << i;
        }
    }
    return battle;
}

inline void sample(gba::GbaBus& bus, std::uint32_t context_slot, std::uint32_t enemy_slot) {
    if (companion_party::djinn::moving) return; // a Djinn comparison holds a toggled record
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const unsigned view = android_companion_view();
    static unsigned polled = 0, shown = 0;
    static int open = 0; // a new picker is sent at once, with the panel's layout for it
    if (!view || !companion_battle_list::menus_read(view) ||
        (now < next && view == polled && open == opening::current.id)) return;
    polled = view;
    open = opening::current.id;
    next = now + std::chrono::milliseconds(50);

    const auto battle = read(bus, context_slot, enemy_slot);
    static Battle last;
    if (battle == last && shown == view) return;
    std::vector<std::string> names;
    std::vector<int> targets;
    std::vector<int> health;
    for (unsigned i = 0; i < battle.count; ++i) {
        const auto& enemy = battle.enemies[i];
        names.push_back(tracker_text::utf8(enemy.name.data()));
        targets.push_back(enemy.target);
        if (enemy.maximum >= 0) {
            health.push_back(enemy.current);
            health.push_back(enemy.maximum);
        }
    }
    if (android_set_battle(battle.active, battle.opening, battle.selected, battle.affected_rows, names, targets, health,
                           battle.ally_cursor, battle.ally_targets, battle.heal_targets, static_cast<int>(battle.recovery))) {
        last = battle;
        shown = view;
    }
}
} // namespace gsr::companion_battle
