#include "companion_party_actions.h"
#include "android_display.h"
#include "radial_psynergy.h"
#include "save_editor.h"

namespace gsr::companion_party {
namespace radial = radial_psynergy;

namespace {
unsigned session = 0;
std::uint32_t last_field = 0, last_room = 0;
std::uint64_t poll_frame = 0;

bool single_ally_ability(gba::GbaBus& bus, unsigned id, unsigned kind) {
    if (!radial::game || !id || id >= radial::game->ability_count) return false;
    const auto row = radial::ability(id);
    return bus.read8(row) == radial::kTargetAlly && bus.read8(row + 8) == 1 &&
           (bus.read8(row + 1) & 0xCF) == kind;
}

bool status_recovery(gba::GbaBus& bus, unsigned id, unsigned effect) {
    // The field executor dispatches by ability byte 3 (3 clears poison, 5 revives).
    return single_ally_ability(bus, id, 0xC2) && bus.read8(radial::ability(id) + 3) == effect;
}

bool apply_action(gba::GbaBus& bus, const CompanionPartyRequest& request) {
    const unsigned member = request.member, target = request.target;
    const auto joined = bus.read8(radial::game->joined);
    if (member >= radial::kCasters || target >= radial::kCasters ||
        !(joined & (1u << member)) || !(joined & (1u << target))) return false;
    const auto members = radial::party(bus);
    if (std::find(members.begin(), members.end(), member) == members.end() ||
        std::find(members.begin(), members.end(), target) == members.end()) return false;

    const bool item = request.item_slot >= 0;
    const auto record = radial::record(member);
    unsigned id = request.spell;
    int cost = 0;
    if (item) {
        const unsigned slot = request.item_slot;
        if (slot >= random_weapons::kItemSlots ||
            random_weapons::item_slot(bus, record, slot) != request.item_word) return false;
        id = field_item_ability(bus, request.item_word & kStackItemMask);
        if (!id) return false;
    } else {
        cost = field_recovery_cost(bus, id);
        if (cost < 0 || !radial::knows(bus, member, id) ||
            static_cast<std::int16_t>(bus.read16(record + radial::kPp)) < cost) return false;
    }

    // Both stock menus supply the roster and a halfword for the result message
    // (Seal +0x25A, Age +0x25E). Give the effect a balanced guest stack frame.
    const auto& c = radial::game->cure;
    const auto sp = g_cpu.R[13];
    const auto menu = sp - 0x260;
    if (!retreat_travel::stack_address(menu) || bus.read32(c.menu_slot)) return false;
    g_cpu.R[13] = menu;
    bus.write8(menu + c.count_offset, static_cast<std::uint8_t>(members.size()));
    for (unsigned i = 0; i < members.size(); ++i)
        bus.write16(menu + c.roster_offset + 2 * i, members[i]);
    bus.write32(c.menu_slot, menu);
    std::uint32_t result;
    const bool applied = gbarecomp::guest_call(c.effect | 1u, id, member, target, item, &result) && result == 0;
    bus.write32(c.menu_slot, 0);
    g_cpu.R[13] = sp;
    if (item) {
        if (!applied) return false;
        // Stock Item handlers (Seal 080A9E48, Age 08100738) spend one from the
        // selected slot, pack the bag and refresh the carrier and target.
        radial::guest(save_editor::state.game->remove_pc, member, request.item_slot);
        radial::guest(c.refresh, member);
        radial::guest(c.refresh, target);
    } else {
        if (applied) radial::guest(c.adjust_pp, member, -cost);
        radial::guest(c.refresh, member);
    }
    return applied;
}
} // namespace

unsigned field_item_ability(gba::GbaBus& bus, unsigned item_id) {
    if (!supports_field_item(item_id)) return 0;
    // The installed inventory profile maps both the item table and stack removal.
    const auto* inventory = save_editor::state.game;
    if (!inventory || !inventory->items || !inventory->remove_pc) return 0;
    const auto item = inventory->items->item_table + item_id * random_weapons::kRecordSize;
    if (bus.read8(item + random_weapons::kUse) != 1) return 0;
    const unsigned id = bus.read16(item + 0x28) & radial::kIdMask;
    if (item_id == kHerb) return single_ally_ability(bus, id, 0xC1) ? id : 0;
    return status_recovery(bus, id, item_id == kWaterOfLife ? 5 : 3) ? id : 0;
}

int field_recovery_cost(gba::GbaBus& bus, unsigned id) {
    // The three Cure spells are followed by the three Ply spells in both cartridges.
    if (id >= radial::kCure && id <= kPurePly && single_ally_ability(bus, id, 0xC1))
        return bus.read8(radial::ability(id) + radial::kCostOffset);
    if ((id == kCurePoison && status_recovery(bus, id, 3)) ||
        (id == kRevive && status_recovery(bus, id, 5)))
        return bus.read8(radial::ability(id) + radial::kCostOffset);
    return -1;
}

int field_spell_cost(gba::GbaBus& bus, unsigned id) {
    if (!radial::game || id > radial::kWordId || !radial::field_psynergy(bus, id)) return -1;
    return bus.read8(radial::ability(id) + radial::kCostOffset);
}

int field_session() {
    // Field updates may skip VBlanks. Keep the chooser through short scheduling gaps.
    return last_field && runtime_current_frame() - poll_frame <= 8 ? session : 0;
}

void reset_field() {
    last_field = 0;
    android_take_party_request();
}

std::uint32_t poll_field(gba::GbaBus& bus, std::uint32_t field, bool available) {
    const auto request = android_take_party_request();
    const auto& c = radial::game->cure;
    if (!available || !c.effect || bus.read32(c.menu_slot) ||
        read_flag(bus.ewram_ptr(), radial::kCastRefusedFlag) || read_flag(bus.ewram_ptr(), 0x150)) {
        last_field = 0;
        return 0;
    }
    const auto at = retreat_travel::game->room;
    const auto room = bus.read16(at) | (std::uint32_t(bus.read16(at + 2)) << 16);
    if (field != last_field || room != last_room || !field_session()) {
        session = session % 0x7fffffffu + 1;
        last_field = field;
        last_room = room;
    }
    poll_frame = runtime_current_frame();
    if (request.field != static_cast<int>(session)) return 0;
    if (request.target < 0) {
        const unsigned who = request.member, id = request.spell;
        const int cost = field_spell_cost(bus, id);
        const auto members = radial::party(bus);
        if (cost >= 0 && who < radial::kCasters && (bus.read8(radial::game->joined) & (1u << who)) &&
            std::find(members.begin(), members.end(), who) != members.end() && radial::knows(bus, who, id) &&
            static_cast<std::int16_t>(bus.read16(radial::record(who) + radial::kPp)) >= cost)
            return id | (who << 10);
        radial::guest(radial::game->sound, 0x72);
        return 0;
    }
    const bool applied = apply_action(bus, request);
    const unsigned success_sound = request.item_slot >= 0 ? 0x7E : 0xAD;
    radial::guest(radial::game->sound, applied ? success_sound : 0x72);
    return 0;
}
} // namespace gsr::companion_party
