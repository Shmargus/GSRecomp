// Android battle companion. Read the formation used by the move resolver so
// the rows stay in battle order even between commands or when a monster flees.
#pragma once
#include "android_display.h"
#include "gba_bus.h"
#include "battle_retarget.h"
#include "companion_battle_list.h"
#include "challenge_mode.h"
#include "companion_party_actions.h"
#include "enemy_hp_bar.h"
#include "tracker_text.h"
#include <array>
#include <chrono>

namespace gsr::companion_battle {
namespace hp = enemy_hp_bar;
constexpr unsigned kSlots = hp::kLastEnemy - hp::kFirstEnemy + 1;

struct Enemy {
    std::array<char, 16> name{}; // the level byte follows the 15-byte name field
    int target = 0;
    int current = 0, maximum = -1;
    bool operator==(const Enemy&) const = default;
};

using AllyTargets = std::array<int, hp::kPartyUnits>;
// Single-target recovery modes from the game's picker, shared with CompanionPartyView.
enum class Recovery { None, CurePoison = 3, Revive = 5 };

struct Battle {
    std::array<Enemy, battle_retarget::kListMax> enemies{};
    unsigned count = 0;
    int selected = -1;
    int affected_rows = 0;
    int ally_cursor = -1;
    AllyTargets ally_targets{};
    unsigned heal_targets = 0;
    Recovery recovery = Recovery::None;
    bool active = false;
    bool operator==(const Battle&) const = default;
};

inline bool battle_block(std::uint32_t address, unsigned bytes) {
    return (address & 3u) == 0 && address >= 0x02000000u && address <= 0x02040000u - bytes;
}

// A row keeps its key only while its unit is a candidate in this picker.
// The frame hook and VBlank sampler both run on the emulation thread.
// Only one side owns the picker at a time. Index by unit ID on that side.
inline std::array<int, std::max<unsigned>(hp::kPartyUnits, kSlots)> targets{};
// The open picker's gem cursors share this tile. Both games build them in the same picker locals.
struct Gem {
    unsigned tile = 0;
    bool ally = false;
    std::uint32_t caller_slot = 0, caller = 0; // the picker's saved return address
    unsigned view = 0; // the attachment and loaded state it was read in
    unsigned long long epoch = 0;
};
inline Gem gem;

// Both games draw their range markers from the same picker locals. The list
// starts with the center, followed by the other units in reach. Input can
// already have moved the cursor at the frame hook, so keep the displayed
// center and its markers together until the game redraws them.
struct Preview {
    unsigned units = 0;
    std::uint16_t center = hp::kNoUnit;
    Recovery recovery = Recovery::None;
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

inline std::uint16_t poll_cursor(const hp::Game& game, std::uint32_t sp, std::uint16_t unit) {
    static unsigned next_key = 0;
    const int request = android_take_battle_target();
    const auto previous = targets;
    targets.fill(0);
    if (!android_companion_view()) {
        preview = {};
        return unit;
    }
    constexpr unsigned kGemAttributeSp = 0xf4, kCallerSp = 0x160;
    gem = {bus_read_u16(sp + kGemAttributeSp) & 0x3ffu, unit < hp::kPartyUnits, sp + kCallerSp,
           bus_read_u32(sp + kCallerSp), android_companion_view(), g_runtime_state_epoch};
    // Range 0xff (all targets) bypasses the game's directional-input handler.
    constexpr unsigned kRangeSp = 0x54, kFlagsSp = 0x38;
    const auto range = bus_read_u32(sp + kRangeSp);
    const bool ally = unit < hp::kPartyUnits;
    const auto previous_recovery = preview.recovery;
    preview = unit != hp::kNoUnit ? read_preview(sp, range, ally) : Preview{};
    if (unit == hp::kNoUnit || range == 0xff) return unit;
    const auto count = bus_read_u32(sp + hp::kCandidateCountSp);
    if (count > (ally ? hp::kPartyUnits : kSlots)) return unit;
    const auto list = bus_read_u32(sp + game.candidate_list_sp);
    const auto last_unit = hp::cursor_unit();
    const bool continuing = last_unit != hp::kNoUnit && (last_unit < hp::kPartyUnits) == ally &&
                            previous_recovery == preview.recovery;
    const unsigned first = ally ? 0 : hp::kFirstEnemy;
    const unsigned last = ally ? hp::kPartyUnits - 1 : hp::kLastEnemy;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(list + 2 * i);
        if (id < first || id > last) continue;
        if (!can_recover(id, preview.recovery)) continue;
        const auto slot = id - first;
        if (continuing && previous[slot]) {
            targets[slot] = previous[slot];
        } else {
            next_key = next_key % 0x7fffffffu + 1;
            targets[slot] = static_cast<int>(next_key);
        }
        if (targets[slot] != request || id == unit) continue;
        if (!ally) {
            const auto base = bus_read_u32(game.enemy_base_slot);
            if (!battle_block(base, kSlots * hp::kUnitStride) ||
                !bus_read_u16(base + slot * hp::kUnitStride + hp::kCurrentHpOffset)) continue;
        }
        bus_write_u32(sp + hp::kCursorIndexSp, i);
        // Directional input sets bit 0 to redraw the name on the next iteration.
        bus_write_u32(sp + kFlagsSp, bus_read_u32(sp + kFlagsSp) | 1u);
        unit = id;
    }
    return unit;
}

inline void sample(gba::GbaBus& bus, std::uint32_t context_slot, std::uint32_t enemy_slot) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const unsigned view = android_companion_view();
    static unsigned polled = 0, shown = 0;
    if (!view || !companion_battle_list::menus_read(view) || (now < next && view == polled)) return;
    polled = view;
    next = now + std::chrono::milliseconds(50);

