// Stock Give and full-bag exchanges. The Party sampler and field poll use the
// same choices, so a changed bag is checked again before touching either record.
#pragma once
#include "android_display.h"
#include "radial_psynergy.h"
#include "save_editor.h"
#include "tracker_text.h"
#include <array>

namespace gsr::companion_party {

// An item's name from the cartridge, as the Party lists, battle rows and Give previews show it.
inline std::string item_name(unsigned item) {
    const char* name = tracker_text::decoded_reward_name(item, false);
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
    int repair_cost = -1, sale_price = 0;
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
    return radial::game->give.class_items ? int(price) : int(std::int16_t(price));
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
    const int price = shop_price(bus, row);
    if (!(item.flags & 8) && item.movable()) item.sale_price = (word & 0x400) ? price / 2 : price * 3 / 4;
    // Both merchants quote a quarter of the live item price. A worn
    // cursed item has to be removed before the merchant accepts it.
    if ((item.word & 0x400) && item.use == random_weapons::kUsable &&
        !(item.equipped() && (item.flags & 2)))
        item.repair_cost = price / 4;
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
    bag.wearer = radial::game->give.class_items ? bus.read16(record + 0x14A) : bus.read8(record + 0x128);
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
    case 7: case 10: return radial::game->give.class_items ? 1 : 0;
    case 2: case 3: case 4: case 5: case 9: return 2;
    default: return 0;
    }
}

// The shop's equip verdict: none for category 0 (-1), whose rings and Psynergy items stock never
// refuses and whose consumables it counts instead; else can_wear, as stock tests the same mask.
inline int shop_wearer(const Bag& bag, const Item& item) {
    return category(item) ? int(can_wear(bag, item)) : -1;
}

inline int replacement_slot(const Bag& bag, const Item& item) {
    // Ability-granting items and Age's equipped quest items can coexist.
    if (item.type == 6 || (radial::game->give.class_items && item.type == 11)) return -1;
    for (int i = 0; i < int(kItemSlots); ++i) {
        const auto& held = bag.slots[i];
        if (held.equipped() && held.type == item.type) return i;
    }
    return -1;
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
    if (!can_wear(bag, item)) return {};
    const int old = replacement_slot(bag, item);
    if (old >= 0 && !bag.slots[old].movable()) return {GearChoice::Locked, old};
    return {GearChoice::Equip, old, bool(item.flags & 2)};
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
    if (can_wear(to, item)) {
        const int old = replacement_slot(to, item);
        result.equip = old < 0 || to.slots[old].movable();
    }
    return result;
}

// Stock finishes inventory changes in a different order in each game.
inline bool refresh(int who) {
    const auto& game = *radial::game;
    auto first = game.cure.refresh, second = game.give.rebuild_abilities;
    if (game.give.class_items) std::swap(first, second);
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
    if (ok && request.equip) ok = call(radial::game->give.equip, recipient, received) == 0;
    if (!ok) {
        std::copy(before_from.begin(), before_from.end(), record_bytes(sender));
        std::copy(before_to.begin(), before_to.end(), record_bytes(recipient));
    }
    return ok;
}
} // namespace gsr::companion_party::give
