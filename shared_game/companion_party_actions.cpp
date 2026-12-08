#include "companion_party_actions.h"
#include "companion_party_profile.h"
#include "companion_battle_rows.h"
#include "companion_party_give.h"
#include "companion_party_transfer.h"
#include "companion_party_status.h"
#include "android_companion.h"
#include "challenge_mode.h"
#include "radial_psynergy.h"
#include "save_editor.h"
#include "unit_record.h"
#include <bit>
#include <bitset>

namespace gsr::companion_party {
namespace radial = radial_psynergy;

namespace {
unsigned session = 0;
std::uint32_t last_field = 0, last_room = 0;
std::uint64_t poll_frame = 0;

constexpr unsigned kHermesWater = 184, kEmptyBottle = 185;
std::bitset<random_weapons::kItemMask + 1> item_events;

int published_snapshot = 0;
unsigned long long published_epoch = 0; // the state the published rows were read from
std::vector<PartyRow> published_rows;

std::uint32_t bag_item_record(gba::GbaBus& bus, unsigned word) {
    const auto* inventory = save_editor::state.game;
    const unsigned item = word & 0x7FF; // reject equipped or broken slots
    if (!inventory || !inventory->items || !item || item > inventory->items->last_item) return 0;
    const auto row = inventory->items->item_table + item * random_weapons::kRecordSize;
    // Stock also takes quest objects and materials through room scripts.
    const auto type = bus.read8(row + random_weapons::kType);
    return type == 0 || type == 11 ? row : 0;
}

void sample_item_events(gba::GbaBus& bus, std::uint32_t field) {
    item_events.reset();
    // Both field loops read twelve-byte room events from field + 0x10. Most
    // rooms have no item interaction, so walking there needs no guest calls.
    auto event = bus.read32(field + 0x10);
    if (!event) return;
    // A list without its end mark is not walked past this many events.
    for (unsigned n = 0;; event += 12) {
        const auto word = bus.read32(event);
        if (word == 0xFFFFFFFFu || ++n > 512) return;
        if ((word & 0xF) == 4) break;
    }
    const auto check = profile->cure.item_event;
    // Zero asks whether *any* item event is in reach. Only then query the
    // actual held items, so overlapping events and Age's wildcard use stock rules.
    if (!radial::guest(check, 0)) return;
    std::bitset<random_weapons::kItemMask + 1> checked;
    for (const auto who : radial::party(bus)) {
        for (unsigned slot = 0; slot < random_weapons::kItemSlots; ++slot) {
            const auto word = random_weapons::item_slot(bus, radial::record(who), slot);
            const auto id = word & random_weapons::kItemMask;
            if (checked[id] || !bag_item_record(bus, word)) continue;
            checked.set(id);
            item_events[id] = radial::guest(check, id) != 0;
        }
    }
}

int ability_target(gba::GbaBus& bus, unsigned ability) {
    if (!radial::game || !ability || ability >= radial::game->ability_count) return 0;
    const auto row = radial::ability(ability);
    const auto flags = bus.read8(row + 1);
    // Stock Use checks bit 6 for menu effects, then bit 7 for battle-only abilities.
    if (!(flags & 0x40))
        return !(flags & 0x80) && bus.read8(row + radial::game->kind_offset) ? UseInField : 0;
    if (bus.read8(row) != radial::kTargetAlly) return 0;
    switch (flags & 0xF) {
    case 1: return bus.read8(row + 8) == 0xFF ? HealParty : HealTarget;
    case 11: return PpTarget;
    case 2:
        if (bus.read8(row + 3) == 3) return PoisonTarget;
        if (bus.read8(row + 3) == 5) return ReviveTarget;
        break;
    case 9: return AnyAlly; // permanent stat boosts work even on a downed ally
    }
    return 0;
}

struct FieldItem {
    int target = 0;
    unsigned ability = 0;
    unsigned container = 0;
};

FieldItem read_item(gba::GbaBus& bus, unsigned word, bool event) {
    const auto row = bag_item_record(bus, word);
    if (!row) return {};
    if (event) return {UseInField};
    const auto use = bus.read8(row + random_weapons::kUse);
    const bool bottle = use == 4 && (word & random_weapons::kItemMask) == kHermesWater;
    if (use != 1 && !bottle) return {};
    const unsigned ability = bus.read16(row + 0x28) & radial::kIdMask;
    return {ability_target(bus, ability), ability, bottle ? kEmptyBottle : 0};
}

bool ally_ability(gba::GbaBus& bus, unsigned id, unsigned kind, unsigned range) {
    if (!radial::game || !id || id >= radial::game->ability_count) return false;
    const auto row = radial::ability(id);
    return bus.read8(row) == radial::kTargetAlly && bus.read8(row + 8) == range &&
           (bus.read8(row + 1) & 0xCF) == kind;
}

bool status_recovery(gba::GbaBus& bus, unsigned id, unsigned effect) {
    // The field executor dispatches by ability byte 3 (3 clears poison, 5 revives).
    return ally_ability(bus, id, 0xC2, 1) && bus.read8(radial::ability(id) + 3) == effect;
}

bool change_gear(gba::GbaBus& bus, const Action& request) {
    const int who = request.member, slot = request.item_slot;
    if (slot < 0 || slot >= int(random_weapons::kItemSlots)) return false;
    const auto bag = give::read_bag(bus, who);
    const auto choice = give::gear_choice(bag, slot);
    if (choice.action != give::GearChoice::Equip && choice.action != give::GearChoice::Remove) return false;
    const int old = choice.replacement;
    if (bag.slots[slot].word != request.item_word || old != request.swap_slot ||
        (old >= 0 && bag.slots[old].word != request.swap_word)) return false;

    const auto record = radial::record(who);
    auto* bytes = bus.ewram_ptr() + (record - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> before;
    std::copy_n(bytes, before.size(), before.begin());
    if (choice.action == give::GearChoice::Remove) {
        // Both stock Remove commands clear only the worn bit in this slot.
        bus.write16(record + random_weapons::kItems + 2 * slot, request.item_word & ~random_weapons::kEquipped);
    } else {
        std::uint32_t result;
        if (!gbarecomp::guest_call(profile->give.equip | 1u, who, slot, 0, 0, &result) || result != 0) {
            std::copy(before.begin(), before.end(), bytes);
            return false;
        }
    }
    if (give::refresh(who)) return true;
    std::copy(before.begin(), before.end(), bytes);
    return false;
}

bool apply_action(gba::GbaBus& bus, const Action& request) {
    const unsigned member = request.member;
    const unsigned target = request.target >= Action::WholeParty ? member : request.target;
    const auto joined = bus.read8(radial::game->joined);
    if (member >= radial::kCasters || target >= radial::kCasters ||
        !(joined & (1u << member)) || !(joined & (1u << target))) return false;
    if (request.order_slot >= 0) {
        const int count = std::popcount(unsigned(joined));
        const int from = request.order_slot, to = request.target_order_slot;
        if (from >= count || to < 0 || to >= count || member == target) return false;
        // Stock Status exchanges these bytes too and changes nothing else (facts.md (c)). Battle reads the front four.
        const auto order = radial::game->order;
        if (bus.read8(order + from) != member || bus.read8(order + to) != target) return false;
        bus.write8(order + from, target);
        bus.write8(order + to, member);
        return true;
    }
    const auto members = radial::party(bus);
    if (std::find(members.begin(), members.end(), member) == members.end() ||
        std::find(members.begin(), members.end(), target) == members.end()) return false;

    if (Action::shortcut_target(request.target)) {
        const unsigned id = request.spell;
        if (!can_assign_shortcut(bus, id) || !radial::knows(bus, member, id)) return false;
        const auto address = request.target == Action::ShortcutL
            ? radial::game->shortcut_l : radial::game->shortcut_r;
        bus.write16(address, id | (member << 10));
        return true;
    }
    if (request.offered >= 0) return djinn::transfer(bus, request);
    if (request.djinni >= 0) return djinn::change(bus, member, request.djinni, request.set_djinni);
    if (request.target == Action::OwnGear) return change_gear(bus, request);
    if (request.quantity)
        return request.target == int(target) && member != target && give::apply(bus, request);

    const bool item = request.item_slot >= 0;
    const auto record = radial::record(member);
    FieldItem field_item;
    unsigned id = request.spell;
    int cost = 0;
    if (item) {
        const unsigned slot = request.item_slot;
        if (slot >= random_weapons::kItemSlots ||
            random_weapons::item_slot(bus, record, slot) != request.item_word) return false;
        const unsigned item_id = request.item_word & random_weapons::kItemMask;
        const auto& c = profile->cure;
        field_item = read_item(bus, request.item_word, radial::guest(c.item_event, item_id) != 0);
        if (!field_item.target ||
            (field_item.target == HealParty) != (request.target == Action::WholeParty) ||
            (field_item.target == UseInField) != (request.target == Action::Field)) return false;
        id = field_item.ability;
        if (field_item.target == UseInField) {
            // The field loop owns the dialogue, script, encounter effect and stack.
            if (bus.read16(last_field + c.item_request)) return false;
            bus.write16(last_field + c.item_slot, slot);
            bus.write16(last_field + c.item_request, item_id | (member << 10));
            return true;
        }
    } else {
        cost = field_recovery_cost(bus, id);
        const bool whole_party = spell_effect(bus, id) == HealParty;
        if (cost < 0 || whole_party != (request.target == Action::WholeParty) ||
            !radial::knows(bus, member, id) ||
            static_cast<std::int16_t>(bus.read16(record + radial::kPp)) < cost) return false;
    }

    // Both stock menus supply the roster and a halfword for the result message
    // (Seal +0x25A, Age +0x25E). Give the effect a balanced guest stack frame.
    const auto& c = profile->cure;
    const auto* items = save_editor::state.game ? save_editor::state.game->items : nullptr;
    if (!items || !items->stats_pc) return false; // the stat rebuild both stock menus finish with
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
        // Stock Use (Seal 080A9E48, Age 08100738) replaces Hermes' Water in
        // place. Ordinary consumables spend one and pack the remaining slots.
        if (field_item.container)
            bus.write16(record + random_weapons::kItems + 2 * request.item_slot, field_item.container);
        else
            radial::guest(save_editor::state.game->remove_pc, member, request.item_slot);
        radial::guest(items->stats_pc, member);
        radial::guest(items->stats_pc, target);
    } else {
        if (applied) radial::guest(c.adjust_pp, member, -cost);
        radial::guest(items->stats_pc, member);
    }
    return applied;
}

// The live word of Djinni `id` held by `who`, or -1.
int djinni_word(gba::GbaBus& bus, unsigned who, unsigned id) {
    const auto* g = save_editor::state.game;
    const unsigned element = id / djinn::kNameStride, index = id % djinn::kNameStride;
    if (!g || who >= radial::kCasters || element >= djinn::kElements || index >= g->djinn_per_element) return -1;
    const auto live = djinn::read(bus, radial::record(who), element, djinn::recovering(bus));
    const auto bit = 1u << index;
    if (!(live.owned & bit)) return -1;
    return int(id << 2) | (live.recovering & bit ? 2 : live.set & bit ? 1 : 0);
}

// An item, Equip, Remove or Djinn row as the request the existing paths take. They re-check the
// live bags, gear and Djinn; a quantity or exchange the live bags no longer allow is refused there.
bool action_row(gba::GbaBus& bus, const PartyRow& row, unsigned target, unsigned extra,
                Action& request) {
    const unsigned hero = row.hero;
    if (target >= radial::kCasters || hero >= radial::kCasters) return false;
    const bool own = target == hero;
    request.member = int(hero);
    request.target = int(target);
    switch (row.kind) {
    case RowGive: {
        if (own) return false;
        const auto from = give::read_bag(bus, hero), to = give::read_bag(bus, target);
        const int swap = int((extra >> 5) & 15) - 1;
        if (row.slot < 0 || row.slot >= int(give::kItemSlots) || from.slots[row.slot].word != row.id) return false;
        request.item_slot = row.slot;
        request.item_word = int(row.id);
        request.swap_slot = swap;
        if (swap >= 0) {
            request.quantity = from.slots[row.slot].count();
            request.swap_word = to.slots[swap].word;
        } else request.quantity = std::max(1u, extra & 31);
        return true;
    }
    case RowEquip:
    case RowRemove: {
        const auto bag = give::read_bag(bus, hero);
        if (row.slot < 0 || row.slot >= int(give::kItemSlots) || bag.slots[row.slot].word != row.id) return false;
        request.item_slot = row.slot;
        request.item_word = int(row.id);
        if (own) {
            const auto choice = give::gear_choice(bag, row.slot);
            if (choice.action != (row.kind == RowEquip ? give::GearChoice::Equip : give::GearChoice::Remove)) return false;
            request.target = Action::OwnGear;
            request.swap_slot = choice.replacement;
            request.swap_word = choice.replacement < 0 ? 0 : bag.slots[choice.replacement].word;
            return true;
        }
        if (row.kind == RowRemove) return false;
        // Equip on another hero is Give of one, or an exchange into a full bag, with the stock Equip after it.
        const auto to = give::read_bag(bus, target);
        const int old = give::replacement_slot(to, bag.slots[row.slot]);
        const int swap = int((extra >> 5) & 15) - 1;
        request.swap_slot = swap;
        if (swap >= 0) request.swap_word = to.slots[swap].word;
        request.quantity = swap >= 0 ? bag.slots[row.slot].count() : 1;
        request.equip = true;
        request.worn_item = old < 0 ? 0 : to.slots[old].word & 0x5FF;
        return true;
    }
    case RowDjinniSet:
        if (!own || djinni_word(bus, hero, row.slot) != int(row.id)) return false;
        request.djinni = row.slot;
        request.set_djinni = (row.id & 3) == 0;
        return true;
    case RowDjinniGive:
        if (own) return false;
        request.offered = int(row.id);
        if (extra) {
            request.returned = djinni_word(bus, target, extra - 1);
            if (request.returned < 0) return false;
        }
        return true;
    }
    return false;
}

// A Party panel row and its target, checked against the live party. The existing
// cast and apply_action paths then re-check the hero, slot word, knows and PP.
bool party_row(gba::GbaBus& bus, const CompanionRequest& asked, Action& request, PartyRow& chosen) {
    const unsigned index = asked.value & 0xFFF, target = (unsigned(asked.value) >> 12) & 15;
    const unsigned extra = (unsigned(asked.value) & (CompanionPartyPanel::ChoiceAim - 1)) >> 16;
    if (index >= published_rows.size()) return false;
    const auto& row = published_rows[index];
    chosen = row;
    if (row.kind == RowOrder || row.kind == RowShortcut) {
        if (asked.action != CompanionRequest::Accept || extra || row.hero >= radial::kCasters) return false;
        request = {};
        request.field = static_cast<int>(session);
        request.member = static_cast<int>(row.hero);
        request.target = static_cast<int>(target);
        if (row.kind == RowShortcut) {
            request.spell = static_cast<int>(row.id);
            return Action::shortcut_target(request.target);
        }
        // The other hero's slot as published: apply_action checks both live order bytes against it.
        for (const auto& other : published_rows)
            if (other.kind == RowOrder && other.hero == target && target != row.hero) {
                request.order_slot = row.slot;
                request.target_order_slot = other.slot;
                return true;
            }
        return false;
    }
    if (row.kind >= RowGive && row.kind <= RowDjinniGive) {
        if (asked.action != CompanionRequest::Tap) return false;
        request = {};
        request.field = static_cast<int>(session);
        return action_row(bus, row, target, extra, request);
    }
    // One hero is aimed first (Tap); the whole party and the field take one press (Accept).
    if (asked.action != (row.target == 1 ? CompanionRequest::Tap : CompanionRequest::Accept) || extra) return false;
    if ((row.target == 1 && target >= radial::kCasters) ||
        (row.target == 2 && target != Action::WholeParty) ||
        (row.target == 3 && target != Action::Field) || row.target < 1 || row.target > 3) return false;
    int effect = 0;
    if (row.kind == 1) {
        effect = spell_effect(bus, row.id);
    } else if (row.kind == 2) {
        effect = field_item_target(bus, row.id);
    }
    if (!effect || effect != row.effect) return false;
    if (row.target == 1 && !(field_targets(bus, target) & effect)) return false;
    if (row.target == 2) {
        bool any = false;
        for (const auto who : radial::party(bus)) any |= (field_targets(bus, who) & effect) != 0;
        if (!any) return false;
    }
    request = {};
    request.field = static_cast<int>(session);
    request.member = static_cast<int>(row.hero);
    request.target = row.target == 1 ? int(target) : row.target == 2 ? int(Action::WholeParty) :
                     row.kind == 2 ? int(Action::Field) : -1; // -1 casts an exploration spell
    if (row.kind == 1) request.spell = static_cast<int>(row.id);
    else {
        request.item_slot = row.slot;
        request.item_word = static_cast<int>(row.id);
    }
    return true;
}

// The one aim owner for Party rows on one hero. A Tap aims: Give, Equip, Remove and Djinn preview,
// running the real action on the live records, reading Status before and after and always putting
// the records and standby list back. A Tap on the aim Java drew when the press began (its token and
// value) confirms it: Use applies, a preview runs again and is kept only when the bytes before and
// after are the preview's. A refusal or a hero's choices is drawn but never confirms.
struct Aim {
    int snapshot = 0, value = -1, token = 0;
    bool confirms = false;
    std::vector<std::uint8_t> before, after;
};
Aim aim;

// Keeps `next` as the aim under a new token and publishes it for Java to draw.
void publish_aim(Aim next, bool refused, const std::vector<std::string>& lines) {
    static int tokens = 0;
    tokens = tokens % CompanionPartyPanel::Tokens + 1;
    next.token = tokens;
    android_set_party_preview(next.snapshot, next.value | next.token << CompanionPartyPanel::TokenShift, refused, lines);
    aim = std::move(next);
}

std::vector<std::uint8_t> save(gba::GbaBus& bus, const std::vector<unsigned>& heroes) {
    auto* ram = bus.ewram_ptr();
    const auto end = profile->djinn.list_count + 4; // the list and its count word
    std::vector<std::uint8_t> bytes(ram + (djinn::kStandbyList - 0x02000000u), ram + (end - 0x02000000u));
    for (const auto who : heroes) {
        const auto* record = ram + (radial::record(who) - 0x02000000u);
        bytes.insert(bytes.end(), record, record + radial::kRecordSize);
    }
    return bytes;
}

void restore(gba::GbaBus& bus, const std::vector<unsigned>& heroes, const std::vector<std::uint8_t>& bytes) {
    auto* ram = bus.ewram_ptr();
    const auto list = profile->djinn.list_count + 4 - djinn::kStandbyList;
    std::copy_n(bytes.begin(), list, ram + (djinn::kStandbyList - 0x02000000u));
    for (std::size_t i = 0; i < heroes.size(); ++i)
        std::copy_n(bytes.begin() + list + i * radial::kRecordSize, radial::kRecordSize,
                    ram + (radial::record(heroes[i]) - 0x02000000u));
}

// The items whose count changed in one hero's bag across a Give, by the cartridge's names ("Herb 2 → 1").
std::string item_changes(const give::Bag& before, const give::Bag& after) {
    std::vector<std::pair<unsigned, std::array<int, 2>>> counts; // item ID, count before and after
    const auto add = [&](const give::Bag& bag, int side) {
        for (const auto& item : bag.slots) {
            if (!item.id()) continue;
            auto at = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == item.id(); });
            if (at == counts.end()) at = counts.insert(counts.end(), {item.id(), {0, 0}});
            at->second[side] += item.count();
        }
    };
    add(before, 0);
    add(after, 1);
    std::string text;
    for (const auto& [id, count] : counts)
        if (count[0] != count[1])
            text += (text.empty() ? "" : "\n") + item_name(id) + " " +
                    djinn::difference(std::to_string(count[0]), std::to_string(count[1]));
    return text;
}

