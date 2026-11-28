// Read the same joined flags, display order and character records as the field menu.
#pragma once
#include "android_display.h"
#include "challenge_mode.h"
#include "companion_battle_list.h"
#include "companion_party_actions.h"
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
#include <unordered_map>

namespace gsr::companion_party {
struct Member {
    unsigned id{};
    std::array<char, 13> name{}; // 12 cartridge bytes plus a terminator
    std::array<int, 4> stats{}; // current HP, maximum HP, current PP, maximum PP
    std::array<int, 4> combat_stats{}; // attack, defense, agility, luck
    std::array<djinn::Element, djinn::kElements> djinn{};
    unsigned character_class = 0;
    int field_targets = 0;
    give::Bag bag{};
    std::array<std::uint16_t, radial_psynergy::kAbilitySlots> psynergy{};
    std::array<int, random_weapons::kItemSlots> field_items{};
    bool operator==(const Member&) const = default;
};

struct Party {
    std::array<Member, 8> members{};
    int field = 0;
    std::array<int, kPurePly - radial_psynergy::kCure + 1> heal_costs{};
    int cure_poison_cost = -1;
    int revive_cost = -1;
    unsigned count = 0;
    bool operator==(const Party&) const = default;
};

inline void read_psynergy(gba::GbaBus& bus, std::uint32_t record, Member& member) {
    // Stock Status puts field-usable spells (including heals) first, in learned-slot order
    // within each group. Both games test the field effect byte and bit 6 of ability byte 1.
    const auto* profile = radial_psynergy::game;
    decltype(member.psynergy) battle{};
    unsigned field_count = 0, battle_count = 0;
    for (unsigned slot = 0; slot < member.psynergy.size(); ++slot) {
        const auto id = radial_psynergy::learned_id(bus, record, slot);
        if (!id) continue;
        if (profile && id < profile->ability_count) {
            const auto row = radial_psynergy::ability(id);
            if (bus.read8(row + profile->kind_offset) || (bus.read8(row + 1) & 0x40)) {
                member.psynergy[field_count++] = id;
                continue;
            }
        }
        battle[battle_count++] = id;
    }
    std::copy_n(battle.begin(), battle_count, member.psynergy.begin() + field_count);
}

inline const std::string& ability_name(gba::GbaBus& bus, unsigned id) {
    // One cartridge per game process. HP/PP changes can reuse previously decoded names.
    static std::unordered_map<unsigned, std::string> names;
    auto [it, added] = names.try_emplace(id);
    if (added) {
        if (radial_psynergy::game && id < radial_psynergy::game->ability_count)
            it->second = tracker_text::utf8(radial_psynergy::name_of(bus, id));
        if (it->second.empty()) it->second = "#" + std::to_string(id);
    }
    return it->second;
}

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

inline std::string command_name(gba::GbaBus& bus, unsigned line) {
    const auto& game = *radial_psynergy::game;
    // The cartridge stays loaded for the lifetime of the game process.
    static mods::TextEncoder text({bus.rom_ptr(), bus.rom_size()}, game.text_table, game.tree_table);
    std::string name;
    if (text.decode(line, &name, 40)) return tracker_text::utf8(name);
    return "#" + std::to_string(line);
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
    if (!game || now < next) return;
    next = now + std::chrono::milliseconds(100);

    publish_battle_list(bus);
    Party party;
    party.field = field_session();
    for (unsigned id = radial_psynergy::kCure; id <= kPurePly; ++id)
        party.heal_costs[id - radial_psynergy::kCure] = field_recovery_cost(bus, id);
    party.cure_poison_cost = field_recovery_cost(bus, kCurePoison);
    party.revive_cost = field_recovery_cost(bus, kRevive);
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
        member.stats = {bus.read16(record + game->hp_offset), bus.read16(record + 0x34),
                        static_cast<std::int16_t>(bus.read16(record + radial_psynergy::kPp)), bus.read16(record + 0x36)};
        member.combat_stats = {bus.read16(record + 0x3C), bus.read16(record + 0x3E), bus.read16(record + 0x40), bus.read8(record + 0x42)};
        if (save_editor::state.game)
            for (unsigned e = 0; e < member.djinn.size(); ++e)
                member.djinn[e] = djinn::read(bus, record, e, recovery);
        member.character_class = bus.read8(record + random_psynergy::kClass);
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
        read_psynergy(bus, record, member);
    }

    static Party last;
    if (party == last) return;
    std::vector<std::string> names, bags, psynergy, status, djinn_names;
    std::vector<int> records;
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
        // One label per physical slot keeps a usable stack in its stock bag position.
        for (unsigned slot = 0; slot < member.bag.slots.size(); ++slot) {
            bags.push_back(item_label(member.bag.slots[slot].word, (member.field_items[slot] >> 16) != 0));
        }
        auto& spells = psynergy.emplace_back();
        std::array<int, radial_psynergy::kAbilitySlots> shortcuts{};
        unsigned index = 0;
        for (auto id : member.psynergy) {
            if (!id) break;
            if (!spells.empty()) spells += '\n';
            spells += ability_name(bus, id);
            int cost;
            if (id >= radial_psynergy::kCure && id <= kPurePly)
                cost = party.heal_costs[id - radial_psynergy::kCure];
            else if (id == kCurePoison)
                cost = party.cure_poison_cost;
            else if (id == kRevive)
                cost = party.revive_cost;
            else
                cost = field_spell_cost(bus, id);
            if (cost >= 0) {
                spells += tracker_text::format(" (%d %s)", cost, gbarecomp::ui_text("PP"));
                shortcuts[index] = member.stats[2] >= cost ? id : -id;
            }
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
    if (android_set_party(party.field, names, records, bags, psynergy, status, djinn_names)) last = party;
}
} // namespace gsr::companion_party
