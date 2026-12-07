// The Town panel: one snapshot per stock shop, inn or Sanctum wait during a visit, and the touches
// made on it (android_display.h CompanionTownPanel). The merchant, innkeeper and priest perform every
// sale, repair, rest, treatment and payment: a touch only moves the stock cursor or quantity
// (companion_shop.h, companion_town.h) and presses A or B through the battle openings' key owner, so a
// key lands once (C0012).
#pragma once
#include "companion_battle_opening.h"
#include "companion_party_djinn.h"
#include "companion_party_status.h"
#include "random_weapons.h"
#include "companion_party_give.h"
#include "companion_party.h"
#include "companion_shop.h"
#include "unit_record.h"
#include <tuple>

namespace gsr::companion_town_panel {
namespace radial = radial_psynergy;
namespace give = companion_party::give;
namespace opening = companion_battle_opening;
using companion_shop::Page;

enum Header { Coins, Service, Kind, Item, Hero, Count, Most, Unit, Total, Asked, ItemIcon, Aimed };
enum Row { Key, Word, Slot, Icon, Price, Held, Reason };
enum Card { Id, Equip, Carried, Worn, Stats };
enum TownCard { Hp = 1, MaxHp, Pp, MaxPp, Fees }; // an inn's or Sanctum's card
enum Reasons { Usable, BagFull, TooFewCoins, Refused, Undamaged, NotRepairable, Locked, StackFull, NoNeed };
enum Kinds { InnKind = 5, SanctumKind = 6 }; // header Kind after the shop's kinds
constexpr int kUnseen = 6; // hooks at an unrecognised wait before the panel shows None

// What the next prompts concern: the purchase, sale or repair last chosen, and the buyer's Recipient card
// as it was chosen (empty for a sale or repair), which stock's windows keep showing until the purchase ends.
struct Context {
    int hero = -1, word = 0, count = 1, unit = 0;
    std::vector<int> card;
    int slot = -1; // a bag pick's slot: the message after it shows the piece as it is now (mended by a repair)
    // A quote outside Sell for the piece a purchase or repair took off, or the Game Ticket picker a purchase
    // opened, and their messages.
    bool follows = false;
};
// A Heroes row taken: the bag opens on its item, and presses A there for a press.
struct Carry {
    int hero = -1, slot = -1, word = 0;
    bool press = false;
};
struct Visit {
    std::uint32_t shop = 0; // the shop struct while a visit is open
    int id = 0, unseen = 0;
    int town = 0; // InnKind or SanctumKind for the whole inn or Sanctum visit, 0 a shop's
    Context context;
    Carry carry;
    Page page = Page::None;        // the last hook's page: fees are reread when it changes
    companion_town::Fees fees{};   // an inn's or Sanctum's, per hero ID and aid (-1 needs none)
    bool age = false;
    std::uint32_t anchor = 0; // the Sanctum routine, which names its services (companion_town::service_line)
    std::string have; // the cartridge's "You have" caption of stock's quantity window, "" unknown
    bool turn = false; // the visit's first snapshot is still to send: Java turns to Town with it
};
inline Visit visit;

// Ends the visit, keeping the count that numbers the next.
inline void forget() {
    const int id = visit.id;
    visit = {};
    visit.id = id;
    companion_town::choice = false;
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

inline int price_of(gba::GbaBus& bus, unsigned id) {
    const auto* items = save_editor::state.game->items;
    return id && id <= items->last_item ? give::shop_price(bus, items->item_table + id * random_weapons::kRecordSize) : 0;
}

// The caption before the count in stock's "You have 3" window beside the quantity spinner: the line its
// helper (Seal b1470, Age 081095B0) loads first, Seal 0xC90 and Age 0x123D "You have \x16", cut at the count's
// code. The load sits a fixed distance before `anchor`; "" where its code differs.
inline std::string you_have(gba::GbaBus& bus, bool age, std::uint32_t anchor) {
    const auto at = anchor - (age ? 0x12a8 : 0x12f4); // ldr r0, =line, after a bl
    const auto op = bus_read_u16(at);
    if ((op & 0xff00) != 0x4800 || (bus_read_u16(at - 4) & 0xf800) != 0xf000) return {};
    const auto line = bus_read_u32(((at + 4) & ~3u) + (op & 0xff) * 4);
    std::string text;
    if (line > 0xffff || !companion_party::party_text(bus).decode(line, &text, 40)) return {};
    const auto end = text.find('\x16');
    if (end == std::string::npos) return {};
    text.resize(end);
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return tracker_text::utf8(text);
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
    const bool town = visit.town != 0;
    const auto fee = [&](unsigned hero, int aid) { return hero < visit.fees.size() ? visit.fees[hero][aid] : -1; };
    const int service = town ? wait.service : wait.page == Page::Services ? -1 : stock::mode(age, shop);
    panel.page = int(wait.page);
    panel.cursor = wait.cursor;
    panel.header = {coins, service, town ? visit.town : stock::kind(age, shop), 0, -1, 0, 0, 0, 0, 0, -1, -1};
    auto& header = panel.header;
    std::array<give::Bag, radial::kCasters> bags;
    for (unsigned i = 0; i < heroes; ++i) bags[i] = give::read_bag(bus, stock::roster(age, shop, i));
    give::Item offered;
    switch (wait.page) {
    case Page::Services:
    case Page::Confirm:
        for (int i = 0; i < wait.count; ++i) {
            // The Sanctum's service no listed hero needs; a Yes the purse cannot pay (stock refuses it after Yes).
            int reason = Usable;
            if (town && wait.page == Page::Services) {
                reason = NoNeed;
                for (unsigned h = 0; h < heroes; ++h)
                    if (fee(stock::roster(age, shop, h), i) >= 0) reason = Usable;
            } else if (town && i == 0 && wait.unit > coins) reason = TooFewCoins;
            // The picker's own icon, an entry of the command-icon container (Art.icons).
            row(panel, i, 0, -1, bus_read_u8(wait.icons + 0x84 + i), -1, 0, reason);
        }
        if (wait.page == Page::Services) break;
        header[Asked] = wait.question;
        if (town) {
            header[Hero] = wait.hero;
            header[Total] = wait.unit;
            break;
        }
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
            row(panel, i, int(id), -1, companion_party::item_icon(bus, id), price, 0, Usable);
        }
        break;
    case Page::Recipient: {
        offered = give::read_item(bus, stock::chosen(age, shop));
        const int price = wait.gift ? -1 : price_of(bus, offered.id()); // the Game Ticket is free
        header[Item] = int(offered.id());
        header[Unit] = price;
        for (unsigned i = 0; i < heroes; ++i) {
            const int room = give::capacity(bags[i], offered); // 0 its stack is full, -1 no free slot
            const int reason = room == 0 ? StackFull : room < 0 ? BagFull : price > coins ? TooFewCoins : Usable;
            row(panel, int(stock::roster(age, shop, i)), int(offered.id()), -1, companion_party::item_icon(bus, offered.id()), price, 0, reason);
        }
        // A consumable's buyers' bags, as Quantity's rows after the recipients: all of them, so an aim keeps the
        // snapshot (Java shows the aimed hero's).
        if (offered.valid && !give::category(offered))
            for (unsigned i = 0; i < heroes; ++i)
                for (int slot = 0; slot < int(random_weapons::kItemSlots); ++slot) {
                    const auto& item = bags[i].slots[slot];
                    if (item.id())
                        row(panel, int(stock::roster(age, shop, i)), item.word, slot, companion_party::item_icon(bus, item.id()), -1,
                            item.count(), Usable);
                }
        break;
    }
    case Page::Patients:
        for (unsigned i = 0; i < heroes; ++i) {
            const unsigned hero = stock::roster(age, shop, i);
            const int price = fee(hero, wait.service);
            row(panel, int(hero), 0, -1, -1, price, 0, price < 0 ? NoNeed : Usable);
        }
        break;
    case Page::Quantity:
        header[Item] = context.word;
        header[Hero] = context.hero;
        header[Count] = wait.cursor;
        header[Most] = wait.count;
        header[Unit] = wait.unit;
        header[Total] = wait.cursor * wait.unit;
        // The buyer's or seller's bag, as Bag's rows, beside stock's "You have" count.
        for (unsigned i = 0; i < heroes; ++i) {
            if (int(stock::roster(age, shop, i)) != context.hero) continue;
            for (int slot = 0; slot < int(random_weapons::kItemSlots); ++slot) {
                const auto& item = bags[i].slots[slot];
                if (item.id()) row(panel, context.hero, item.word, slot, companion_party::item_icon(bus, item.id()), -1, item.count(), Usable);
            }
        }
        break;
    case Page::Message:
        if (wait.busy) header[Asked] = stock::Repair; // the repair being made: nothing to tap
        if (town || !context.word) break;
        // The choice it follows: its item, hero and price.
        header[Item] = context.word;
        header[Hero] = context.hero;
        header[Count] = context.count;
        header[Unit] = context.unit;
        header[Total] = context.unit >= 0 ? context.unit * context.count : -1;
        if (context.hero >= 0 && context.slot >= 0) {
            const int live = bus_read_u16(radial::record(context.hero) + random_weapons::kItems + 2 * context.slot);
            if ((live & random_weapons::kItemMask) == (context.word & random_weapons::kItemMask)) header[Item] = live;
        }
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
                row(panel, hero, item.word, slot, companion_party::item_icon(bus, item.id()), price, item.count(), reason);
            }
        }
        if (wait.page == Page::Bag) header[Hero] = wait.hero;
        break;
    default:
        break;
    }
    if (header[Item]) header[ItemIcon] = companion_party::item_icon(bus, unsigned(header[Item]) & random_weapons::kItemMask);
    // The purchase's prompts and the messages after a choice keep the chosen hero's card, as frozen on Recipient.
    if (!town && context.hero >= 0 &&
        (wait.page == Page::Quantity || (wait.page == Page::Message && context.word) ||
         (wait.page == Page::Confirm && (wait.question == stock::StillWant || wait.question == stock::EquipNow)))) {
        panel.cards = context.card;
        if (panel.cards.size() != kTownCard || panel.cards[Id] != context.hero) {
            panel.cards.assign(kTownCard, -1);
            panel.cards[Id] = context.hero;
        }
        // A message counts the hero's copies as the bag holds them now (a receipt: the purchase added them).
        const unsigned at = stock::roster_index(age, shop, unsigned(context.hero));
        if (wait.page == Page::Message && panel.cards[Carried] >= 0 && at < heroes) {
            int held = 0;
            for (const auto& item : bags[at].slots)
                if (int(item.id()) == (context.word & int(random_weapons::kItemMask))) held += item.count();
            panel.cards[Carried] = held;
        }
        return;
    }
    const bool town_page = town && (wait.page == Page::Services || wait.page == Page::Patients ||
                                    wait.page == Page::Confirm || wait.page == Page::Message);
    for (unsigned i = 0; i < heroes; ++i) {
        const unsigned hero = stock::roster(age, shop, i);
        if (town_page && wait.question == companion_town::Donation && int(hero) != wait.hero) continue;
        panel.cards.insert(panel.cards.end(), {int(hero), -1, -1, -1, -1, -1, -1, -1, -1, -1});
        int* card = &panel.cards[panel.cards.size() - kTownCard];
        if (town_page) {
            // HP and PP as the records hold them (stock_town.md Inn step 6), then the Sanctum's fees.
            const auto stats = unit_record::read_stats(bus, unit_record::record(hero));
            card[Hp] = std::int16_t(stats[0]);
            card[MaxHp] = stats[1];
            card[Pp] = stats[2];
            card[MaxPp] = stats[3];
            for (int aid = 0; aid < 4; ++aid) card[Fees + aid] = fee(hero, aid);
            continue;
        }
        if (wait.page != Page::Recipient || !offered.valid) continue;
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
    static constexpr const char* titles[] = {"Items", "Weapons", "Armor", "Shop", "Inn", "Sanctum"};
    const int kind = panel.header[Kind];
    panel.title = gbarecomp::ui_text(titles[kind >= 0 && kind < 3 ? kind : kind == InnKind ? 4 : kind == SanctumKind ? 5 : 3]);
    const unsigned item = unsigned(panel.header[Item]) & random_weapons::kItemMask;
    if (item) panel.item = companion_party::item_name(item);
    // Patients and a Donation name the Sanctum's service by its icon caption.
    if (const auto line = visit.town && wait.service >= 0
            ? companion_town::service_line(visit.age, visit.anchor, unsigned(wait.service)) : 0)
        panel.item = companion_party::command_name(bus, line);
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
        case Page::Patients:
            if (row[Slot] < 0) {
                panel.labels.push_back(hero_name(bus, row[Key]));
                break;
            }
            [[fallthrough]]; // a Recipient's bag row names its item
        default:
            panel.labels.push_back(companion_party::item_name(row[Word] & random_weapons::kItemMask));
        }
    }
    for (std::size_t i = 0; i < panel.cards.size(); i += kTownCard) {
        panel.names.push_back(hero_name(bus, panel.cards[i + Id]));
        const int worn = visit.town ? 0 : panel.cards[i + Worn]; // an inn's or Sanctum's card holds PP there
        panel.names.push_back(worn > 0 ? companion_party::item_name(worn & random_weapons::kItemMask) : "");
    }
    panel.names.push_back(visit.have); // "You have" before a count, once per panel
}

