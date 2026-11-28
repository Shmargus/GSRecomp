// Android battle companion. Read the formation used by the move resolver so
// the rows stay in battle order even between commands or when a monster flees.
#pragma once
#include "android_display.h"
#include "battle_retarget.h"
#include "enemy_hp_bar.h"
#include "gba_bus.h"
#include "tracker_text.h"
#include <array>
#include <chrono>

namespace gsr::companion_battle {
namespace hp = enemy_hp_bar;
constexpr unsigned kSlots = hp::kLastEnemy - hp::kFirstEnemy + 1;

struct Enemy {
    std::array<char, 16> name{}; // the level byte follows the 15-byte name field
    int current = 0, maximum = -1;
    bool operator==(const Enemy&) const = default;
};

struct Battle {
    std::array<Enemy, kSlots> enemies{};
    unsigned count = 0;
    int selected = -1;
    bool active = false;
    bool operator==(const Battle&) const = default;
};

inline bool battle_block(std::uint32_t address, unsigned bytes) {
    return (address & 3u) == 0 && address >= 0x02000000u && address <= 0x02040000u - bytes;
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
        for (int i = 0; i < battle_retarget::kListMax && battle.count < kSlots; ++i) {
            const auto unit = bus.read16(context + battle_retarget::kEnemyList + 2 * i);
            if (unit == 0xFF) break;
            if (unit < hp::kFirstEnemy || unit > hp::kLastEnemy) continue;
            const auto record = base + (unit - hp::kFirstEnemy) * hp::kUnitStride;
            const auto current = bus.read16(record + hp::kCurrentHpOffset);
            if (!current) continue;
            auto& enemy = battle.enemies[battle.count];
            for (unsigned j = 0; j + 1 < enemy.name.size(); ++j) {
                enemy.name[j] = static_cast<char>(bus.read8(record + j));
                if (!enemy.name[j]) break;
            }
            if (show_hp) {
                enemy.maximum = bus.read16(record + hp::kMaxHpOffset);
                enemy.current = std::min<int>(current, enemy.maximum);
            }
            if (unit == cursor) battle.selected = static_cast<int>(battle.count);
            ++battle.count;
        }
    }

    static Battle last;
    if (battle == last) return;
    std::vector<std::string> names;
    std::vector<int> health;
    for (unsigned i = 0; i < battle.count; ++i) {
        const auto& enemy = battle.enemies[i];
        names.push_back(tracker_text::utf8(enemy.name.data()));
        if (enemy.maximum >= 0) {
            health.push_back(enemy.current);
            health.push_back(enemy.maximum);
        }
    }
    if (android_set_battle(battle.active, battle.selected, names, health)) last = battle;
}
} // namespace gsr::companion_battle
