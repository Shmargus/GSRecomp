// Android Party actions run at the field button poll on the emulation thread.
#pragma once
#include <cstdint>

namespace gba { class GbaBus; }

namespace gsr::companion_party {
// Both games' Cure Poison target checks read this byte of the character record.
constexpr unsigned kPoisonOffset = 0x131;

// Returns a validated shortcut word when Party requests an exploration spell.
std::uint32_t poll_field(gba::GbaBus& bus, std::uint32_t field, bool available);
void reset_field();
int field_session();
int field_spell_cost(gba::GbaBus& bus, unsigned id); // -1 for inspection-only abilities
constexpr unsigned kPurePly = 95, kCurePoison = 99, kRevive = 101;
int field_recovery_cost(gba::GbaBus& bus, unsigned id);

constexpr unsigned kHerb = 180, kAntidote = 187, kWaterOfLife = 189;
constexpr bool supports_field_item(unsigned item) {
    return item == kHerb || item == kAntidote || item == kWaterOfLife;
}
// Keep the equipped and broken flags when matching a usable stack.
constexpr unsigned kStackItemMask = 0x7FF;
unsigned field_item_ability(gba::GbaBus& bus, unsigned item);
} // namespace gsr::companion_party
