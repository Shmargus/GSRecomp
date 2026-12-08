// Stock Give and full-bag exchanges. The Party sampler and field poll use the
// same choices, so a changed bag is checked again before touching either record.
#pragma once
#include "android_companion.h"
#include "companion_party_djinn.h"
#include "companion_party_profile.h"
#include "radial_psynergy.h"
#include "save_editor.h"
#include "tracker_text.h"
#include "unit_record.h"
#include <algorithm>
#include <array>
#include <vector>

namespace gsr::companion_party {

// An item's name from the cartridge, as the Party lists, battle rows and Give previews show it.
inline std::string item_name(unsigned item) {
    const char* name = tracker_text::decoded_reward_name(item, false);
    if (name && item >= tracker_text::config->item_count) name = nullptr; // past the items: other text
    return name ? name : "#" + std::to_string(item);
}

// An item's icon from the cartridge's item table, -1 without one (Party, battle rows, shop shelves).
inline int item_icon(gba::GbaBus& bus, unsigned item) {
    const auto* items = save_editor::state.game ? save_editor::state.game->items : nullptr;
    return items && item && item <= items->last_item
        ? bus.read16(items->item_table + item * random_weapons::kRecordSize + 6) : -1;
}

} // namespace gsr::companion_party

namespace gsr::companion_party::give {
namespace radial = radial_psynergy;
using random_weapons::kItemSlots;
constexpr int stack_limit = 30;

struct Item {
    std::uint16_t word{}, wearers{};
    std::uint8_t type{}, flags{}, use{};
    std::int16_t attack{};
    std::uint8_t defense{};
    bool valid = false;
    bool operator==(const Item&) const = default;

