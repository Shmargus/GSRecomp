// Companion cursors for the stock shop. The merchant owns sales, purchases, quantities and equipment prompts.
#pragma once
#include "companion_battle_list.h"
#include "save_editor.h"
#include <utility>

namespace gsr::companion_shop {
namespace radial = radial_psynergy;
inline CompanionShopInventory inventory;
inline unsigned long long epoch = 0;
inline CompanionPartyRequest opening;
inline std::uint32_t opening_sp = 0, opening_shop = 0, owner_accept = 0;

struct BuyOffer {
    unsigned id = 0, roster = 0;
    std::uint32_t artifact_stock = 0;
    unsigned artifact_count = 0;
    int session = 0, recipient = -1;
    bool operator==(const BuyOffer&) const = default;
};
inline BuyOffer current_offer;

// Buy and Artifacts use the same shelf and recipient redraw loops. Artifacts
// rebuilds the shop's stock from available copies before entering the shelf.
inline BuyOffer buy_picker(bool age, std::uint32_t loop, std::uint32_t sp) {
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
    const bool artifacts = bus_read_u8(shop + (age ? 0x507 : 0x3aa)) == 2;
    BuyOffer offer;
    static int next = 0;
    unsigned id;
    if (shelf) {
        const unsigned stock_count = age ? bus_read_u16(shop + 0x502) : bus_read_u8(shop + 0x3a6);
        if (slot >= stock_count) return {};
        const auto stock = shop + (age ? 0x270 : 0x26c);
        id = bus_read_u16(stock + 2 * slot);
        if (artifacts) {
            if (stock_count > (age ? 300u : 128u)) return {};
            offer.artifact_stock = stock;
            offer.artifact_count = stock_count;
            offer.session = current_offer.artifact_stock == stock && current_offer.artifact_count == stock_count ?
                current_offer.session : (next = next % 0x7fffffff + 1);
            const auto tap = android_take_party_request();
            if (tap.field == -offer.session && tap.target == CompanionPartyRequest::BuyItem && tap.item_word > 0) {
                // Match the item against this merchant's current list before moving the stock cursor.
                for (unsigned i = 0; i < stock_count; ++i) {
                    if (bus_read_u16(stock + 2 * i) != tap.item_word) continue;
                    if (age) bus_write_u32(sp + 0x24, i);
                    else g_cpu.R[7] = i;
                    g_cpu.R[age ? 9 : 11] = 1;
                    id = tap.item_word;
                    break;
                }
            }
        }
    } else {
        id = bus_read_u16(shop + (age ? 0x4fc : 0x39e));
    }
    const auto& items = *save_editor::state.game->items;
    if (!id || id > items.last_item) return {};
    const auto row = items.item_table + id * random_weapons::kRecordSize;
    const auto type = bus_read_u8(row + random_weapons::kType);
    if (!artifacts && type != random_weapons::kWeapon && !random_weapons::armour_type(type) &&
        bus_read_u8(row + random_weapons::kUse) != 1) return {};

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
    offer.session = current_offer.recipient >= 0 && current_offer.id == id && current_offer.roster == offer.roster ?
        current_offer.session : (next = next % 0x7fffffff + 1);
    const auto tap = android_take_party_request();
    if (tap.field == -offer.session && tap.target == CompanionPartyRequest::BuyItem && !tap.item_word &&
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
    if (!android_companion_view()) {
        opening = {};
        inventory = {};
        current_offer = {};
        return;
    }
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    // The shop precedes the mapped Sanctum service routine.
    // Sell shares the hero picker, and Age also shares the inventory grid.
    const auto loop = lr < shop_anchor && shop_anchor - lr < 0x2000 ?
        companion_battle_list::loop_start(lr) : 0;
    const bool heroes = loop && bus_read_u16(loop) == (age ? 0x2f00 : 0x464b) &&
        bus_read_u16(loop + (age ? 4 : 2)) == (age ? 0x9c01 : 0x2b00) &&
        (!age || bus_read_u16(lr + 2) == 0x2000); // exclude the separate service picker
    const bool bag = loop && bus_read_u16(loop) == (age ? 0x4649 : 0x4652) &&
        bus_read_u16(loop + 8) == (age ? 0x9806 : 0x9805) && bus_read_u16(lr + 4) == 0x2102;
    if (epoch != g_runtime_state_epoch) {
        epoch = g_runtime_state_epoch;
        opening = {};
        inventory = {};
        current_offer = {};
    }
    current_offer = buy_picker(age, loop, sp);
    const auto shop = g_cpu.R[heroes ? 6 : 11];
    const int mode = (heroes || bag) && radial::game ? bus_read_u8(shop + (age ? 0x507 : 0x3aa)) : 0;
    const bool selling = mode == 1;
    if (!selling && mode != 3) {
        // The hero picker waits one frame on A, and Age waits during a portrait page change.
        const bool same_picker = opening.field && sp == opening_sp &&
            (lr == owner_accept || (age && lr + 0x26 == owner_accept));
        if (opening.field && sp >= opening_sp && !same_picker) opening = {};
        if (!same_picker) inventory = {};
        return;
    }
    const int member = heroes ? -1 : int(bus_read_u32(sp + (age ? 0x18 : 0x14)));
    static int next = 0;
    if (!inventory.session || member != inventory.owner || selling != (inventory.sale_hero >= 0))
        inventory.session = next = next % 0x7fffffff + 1;
    inventory.owner = member;
    if (selling) {
        inventory.sale_hero = heroes ? int(g_cpu.R[age ? 8 : 10]) : member;
        inventory.slot = heroes ? 0 : int(g_cpu.R[age ? 10 : 7]);
    } else inventory.sale_hero = inventory.slot = -1;
    auto tap = android_take_party_request();
    // Age enters Repair's bag through a one-word wrapper. Sell enters directly.
    const unsigned bag_frame = age ? (selling ? 0x3c : 0x40) : 0x38;
    if (bag && opening.field && shop == opening_shop && sp + bag_frame == opening_sp &&
        member == opening.member) tap = std::exchange(opening, {});
    else {
        if (tap.field != -inventory.session) {
            // Navigation cancels a preferred copy even if the player later returns to this owner.
            if (!heroes || opening.field != -inventory.session || g_cpu.R[age ? 8 : 10] != unsigned(opening.member))
                opening = {};
            else if (selling) inventory.slot = opening.item_slot;
            return;
        }
        opening = {};
    }
    if (tap.target != CompanionPartyRequest::ShopItem || unsigned(tap.member) >= radial::kCasters ||
        unsigned(tap.item_slot) >= random_weapons::kItemSlots || !tap.item_word || (!selling && !(tap.item_word & 0x400)) ||
        bus_read_u16(radial::record(tap.member) + random_weapons::kItems + 2 * tap.item_slot) != tap.item_word)
        return;
    if (heroes) {
        const auto count = bus_read_u8(shop + (age ? 0x504 : 0x3a7));
        if (count > radial::kCasters) return;
        unsigned index = 0;
        while (index < count && bus_read_u16(shop + (age ? 0x4ca : 0x36e) + 2 * index) != tap.member) ++index;
        if (index == count) return;
        if (age) {
            const auto old = bus_read_u32(sp + 4);
            bus_write_u32(sp + 4, index);
            g_cpu.R[7] = g_cpu.R[7] == 2 || old / 4 != index / 4 ? 2 : 1;
        } else {
            g_cpu.R[7] = index;
            g_cpu.R[9] = 1;
        }
        opening = tap;
        opening_sp = sp;
        opening_shop = shop;
        owner_accept = lr - (age ? 0x9a : 0xc6);
    } else {
        if (member != tap.member) return;
        g_cpu.R[age ? 10 : 7] = tap.item_slot;
        g_cpu.R[age ? 9 : 10] = 1;
    }
    if (selling) {
        inventory.sale_hero = tap.member;
        inventory.slot = tap.item_slot;
    }
}
} // namespace gsr::companion_shop
