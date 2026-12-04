// Read the same joined flags, display order and character records as the field menu.
#pragma once
#include "android_display.h"
#include "challenge_mode.h"
#include "companion_battle_art.h"
#include "companion_battle_rows.h"
#include "companion_shop.h"
#include "companion_town.h"
#include "companion_icons.h"
#include "companion_party_actions.h"
#include "companion_party_status.h"
#include "companion_party_give.h"
#include "companion_party_djinn.h"
#include "companion_party_transfer.h"
#include "djinn_tracker.h"
#include "party_window_fade.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "run_sheet.h"
#include "tracker_text.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <tuple>

namespace gsr::companion_party {
struct Member : Status {
    unsigned id{};
    std::array<char, 13> name{}; // 12 cartridge bytes plus a terminator
    std::array<djinn::Element, djinn::kElements> djinn{};
    int field_targets = 0, level = 0;
    companion_icons::Conditions conditions{};
    give::Bag bag{};
    std::array<int, random_weapons::kItemSlots> field_items{};
    std::vector<int> page; // its Status page words (status_page)
    bool operator==(const Member&) const = default;
};

struct Party {
    std::array<Member, 8> members{};
    int field = 0, recent_slot = -1;
    companion_town::Visit visit;
    unsigned coins = 0;
    CompanionShopInventory inventory;
    companion_shop::BuyOffer offer;
    std::vector<std::pair<int, int>> artifacts; // item ID and current unit price, in shelf order
    give::Item merchandise;
    int price = 0;
    std::array<std::uint16_t, 2> shortcuts{};
    std::array<int, kRevive - kAura + 1> recovery_costs{};
    unsigned count = 0;
    bool operator==(const Party&) const = default;
};

// A newly carried piece gets a direct comparison on Party. Count across all bags so
// Give, Remove and stock inventory compaction do not announce another pickup.
// Several pickups can pass without a view, in an order the bags do not show.
inline int recently_acquired(const Party& before, const Party& now, bool gap) {
    if (!now.count || now.count != before.count) return -1;
    constexpr int slots = random_weapons::kItemSlots;
    std::array<int, random_weapons::kItemMask + 1> gained{};
    for (unsigned i = 0; i < now.count; ++i) {
        if (now.members[i].id != before.members[i].id) return -1;
        for (int j = 0; j < slots; ++j) {
            const auto& old = before.members[i].bag.slots[j];
            const auto& item = now.members[i].bag.slots[j];
            gained[old.id()] -= old.count();
            gained[item.id()] += item.count();
        }
    }
    int retained = -1, only = -1;
    for (unsigned i = 0; i < now.count; ++i) {
        for (int j = 0; j < slots; ++j) {
            const auto& item = now.members[i].bag.slots[j];
            if (!item.wearers || item.equipped()) continue;
            const int slot = int(i) * slots + j;
            if (item.word != before.members[i].bag.slots[j].word) {
                if (gained[item.id()] > 0) {
                    if (!gap) return slot;
                    if (only >= 0) return -1;
                    only = slot;
                }
            } else if (slot == before.recent_slot) retained = slot;
        }
    }
    return only >= 0 ? only : retained;
}

inline const std::string& recovery_description(gba::GbaBus& bus, unsigned base, unsigned id) {
    static std::unordered_map<unsigned, std::string> lines;
    const unsigned line = base ? base + id : 0;
    auto [it, added] = lines.try_emplace(line);
    if (added && line) {
        std::string raw;
        if (party_text(bus).decode(line, &raw)) it->second = tracker_text::utf8(raw);
    }
    return it->second;
}

inline std::string item_name(unsigned item) {
    const char* name = tracker_text::decoded_reward_name(item, false);
    return name ? name : "#" + std::to_string(item);
}

inline std::string item_label(gba::GbaBus& bus, std::uint16_t word, bool show_count, bool battle = false) {
    const unsigned item = word & random_weapons::kItemMask;
    if (!item) return {};
    std::string label = item_name(item);
    const auto count = random_weapons::item_count(word);
    if (count > 1 || show_count) label += " x" + std::to_string(count);
    const auto* sheet = run_sheet::state.game;
    const auto* equipment = sheet ? sheet->equipment : nullptr;
    const auto record = equipment && item <= equipment->last_item ?
        equipment->item_table + item * random_weapons::kRecordSize : 0;
    const unsigned use = record ? bus.read8(record + random_weapons::kUse) : 0;
    if (word & 0x400) label += std::string(" [") + gbarecomp::ui_text("Broken") + "]";
    else if (use == random_weapons::kUsable) label += std::string(" [") + gbarecomp::ui_text("Intact") + "]";
    if (word & random_weapons::kEquipped) label += " [E]";
    // The battle list includes the entire bag. Only reusable battle effects
    // get a second line. Kind zero can also cast without wearing out (Trident).
    if (!battle || !record || (use != random_weapons::kUsable && use != 0)) return label;
    const unsigned ability = bus.read16(record + random_psynergy::kItemAbility);
    if (!radial_psynergy::game || !ability || ability >= radial_psynergy::game->ability_count ||
        !(bus.read8(radial_psynergy::ability(ability) + 1) & 0x80)) return label;

    label += "\n" + ability_name(bus, ability);
    const auto& effect = recovery_description(bus, sheet->psynergy ? sheet->psynergy->description_text : 0, ability);
    // Some item-only abilities have a question mark for their description.
    const auto& detail = effect.empty() || effect == "?" ?
        recovery_description(bus, equipment->description_text, item) : effect;
    if (!detail.empty() && detail != "?") label += " · " + detail;
    return label;
}

// needs_room: the piece must enter this bag (a purchase or a Give); its own holder needs no space.
inline std::string compare_equipment(gba::GbaBus& bus, const give::Bag& bag, const give::Item& item,
                                     bool needs_room = true) {
    const int slot = give::replacement_slot(bag, item);
    const give::Item worn = slot < 0 ? give::Item{} : bag.slots[slot];
    std::string label = slot < 0 ? gbarecomp::ui_text("(none)") : item_label(bus, worn.word, false);
    const bool weapon = item.type == random_weapons::kWeapon;
    const int current = weapon ? worn.attack : worn.defense;
    const int offered = weapon ? item.attack : item.defense;
    label += tracker_text::format("\n%s %d", gbarecomp::ui_text(weapon ? "Weapon Attack" : "Defense"), current);
    if (!give::can_wear(bag, item)) label += std::string(" · ") + gbarecomp::ui_text("Cannot equip");
    else if (slot >= 0 && !worn.movable()) label += std::string(" · ") + gbarecomp::ui_text("Locked");
    else label += tracker_text::format(" → %d (%+d)", offered, offered - current);
    if (needs_room && give::capacity(bag, item) < 1) label += std::string(" · ") + gbarecomp::ui_text("Bag full");
    return label;
}

inline void town_rows(gba::GbaBus& bus, const Party& party, CompanionShopOffer& offer) {
    using companion_town::Menu;
    const auto& visit = party.visit;
    const auto coins = gbarecomp::ui_text("Coins");
    const auto price = [&](int value) { return std::to_string(value) + " " + coins; };
    const auto service = [&](int i) {
        constexpr const char* fallback[] = {"Revive", "Cure poison", "Repel Evil", "Remove Curse"};
        return visit.service_text ? command_name(bus, visit.service_text + i) : std::string(gbarecomp::ui_text(fallback[i]));
    };
    const auto row = [&](int key, std::string text) {
        offer.town_choices.push_back(key);
        offer.rows.push_back(std::move(text));
    };
    offer.session = visit.session;
    offer.recipient = visit.cursor;
    const bool inn = visit.menu == Menu::Inn;
    const bool donation = visit.menu == Menu::Donation;
    std::string title = inn ? std::string(gbarecomp::ui_text("Inn")) + " · " + price(visit.price) :
        visit.service >= 0 ? service(visit.service) : gbarecomp::ui_text("Sanctum");
    if (donation) {
        for (unsigned i = 0; i < party.count; ++i)
            if (int(party.members[i].id) == visit.patient)
                title += " · " + tracker_text::utf8(party.members[i].name.data());
        title += " · " + price(visit.price);
    }
    offer.rows.push_back(title + "\n" + gbarecomp::ui_text("Your Coins") + "  " + std::to_string(party.coins) +
                         "     A · " + gbarecomp::ui_text("Confirm"));
    if (visit.menu == Menu::Services) {
        for (int i = 0; i < 4; ++i) {
            std::string patients;
            for (unsigned j = 0; j < party.count; ++j) {
                const auto& hero = party.members[j];
                if (int fee = visit.fees[hero.id][i]) {
                    if (!patients.empty()) patients += ", ";
                    patients += tracker_text::utf8(hero.name.data()) + " · " + price(fee);
                }
            }
            row(i, service(i) + "\n" + (patients.empty() ? gbarecomp::ui_text("(none)") : patients));
        }
        return;
    }
    bool needs_rest = false;
    for (unsigned j = 0; !donation && j < party.count; ++j) {
        const auto& hero = party.members[j];
        const auto name = tracker_text::utf8(hero.name.data());
        if (inn) {
            const auto& s = hero.stats;
            needs_rest |= s[0] > 0 && (s[0] < s[1] || s[2] < s[3]);
            row(-1, name + (s[0] <= 0 ? " · " + service(0) : tracker_text::format("   %s %d/%d   %s %d/%d",
                gbarecomp::ui_text("HP"), s[0], s[1], gbarecomp::ui_text("PP"), s[2], s[3])));
        } else {
            const int fee = visit.fees[hero.id][visit.service];
            row(fee ? int(hero.id) : -1, name + " · " + (fee ? price(fee) : gbarecomp::ui_text("(none)")));
        }
    }
    if (inn)
        offer.rows[0] += std::string("\n") + gbarecomp::ui_text(needs_rest ? "A rest would help" : "No rest needed");
    if (inn || donation) {
        row(0, gbarecomp::ui_text("Yes"));
        row(1, gbarecomp::ui_text("No"));
    }
}

// The stock Status page of one hero, as the page draws it (facts.md T3.c1), for battle's Status
// list and the Party panel's Status page. Read from the hero record; levels are the game's element
// levels (-1 unread). words: class id (-1 none), Lv, Exp, Attack, Defense, Agility, Luck, then per
// element (Venus, Mercury, Mars, Jupiter) Lv, Power, Resist, Djinn set, Djinn total (both -1 when
// the party has no Djinn), then the Psynergy, Djinn and Item counts (-1 each: the title's page has
// none), then per Psynergy (ability id, icon, PP cost), per Djinni (id: element * 20 + index,
// StatusDjinn), per item (item word, icon, count, flags 1 equipped, 2 broken). The Lost Age's A
// pages, Psynergy, Djinn and Items, follow in the same words.
enum StatusDjinn { DjinniSet, DjinniStandby, DjinniRecovering };
inline constexpr unsigned kStatusWords = 7 + 4 * 5 + 3;
// The page's labels from Source::status_labels on: Attack, Defense, Agility, Luck, Lv, Power,
// Resist, Djinn, Exp, Normal, Unable to fight (Seal 0x8B0.., Age 0xD10..).
inline constexpr std::array<unsigned, 11> kStatusLabels{0, 1, 2, 3, 5, 6, 7, 9, 10, 13, 14};

inline void status_page(gba::GbaBus& bus, const companion_battle_art::Source& source, unsigned hero,
                        const std::array<int, 4>& levels, std::vector<int>& words) {
    const auto record = radial_psynergy::record(hero);
    // The Broken Seal's page shows at most seven digits (facts.md (f)).
    const unsigned exp = source.exp_cap ? std::min(bus.read32(record + 0x124), 9999999u) : bus.read32(record + 0x124);
    words = {source.class_names ? int(bus.read8(record + 0x129)) : -1, bus.read8(record + 0x0f), static_cast<int>(exp),
             bus.read16(record + 0x3c), bus.read16(record + 0x3e), bus.read16(record + 0x40), bus.read8(record + 0x42)};
    // The Djinn row is drawn when 0x08077290(-1) / 0x080AD250 is nonzero: it sums the
    // Djinn totals (+0x118..) over the party.
    const auto* game = party_window_fade::game;
    const unsigned joined = bus.read8(game->joined);
    unsigned party_djinn = 0;
    for (unsigned id = 0; id < radial_psynergy::kCasters; ++id)
        for (unsigned e = 0; (joined >> id & 1u) && e < 4; ++e) party_djinn += bus.read8(radial_psynergy::record(id) + 0x118 + e);
    for (unsigned e = 0; e < 4; ++e)
        words.insert(words.end(), {levels[e],
                                   static_cast<std::int16_t>(bus.read16(record + 0x48 + 4 * e)),
                                   static_cast<std::int16_t>(bus.read16(record + 0x4a + 4 * e)),
                                   party_djinn ? int(bus.read8(record + 0x11c + e)) : -1,
                                   party_djinn ? int(bus.read8(record + 0x118 + e)) : -1});
    if (!source.pages) {
        words.insert(words.end(), {-1, -1, -1});
        return;
    }
    std::vector<int> psynergy, djinn_rows, items;
    Status status;
    read_psynergy(bus, record, status);
    const auto* abilities = radial_psynergy::game;
    for (const unsigned id : status.psynergy) {
        if (!id) break;
        const int cost = id < abilities->ability_count ? bus.read8(radial_psynergy::ability(id) + radial_psynergy::kCostOffset) : -1;
        psynergy.insert(psynergy.end(), {int(id), companion_icons::psynergy_icon(bus, id), cost});
    }
    if (save_editor::state.game) {
        const auto recovery = djinn::recovering(bus);
        for (unsigned e = 0; e < djinn::kElements; ++e) {
            const auto group = djinn::read(bus, record, e, recovery);
            for (auto bits = group.owned; bits; bits &= bits - 1) {
                const unsigned index = std::countr_zero(bits), bit = 1u << index;
                const int state = group.recovering & bit ? DjinniRecovering : group.set & bit ? DjinniSet : DjinniStandby;
                djinn_rows.insert(djinn_rows.end(), {int(e * djinn::kNameStride + index), state});
            }
        }
    }
    const auto* sheet = run_sheet::state.game;
    const auto* equipment = sheet ? sheet->equipment : nullptr;
    for (unsigned slot = 0; slot < random_weapons::kItemSlots; ++slot) {
        const auto word = random_weapons::item_slot(bus, record, slot);
        const unsigned item = word & random_weapons::kItemMask;
        if (!item) continue;
        int icon = -1;
        if (equipment && item <= equipment->last_item && source.item_icons)
            icon = bus.read16(equipment->item_table + item * random_weapons::kRecordSize + 6);
        const int flags = (word & random_weapons::kEquipped ? 1 : 0) | (word & 0x400 ? 2 : 0);
        items.insert(items.end(), {int(word), icon, int(random_weapons::item_count(word)), flags});
    }
    words.insert(words.end(), {int(psynergy.size() / 3), int(djinn_rows.size() / 2), int(items.size() / 4)});
    words.insert(words.end(), psynergy.begin(), psynergy.end());
    words.insert(words.end(), djinn_rows.begin(), djinn_rows.end());
    words.insert(words.end(), items.begin(), items.end());
}

// The class name, labels and names that go with the Status words.
inline void status_names(gba::GbaBus& bus, const companion_battle_art::Source& source, const std::vector<int>& words,
                         std::vector<std::string>& names) {
    if (words.size() < kStatusWords) return;
    names.push_back(words[0] >= 0 ? recovery_description(bus, source.class_names, words[0]) : "");
    for (const unsigned label : kStatusLabels)
        names.push_back(source.status_labels ? recovery_description(bus, source.status_labels, label) : std::string());
    const int psynergy = std::max(0, words[kStatusWords - 3]), djinn_count = std::max(0, words[kStatusWords - 2]),
              items = std::max(0, words[kStatusWords - 1]);
    if (words.size() < kStatusWords + 3u * psynergy + 2u * djinn_count + 4u * items) return;
    auto at = words.begin() + kStatusWords;
    for (int i = 0; i < psynergy; ++i, at += 3) names.push_back(ability_name(bus, *at));
    for (int i = 0; i < djinn_count; ++i, at += 2) names.push_back(ability_name(bus, 300 + *at));
    for (int i = 0; i < items; ++i, at += 4) names.push_back(item_name(*at & random_weapons::kItemMask));
}

// The Party panel's heroes and rows (android_display.h), with each row's identity for requests.
inline void party_panel(gba::GbaBus& bus, const Party& party, CompanionPartyPanel& panel, std::vector<PartyRow>& ids) {
    const auto* sheet = run_sheet::state.game;
    const auto* equipment = sheet ? sheet->equipment : nullptr;
    const unsigned spell_text = sheet && sheet->psynergy ? sheet->psynergy->description_text : 0;
    panel.field = party.field;
    int joined = 0;
    for (unsigned j = 0; j < party.count; ++j) joined |= 1 << party.members[j].id;
    for (const unsigned word : party.shortcuts) {
        auto& label = panel.shortcuts.emplace_back();
        if (!word) continue;
        label = ability_name(bus, word & radial_psynergy::kWordId);
        if (sheet && (word >> 10) < radial_psynergy::kCasters) label += " · " + run_sheet::hero_name(bus, *sheet, word >> 10);
    }
    const auto takes = [&](int effect) {
        int mask = 0;
        for (unsigned j = 0; j < party.count; ++j)
            if (party.members[j].field_targets & effect) mask |= 1 << party.members[j].id;
        return mask;
    };
    for (unsigned i = 0; i < party.count; ++i) {
        const auto& member = party.members[i];
        panel.names.push_back(tracker_text::utf8(member.name.data()));
        panel.heroes.insert(panel.heroes.end(), {int(member.id), int(i >= 4), member.level, member.stats[0],
                                                 member.stats[1], member.stats[2], member.stats[3]});
        panel.heroes.insert(panel.heroes.end(), member.conditions.begin(), member.conditions.end());
        // Psynergy and Item rows take their target from the FieldTarget mode; the other kinds bring
        // their own masks, a second mask, their notes and one choice word per hero.
        const auto add = [&](PartyRow row, int icon, int cost, int count, int flags, std::string label, std::string line,
                             int mask = 0, int second = 0, int note = -1, const std::array<int, 8>& choices = {}) {
            const int effect = row.effect;
            int group = 0, state = 0;
            if (row.kind <= RowItem) {
                row.target = !effect ? 0 : effect == UseInField ? 3 : effect == HealParty ? 2 : 1;
                group = effect == ReviveTarget ? 1 : effect == PoisonTarget ? 2 : effect == HealTarget ? 3 :
                        effect == HealParty ? 4 : effect == PpTarget ? 5 : effect == AnyAlly ? 6 : 0;
                mask = row.target == 1 || row.target == 2 ? takes(effect) : 0;
                if (row.target && !party.field) state = 3;
                else if (row.target && cost > member.stats[2]) state = 1;
                else if (row.target && row.target != 3 && !mask) state = 2;
            } else if (row.kind == RowDjinni) {
                state = flags & 16 ? 2 : 0;
            } else {
                state = !party.field ? 3 : (mask | second) ? 0 : 2;
            }
            panel.rows.insert(panel.rows.end(), {int(i), row.kind, icon, cost, count, flags, row.target, group, state,
                                                 mask, second, note, row.slot});
            panel.rows.insert(panel.rows.end(), choices.begin(), choices.end());
            panel.labels.push_back(std::move(label));
            panel.descriptions.push_back(std::move(line));
            ids.push_back(row);
        };
        // Its place in the order: any other joined hero may exchange places with it (stock rule, facts.md (c)).
        add({member.id, RowOrder, int(i), member.id, 1, 0}, -1, -1, 0, 0, "", "", joined & ~(1 << member.id));
        unsigned index = 0;
        for (const unsigned id : member.psynergy) {
            if (!id) break;
            const int recovery_cost = id >= kAura && id <= kRevive ? party.recovery_costs[id - kAura] : -1;
            const int field_cost = recovery_cost >= 0 ? -1 : field_spell_cost(bus, id);
            const int effect = recovery_cost >= 0 ? recovery_target(id) : field_cost >= 0 ? UseInField : 0;
            int cost = recovery_cost >= 0 ? recovery_cost : field_cost;
            if (cost < 0 && radial_psynergy::game && id < radial_psynergy::game->ability_count)
                cost = bus.read8(radial_psynergy::ability(id) + radial_psynergy::kCostOffset);
            add({member.id, 1, int(index), id, 0, effect}, companion_icons::psynergy_icon(bus, id), cost, 0, 0,
                ability_name(bus, id), recovery_description(bus, spell_text, id));
            // The stock shortcut list: spells with a field effect, PP checked at the shoulder press.
            if (can_assign_shortcut(bus, id)) {
                const unsigned word = id | (member.id << 10);
                const int flags = (word == party.shortcuts[0] ? 32 : 0) | (word == party.shortcuts[1] ? 64 : 0);
                add({member.id, RowShortcut, int(index), id, 0, 0}, companion_icons::psynergy_icon(bus, id), cost, 0, flags,
                    ability_name(bus, id), recovery_description(bus, spell_text, id), 1 << member.id);
            }
            ++index;
        }
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            const unsigned word = member.bag.slots[slot].word, item = word & random_weapons::kItemMask;
            if (!item) continue;
            int icon = -1;
            std::string line;
            if (equipment && item <= equipment->last_item) {
                icon = bus.read16(equipment->item_table + item * random_weapons::kRecordSize + 6);
                if (random_weapons::line_text(*equipment, equipment->description_text + item, line)) line = tracker_text::utf8(line);
                else line = recovery_description(bus, equipment->description_text, item);
            }
            const auto& held = member.bag.slots[slot];
            const bool recent = int(i * random_weapons::kItemSlots + slot) == party.recent_slot;
            const int flags = (word & random_weapons::kEquipped ? 1 : 0) | (word & 0x400 ? 2 : 0) | (recent ? 4 : 0);
            const int count = int(random_weapons::item_count(word));
            const auto row = [&](int kind) { return PartyRow{member.id, kind, int(slot), word, 1, 0}; };
            add({member.id, RowItem, int(slot), word, 0, member.field_items[slot] >> 16}, icon, -1, count, flags,
                item_name(item), line);
            // Give: the recipients stock Give takes it to, the quantity or exchange each allows, and those it
            // refuses with its own message (a saturated stack, a full bag with nothing to exchange).
            if (held.movable()) {
                int mask = 0, refused = 0;
                std::array<int, 8> choices{};
                for (unsigned j = 0; j < party.count; ++j) {
                    const auto& to = party.members[j];
                    if (j == i) continue;
                    const auto options = give::options(member.bag, slot, to.bag);
                    if (options.quantity || options.swaps) {
                        mask |= 1 << to.id;
                        choices[j] = options.quantity | (options.swaps << 5);
                    } else if (radial_psynergy::game->give.refused_text) refused |= 1 << to.id;
                }
                add(row(RowGive), icon, -1, count, flags, item_name(item), line, mask, refused, -1, choices);
            }
            // Equip on its owner (the stock Equip rule), or on another hero as Give of one then Equip.
            // Each hero's note compares the piece with what that hero wears. A worn piece goes to another
            // hero this way too (stock Give asks to equip it); its owner has Remove.
            if (held.wearers && held.movable()) {
                int mask = !held.equipped() && give::gear_choice(member.bag, slot).action == give::GearChoice::Equip ?
                           1 << member.id : 0;
                const int note = int(panel.notes.size());
                std::array<int, 8> choices{};
                for (unsigned j = 0; j < party.count; ++j) {
                    const auto& to = party.members[j];
                    auto compared = compare_equipment(bus, to.bag, held, j != i);
                    if (held.flags & 2) compared += std::string("\n") + gbarecomp::ui_text("Locks when equipped");
                    panel.notes.push_back(std::move(compared));
                    if (j == i) continue;
                    // A full bag takes it in exchange for one of its items, as Give does.
                    const auto options = give::options(member.bag, slot, to.bag);
                    if (!options.equip || (options.quantity < 1 && !options.swaps)) continue;
                    mask |= 1 << to.id;
                    if (!options.quantity) choices[j] = options.swaps << 5;
                }
                add(row(RowEquip), icon, -1, count, flags, item_name(item), line, mask, 0, note, choices);
            }
            if (held.equipped()) {
                const bool removable = give::gear_choice(member.bag, slot).action == give::GearChoice::Remove;
                add(row(RowRemove), icon, -1, count, flags, item_name(item), line, removable ? 1 << member.id : 0);
            }
        }
        // Each Djinni, then for one not recovering: Set or Standby on its hero, and Give or Trade.
        // Give goes one way only to a hero holding fewer Djinn (stock rule); a trade takes one of the
        // other hero's Djinn that is not recovering.
        if (!save_editor::state.game) continue;
        const auto trades = [&](const Member& hero) {
            for (const auto& group : hero.djinn)
                if (group.owned & ~group.recovering) return true;
            return false;
        };
        for (unsigned e = 0; e < member.djinn.size(); ++e) {
            const auto& group = member.djinn[e];
            for (auto bits = group.owned; bits; bits &= bits - 1) {
                const unsigned index = std::countr_zero(bits);
                const unsigned id = e * djinn::kNameStride + index, bit = 1u << index;
                const bool recovering = group.recovering & bit, set = group.set & bit;
                const unsigned word = (id << 2) | (recovering ? 2 : set ? 1 : 0);
                const auto& name = ability_name(bus, 300 + id);
                const int flags = (set ? 8 : 0) | (recovering ? 16 : 0);
                add({member.id, RowDjinni, int(id), word, 0, 0}, int(e), -1, 0, flags, name, "");
                if (recovering) continue;
                add({member.id, RowDjinniSet, int(id), word, 1, 0}, int(e), -1, 0, flags, name, "", 1 << member.id);
                int mask = 0, one_way = 0;
                for (unsigned j = 0; j < party.count; ++j) {
                    const auto& to = party.members[j];
                    if (j == i) continue;
                    if (djinn::gives_one_way(bus, member.id, to.id)) one_way |= 1 << to.id;
                    if (trades(to)) mask |= 1 << to.id;
                }
                add({member.id, RowDjinniGive, int(id), word, 1, 0}, int(e), -1, 0, flags, name, "", mask | one_way, one_way);
            }
        }
    }
}

