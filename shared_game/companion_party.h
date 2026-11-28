// Read the same joined flags, display order and character records as the field menu.
#pragma once
#include "android_display.h"
#include "challenge_mode.h"
#include "companion_battle_list.h"
#include "companion_party_actions.h"
#include "companion_party_status.h"
#include "companion_party_give.h"
#include "companion_party_djinn.h"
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

namespace gsr::companion_party {
struct Member : Status {
    unsigned id{};
    std::array<char, 13> name{}; // 12 cartridge bytes plus a terminator
    std::array<djinn::Element, djinn::kElements> djinn{};
    int field_targets = 0;
    give::Bag bag{};
    std::array<int, random_weapons::kItemSlots> field_items{};
    bool operator==(const Member&) const = default;
};

struct Party {
    std::array<Member, 8> members{};
    int field = 0;
    std::array<std::uint16_t, 2> shortcuts{};
    std::array<int, kRevive - kAura + 1> recovery_costs{};
    unsigned count = 0;
    bool operator==(const Party&) const = default;
};

inline std::string item_label(std::uint16_t word, bool show_count) {
    const auto item = word & random_weapons::kItemMask;
    if (!item) return {};
    const char* name = tracker_text::decoded_reward_name(item, false);
    std::string label = name ? name : "#" + std::to_string(item);
    const auto count = random_weapons::item_count(word);
    if (count > 1 || show_count) label += " x" + std::to_string(count);
    if (word & 0x400) label += std::string(" [") + gbarecomp::ui_text("Broken") + "]";
    if (word & random_weapons::kEquipped) label += " [E]";
    return label;
}

inline std::string summon_label(gba::GbaBus& bus, std::uint32_t record) {
    auto label = ability_name(bus, bus.read16(record));
    std::string costs;
    for (unsigned e = 0; e < djinn_tracker::kElements; ++e) {
        const unsigned count = bus.read8(record + 4 + e);
        if (!count) continue;
        if (!costs.empty()) costs += ", ";
        costs += std::to_string(count) + " " + gbarecomp::ui_text(djinn_tracker::kElementNames[e]);
    }
    if (!costs.empty()) label += " (" + costs + ")";
    return label;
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

inline void publish_battle_list(gba::GbaBus& bus) {
    const auto& picker = companion_battle_list::current;
    static companion_battle_list::Picker last;
    if (picker == last) return;
    std::vector<std::string> names;
    std::vector<int> list_members;
    for (unsigned i = 0; i < picker.list.count; ++i) {
        const auto id = picker.list.ids[i];
        if (picker.list.kind == companion_battle_list::Kind::Status ||
            picker.list.kind == companion_battle_list::Kind::SwitchReserve) {
            list_members.push_back(id);
            continue;
        }
        if (picker.list.kind == companion_battle_list::Kind::Command) {
            names.push_back(command_name(bus, id));
            continue;
        }
        if (picker.list.kind == companion_battle_list::Kind::Item) {
            names.push_back(item_label(id, field_item_target(bus, id) != 0));
            continue;
        }
        if (picker.list.kind == companion_battle_list::Kind::Summon) {
            names.push_back(summon_label(bus, picker.list.summon_table + id * companion_battle_list::kSummonRecordSize));
            continue;
        }
        auto label = ability_name(bus, id);
        if (picker.list.kind == companion_battle_list::Kind::Psynergy &&
            radial_psynergy::game && id < radial_psynergy::game->ability_count) {
            const int cost = bus.read8(radial_psynergy::ability(id) + radial_psynergy::kCostOffset);
            label += tracker_text::format(" (%d %s)", cost, gbarecomp::ui_text("PP"));
        }
        names.push_back(std::move(label));
    }
    if (android_set_battle_list(static_cast<int>(picker.list.kind), picker.list.actor,
                                picker.cursor, picker.first_key, names, list_members)) last = picker;
}

inline void sample(gba::GbaBus& bus, std::uint32_t map_number) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const auto* game = party_window_fade::game;
    if (!game || djinn::moving || now < next) return;
    next = now + std::chrono::milliseconds(100);

    publish_battle_list(bus);
    Party party;
    party.field = field_session();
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
        member.field_targets = AnyAlly | UseInField;
        if (member.stats[2] < member.stats[3]) member.field_targets |= PpTarget;
        if (member.stats[0] > 0 && member.stats[0] < member.stats[1]) member.field_targets |= HealTarget | HealParty;
        if (bus.read8(record + kPoisonOffset)) member.field_targets |= PoisonTarget;
        if (member.stats[0] == 0 && !challenge::excluded(id)) member.field_targets |= ReviveTarget;
        member.bag = give::read_bag(bus, id);
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            const auto word = member.bag.slots[slot].word;
            const int target = field_item_target(bus, word);
            member.field_items[slot] = (target << 16) | word;
        }
    }

    static Party last;
    if (party == last) return;
    std::vector<std::string> names, bags, psynergy, status, djinn_names, recovery_text;
    std::vector<int> records;
    std::vector<int> shortcut_words(party.shortcuts.begin(), party.shortcuts.end());
    std::vector<std::string> shortcut_names;
    for (const unsigned word : party.shortcuts) {
        auto& label = shortcut_names.emplace_back();
        if (!word) continue;
        label = ability_name(bus, word & radial_psynergy::kWordId);
        if (const auto* sheet = run_sheet::state.game; sheet && (word >> 10) < radial_psynergy::kCasters)
            label += " · " + run_sheet::hero_name(bus, *sheet, word >> 10);
    }
    for (unsigned i = 0; i < party.count; ++i) {
        const auto& member = party.members[i];
        names.push_back(tracker_text::utf8(member.name.data()));
        auto& summary = status.emplace_back();
        if (const auto* sheet = run_sheet::state.game)
            summary = command_name(bus, sheet->class_name_text + member.character_class) + "   ";
        const auto& stats = member.combat_stats;
        summary += tracker_text::format("%s %d   %s %d   %s %d   %s %d", gbarecomp::ui_text("Attack"), stats[0],
                                        gbarecomp::ui_text("Defense"), stats[1], gbarecomp::ui_text("Agility"), stats[2],
                                        gbarecomp::ui_text("Luck"), stats[3]);
        records.push_back(member.id);
        records.insert(records.end(), member.stats.begin(), member.stats.end());
        records.push_back(member.field_targets);
        records.insert(records.end(), member.field_items.begin(), member.field_items.end());
        auto& descriptions = recovery_text.emplace_back();
        const auto* sheet = run_sheet::state.game;
        // One line per bag slot, followed by one per learned spell in the same display order.
        // Keep the stock strength and the physical slot of each remedy.
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            const auto word = member.bag.slots[slot].word;
            const int target = member.field_items[slot] >> 16;
            bags.push_back(item_label(word, target != 0));
            if (party.field && sheet && sheet->equipment && (target & (HealTarget | HealParty | ReviveTarget | PoisonTarget | PpTarget)))
                descriptions += recovery_description(bus, sheet->equipment->description_text, word & random_weapons::kItemMask);
            descriptions += '\n';
        }
        auto& spells = psynergy.emplace_back();
        std::array<int, radial_psynergy::kAbilitySlots> shortcuts{};
        unsigned index = 0;
        for (auto id : member.psynergy) {
            if (!id) break;
            if (!spells.empty()) spells += '\n';
            const auto& name = ability_name(bus, id);
            spells += name;
            if (party.field && can_assign_shortcut(bus, id)) {
                shortcut_words.push_back(id | (member.id << 10));
                shortcut_names.push_back(name + " · " + names.back());
            }
            const int recovery_cost = id >= kAura && id <= kRevive ? party.recovery_costs[id - kAura] : -1;
            const int cost = recovery_cost >= 0 ? recovery_cost : field_spell_cost(bus, id);
            if (cost >= 0) {
                spells += tracker_text::format(" (%d %s)", cost, gbarecomp::ui_text("PP"));
                const int word = id | ((recovery_cost >= 0 ? recovery_target(id) : 0) << 16);
                shortcuts[index] = member.stats[2] >= cost ? word : -word;
            }
            if (party.field && sheet && sheet->psynergy && recovery_cost >= 0)
                descriptions += recovery_description(bus, sheet->psynergy->description_text, id);
            descriptions += '\n';
            ++index;
        }
        records.insert(records.end(), shortcuts.begin(), shortcuts.end());
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            std::array<int, 8> choices{};
            if (party.field && member.bag.slots[slot].movable()) {
                for (unsigned j = 0; j < party.count; ++j) {
                    const auto& recipient = party.members[j];
                    if (i != j) choices[recipient.id] = give::options(member.bag, slot, recipient.bag).packed();
                }
            }
            records.insert(records.end(), choices.begin(), choices.end());
        }
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot)
            records.push_back(party.field ? give::gear_choice(member.bag, slot).packed() : 0);
        const auto count_at = records.size();
        records.push_back(0);
        for (unsigned e = 0; e < member.djinn.size(); ++e) {
            const auto& group = member.djinn[e];
            for (auto bits = group.owned; bits; bits &= bits - 1) {
                const unsigned index = std::countr_zero(bits);
                const unsigned id = e * djinn::kNameStride + index, bit = 1u << index;
                const int state = group.recovering & bit ? 2 : (group.set & bit ? 1 : 0);
                records.push_back((id << 2) | state);
                djinn_names.push_back(ability_name(bus, 300 + id));
                ++records[count_at];
            }
        }
    }
    if (android_set_party(party.field, names, records, bags, psynergy, status, djinn_names,
                          shortcut_words, shortcut_names, recovery_text)) last = party;
}
} // namespace gsr::companion_party
