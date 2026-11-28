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
bool can_assign_shortcut(gba::GbaBus& bus, unsigned id);
int field_spell_cost(gba::GbaBus& bus, unsigned id); // -1 for inspection-only abilities
constexpr unsigned kPurePly = 95, kCurePoison = 99, kRevive = 101;
int field_recovery_cost(gba::GbaBus& bus, unsigned id);

// Single-ally eligibility bits shared with CompanionPartyView. The last two
// modes apply immediately, as the stock Item menu does for range FF and field use.
enum FieldTarget { HealTarget = 1, PoisonTarget = 2, ReviveTarget = 4, PpTarget = 8,
                   AnyAlly = 16, HealParty = 32, UseInField = 64 };
int field_item_target(gba::GbaBus& bus, unsigned word);
} // namespace gsr::companion_party