// The stock Give message for a recipient the item cannot go to, or "".
std::string give_refusal(gba::GbaBus& bus, const Action& request) {
    const unsigned text = profile->give.refused_text;
    const auto from = give::read_bag(bus, request.member), to = give::read_bag(bus, request.target);
    const auto& item = from.slots[request.item_slot];
    const auto choices = give::options(from, request.item_slot, to);
    if (!text || !item.movable() || choices.quantity || choices.swaps) return {};
    // A saturated stack: the add fails ("Can't hold more!"); a full bag with nothing to exchange.
    return command_name(bus, give::capacity(to, item) == 0 ? text + 1 : text);
}

// `confirm`: the Tap named the aim (poll_field); otherwise it previews.
bool preview_action(gba::GbaBus& bus, const CompanionRequest& asked, const Action& request,
                    const PartyRow& row, bool confirm) {
    const unsigned member = request.member, other = (unsigned(asked.value) >> 12) & 15;
    std::vector<unsigned> heroes{member};
    if (other != member) heroes.push_back(other);
    if (!confirm && row.kind == RowGive && !request.equip) {
        if (auto reason = give_refusal(bus, request); !reason.empty()) {
            publish_aim({asked.opening, asked.value}, true, {std::move(reason)});
            return false;
        }
    }
    const auto start = save(bus, heroes);
    if (confirm && start != aim.before) return false;
    std::vector<Status> before(heroes.size()), after(heroes.size());
    for (std::size_t i = 0; i < heroes.size(); ++i) read_status(bus, radial::record(heroes[i]), before[i]);
    // A Give card shows the bags' changed counts, and Status only where it changed (worn gear given away).
    const bool gives = !confirm && row.kind == RowGive;
    std::vector<give::Bag> bags_before, bags_after;
    if (gives) for (const auto who : heroes) bags_before.push_back(give::read_bag(bus, who));
    // A VBlank inside a guest rebuild must not publish the half-done change (E3).
    djinn::moving = true;
    bool ok = apply_action(bus, request);
    const auto end = save(bus, heroes);
    if (ok) for (std::size_t i = 0; i < heroes.size(); ++i) read_status(bus, radial::record(heroes[i]), after[i]);
    if (ok && gives) for (const auto who : heroes) bags_after.push_back(give::read_bag(bus, who));
    if (confirm) ok = ok && end == aim.after;
    if (!confirm || !ok) restore(bus, heroes, start);
    djinn::moving = false;
    if (confirm) return ok;
    if (!ok) {
        publish_aim({asked.opening, asked.value}, true, {});
        return false;
    }
    std::vector<std::string> cards;
    for (std::size_t i = 0; i < heroes.size(); ++i) {
        std::string lines = gives ? item_changes(bags_before[i], bags_after[i]) : "";
        if (!gives || !(before[i] == after[i]))
            lines += (lines.empty() ? "" : "\n") + djinn::changes(bus, before[i], after[i]);
        cards.push_back(run_sheet::hero_name(bus, *run_sheet::state.game, heroes[i]) + "\n" + lines);
    }
    publish_aim({asked.opening, asked.value, 0, true, start, end}, false, cards);
    return true;
}
} // namespace

