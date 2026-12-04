// Android Party actions run at the field button poll on the emulation thread.
#pragma once
#include <cstdint>
#include <vector>

namespace gba { class GbaBus; }

namespace gsr::companion_party {
// Both games' Cure Poison target checks read this byte of the character record.
constexpr unsigned kPoisonOffset = 0x131;

// A validated shortcut word when Party requests an exploration spell. handled: a Party
// tap was acted on or refused this poll. The poll's own A rules still read the physical pad.
struct FieldPoll { std::uint32_t cast; bool handled; };
FieldPoll poll_field(gba::GbaBus& bus, std::uint32_t field, bool available);
void reset_field();
int field_session();
bool can_assign_shortcut(gba::GbaBus& bus, unsigned id);
int field_spell_cost(gba::GbaBus& bus, unsigned id); // -1 for inspection-only abilities
constexpr unsigned kAura = 87, kWish = 96, kPureWish = 98, kCurePoison = 99, kRevive = 101;
int field_recovery_cost(gba::GbaBus& bus, unsigned id);

// Field target modes shared with CompanionPartyView.
enum FieldTarget { HealTarget = 1, PoisonTarget = 2, ReviveTarget = 4, PpTarget = 8,
                   AnyAlly = 16, HealParty = 32, UseInField = 64 };
int recovery_target(unsigned spell);
int field_item_target(gba::GbaBus& bus, unsigned word);
// The FieldTarget modes hero `id` can take now. Party rows and their execution both use it.
int field_targets(gba::GbaBus& bus, unsigned id);

// Party panel row kinds (android_display.h CompanionPartyPanel). Give to Djinni Give or Trade
// preview on Aim and confirm on Accept.
enum PartyRowKind { RowPsynergy = 1, RowItem, RowGive, RowEquip, RowRemove, RowDjinniSet, RowDjinniGive, RowDjinni };

// A published Party panel row: hero ID, kind, display or bag slot (a Djinni's ID), spell ID,
// item word or Djinni word (ID << 2 | state: 0 standby, 1 set, 2 recovering), target kind
// (0 display-only, 1 one hero, 2 whole party, 3 field) and the FieldTarget mode it was published with.
struct PartyRow {
    unsigned hero = 0;
    int kind = 0, slot = 0;
    unsigned id = 0;
    int target = 0, effect = 0;
    bool operator==(const PartyRow&) const = default;
};
// The rows of the snapshot last sent. Party requests name a row by its index here.
void publish_rows(int snapshot, std::vector<PartyRow> rows);
} // namespace gsr::companion_party
