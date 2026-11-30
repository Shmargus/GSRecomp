// Companion cursors for the stock shop. The merchant owns purchases, repairs and equip prompts.
#pragma once
#include "companion_battle_list.h"
#include "save_editor.h"
#include <utility>

namespace gsr::companion_shop {
namespace radial = radial_psynergy;
inline int session = 0, owner = -1; // -1 at the merchant's hero picker
inline unsigned long long epoch = 0;
inline CompanionPartyRequest opening;
inline std::uint32_t opening_sp = 0, opening_shop = 0, owner_accept = 0;

struct EquipmentOffer {
    unsigned id = 0, roster = 0;
    int session = 0, recipient = -1;
    bool operator==(const EquipmentOffer&) const = default;
};
inline EquipmentOffer current_offer;

// Buy waits in the shelf and recipient redraw loops of the same routine.
// The shelf indexes the shop's live stock, including randomized merchandise.
inline EquipmentOffer equipment_picker(bool age, std::uint32_t loop, std::uint32_t sp) {
    if (!loop || !radial::game || !save_editor::state.game || !save_editor::state.game->items) return {};
    const auto first = bus_read_u16(loop);
    const bool shelf = age ? first == 0x23a0 && bus_read_u16(loop + 4) == 0x3302 :
        (first & 0xff00) == 0x4b00 && bus_read_u16(loop + 2) == 0x4453 && bus_read_u16(loop + 0x12) == 0x229b;
    const bool choosing = first == (age ? 0x4659 : 0x9801) &&
        bus_read_u16(loop + 2) == (age ? 0x2900 : 0x2800) && bus_read_u16(loop + 4) == 0xd006 &&
        bus_read_u16(loop + 0x14) == (age ? 0x4649 : 0x465b);
    if (!shelf && !choosing) return {};

    const auto shop = g_cpu.R[10];
    const auto slot = age ? bus_read_u32(sp + 0x24) : g_cpu.R[7];
    const auto count = bus_read_u8(shop + (age ? 0x504 : 0x3a7));
    if (!count || count > radial::kCasters) return {};
    unsigned id;
    if (shelf) {
        const auto stock_count = age ? bus_read_u16(shop + 0x502) : bus_read_u8(shop + 0x3a6);
        if (slot >= stock_count) return {};
        id = bus_read_u16(shop + (age ? 0x270 : 0x26c) + 2 * slot);
    } else {
        id = bus_read_u16(shop + (age ? 0x4fc : 0x39e));
    }
    const auto& items = *save_editor::state.game->items;
    if (!id || id > items.last_item) return {};
    const auto type = bus_read_u8(items.item_table + id * random_weapons::kRecordSize + random_weapons::kType);
    if (type != random_weapons::kWeapon && !random_weapons::armour_type(type)) return {};

    EquipmentOffer offer;
    offer.id = id;
    const auto roster = shop + (age ? 0x4ca : 0x36e);
    for (unsigned i = 0; i < count; ++i) {
        const auto hero = bus_read_u16(roster + 2 * i);
        if (hero >= radial::kCasters) return {};
        offer.roster |= 1u << hero;
    }
    if (shelf) return offer;

    // Seal wraps the D-pad index at the beginning of the next redraw.
    if (slot >= count && (age || (slot != count && slot != UINT32_MAX))) return {};
    const unsigned cursor = slot == UINT32_MAX ? count - 1 : slot % count;
    offer.recipient = bus_read_u16(roster + 2 * cursor);
    static int next = 0;
    offer.session = current_offer.session && current_offer.id == id && current_offer.roster == offer.roster ?
        current_offer.session : (next = next % 0x7fffffff + 1);
    const auto tap = android_take_party_request();
    if (tap.field == -offer.session && tap.target == CompanionPartyRequest::BuyEquipment &&
        unsigned(tap.member) < radial::kCasters && (offer.roster & (1u << tap.member))) {
        unsigned index = 0;
        while (index < count && bus_read_u16(roster + 2 * index) != tap.member) ++index;
        if (index == count) return offer;
        if (age) {
            bus_write_u32(sp + 0x24, index);
            // A reserve on a different page also needs the four portraits redrawn.
            g_cpu.R[9] = g_cpu.R[9] == 2 || index / 4 != cursor / 4 ? 2 : 1;
        } else {
            g_cpu.R[7] = index;
            g_cpu.R[11] = 1;
        }
        offer.recipient = tap.member;
    }
    return offer;
}

inline void frame(bool age, std::uint32_t shop_anchor) {
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    // The shop precedes the mapped Sanctum service routine.
    // Sell shares the hero picker, and Age also shares the inventory grid.
    const auto loop = lr < shop_anchor && shop_anchor - lr < 0x2000 ?
        companion_battle_list::loop_start(lr) : 0;
    const bool heroes = loop && bus_read_u16(loop) == (age ? 0x2f00 : 0x464b) &&
        bus_read_u16(loop + (age ? 4 : 2)) == (age ? 0x9c01 : 0x2b00);
    const bool bag = loop && bus_read_u16(loop) == (age ? 0x4649 : 0x4652) &&
        bus_read_u16(loop + 8) == (age ? 0x9806 : 0x9805) && bus_read_u16(lr + 4) == 0x2102;
    if (epoch != g_runtime_state_epoch) {
        epoch = g_runtime_state_epoch;
        opening = {};
        session = 0;
        current_offer = {};
    }
    current_offer = equipment_picker(age, loop, sp);
    const auto shop = g_cpu.R[heroes ? 6 : 11];
    if ((!heroes && !bag) || !radial::game ||
        bus_read_u8(shop + (age ? 0x507 : 0x3aa)) != 3) {
        session = 0;
        // Only the one-frame A wait in the hero picker and deeper calls
        // may intervene before the selected hero's bag opens.
        if (opening.field && sp >= opening_sp && !(sp == opening_sp && lr == owner_accept)) opening = {};
        return;
    }
    const int member = heroes ? -1 : int(bus_read_u32(sp + (age ? 0x18 : 0x14)));
    static int next = 0;
    if (!session || member != owner) session = next = next % 0x7fffffff + 1;
    owner = member;
    auto tap = android_take_party_request();
    if (bag && opening.field && shop == opening_shop && sp + (age ? 0x40 : 0x38) == opening_sp &&
        member == opening.member) tap = std::exchange(opening, {});
    else {
        if (tap.field != -session) {
            // A opens the highlighted hero's bag. A D-pad change drops the
            // preferred copy, even if the player moves back to the first hero.
            if (!heroes || opening.field != -session || g_cpu.R[age ? 8 : 10] != unsigned(opening.member))
                opening = {};
            return;
        }
        opening = {};
    }
    if (tap.target != CompanionPartyRequest::Repair || unsigned(tap.member) >= radial::kCasters ||
        unsigned(tap.item_slot) >= random_weapons::kItemSlots || !(tap.item_word & 0x400) ||
        bus_read_u16(radial::record(tap.member) + random_weapons::kItems + 2 * tap.item_slot) != tap.item_word)
        return;
    if (heroes) {
        const auto count = bus_read_u8(shop + (age ? 0x504 : 0x3a7));
        if (count > radial::kCasters) return;
        unsigned index = 0;
        while (index < count && bus_read_u16(shop + (age ? 0x4ca : 0x36e) + 2 * index) != tap.member) ++index;
        if (index == count) return;
        if (age) bus_write_u32(sp + 4, index);
        else g_cpu.R[7] = index;
        g_cpu.R[age ? 7 : 9] = 1; // redraw the selected owner and their bag
        opening = tap;
        opening_sp = sp;
        opening_shop = shop;
        owner_accept = lr - (age ? 0x9a : 0xc6);
    } else {
        if (member != tap.member) return;
        g_cpu.R[age ? 10 : 7] = tap.item_slot;
        g_cpu.R[age ? 9 : 10] = 1;
    }
}
} // namespace gsr::companion_shop
