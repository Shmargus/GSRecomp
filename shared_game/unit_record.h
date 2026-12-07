// The unit record heroes and enemies share in both games (0x14C bytes): one reader for its
// name, HP and PP and combat stats, for the battle, Party and town companion panels.
#pragma once
#include "enemy_hp_bar.h"
#include "gba_bus.h"
#include "radial_psynergy.h"
#include "random_psynergy.h"
#include "run_sheet.h"
#include <algorithm>
#include <array>
#include <string>

namespace gsr::unit_record {
constexpr std::uint32_t kNameBytes = 15; // the level byte follows the name field
constexpr std::uint32_t kMaxHp = enemy_hp_bar::kMaxHpOffset, kMaxPp = 0x36, kHp = enemy_hp_bar::kCurrentHpOffset,
                        kPp = radial_psynergy::kPp, kAttack = 0x3C, kDefense = 0x3E, kAgility = 0x40, kLuck = 0x42,
                        kClass = random_psynergy::kClass;
static_assert(radial_psynergy::kRecordSize == enemy_hp_bar::kUnitStride);
static_assert(kMaxHp == 0x34 && kHp == 0x38 && kPp == 0x3A && kNameBytes == random_psynergy::kLevel);

// Hero `id`'s record.
inline std::uint32_t record(unsigned id) { return radial_psynergy::record(id); }

// Current HP, maximum HP, current PP (signed), maximum PP.
inline std::array<int, 4> read_stats(gba::GbaBus& bus, std::uint32_t record) {
    return {bus.read16(record + kHp), bus.read16(record + kMaxHp), static_cast<std::int16_t>(bus.read16(record + kPp)),
            bus.read16(record + kMaxPp)};
}

// Attack, defense, agility, luck.
inline std::array<int, 4> read_combat(gba::GbaBus& bus, std::uint32_t record) {
    return {bus.read16(record + kAttack), bus.read16(record + kDefense), bus.read16(record + kAgility),
            bus.read8(record + kLuck)};
}

// Hero `id`'s name as the cartridge bytes; an unnamed or garbled record gives the run sheet's
// default name (run_sheet::hero_name's rule).
inline std::string name(gba::GbaBus& bus, unsigned id) {
    std::string name;
    const auto at = record(id);
    for (std::uint32_t i = 0; i < kNameBytes; ++i) {
        const std::uint8_t c = bus.read8(at + i);
        if (c == 0) break;
        if (c < 0x20u) { name.clear(); break; }
        name += static_cast<char>(c);
    }
    if (!name.empty()) return name;
    const auto* sheet = run_sheet::state.game;
    return sheet && id < sheet->hero_names.size() ? sheet->hero_names[id] : std::to_string(id);
}

// The same into a fixed, terminated field.
template <std::size_t N>
inline void name(gba::GbaBus& bus, unsigned id, std::array<char, N>& out) {
    const auto text = name(bus, id);
    out = {};
    std::copy_n(text.begin(), std::min(text.size(), N - 1), out.begin());
}
} // namespace gsr::unit_record