int field_targets(gba::GbaBus& bus, unsigned id, bool battle) {
    if (!radial::game || id >= radial::kCasters) return 0;
    const auto record = unit_record::record(id);
    const auto [hp, hp_max, pp, pp_max] = unit_record::read_stats(bus, record);
    int targets = AnyAlly | UseInField;
    if (pp < pp_max) targets |= PpTarget;
    if (hp > 0 && hp < hp_max) targets |= HealTarget | HealParty;
    if (bus.read8(record + kPoisonOffset) && (!battle || hp != 0)) targets |= PoisonTarget;
    if (hp == 0 && !challenge::excluded(id)) targets |= ReviveTarget;
    return targets;
}

void publish_rows(int snapshot, std::vector<PartyRow> rows) {
    published_snapshot = snapshot;
    published_epoch = g_runtime_state_epoch;
    published_rows = std::move(rows);
}

int field_item_target(gba::GbaBus& bus, unsigned word) {
    return read_item(bus, word, item_events[word & random_weapons::kItemMask]).target;
}

int recovery_target(unsigned id) {
    if (id >= kCure && id < kWish) return HealTarget;
    if ((id >= kAura && id < kCure) || (id >= kWish && id <= kPureWish)) return HealParty;
    if (id == kCurePoison) return PoisonTarget;
    if (id == kRevive) return ReviveTarget;
    return 0;
}

