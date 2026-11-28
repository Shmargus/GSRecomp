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

constexpr unsigned kHerb = 180;
unsigned herb_ability(gba::GbaBus& bus); // zero if this cartridge's Herb cannot heal one ally
inline int herb_count(std::uint16_t word) {
    // Bits 9 and 10 mark equipped and broken items.
    return (word & 0x7FF) == kHerb ? (word >> 11) + 1 : 0;
}
} // namespace gsr::companion_party
