// Android Party actions run at the field button poll on the emulation thread.
#pragma once
#include "android_companion.h"

#include <cstdint>
#include <vector>

namespace gba { class GbaBus; }

namespace gsr::companion_party {
// Both games' Cure Poison target checks read this byte of the character record.
constexpr unsigned kPoisonOffset = 0x131;

// A Party request acted this poll (beside radial_psynergy's Hotkey bits 1, 2, 4): the field
// poll's auto-cast and Select checks skip it.
constexpr unsigned kPartyActed = 8;
// kPartyActed when a Party request acted, else zero. A requested exploration spell's
// validated shortcut word goes to `word`. The poll's own A rules still read the physical pad.
unsigned poll_field(gba::GbaBus& bus, std::uint32_t field, bool available, std::uint32_t& word);
void reset_field();
int field_session();
bool can_assign_shortcut(gba::GbaBus& bus, unsigned id);
int field_spell_cost(gba::GbaBus& bus, unsigned id); // -1 for inspection-only abilities
constexpr unsigned kAura = 87, kCure = 90, kWish = 96, kPureWish = 98, kCurePoison = 99, kRevive = 101;
int field_recovery_cost(gba::GbaBus& bus, unsigned id);

// One Party action, decoded from a Party request (party_row) for give, transfer and the field actions.
struct Action {
    enum { WholeParty = CompanionPartyPanel::WholeParty, Field = CompanionPartyPanel::Field, OwnGear = 10,
           ShortcutL = CompanionPartyPanel::ShortcutL, ShortcutR = CompanionPartyPanel::ShortcutR };
    static bool shortcut_target(int target) { return target == ShortcutL || target == ShortcutR; }
    int field = 0, member = -1, target = -1;
    int order_slot = -1, target_order_slot = -1;
    int item_slot = -1, item_word = 0;
    int spell = 0;
    int quantity = 0, swap_slot = -1, swap_word = 0; // positive quantity requests Give
    bool equip = false;
    int worn_item = 0; // expected displaced item ID and broken bit for Give + Equip
    int djinni = -1;
    bool set_djinni = false;
    // Transfers carry each selected (id << 2 | state) word. -1 means a one-way gift.
    int offered = -1, returned = -1;
};

// Field target modes of the Party panel's rows.
enum FieldTarget { HealTarget = 1, PoisonTarget = 2, ReviveTarget = 4, PpTarget = 8,
                   AnyAlly = 16, HealParty = 32, UseInField = 64 };
int recovery_target(unsigned spell);
// A spell's field effect: its recovery target, else UseInField for a field spell, else 0 (Party rows and requests).
int spell_effect(gba::GbaBus& bus, unsigned spell);
int field_item_target(gba::GbaBus& bus, unsigned word);
// The FieldTarget modes hero `id` can take now. Party rows and their execution both use it, and
// the battle ally picker (`battle`: as the stock Cure Poison pick, a downed hero is no poison target).
int field_targets(gba::GbaBus& bus, unsigned id, bool battle = false);

// Party panel row kinds (android_companion.h CompanionPartyPanel). Give to Djinni Give or Trade
// preview on a Tap and confirm on a Tap of the aim drawn; a Use on one hero aims and confirms the
// same way. Order (exchange places with the target hero) and Shortcut (put the spell on L or R) take
// Accept only.
enum PartyRowKind { RowPsynergy = 1, RowItem, RowGive, RowEquip, RowRemove, RowDjinniSet, RowDjinniGive, RowDjinni,
                    RowOrder, RowShortcut };

// A published Party panel row: hero ID, kind, display or bag slot (a Djinni's ID, an order slot),
// spell ID, item word, Djinni word (ID << 2 | state: 0 standby, 1 set, 2 recovering) or the hero ID
// (Order), target kind (0 display-only, 1 one hero, 2 whole party, 3 field) and the FieldTarget mode it was published with.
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