    Battle battle;
    const auto context = bus.read32(context_slot);
    battle.active = battle_block(context, battle_retarget::kEnemyList + 2 * battle_retarget::kListMax);
    const auto base = battle.active ? bus.read32(enemy_slot) : 0;
    if (battle_block(base, kSlots * hp::kUnitStride)) {
        const bool show_hp = gbarecomp::game_option_get(hp::kOptionKey, 0) != 0;
        const auto cursor = hp::cursor_unit();
        const bool enemy_picker = cursor >= hp::kFirstEnemy && cursor <= hp::kLastEnemy;
        const auto center = enemy_picker && preview.units ? preview.center : cursor;
        if (cursor < hp::kPartyUnits) battle.heal_targets = preview.units;
        if (cursor < hp::kPartyUnits && (targets[cursor] || preview.recovery != Recovery::None)) {
            battle.recovery = preview.recovery;
            battle.ally_cursor = cursor;
            std::copy_n(targets.begin(), hp::kPartyUnits, battle.ally_targets.begin());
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
            if (enemy_picker) enemy.target = targets[unit - hp::kFirstEnemy];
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

    static Battle last;
    if (battle == last && shown == view) return;
    std::vector<std::string> names;
    std::vector<int> keys;
    std::vector<int> health;
    for (unsigned i = 0; i < battle.count; ++i) {
        const auto& enemy = battle.enemies[i];
        names.push_back(tracker_text::utf8(enemy.name.data()));
        keys.push_back(enemy.target);
        if (enemy.maximum >= 0) {
            health.push_back(enemy.current);
            health.push_back(enemy.maximum);
        }
    }
    std::vector<int> allies;
    if (battle.ally_cursor >= 0) allies.assign(battle.ally_targets.begin(), battle.ally_targets.end());
    if (android_set_battle(battle.active, battle.selected, battle.affected_rows, names, keys, health,
                           battle.ally_cursor, allies, battle.heal_targets, static_cast<int>(battle.recovery))) {
        last = battle;
        shown = view;
    }
}
} // namespace gsr::companion_battle