int spell_effect(gba::GbaBus& bus, unsigned id) {
    return field_recovery_cost(bus, id) >= 0 ? recovery_target(id) : field_spell_cost(bus, id) >= 0 ? UseInField : 0;
}

int field_recovery_cost(gba::GbaBus& bus, unsigned id) {
    // Aura's three rows are empty in Seal. Check the cartridge's effect and range.
    const auto target = recovery_target(id);
    if ((target == HealTarget || target == HealParty) && ally_ability(bus, id, 0xC1, target == HealParty ? 0xFF : 1))
        return bus.read8(radial::ability(id) + radial::kCostOffset);
    if ((id == kCurePoison && status_recovery(bus, id, 3)) ||
        (id == kRevive && status_recovery(bus, id, 5)))
        return bus.read8(radial::ability(id) + radial::kCostOffset);
    return -1;
}

bool can_assign_shortcut(gba::GbaBus& bus, unsigned id) {
    // The stock shortcut list tests the field effect, including the Ply spells.
    // PP is checked when the player presses the shoulder in the field.
    return radial::game && id && id <= radial::kWordId && id < radial::game->ability_count &&
           bus.read8(radial::ability(id) + radial::game->kind_offset) != 0;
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
}

unsigned poll_field(gba::GbaBus& bus, std::uint32_t field, bool available, std::uint32_t& word) {
    // Taps wait here, unexpired, while the ring, a hotkey or a cast has this poll.
    if (!available || !profile || !profile->cure.effect || bus.read32(profile->cure.menu_slot) ||
        read_flag(bus.ewram_ptr(), radial::kCastRefusedFlag) || read_flag(bus.ewram_ptr(), 0x150)) {
        android_peek_request(CompanionRequest::Party);
        last_field = 0;
        return 0;
    }
    const auto at = retreat_travel::game->room;
    const auto room = bus.read16(at) | (std::uint32_t(bus.read16(at + 2)) << 16);
    const auto frame = runtime_current_frame();
    static std::uint64_t event_frame = 0;
    const bool changed = field != last_field || room != last_room || !field_session();
    if (android_companion_view() && (changed || frame - event_frame >= 6)) {
        sample_item_events(bus, field);
        event_frame = frame;
    }
    if (android_companion_view()) companion_battle_rows::read_field_levels(bus); // the Status page's element levels
    if (changed) {
        session = session % 0x7fffffffu + 1;
        last_field = field;
        last_room = room;
    }
    poll_frame = runtime_current_frame();
    Action request;
    PartyRow row;
    // A Party tap made on a replaced snapshot, or on rows read before a load, does nothing.
    // The old request waits a poll.
    auto asked = android_take_request(CompanionRequest::Party);
    if (!asked.opening || asked.opening != published_snapshot || published_epoch != g_runtime_state_epoch) return 0;
    // A Tap carries the token of the aim drawn when its press began (0 none), and may only aim a hero.
    const bool tap = asked.action == CompanionRequest::Tap;
    const int token = tap ? (unsigned(asked.value) >> CompanionPartyPanel::TokenShift) & CompanionPartyPanel::Tokens : 0;
    const bool choose = tap && (asked.value & CompanionPartyPanel::ChoiceAim);
    if (tap) asked.value &= CompanionPartyPanel::ChoiceAim - 1;
    if (!party_row(bus, asked, request, row)) {
        radial::guest(radial::game->sound, 0x72);
        return 0;
    }
    if (request.field != static_cast<int>(session)) return 0;
    if (request.target < 0) {
        const unsigned who = request.member, id = request.spell;
        const int cost = field_spell_cost(bus, id);
        const auto members = radial::party(bus);
        if (cost >= 0 && who < radial::kCasters && (bus.read8(radial::game->joined) & (1u << who)) &&
            std::find(members.begin(), members.end(), who) != members.end() && radial::knows(bus, who, id) &&
            static_cast<std::int16_t>(bus.read16(radial::record(who) + radial::kPp)) >= cost) {
            word = id | (who << 10);
            return kPartyActed;
        }
        radial::guest(radial::game->sound, 0x72);
        return 0;
    }
    const bool previewed = row.kind >= RowGive && row.kind <= RowDjinniGive;
    const bool confirm = tap && !choose && token && aim.confirms && aim.token == token &&
                         aim.snapshot == asked.opening && aim.value == asked.value;
    if (tap && !confirm) {
        if (previewed && !choose) {
            if (!preview_action(bus, asked, request, row, false)) radial::guest(radial::game->sound, 0x72);
        } else publish_aim({asked.opening, asked.value | (choose ? CompanionPartyPanel::ChoiceAim : 0), 0, !choose},
                           false, {});
        return 0;
    }
    const bool applied = previewed ? preview_action(bus, asked, request, row, true) : apply_action(bus, request);
    if (tap) {
        aim = {};
        android_set_party_preview(asked.opening, -1, false, {});
    }
    unsigned success_sound = (request.item_slot >= 0 || request.offered >= 0) ? 0x7E : 0xAD;
    if (request.djinni >= 0) success_sound = request.set_djinni ? 0x8B : 0xAF;
    if (request.order_slot >= 0 || Action::shortcut_target(request.target))
        success_sound = retreat_travel::kSelect;
    if (!applied || request.target != Action::Field)
        radial::guest(radial::game->sound, applied ? success_sound : 0x72);
    return applied ? kPartyActed : 0;
}
} // namespace gsr::companion_party