    unsigned id() const { return word & random_weapons::kItemMask; }
    int count() const { return random_weapons::item_count(word); }
    bool equipped() const { return word & random_weapons::kEquipped; }
    bool movable() const { return valid && !(equipped() && (flags & 2)); }
};

struct Bag {
    std::array<Item, kItemSlots> slots{};
    unsigned wearer{};
    bool operator==(const Bag&) const = default;
};

// Seal shops interpret the price halfword as signed, Age shops as unsigned.
inline int shop_price(gba::GbaBus& bus, std::uint32_t row) {
    const auto price = bus.read16(row);
    return companion_party::profile->give.class_items ? int(price) : int(std::int16_t(price));
}

// Item `id`'s shop price, 0 for none.
inline int item_price(gba::GbaBus& bus, unsigned id) {
    const auto* items = save_editor::state.game->items;
    return id && id <= items->last_item ? shop_price(bus, items->item_table + id * random_weapons::kRecordSize) : 0;
}

// Sell (Seal b19cc / b1f4c, Age 08109A98 / 0810A108) and Repair (Seal b20e8 / b2328, Age 0810A2AC /
// 0810A2D8) of a bag piece: the unit price or cost, and the merchant's refusal in stock order. Both
// merchants quote from the live item price; a worn cursed piece has to be removed first.
struct Offer {
    enum Refusal { None, NoSale, Cursed, NotRepairable, Undamaged, TooFewCoins };
    int price = 0;
    Refusal refusal = None;
};
inline Offer bag_offer(gba::GbaBus& bus, const Item& item, bool selling, int coins) {
    const int price = item_price(bus, item.id());
    const bool broken = item.word & 0x400, cursed = item.equipped() && (item.flags & 2);
    if (selling) {
        const int sale = (item.flags & 8) ? 0 : broken ? price / 2 : price * 3 / 4;
        return {sale, !sale ? Offer::NoSale : cursed ? Offer::Cursed : Offer::None};
    }
    const int cost = broken ? price / 4 : 0;
    return {cost, item.use != random_weapons::kUsable ? Offer::NotRepairable : !broken ? Offer::Undamaged :
                  cursed ? Offer::Cursed : cost > coins ? Offer::TooFewCoins : Offer::None};
}

inline Item read_item(gba::GbaBus& bus, std::uint16_t word) {
    Item item;
    item.word = word;
    const auto* game = save_editor::state.game;
    if (!game || !game->items || !item.id() || item.id() > game->items->last_item) return item;
    const auto row = game->items->item_table + item.id() * random_weapons::kRecordSize;
    item.type = bus.read8(row + random_weapons::kType);
    item.flags = bus.read8(row + 3);
    item.use = bus.read8(row + random_weapons::kUse);
    item.valid = true;
    item.wearers = bus.read16(row + random_weapons::kMask);
    if (item.wearers) {
        item.attack = static_cast<std::int16_t>(bus.read16(row + random_weapons::kAttack));
        item.defense = bus.read8(row + random_weapons::kDefense);
    }
    return item;
}

inline Bag read_bag(gba::GbaBus& bus, unsigned member) {
    Bag bag;
    const auto record = radial::record(member);
    // These are the character identity fields used by the stock Equip check.
    bag.wearer = companion_party::profile->give.class_items ? bus.read16(record + 0x14A) : bus.read8(record + 0x128);
    for (unsigned i = 0; i < kItemSlots; ++i)
        bag.slots[i] = read_item(bus, random_weapons::item_slot(bus, record, i));
    return bag;
}

// Return -1 only when stock asks for an exchange. A saturated matching stack
// refuses more of that item even if the bag has free slots.
inline int capacity(const Bag& bag, const Item& item, int removed = -1) {
    bool space = false;
    for (int i = 0; i < int(kItemSlots); ++i) {
        const auto& held = bag.slots[i];
        if (i == removed || !held.word) space = true;
        else if ((item.flags & 0x10) && held.id() == item.id())
            return std::max(0, stack_limit - held.count());
    }
    return space ? stack_limit : -1;
}

inline bool can_wear(const Bag& bag, const Item& item) {
    return bag.wearer < 8 && (item.wearers & (1u << bag.wearer));
}

// The party's coins, as the merchants, the innkeeper and the priest read them ([0x02000240 + 0x10]).
inline unsigned wallet(gba::GbaBus& bus) {
    const auto* game = save_editor::state.game;
    return game ? bus.read32(game->coins) : 0;
}

// The stock shop's item category (Seal 0x08078480, Age 0x080AEC68): 1 weapon, 2 armour, 0 anything else.
inline int category(const Item& item) {
    switch (item.type) {
    case 1: return 1;
    case 7: case 10: return companion_party::profile->give.class_items ? 1 : 0;
    case 2: case 3: case 4: case 5: case 9: return 2;
    default: return 0;
    }
}

inline int replacement_slot(const Bag& bag, const Item& item) {
    // Ability-granting items and Age's equipped quest items can coexist.
    if (item.type == 6 || (companion_party::profile->give.class_items && item.type == 11)) return -1;
    for (int i = 0; i < int(kItemSlots); ++i) {
        const auto& held = bag.slots[i];
        if (held.equipped() && held.type == item.type) return i;
    }
    return -1;
}

// What wearing `offered` changes for hero `hero` (stock's comparison, Seal b1260, Age 081093A4, C0015): the
// piece it replaces, whether the hero may wear it now (a cursed piece of its type stays on: stock skips "Equip
// it now?"), and attack, defense and agility before and after one stat rebuild with it worn. The Party note and
// the shop's Recipient card both show it, as stock's equip window does.
struct Comparison {
    enum Verdict { CannotWear, Locked, Ok };
    Verdict verdict = CannotWear;
    int slot = -1; // the worn piece it replaces, -1 none
    std::array<int, 3> before{}, after{}; // after: -1 unless Ok and the rebuild ran
};

// The verdict and replaced piece alone: the one equip rule Party's Equip, Give's equip choice and the
// comparison share.
inline Comparison fit(const Bag& bag, const Item& item) {
    Comparison result;
    result.slot = replacement_slot(bag, item);
    if (!can_wear(bag, item)) return result;
    result.verdict = result.slot >= 0 && !bag.slots[result.slot].movable() ? Comparison::Locked : Comparison::Ok;
    return result;
}

struct GearChoice {
    enum Action { None, Equip, Remove, Locked };
    Action action = None;
    int replacement = -1;
    bool locks_on_equip = false;
};

inline GearChoice gear_choice(const Bag& bag, int slot) {
    const auto& item = bag.slots[slot];
    if (!item.valid) return {};
    if (item.equipped()) return {item.movable() ? GearChoice::Remove : GearChoice::Locked};
    const auto wear = fit(bag, item);
    if (wear.verdict == Comparison::CannotWear) return {};
    if (wear.verdict == Comparison::Locked) return {GearChoice::Locked, wear.slot};
    return {GearChoice::Equip, wear.slot, bool(item.flags & 2)};
}

// One per hero and item, kept while the hero's record (bag, Djinn, base stats; not current HP or PP) and the
// loaded state stay: the Party sample asks for every wearable piece on every hero, and the rebuild is a guest
// call. `rebuilt`: `after` is read, or the verdict needs none.
struct Compared {
    unsigned item = 0;
    Item offered;
    std::array<std::uint8_t, radial::kRecordSize> record{};
    bool rebuilt = false;
    Comparison result;
};
inline std::array<std::vector<Compared>, radial::kCasters> compared;
inline unsigned long long compared_epoch = 0;
inline unsigned compared_items = 0; // random_weapons::state.revision: a new seed rewrites the item table
inline unsigned compared_revision = 0; // counts finished rebuilds: the Party sample republishes its notes

// `rebuild`: run the stat rebuild now, from a frame hook only (C0015: never the VBlank sampler). Without it a
// new or changed entry answers with `after` unread, and compare_pending rebuilds it at the next frame hook.
inline Comparison compare(gba::GbaBus& bus, unsigned hero, const Bag& bag, const Item& offered, bool rebuild = true) {
    if (compared_epoch != g_runtime_state_epoch || compared_items != random_weapons::state.revision) {
        for (auto& list : compared) list.clear();
        compared_epoch = g_runtime_state_epoch;
        compared_items = random_weapons::state.revision;
    }
    const auto record = radial::record(hero);
    auto* bytes = bus.ewram_ptr() + (record - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> key;
    std::copy_n(bytes, key.size(), key.begin());
    // Current HP and PP and their fractions (+0x14, +0x16, written beside them: Seal 0807822C, Age 080AEA30):
    // no total depends on them.
    std::fill_n(key.begin() + 0x14, 4, 0);
    std::fill_n(key.begin() + 0x38, 4, 0);
    auto& list = compared[hero];
    auto kept = std::find_if(list.begin(), list.end(), [&](const Compared& c) { return c.item == offered.id(); });
    if (kept != list.end() && kept->record == key && (kept->rebuilt || !rebuild)) return kept->result;
    if (kept == list.end()) kept = list.insert(list.end(), Compared{offered.id()});
    kept->offered = offered;
    kept->record = key;
    kept->rebuilt = false;
    auto& result = kept->result;
    result = fit(bag, offered);
    const auto combat = unit_record::read_combat(bus, record);
    result.before = {combat[0], combat[1], combat[2]};
    result.after.fill(-1);
    const auto* g = save_editor::state.game;
    kept->rebuilt = result.verdict != Comparison::Ok || !g || !g->items || !g->items->stats_pc;
    if (kept->rebuilt || !rebuild) return result;
    // The replaced piece, else the first slot not worn, else the first Psynergy item, else slot 0, holds
    // the offer as worn for the rebuild.
    int slot = result.slot;
    for (int i = 0; slot < 0 && i < int(kItemSlots); ++i)
        if (!bag.slots[i].equipped()) slot = i;
    for (int i = 0; slot < 0 && i < int(kItemSlots); ++i)
        if (bag.slots[i].type == 6) slot = i;
    if (slot < 0) slot = 0;
    std::array<std::uint8_t, radial::kRecordSize> saved;
    std::copy_n(bytes, saved.size(), saved.begin());
    djinn::moving = true; // no sampler publishes the toggled record
    bus.write16(record + random_weapons::kItems + 2 * slot, offered.id() | random_weapons::kEquipped);
    // A call that does not come back (inside an interrupt) leaves the entry unread, for the next frame hook.
    if (gbarecomp::guest_call(g->items->stats_pc | 1u, hero, 0, 0, 0, nullptr)) {
        const auto rebuilt = unit_record::read_combat(bus, record);
        std::copy_n(rebuilt.begin(), 3, result.after.begin());
        kept->rebuilt = true;
        ++compared_revision;
    }
    std::copy(saved.begin(), saved.end(), bytes);
    djinn::moving = false;
    return result;
}

// compare's frame-hook half (the frame routine, field and battle): rebuilds the entries a sample found new or
// changed, a few each frame.
inline void compare_pending(gba::GbaBus& bus) {
    // compare would clear the lists this walks.
    if (compared_epoch != g_runtime_state_epoch || compared_items != random_weapons::state.revision) return;
    int budget = 8;
    for (unsigned hero = 0; hero < compared.size(); ++hero)
        for (auto& entry : compared[hero])
            if (!entry.rebuilt && budget-- > 0) compare(bus, hero, read_bag(bus, hero), entry.offered);
}

struct Options {
    int quantity = 0, swaps = 0;
    bool equip = false;
};

inline Options options(const Bag& from, int slot, const Bag& to) {
    const auto& item = from.slots[slot];
    if (!item.movable()) return {};
    Options result;
    const int room = capacity(to, item);
    if (room < 0) {
        for (int i = 0; i < int(kItemSlots); ++i) {
            const auto& back = to.slots[i];
            if (back.movable() && capacity(from, back, slot) >= back.count())
                result.swaps |= 1 << i;
        }
    } else result.quantity = std::min(room, item.count());
    if (!result.quantity && !result.swaps) return {};
    result.equip = fit(to, item).verdict == Comparison::Ok;
    return result;
}

// Stock finishes inventory changes in a different order in each game.
inline bool refresh(int who) {
    const auto& give = companion_party::profile->give;
    auto first = save_editor::state.game->items->stats_pc, second = give.rebuild_abilities;
    if (give.class_items) std::swap(first, second);
    return gbarecomp::guest_call(first | 1u, who, 0, 0, 0, nullptr) &&
           gbarecomp::guest_call(second | 1u, who, 0, 0, 0, nullptr);
}

inline bool apply(gba::GbaBus& bus, const Action& request) {
    const int sender = request.member, recipient = request.target;
    const int slot = request.item_slot, swap = request.swap_slot;
    if (slot < 0 || slot >= int(kItemSlots) || swap < -1 || swap >= int(kItemSlots)) return false;
    const auto from = read_bag(bus, sender), to = read_bag(bus, recipient);
    const auto& item = from.slots[slot];
    const auto choices = options(from, slot, to);
    if (item.word != request.item_word || (request.equip && !choices.equip)) return false;
    if (request.equip) {
        const int old = replacement_slot(to, item);
        const int worn = old < 0 ? 0 : to.slots[old].word & 0x5FF; // identity and broken bit
        if (worn != request.worn_item) return false;
    }
    if (swap >= 0) {
        if (!(choices.swaps & (1 << swap)) || request.swap_word != to.slots[swap].word ||
            request.quantity != item.count()) return false;
    } else if (request.quantity < 1 || request.quantity > choices.quantity) return false;

    // Stock exchanges save both records before removing either stack. A refused
    // grant must also restore the stats and Psynergy rebuilt by Remove or Equip.
    const auto record_bytes = [&](int who) {
        return bus.ewram_ptr() + (radial::record(who) - 0x02000000u);
    };
    std::array<std::uint8_t, radial::kRecordSize> before_from, before_to;
    std::copy_n(record_bytes(sender), before_from.size(), before_from.begin());
    std::copy_n(record_bytes(recipient), before_to.size(), before_to.begin());
    auto call = [](std::uint32_t pc, int who, int arg) -> int {
        std::uint32_t result;
        return gbarecomp::guest_call(pc | 1u, who, arg, 0, 0, &result) ? static_cast<int>(result) : -1;
    };
    const auto& inventory = *save_editor::state.game;
    auto remove = [&](int who, int pos, int count) {
        for (int i = 0; i < count; ++i)
            if (call(inventory.remove_pc, who, pos) < 0) return false;
        return true;
    };
    auto add = [&](int who, const Item& incoming) {
        // Give strips the equipped and count bits, retaining the broken bit.
        return call(inventory.give_pc, who, incoming.word & 0x5FF);
    };
    bool ok = true;
    if (swap >= 0)
        ok = remove(sender, slot, item.count()) && remove(recipient, swap, to.slots[swap].count());
    int received = -1;
    for (int i = 0; ok && i < request.quantity; ++i) {
        received = add(recipient, item);
        ok = received >= 0 && (swap >= 0 || remove(sender, slot, 1));
    }
    if (swap >= 0) {
        const auto& back = to.slots[swap];
        for (int i = 0; ok && i < back.count(); ++i) ok = add(sender, back) >= 0;
    }
    ok = ok && refresh(sender) && refresh(recipient);
    if (ok && request.equip) ok = call(companion_party::profile->give.equip, recipient, received) == 0;
    if (!ok) {
        std::copy(before_from.begin(), before_from.end(), record_bytes(sender));
        std::copy(before_to.begin(), before_to.end(), record_bytes(recipient));
    }
    return ok;
}
} // namespace gsr::companion_party::give
