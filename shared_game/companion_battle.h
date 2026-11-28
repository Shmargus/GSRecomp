// Android battle companion. Read the formation used by the move resolver so
// the rows stay in battle order even between commands or when a monster flees.
#pragma once
#include "android_display.h"
#include "gba_bus.h"
#include "battle_retarget.h"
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

struct Battle {
    std::array<Enemy, kSlots> enemies{};
    unsigned count = 0;
    int selected = -1;
    int affected_rows = 0;
    bool active = false;
    bool operator==(const Battle&) const = default;
};

inline bool battle_block(std::uint32_t address, unsigned bytes) {
    return (address & 3u) == 0 && address >= 0x02000000u && address <= 0x02040000u - bytes;
}

// A row keeps its key only while its unit is a candidate in this picker.
// The frame hook and VBlank sampler both run on the emulation thread.
inline std::array<int, kSlots> targets{};

// Both games draw their range markers from the same picker locals. The list
// starts with the center, followed by the other units in reach. Input can
// already have moved the cursor at the frame hook, so keep the displayed
// center and its markers together until the game redraws them.
struct Preview {
    unsigned units = 0;
    std::uint16_t center = 0;
};
inline Preview preview;

inline Preview read_preview(std::uint32_t sp, unsigned range) {
    constexpr unsigned kMarkerCountSp = 0x40, kMarkerListSp = 0xac;
    Preview result;
    const auto count = bus_read_u32(sp + kMarkerCountSp);
    if (range <= 1 || count > kSlots) return result;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(sp + kMarkerListSp + 2 * i);
        if (id < hp::kFirstEnemy || id > hp::kLastEnemy) continue;
        result.units |= 1u << (id - hp::kFirstEnemy);
        if (i == 0 && range != 0xff) result.center = id;
    }
    return result;
}

inline std::uint16_t poll_cursor(const hp::Game& game, std::uint32_t sp, std::uint16_t unit) {
    static unsigned next_key = 0;
    const int request = android_take_battle_target();
    const auto previous = targets;
    targets.fill(0);
    // Range 0xff (all targets) bypasses the game's directional-input handler.
    constexpr unsigned kRangeSp = 0x54, kFlagsSp = 0x38;
    const auto range = bus_read_u32(sp + kRangeSp);
    preview = unit ? read_preview(sp, range) : Preview{};
    if (!unit || range == 0xff) return unit;
    const auto count = bus_read_u32(sp + hp::kCandidateCountSp);
    if (count > kSlots) return unit;
    const auto list = bus_read_u32(sp + game.candidate_list_sp);
    const bool continuing = hp::cursor_unit() != 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(list + 2 * i);
        if (id < hp::kFirstEnemy || id > hp::kLastEnemy) continue;
        const auto slot = id - hp::kFirstEnemy;
        if (continuing && previous[slot]) {
            targets[slot] = previous[slot];
        } else {
            next_key = next_key % 0x7fffffffu + 1;
            targets[slot] = static_cast<int>(next_key);
        }
        if (targets[slot] != request || id == unit) continue;
        const auto base = bus_read_u32(game.enemy_base_slot);
        if (!battle_block(base, kSlots * hp::kUnitStride) ||
            !bus_read_u16(base + slot * hp::kUnitStride + hp::kCurrentHpOffset)) continue;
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
    if (now < next) return;
    next = now + std::chrono::milliseconds(50);

    Battle battle;
    const auto context = bus.read32(context_slot);
    battle.active = battle_block(context, battle_retarget::kEnemyList + 2 * battle_retarget::kListMax);
    const auto base = battle.active ? bus.read32(enemy_slot) : 0;
    if (battle_block(base, kSlots * hp::kUnitStride)) {
        const bool show_hp = gbarecomp::game_option_get(hp::kOptionKey, 0) != 0;
        const auto cursor = hp::cursor_unit();
        const auto center = cursor && preview.units ? preview.center : cursor;
        for (int i = 0; i < battle_retarget::kListMax && battle.count < kSlots; ++i) {
            const auto unit = bus.read16(context + battle_retarget::kEnemyList + 2 * i);
            if (unit == 0xFF) break;
            if (unit < hp::kFirstEnemy || unit > hp::kLastEnemy) continue;
            const auto record = base + (unit - hp::kFirstEnemy) * hp::kUnitStride;
            const auto current = bus.read16(record + hp::kCurrentHpOffset);
            if (!current) continue;
            auto& enemy = battle.enemies[battle.count];
            if (cursor) enemy.target = targets[unit - hp::kFirstEnemy];
            for (unsigned j = 0; j + 1 < enemy.name.size(); ++j) {
                enemy.name[j] = static_cast<char>(bus.read8(record + j));
                if (!enemy.name[j]) break;
            }
            if (show_hp) {
                enemy.maximum = bus.read16(record + hp::kMaxHpOffset);
                enemy.current = std::min<int>(current, enemy.maximum);
            }
            if (unit == center) battle.selected = static_cast<int>(battle.count);
            if (cursor && (preview.units & (1u << (unit - hp::kFirstEnemy))))
                battle.affected_rows |= 1 << battle.count;
            ++battle.count;
        }
    }

    static Battle last;
    if (battle == last) return;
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
    if (android_set_battle(battle.active, battle.selected, battle.affected_rows, names, keys, health)) last = battle;
}
} // namespace gsr::companion_battle