// What the next prompts concern, from the cursor as this hook leaves it (a request may have moved it).
inline void remember(bool age, std::uint32_t shop, const companion_shop::Wait& wait, const CompanionTownPanel& panel,
                     int cursor) {
    auto& context = visit.context;
    if (wait.page == Page::Recipient && unsigned(cursor) < companion_shop::roster_count(age, shop)) {
        const int hero = int(companion_shop::roster(age, shop, cursor));
        context = {hero, panel.header[Item], 1, panel.header[Unit]};
        context.follows = wait.gift; // the Game Ticket a purchase earned: stock keeps that purchase on top
        for (std::size_t i = 0; i < panel.cards.size(); i += kTownCard)
            if (panel.cards[i + Id] == hero) context.card.assign(panel.cards.begin() + i, panel.cards.begin() + i + kTownCard);
    }
    // A sale quote is the choice the next messages follow: its piece, seller and price.
    else if (wait.page == Page::Confirm && wait.question == companion_shop::Sale && panel.header[Hero] >= 0) {
        context = {panel.header[Hero], panel.header[Item], panel.header[Count], panel.header[Unit]};
        context.follows = companion_shop::mode(age, shop) != 1;
    }
    // A new choice starts: the messages after it name nothing yet.
    else if (wait.page == Page::Services || wait.page == Page::Shelf || wait.page == Page::Heroes)
        context = {};
    else if (wait.page == Page::Quantity) {
        context.count = cursor;
        context.unit = wait.unit;
    } else if (wait.page == Page::Bag) {
        for (std::size_t i = 0; i < panel.rows.size(); i += kTownRow)
            if (panel.rows[i + Slot] == cursor)
                context = {wait.hero, panel.rows[i + Word], 1, panel.rows[i + Price], {}, cursor};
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
            if (wait.page == Page::Recipient && row[Slot] >= 0) return take(); // a bag row is only shown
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
        case Page::Patients:
            to = int(companion_shop::roster_index(age, shop, row[Key]));
            if (to >= int(companion_shop::roster_count(age, shop))) return take();
            break;
        default:
            return take();
        }
    }
    // The loop already read its hero for this pass: a move waits for the next hook, the request kept.
    if (wait.redraw && to != wait.cursor) return;
    const bool press = usable && (request.action == CompanionRequest::Accept ||
                                  (request.action == CompanionRequest::Tap && open.aimed == value));
    open.aimed = value;
    if (to != wait.cursor) {
        if (visit.town) companion_town::aim(age, wait, to);
        else companion_shop::aim(age, wait, to);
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

// The panel Java last received: open, Java may still show it after a detach.
inline CompanionSent<CompanionTownPanel> shown;

inline void send(gba::GbaBus& bus, const companion_shop::Wait& wait, CompanionTownPanel panel, unsigned view) {
    if (!shown.due(panel, view)) return;
    const auto words = panel;
    if (panel.snapshot) label(bus, wait, panel);
    if (!android_set_town_panel(panel, visit.turn)) return;
    visit.turn = false;
    shown.sent(words, view);
}

inline void close(gba::GbaBus& bus, unsigned view) {
    if (!visit.shop) return;
    forget();
    send(bus, {}, {}, view);
}

// The frame hook, inside the battle openings' begin/end bracket, the one owner of shop, inn and Sanctum
// visits. `anchor` is the Sanctum routine that follows the shop in the service module (Seal 080B27B0,
// Age 0810A898).
inline void frame(bool age, std::uint32_t anchor) {
    const unsigned view = android_companion_view();
    static CompanionStamp attached; // the view and the state this hook last ran in
    static bool stale = false; // attached after a detach forgot the visit: Java may still show it
    static int quiet = 0;      // hooks since that attach without a shop page
    if (!view) {
        if (visit.shop) forget();
        attached.view = 0;
        return;
    }
    if (!radial::game || !radial::game->cure.menu_slot || !save_editor::state.game || !save_editor::state.game->items)
        return;
    auto& bus = *gbarecomp::active_bus();
    const auto now = CompanionStamp::now(view);
    if (attached.view != now.view) {
        stale = true;
        quiet = 0;
    }
    const bool loaded = attached.epoch != now.epoch;
    attached = now;
    if (loaded) close(bus, view);
    // The service module's object slot holds the shop, inn or Sanctum record from greeting to farewell.
    // The field menu uses it too, so a visit starts at the first recognised wait and ends when the slot changes.
    const auto shop = bus_read_u32(radial::game->cure.menu_slot);
    if (visit.shop && shop != visit.shop) close(bus, view);
    if (!shop) {
        // A shop left while detached sends no close: the empty slot sends it, and a visit still open reopens.
        if (stale) send(bus, {}, {}, view);
        stale = false;
        return;
    }
    auto wait = companion_shop::read(age, anchor, shop);
    int town = 0; // the inn or the Sanctum, by its page: the inn marker shares the shop's kind byte
    if (wait.page == Page::None) {
        wait = companion_town::read(age, anchor, shop);
        if (wait.page != Page::None) town = wait.question == companion_town::Inn ? InnKind : SanctumKind;
    }
    if (!visit.shop) {
        // The inn's and Sanctum's greetings use the shop's say routine too: only a service page opens a visit.
        if (wait.page == Page::None || wait.page == Page::Message) {
            // Another owner of the slot (the field menu) after a reattach: close the stale panel.
            if (stale && ++quiet >= kUnseen) {
                send(bus, {}, {}, view);
                stale = false;
            }
            return;
        }
        visit = {shop, companion_next_id(visit.id)};
        visit.town = town;
        visit.age = age;
        visit.anchor = anchor;
        if (!town) visit.have = you_have(bus, age, anchor);
        // Java may still show this visit on another tab after a reattach: it turns to Town only when the
        // last panel it received was closed (none yet, or a close sent since, as after a load).
        visit.turn = !shown.last.snapshot;
        stale = false;
    }
    if (visit.town && wait.page != visit.page && wait.page != Page::None) {
        // A treatment or a rest always passes a message first: eligibility and fees are read again.
        visit.fees = companion_town::fees(age, anchor);
    }
    visit.page = wait.page;
    // The top screen keeps a choice's cut through the keeper's messages that follow it, and gets it back at such
    // a message after an animation's unrecognised frames dropped it. A Quantity or a shop's Confirm that names
    // a choice this visit did not see (attached or loaded there; a sale quote reads its own piece) keeps stock's
    // windows, which name the item, the price and the buyer. So does a quote outside Sell, for the piece a
    // purchase or repair just took off, the Game Ticket picker a purchase opened, and the keeper's replies:
    // stock keeps that purchase's item, price and comparison beside them.
    const bool missed = !visit.town && !visit.context.word &&
        (wait.page == Page::Quantity || (wait.page == Page::Confirm && wait.question != companion_shop::Sale));
    const bool follows = !visit.town && companion_shop::mode(age, shop) != 1 &&
        ((wait.page == Page::Confirm && wait.question == companion_shop::Sale) ||
         (wait.page == Page::Recipient && wait.gift) || (wait.page == Page::Message && visit.context.follows));
    if (missed || follows) companion_town::choice = false;
    else if (wait.page != Page::None && (wait.page != Page::Message || visit.context.word)) companion_town::choice = true;
    if (wait.page != Page::None) visit.unseen = 0;
    else if (++visit.unseen < kUnseen) return; // a frame between two waits keeps the last panel
    else companion_town::choice = false;

    CompanionTownPanel panel;
    build(bus, age, shop, wait, panel);
    static CompanionSnapshotId<std::tuple<int, int, std::vector<int>, std::vector<int>, std::vector<int>>> snapshot;
    auto header = panel.header;
    if (wait.page == Page::Quantity) header[Count] = header[Total] = 0;
    const int was = snapshot.id;
    panel.snapshot = snapshot.of({visit.id, panel.page, header, panel.rows, panel.cards}, view);
    // A new snapshot id: Java drops its tapped row, so the aim goes too (a resume included).
    const bool fresh = panel.snapshot != was;
    if (wait.page != Page::None) {
        // A busy message is a Town wait: its Continue is taken without pressing A.
        opening::wait(wait.page == Page::Message && !wait.busy ? opening::Kind::Message : opening::Kind::Town, 0, wait.lr,
                      wait.back, true, CompanionRequest::Town);
        auto& open = opening::current;
        open.answers = panel.snapshot;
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
        // The hero card a first tap aimed, after this hook's answer: outside the snapshot (an aim keeps the id),
        // so Java's frame and "Tap again" follow the one aim that presses A.
        if ((wait.page == Page::Recipient || wait.page == Page::Patients) && open.aimed >= 0 &&
            std::size_t(open.aimed) * kTownRow < panel.rows.size() && panel.rows[open.aimed * kTownRow + Slot] < 0)
            panel.header[Aimed] = open.aimed;
    }
    send(bus, wait, std::move(panel), view);
}
} // namespace gsr::companion_town_panel