inline void sample(gba::GbaBus& bus, std::uint32_t map_number, const companion_battle_art::Source& source) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const auto* game = party_window_fade::game;
    const unsigned view = android_companion_view();
    static unsigned polled = 0, shown = 0;
    if (!game || !view || !companion_battle_list::menus_read(view)) return;
    if (djinn::moving || (now < next && view == polled)) return;
    polled = view;
    next = now + std::chrono::milliseconds(100);

    Party party;
    party.field = field_session();
    party.visit = companion_town::current;
    if (party.visit.session && save_editor::state.game) party.coins = bus.read32(save_editor::state.game->coins);
    party.offer = companion_shop::current_offer;
    if (party.offer.id) {
        party.merchandise = give::read_item(bus, party.offer.id);
        const auto* items = save_editor::state.game->items;
        party.price = give::shop_price(bus, items->item_table + party.offer.id * random_weapons::kRecordSize);
        for (unsigned i = 0; i < party.offer.artifact_count; ++i) {
            const auto id = bus.read16(party.offer.artifact_stock + 2 * i);
            if (id && id <= items->last_item)
                party.artifacts.emplace_back(id, give::shop_price(bus, items->item_table + id * random_weapons::kRecordSize));
        }
    }
    party.inventory = companion_shop::inventory;
    if (const auto* profile = radial_psynergy::game)
        party.shortcuts = {bus.read16(profile->shortcut_l), bus.read16(profile->shortcut_r)};
    for (unsigned id = kAura; id <= kRevive; ++id)
        party.recovery_costs[id - kAura] = field_recovery_cost(bus, id);
    // The title screen can retain the previous game's character records.
    unsigned joined = bus.read16(map_number) == 1 ? 0 : bus.read8(game->joined);
    const unsigned count = std::popcount(joined);
    const auto recovery = djinn::recovering(bus);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned id = bus.read8(game->order + i);
        if (id >= party.members.size() || !(joined & (1u << id))) continue;
        joined &= ~(1u << id);
        const auto record = game->hero_records + id * game->hero_record_size;
        auto& member = party.members[party.count++];
        member.id = id;
        for (unsigned j = 0; j + 1 < member.name.size(); ++j) {
            member.name[j] = static_cast<char>(bus.read8(record + j));
            if (!member.name[j]) break;
        }
        read_status(bus, record, member);
        if (save_editor::state.game)
            for (unsigned e = 0; e < member.djinn.size(); ++e)
                member.djinn[e] = djinn::read(bus, record, e, recovery);
        member.field_targets = field_targets(bus, id);
        member.level = bus.read8(record + 0x0F);
        member.conditions = companion_icons::conditions(bus, record);
        member.bag = give::read_bag(bus, id);
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            const auto word = member.bag.slots[slot].word;
            const int target = field_item_target(bus, word);
            member.field_items[slot] = (target << 16) | word;
        }
        // Without the cartridge's Status labels there is no page, as battle keeps the stock one.
        if (source.status_labels) status_page(bus, source, id, companion_battle_rows::field_level(bus, id), member.page);
    }

    static Party last;
    static unsigned long long epoch = 0;
    const bool same_save = epoch == g_runtime_state_epoch;
    party.recent_slot = same_save ? last.recent_slot : -1;
    const bool same = same_save && party == last;
    if (same && shown == view) return;
    if (same_save && !same) party.recent_slot = recently_acquired(last, party, shown != view);
    std::vector<std::string> names, bags;
    std::vector<int> records;
    CompanionShopOffer shop;
    shop.session = party.offer.session;
    shop.recipient = party.offer.recipient;
    const bool equipment = party.merchandise.type == random_weapons::kWeapon || random_weapons::armour_type(party.merchandise.type);
    if (party.visit.session) {
        town_rows(bus, party, shop);
    } else if (party.inventory.sale_hero >= 0) {
        shop.rows.emplace_back(gbarecomp::ui_text(party.inventory.owner < 0 ?
            "Choose a copy, then press A to open its bag." : "Press A to review the sale."));
    } else if (party.offer.artifact_stock) {
        shop.artifact = party.offer.id;
        shop.rows.emplace_back(gbarecomp::ui_text("Artifacts"));
        for (const auto& [id, price] : party.artifacts) {
            shop.artifact_ids.push_back(id);
            shop.rows.push_back(item_label(bus, id, false) + tracker_text::format(" · %d %s", price, gbarecomp::ui_text("Coins")));
        }
    } else if (party.offer.id) {
        auto& title = shop.rows.emplace_back(item_label(bus, party.offer.id, false));
        if (random_weapons::armour_type(party.merchandise.type))
            title += tracker_text::format(" · %s %d", gbarecomp::ui_text("Defense"), party.merchandise.defense);
        title += tracker_text::format(" · %d %s", party.price, gbarecomp::ui_text("Coins"));
        if (equipment && (party.merchandise.flags & 2)) title += std::string(" · ") + gbarecomp::ui_text("Locks when equipped");
    }
    for (unsigned i = 0; i < party.count; ++i) {
        const auto& member = party.members[i];
        names.push_back(tracker_text::utf8(member.name.data()));
        if (party.offer.id && !party.offer.artifact_stock) {
            auto& label = shop.rows.emplace_back();
            if (party.offer.roster & (1u << member.id)) {
                label = names.back() + " · ";
                if (equipment) label += compare_equipment(bus, member.bag, party.merchandise);
                else {
                    int count = 0;
                    for (const auto& held : member.bag.slots)
                        if (held.id() == party.offer.id) count += held.count();
                    label += item_name(party.offer.id) + " x" + std::to_string(count);
                    if (party.merchandise.wearers && !give::can_wear(member.bag, party.merchandise))
                        label += std::string(" · ") + gbarecomp::ui_text("Cannot equip");
                    if (give::capacity(member.bag, party.merchandise) < 1)
                        label += std::string(" · ") + gbarecomp::ui_text("Bag full");
                }
            }
        }
        // The shop rows' words: the bag's labels and items, then sale prices or repair costs.
        records.push_back(member.id);
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            const auto word = member.bag.slots[slot].word;
            bags.push_back(item_label(bus, word, (member.field_items[slot] >> 16) != 0));
            records.push_back(word);
        }
        for (const auto& item : member.bag.slots) records.push_back(party.inventory.sale_hero >= 0 ? item.sale_price : item.repair_cost);
    }
    // Requests name the snapshot they were made on: its rows, the state and the view.
    // HP, PP, conditions and the field session change what a row may do, not which row it is;
    // the Status page words are shown, never touched, so they are not part of it either.
    CompanionPartyPanel panel;
    std::vector<PartyRow> rows;
    party_panel(bus, party, panel, rows);
    for (unsigned i = 0; i < party.count; ++i) {
        const auto& page = party.members[i].page;
        const auto named = panel.status_names.size();
        status_names(bus, source, page, panel.status_names);
        panel.status.insert(panel.status.end(), {int(page.size()), int(panel.status_names.size() - named)});
        panel.status.insert(panel.status.end(), page.begin(), page.end());
    }
    static int snapshot = 0;
    static std::tuple<std::vector<PartyRow>, unsigned long long, unsigned> snapshot_of{};
    if (std::tuple of{rows, g_runtime_state_epoch, view}; !snapshot || of != snapshot_of) {
        snapshot_of = std::move(of);
        snapshot = snapshot % 0x7fffffff + 1;
    }
    panel.snapshot = snapshot;
    const bool panel_sent = android_set_party_panel(panel);
    if (panel_sent) publish_rows(snapshot, std::move(rows));
    if (android_set_shop(party.inventory, shop, names, records, bags) && panel_sent) {
        last = party;
        shown = view;
        epoch = g_runtime_state_epoch;
    }
}
} // namespace gsr::companion_party
