// Icon keys the stock menus draw for a character record and a Psynergy, shared by the
// battle panel and the Party panel.
#pragma once

#include "gba_bus.h"
#include "radial_psynergy.h"
#include <array>
#include <cstdint>

namespace gsr::companion_icons {

// --- conditions ---------------------------------------------------------------
// The status icons the stock Status page draws for a battle record, in its
// order and at most eight (Seal 0x080238F4, Age 0x08048032). Heroes and
// enemies share the record layout. -1 after the last.
inline constexpr unsigned kConditions = 8;
using Conditions = std::array<int, kConditions>;

inline Conditions conditions(gba::GbaBus& bus, std::uint32_t record) {
    Conditions icons;
    icons.fill(-1);
    unsigned n = 0;
    auto add = [&](int icon) { if (n < kConditions) icons[n++] = icon; };
    auto level = [&](unsigned turns, int up, int down) {
        const auto value = static_cast<std::int8_t>(bus.read8(record + turns + 1));
        if (bus.read8(record + turns) && value) add(value > 0 ? up : down);
    };
    if (!bus.read16(record + 0x38)) add(16); // down
    const auto poison = bus.read8(record + 0x131);
    if (poison == 1) add(1);
    else if (poison == 2) add(2); // venom
    if (bus.read8(record + 0x13d)) add(4); // Psynergy sealed
    if (bus.read8(record + 0x13b)) add(3); // stun
    if (bus.read8(record + 0x13c)) add(5); // sleep
    if (bus.read8(record + 0x140)) add(7); // haunt
    if (bus.read8(record + 0x138)) add(6); // delusion
    level(0x132, 9, 10);                   // Attack
    level(0x134, 11, 12);                  // Defense
    level(0x136, 13, 14);                  // Resist
    const auto agility = static_cast<std::int8_t>(bus.read8(record + 0x147));
    if (agility) add(agility > 0 ? 17 : 18);
    if (bus.read8(record + 0x130)) add(15); // curse
    if (bus.read8(record + 0x141)) add(8);  // doom count
    return icons;
}

inline int psynergy_icon(gba::GbaBus& bus, unsigned ability) {
    const auto* game = radial_psynergy::game;
    if (!game || !ability || ability >= game->ability_count) return -1;
    const auto at = radial_psynergy::ability(ability) + radial_psynergy::kIconOffset;
    const unsigned icon = game->icon_halfword ? bus.read16(at) : bus.read8(at);
    return icon < game->icon_count ? static_cast<int>(icon) : 0; // as the games' icon routines do
}

} // namespace gsr::companion_icons
