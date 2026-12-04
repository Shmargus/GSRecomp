// The Town panel's shop half: one snapshot per stock shop wait during a visit, and the touches
// made on it (android_display.h CompanionTownPanel). The merchant performs every sale, repair and
// payment: a touch only moves the stock cursor or quantity (companion_shop.h) and presses A or B
// through the battle openings' key owner, so a key lands once (C0012).
#pragma once
#include "companion_battle_opening.h"
#include "companion_party_djinn.h"
#include "companion_party_status.h"
#include "random_weapons.h"
#include "companion_party_give.h"
#include "companion_party.h"
#include "companion_shop.h"
#include <tuple>

namespace gsr::companion_town_panel {
namespace radial = radial_psynergy;
namespace give = companion_party::give;
namespace opening = companion_battle_opening;
using companion_shop::Page;

enum Header { Coins, Service, Kind, Item, Hero, Count, Most, Unit, Total, Asked };
enum Row { Key, Word, Slot, Icon, Price, Held, Reason };
enum Card { Id, Equip, Carried, Worn, Stats };
enum Reasons { Usable, BagFull, TooFewCoins, Refused, Undamaged, NotRepairable, Locked, StackFull };
constexpr int kUnseen = 6; // hooks at an unrecognised wait before the panel shows None

// What the next prompts concern: the purchase, sale or repair last chosen.
struct Context {
    int hero = -1, word = 0, count = 1, unit = 0;
};
// A Heroes row taken: the bag opens on its item, and presses A there for a press.
struct Carry {
    int hero = -1, slot = -1, word = 0;
    bool press = false;
};
struct Visit {
    std::uint32_t shop = 0; // the shop struct while a visit is open
    int id = 0, unseen = 0;
    Context context;
    Carry carry;
};
inline Visit visit;

// Ends the visit, keeping the count that numbers the next.
inline void forget() {
    const int id = visit.id;
    visit = {};
    visit.id = id;
}

// Stock's comparison (Seal b1260, Age 081093A4), rerun for one hero and item (C0015).
struct Comparison {
    unsigned item = 0;
    unsigned long long epoch = 0;
    std::array<std::uint16_t, random_weapons::kItemSlots> bag{};
    std::array<int, 7> words{}; // worn word, then ATK, DEF, AGL before and after
    bool wears = false;
    std::array<std::uint16_t, 3> totals{}; // the hero's ATK, DEF, AGL when compared (a Djinn moved changes them)
};
inline std::array<Comparison, radial::kCasters> comparisons;

// A hero who cannot wear the offer, or whose worn piece of its type is cursed, gets no comparison, as stock
// offers no equip then (worn word, ATK, DEF, AGL -1).
inline const std::array<int, 7>& compare(gba::GbaBus& bus, unsigned hero, const give::Bag& bag,
                                         const give::Item& offered, bool wears) {
    auto& kept = comparisons[hero];
    std::array<std::uint16_t, random_weapons::kItemSlots> words{};
    for (unsigned i = 0; i < words.size(); ++i) words[i] = bag.slots[i].word;
    const auto record = radial::record(hero);
    std::array<std::uint16_t, 3> totals{};
    for (int s = 0; s < 3; ++s) totals[s] = bus.read16(record + 0x3C + 2 * s);
    if (kept.item == offered.id() && kept.epoch == g_runtime_state_epoch && kept.bag == words && kept.wears == wears &&
        kept.totals == totals)
        return kept.words;
    kept = {offered.id(), g_runtime_state_epoch, words, {}, wears, totals};
    kept.words.fill(-1);
    const auto* g = save_editor::state.game;
    if (!wears || !g || !g->items || !g->items->stats_pc) return kept.words;
    // The first worn piece of the offered type, else the first slot not worn, else the first
    // Psynergy item, else slot 0, takes the offer as worn for one stat rebuild.
    int slot = -1;
    for (int i = 0; slot < 0 && i < int(words.size()); ++i)
        if (bag.slots[i].equipped() && bag.slots[i].type == offered.type) slot = i;
    const bool replaces = slot >= 0;
    if (replaces && !bag.slots[slot].movable()) return kept.words; // a cursed piece stays on: stock skips "Equip it now?"
    for (int i = 0; slot < 0 && i < int(words.size()); ++i)
        if (!bag.slots[i].equipped()) slot = i;
    for (int i = 0; slot < 0 && i < int(words.size()); ++i)
        if (bag.slots[i].type == 6) slot = i;
    if (slot < 0) slot = 0;
    kept.words[0] = replaces ? bag.slots[slot].word : 0;
    for (int s = 0; s < 3; ++s) kept.words[1 + 2 * s] = bus.read16(record + 0x3C + 2 * s);
    auto* bytes = bus.ewram_ptr() + (record - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> saved;
    std::copy_n(bytes, saved.size(), saved.begin());
    companion_party::djinn::moving = true; // no sampler publishes the toggled record
    bus_write_u16(record + random_weapons::kItems + 2 * slot, offered.id() | random_weapons::kEquipped);
    if (gbarecomp::guest_call(g->items->stats_pc | 1u, hero, 0, 0, 0, nullptr))
        for (int s = 0; s < 3; ++s) kept.words[2 + 2 * s] = bus.read16(record + 0x3C + 2 * s);
    std::copy(saved.begin(), saved.end(), bytes);
    companion_party::djinn::moving = false;
    return kept.words;
}

inline int icon_of(gba::GbaBus& bus, unsigned id) {
    const auto* items = save_editor::state.game->items;
    return id && id <= items->last_item ? bus.read16(items->item_table + id * random_weapons::kRecordSize + 6) : -1;
}
inline int price_of(gba::GbaBus& bus, unsigned id) {
    const auto* items = save_editor::state.game->items;
    return id && id <= items->last_item ? give::shop_price(bus, items->item_table + id * random_weapons::kRecordSize) : 0;
}

// Sell (Seal b19cc / b1f4c, Age 08109A98 / 0810A108) and Repair (Seal b20e8 / b2328, Age 0810A2AC /
// 0810A2D8): the unit price or cost, and the merchant's refusal in stock order.
inline std::pair<int, int> bag_offer(gba::GbaBus& bus, const give::Item& item, bool selling, int coins) {
    const int price = price_of(bus, item.id());
    const bool broken = item.word & 0x400, cursed = item.equipped() && (item.flags & 2);
    if (selling) {
        const int sale = (item.flags & 8) ? 0 : broken ? price / 2 : price * 3 / 4;
        return {sale, !sale ? Refused : cursed ? Locked : Usable};
    }
    const int cost = broken ? price / 4 : 0;
    return {cost, item.use != random_weapons::kUsable ? NotRepairable : !broken ? Undamaged : cursed ? Locked :
                  cost > coins ? TooFewCoins : Usable};
}

inline void row(CompanionTownPanel& panel, int key, int word, int slot, int icon, int price, int held, int reason) {
    panel.rows.insert(panel.rows.end(), {key, word, slot, icon, price, held, reason});
}

// The panel's words for this wait; labels and names are added when it is sent.
inline void build(gba::GbaBus& bus, bool age, std::uint32_t shop, const companion_shop::Wait& wait,
                  CompanionTownPanel& panel) {
    namespace stock = companion_shop;
    auto& context = visit.context;
    const int coins = int(give::wallet(bus));
    const unsigned heroes = stock::roster_count(age, shop);
    const int service = wait.page == Page::Services ? -1 : stock::mode(age, shop);
    panel.page = int(wait.page);
    panel.cursor = wait.cursor;
    panel.header = {coins, service, stock::kind(age, shop), 0, -1, 0, 0, 0, 0, 0};
    auto& header = panel.header;
    std::array<give::Bag, radial::kCasters> bags;
    for (unsigned i = 0; i < heroes; ++i) bags[i] = give::read_bag(bus, stock::roster(age, shop, i));
    give::Item offered;
    switch (wait.page) {
    case Page::Services:
    case Page::Confirm:
        for (int i = 0; i < wait.count; ++i) row(panel, i, 0, -1, -1, -1, 0, Usable);
        if (wait.page == Page::Services) break;
        header[Asked] = wait.question;
        header[Item] = context.word;
        header[Hero] = context.hero;
        header[Count] = context.count;
        header[Unit] = context.unit;
        if (wait.question == stock::Sale) {
            // The quote names its own piece: a sale, or the piece a purchase or repair took off.
            header[Item] = header[Count] = header[Unit] = 0;
            header[Hero] = wait.hero;
            if (wait.hero >= 0) {
                const int word = bus_read_u16(radial::record(wait.hero) + random_weapons::kItems + 2 * wait.slot);
                header[Item] = word;
                header[Count] = wait.amount;
                header[Unit] = bag_offer(bus, give::read_item(bus, word), true, coins).first;
            }
        }
        if (wait.question == stock::EquipNow) header[Item] &= ~0x400; // asked only once a repair has mended it
        header[Total] = wait.question == stock::EquipNow ? 0 : header[Item] ? header[Unit] * header[Count] : -1;
        break;
    case Page::Shelf:
        for (int i = 0; i < wait.count; ++i) {
            const unsigned id = stock::stock(age, shop, i);
            const int price = price_of(bus, id);
            // Stock's A opens the recipients for any shelf item; their cards say "Not enough coins".
            row(panel, i, int(id), -1, icon_of(bus, id), price, 0, Usable);
        }
        break;
    case Page::Recipient: {
        offered = give::read_item(bus, stock::chosen(age, shop));
        const int price = price_of(bus, offered.id());
        header[Item] = int(offered.id());
        header[Unit] = price;
        for (unsigned i = 0; i < heroes; ++i) {
            const int room = give::capacity(bags[i], offered); // 0 its stack is full, -1 no free slot
            const int reason = room == 0 ? StackFull : room < 0 ? BagFull : price > coins ? TooFewCoins : Usable;
            row(panel, int(stock::roster(age, shop, i)), int(offered.id()), -1, icon_of(bus, offered.id()), price, 0, reason);
        }
        break;
    }
    case Page::Quantity:
        header[Item] = context.word;
        header[Hero] = context.hero;
        header[Count] = wait.cursor;
        header[Most] = wait.count;
        header[Unit] = wait.unit;
        header[Total] = wait.cursor * wait.unit;
        break;
    case Page::Heroes:
    case Page::Bag:
        for (unsigned i = 0; i < heroes; ++i) {
            const int hero = int(stock::roster(age, shop, i));
            if (wait.page == Page::Bag && hero != wait.hero) continue;
            for (int slot = 0; slot < int(random_weapons::kItemSlots); ++slot) {
                const auto& item = bags[i].slots[slot];
                if (!item.id()) continue;
                const auto [price, reason] = bag_offer(bus, item, service == 1, coins);
                row(panel, hero, item.word, slot, icon_of(bus, item.id()), price, item.count(), reason);
            }
        }
        if (wait.page == Page::Bag) header[Hero] = wait.hero;
        break;
    default:
        break;
    }
    for (unsigned i = 0; i < heroes; ++i) {
        const unsigned hero = stock::roster(age, shop, i);
        panel.cards.insert(panel.cards.end(), {int(hero), -1, -1, -1, -1, -1, -1, -1, -1, -1});
        if (wait.page != Page::Recipient || !offered.valid) continue;
        int* card = &panel.cards[panel.cards.size() - kTownCard];
        if (!give::category(offered)) {
            int held = 0;
            for (const auto& item : bags[i].slots)
                if (item.id() == offered.id()) held += item.count();
            card[Carried] = held;
            continue;
        }
        card[Equip] = give::shop_wearer(bags[i], offered);
        const int old = give::replacement_slot(bags[i], offered);
        if (card[Equip] == 1 && old >= 0 && !bags[i].slots[old].movable()) card[Equip] = 2;
        const auto& compared = compare(bus, hero, bags[i], offered, card[Equip] == 1);
        std::copy(compared.begin(), compared.end(), card + Worn);
        if (card[Equip] > 0 && (offered.flags & 2)) card[Equip] |= 4; // the offer locks when equipped
    }
}

inline std::string hero_name(gba::GbaBus& bus, unsigned hero) {
    std::string name;
    const auto record = radial::record(hero);
    for (unsigned j = 0; j < 12; ++j) {
        const char c = char(bus.read8(record + j));
        if (!c) break;
        name += c;
    }
    return tracker_text::utf8(name.c_str());
}

inline void label(gba::GbaBus& bus, const companion_shop::Wait& wait, CompanionTownPanel& panel) {
    static constexpr const char* titles[] = {"Items", "Weapons", "Armor", "Shop"};
    const int kind = panel.header[Kind];
    panel.title = gbarecomp::ui_text(titles[kind >= 0 && kind < 3 ? kind : 3]);
    const unsigned item = unsigned(panel.header[Item]) & random_weapons::kItemMask;
    if (item) panel.item = companion_party::item_name(item);
    for (std::size_t i = 0; i < panel.rows.size(); i += kTownRow) {
        const int* row = &panel.rows[i];
        const unsigned id = unsigned(row[Word]) & random_weapons::kItemMask;
        panel.descriptions.push_back(id ? companion_party::item_description(bus, id) : std::string());
        switch (wait.page) {
        case Page::Services:
            panel.labels.push_back(companion_party::command_name(bus, companion_town::icon_line(wait.lr, wait.icons, row[Key])));
            break;
        case Page::Confirm:
            panel.labels.emplace_back(gbarecomp::ui_text(row[Key] ? "No" : "Yes"));
            break;
        case Page::Recipient:
            panel.labels.push_back(hero_name(bus, row[Key]));
            break;
        default:
            panel.labels.push_back(companion_party::item_name(row[Word] & random_weapons::kItemMask));
        }
    }
    for (std::size_t i = 0; i < panel.cards.size(); i += kTownCard) {
        panel.names.push_back(hero_name(bus, panel.cards[i + Id]));
        const int worn = panel.cards[i + Worn];
        panel.names.push_back(worn > 0 ? companion_party::item_name(worn & random_weapons::kItemMask) : "");
    }
}

// What the next prompts concern, from the cursor as this hook leaves it (a request may have moved it).
inline void remember(bool age, std::uint32_t shop, const companion_shop::Wait& wait, const CompanionTownPanel& panel,
                     int cursor) {
    auto& context = visit.context;
    if (wait.page == Page::Recipient && unsigned(cursor) < companion_shop::roster_count(age, shop)) {
        const int hero = int(companion_shop::roster(age, shop, cursor));
        context = {hero, panel.header[Item], 1, panel.header[Unit]};
    }
    else if (wait.page == Page::Quantity) {
        context.count = cursor;
        context.unit = wait.unit;
    } else if (wait.page == Page::Bag) {
        for (std::size_t i = 0; i < panel.rows.size(); i += kTownRow)
            if (panel.rows[i + Slot] == cursor) context = {wait.hero, panel.rows[i + Word], 1, panel.rows[i + Price]};
    }
}

inline void take() { android_take_request(CompanionRequest::Town); }

// Aim, Accept or Tap on a row (Quantity: a count). The row is checked against the live game first.
inline void answer(bool age, std::uint32_t shop, const companion_shop::Wait& wait, const CompanionTownPanel& panel,
                   const CompanionRequest& request) {
    auto& open = opening::current;
    const int value = request.value;
    int to = value;
    bool usable = true;
    Carry carry;
    if (wait.page == Page::Quantity) {
        if (value < 1 || value > wait.count) return take();
    } else {
        if (value < 0 || std::size_t(value) * kTownRow >= panel.rows.size()) return take();
        const int* row = &panel.rows[value * kTownRow];
        usable = row[Reason] == Usable;
        const auto live = [&] {
            return row[Slot] >= 0 && bus_read_u16(radial::record(row[Key]) + random_weapons::kItems + 2 * row[Slot]) ==
                unsigned(row[Word]);
        };
        switch (wait.page) {
        case Page::Services:
        case Page::Confirm:
            to = row[Key];
            break;
        case Page::Shelf:
            if (companion_shop::stock(age, shop, row[Key]) != unsigned(row[Word])) return take();
            to = row[Key];
            break;
        case Page::Recipient:
        case Page::Heroes:
            to = int(companion_shop::roster_index(age, shop, row[Key]));
            if (to >= int(companion_shop::roster_count(age, shop))) return take();
            if (wait.page == Page::Heroes) {
                if (!live()) return take();
                carry = {row[Key], row[Slot], row[Word]};
            }
            break;
        case Page::Bag:
            if (row[Key] != wait.hero || !live()) return take();
            to = row[Slot];
            break;
        default:
            return take();
        }
    }
    const bool press = usable && (request.action == CompanionRequest::Accept ||
                                  (request.action == CompanionRequest::Tap && open.aimed == value));
    open.aimed = value;
    if (to != wait.cursor) {
        companion_shop::aim(age, wait, to);
        open.cursor = to;
        // Age pickers ignore A in the frame that redraws a moved cursor (C0016): A goes at a later hook.
        if (press) return;
    }
    if (press && !opening::press(opening::kA)) return; // stays pending until the key can go down
    if (carry.hero >= 0) {
        carry.press = press;
        visit.carry = carry;
    }
    take();
}

// A Heroes row's item, once its bag is open.
inline void follow(bool age, const companion_shop::Wait& wait, const CompanionTownPanel& panel) {
    auto& carry = visit.carry;
    if (carry.hero < 0) return;
    if (wait.page == Page::Heroes) {
        if (unsigned(wait.cursor) >= companion_shop::roster_count(age, visit.shop) ||
            int(companion_shop::roster(age, visit.shop, wait.cursor)) != carry.hero) carry = {};
        return;
    }
    if (wait.page != Page::Bag || wait.hero != carry.hero ||
        bus_read_u16(radial::record(carry.hero) + random_weapons::kItems + 2 * carry.slot) != unsigned(carry.word)) {
        carry = {};
        return;
    }
    int index = 0, reason = Usable;
    for (std::size_t i = 0; i < panel.rows.size(); i += kTownRow)
        if (panel.rows[i + Slot] == carry.slot) {
            index = int(i / kTownRow);
            reason = panel.rows[i + Reason];
        }
    auto& open = opening::current;
    open.aimed = index;
    if (carry.slot != wait.cursor) {
        companion_shop::aim(age, wait, carry.slot);
        open.cursor = carry.slot;
        if (carry.press && reason == Usable) return; // A at a later hook, as in answer()
    }
    if (!carry.press || reason != Usable || opening::press(opening::kA)) carry = {};
}

inline void send(gba::GbaBus& bus, const companion_shop::Wait& wait, CompanionTownPanel panel, unsigned view) {
    static CompanionTownPanel shown;
    static unsigned shown_view = 0;
    if (shown_view == view && shown == panel) return;
    const auto words = panel;
    if (panel.snapshot) label(bus, wait, panel);
    if (!android_set_town_panel(panel)) return;
    shown = words;
    shown_view = view;
}

inline void close(gba::GbaBus& bus, unsigned view) {
    if (!visit.shop) return;
    forget();
    send(bus, {}, {}, view);
}

// The frame hook, inside the battle openings' begin/end bracket. `anchor` is the Sanctum routine
// that follows the shop in the service module (Seal 080B27B0, Age 0810A898).
inline void frame(bool age, std::uint32_t anchor) {
    const unsigned view = android_companion_view();
    static unsigned attached = 0;
    static bool stale = false; // attached after a detach forgot the visit: Java may still show it
    static int quiet = 0;      // hooks since that attach without a shop page
    if (!view) {
        if (visit.shop) forget();
        attached = 0;
        return;
    }
    if (!radial::game || !radial::game->cure.menu_slot || !save_editor::state.game || !save_editor::state.game->items)
        return;
    auto& bus = *gbarecomp::active_bus();
    if (attached != view) {
        attached = view;
        stale = true;
        quiet = 0;
    }
    static unsigned long long epoch = 0;
    if (epoch != g_runtime_state_epoch) {
        epoch = g_runtime_state_epoch;
        close(bus, view);
    }
    // The service module's object slot holds the shop struct from greeting to farewell. The field
    // menu uses it too, so a visit starts at the first shop wait and ends when the slot changes.
    const auto shop = bus_read_u32(radial::game->cure.menu_slot);
    if (visit.shop && shop != visit.shop) close(bus, view);
    if (!shop) {
        // A shop left while detached sends no close: the empty slot sends it, and a visit still open reopens.
        if (stale) send(bus, {}, {}, view);
        stale = false;
        return;
    }
    const auto wait = companion_shop::read(age, anchor, shop);
    if (!visit.shop) {
        // The inn's and Sanctum's greetings use the shop's say routine too: only a shop page opens a visit.
        if (wait.page == Page::None || wait.page == Page::Message) {
            // Another owner of the slot (an inn, the field menu) after a reattach: close the stale panel.
            if (stale && ++quiet >= kUnseen) {
                send(bus, {}, {}, view);
                stale = false;
            }
            return;
        }
        visit = {shop, visit.id % 0x7fffffff + 1};
        stale = false;
    }
    if (wait.page != Page::None) visit.unseen = 0;
    else if (++visit.unseen < kUnseen) return; // a frame between two waits keeps the last panel

    CompanionTownPanel panel;
    build(bus, age, shop, wait, panel);
    static int snapshot = 0;
    static std::tuple<int, int, std::vector<int>, std::vector<int>, std::vector<int>, unsigned long long, unsigned> of{};
    bool fresh = false; // a new snapshot id: Java drops its tapped row, so the aim goes too (a resume included)
    auto header = panel.header;
    if (wait.page == Page::Quantity) header[Count] = header[Total] = 0;
    if (std::tuple now{visit.id, panel.page, header, panel.rows, panel.cards, g_runtime_state_epoch, view};
        !snapshot || now != of) {
        of = std::move(now);
        snapshot = snapshot % 0x7fffffff + 1;
        fresh = true;
    }
    panel.snapshot = snapshot;
    if (wait.page != Page::None) {
        opening::wait(wait.page == Page::Message ? opening::Kind::Message : opening::Kind::Town, 0, wait.lr, wait.back,
                      true, CompanionRequest::Town);
        auto& open = opening::current;
        open.answers = snapshot;
        if (open.cursor != wait.cursor || fresh) {
            open.cursor = wait.cursor;
            open.aimed = opening::kNoAim;
        }
        follow(age, wait, panel);
        const auto request = opening::pending();
        if (request.action == CompanionRequest::Aim || request.action == CompanionRequest::Accept ||
            request.action == CompanionRequest::Tap)
            answer(age, shop, wait, panel, request);
        remember(age, shop, wait, panel, opening::current.cursor);
    }
    send(bus, wait, std::move(panel), view);
}
} // namespace gsr::companion_town_panel
