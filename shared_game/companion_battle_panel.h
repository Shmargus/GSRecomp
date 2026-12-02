// Android battle panel: what the companion shows through a battle. One snapshot
// is published when it changes. The panel only draws it and sends the touches.
#pragma once

#include "battle_clear_top.h"
#include "companion_battle.h"
#include "companion_battle_art.h"
#include "companion_party.h"

namespace gsr::companion_battle_panel {

namespace battle = companion_battle;
namespace list = companion_battle_list;
namespace opening = companion_battle_opening;
namespace row_facts = companion_battle_rows;
using opening::Kind;

// Shared with CompanionBattlePanel.java. Every word sent, in order:
// state: layout, opening, message, back, actor, cursor, aimed, list kind (opening::Kind, List layout only, else 0).
//   AllyTarget is a pick among the heroes; Reserve is The Lost Age's Switch
//   reserve, actor the outgoing hero, cursor the waiting row. Status: actor the cursor hero, cursor its row.
// enemy, kEnemyWords each: tap key (unit id, 0 when not a candidate), marks, HP,
//   maximum HP (-1 when hidden), then kConditions condition icon ids (-1 after the last).
// hero, kHeroWords each: character id, HP, maximum HP, PP, maximum PP, tap key
//   (character id when a candidate of an AllyTarget pick, Status: the row; else -1:
//   character 0 is a unit), marks, then kConditions condition icon ids (-1 after the last).
//   The formation, or Status: the Status list's heroes in its order.
// row (List and Reserve), kRowWords each, with a name and a description each:
//   id (List: ability id, item word, summon index or Djinni name line; Reserve: character id),
//   icon key (-1 none; Psynergy and Summon: Psynergy icon; Item: item icon; Djinn: element 0..3
//   for the font's orb tile 1 + element), value (-1 none; Psynergy PP cost, Item count, Djinn
//   recovery turns), RowColour, RowFlag bits, then four words (Summon: Djinn cost per element,
//   Venus, Mercury, Mars, Jupiter; Reserve: HP, maximum HP, PP, maximum PP; else 0).
// detail: Summon: values = the actor's Djinn on standby per element (-1 unread).
//   Djinn, when the cursor row's comparison ran: names = class before, class after;
//   values = row, then HP, PP, Attack, Defense, Agility, Luck before, then after.
//   Status, the cursor hero's page (facts.md T3.c1): values = class id (-1 none), Lv, Exp,
//   Attack, Defense, Agility, Luck, then per element (Venus, Mercury, Mars, Jupiter) Lv (-1
//   unread), Power, Resist, Djinn set, Djinn total (both -1 when the party has no Djinn), then
//   the Psynergy, Djinn and Item counts (-1 each: the title's page has none), then per Psynergy
//   (ability id, icon, PP cost), per Djinni (id: element * 20 + index, StatusDjinn), per item
//   (item word, icon, count, RowFlag bits). names = class name, the kStatusLabels in order,
//   then the Psynergy, Djinn and item names.
enum class Layout { Closed, Round, Opening, Command, List, EnemyTarget, Status, AllyTarget, Reserve };
enum EnemyMark { Cursor = 1, Affected = 2, Aimed = 4 };
enum RowColour { White, Red, Yellow };
enum RowFlag { Equipped = 1, Broken = 2, Refused = 4, Unusable = 8, Set = 16, Standby = 32, Recovering = 64, Queued = 128 };
inline constexpr unsigned kEnemyWords = 4 + row_facts::kConditions, kHeroWords = 7 + row_facts::kConditions, kRowWords = 9;
enum StatusDjinn { DjinniSet, DjinniStandby, DjinniRecovering };
inline constexpr unsigned kStatusWords = 7 + 4 * 5 + 3;
// The page's labels from Source::status_labels on: Attack, Defense, Agility, Luck, Lv, Power,
// Resist, Djinn, Exp, Normal, Unable to fight (Seal 0x8B0.., Age 0xD10..).
inline constexpr std::array<unsigned, 11> kStatusLabels{0, 1, 2, 3, 5, 6, 7, 9, 10, 13, 14};
inline constexpr unsigned kFormation = 4;

// The row last highlighted before a target pick, for the name of the action.
struct Action {
    Kind kind = Kind::Closed;
    unsigned id = 0;
    std::uint32_t summon_table = 0;
    bool operator==(const Action&) const = default;
};

// One list row, numbers only; send() names and describes it.
struct Row {
    unsigned id = 0;
    int icon = -1, value = -1, colour = White;
    unsigned flags = 0;
    std::array<int, 4> extra{};
    unsigned text = 0; // the description's text line, 0 none
    bool operator==(const Row&) const = default;
};

// What belongs to the picker. It stays until the next picker or the round.
struct Picker {
    Layout layout = Layout::Round;
    bool back = false, aimed = false;
    int actor = -1, cursor = -1;
    unsigned commands = 0;
    std::array<std::uint16_t, 6> lines{};
    std::array<std::uint8_t, 6> icons{};
    Action action;
    std::array<int, battle_retarget::kListMax> targets{}, marks{};
    Kind list_kind = Kind::Closed; // whose rows these are
    std::uint32_t summon_table = 0;
    std::vector<Row> rows;
    std::vector<int> detail;
    std::array<int, 2> classes{-1, -1}; // Djinn comparison class ids
    bool operator==(const Picker&) const = default;
};

struct Hero {
    std::array<char, 13> name{};
    int id = -1;
    std::array<int, 4> stats{}; // HP, maximum HP, PP, maximum PP
    int target = -1, marks = 0;
    row_facts::Conditions conditions{};
    bool operator==(const Hero&) const = default;
};

struct Snapshot {
    bool active = false, message = false;
    int opening = 0;
    Picker picker;
    std::array<battle::Enemy, battle_retarget::kListMax> enemies{};
    std::array<row_facts::Conditions, battle_retarget::kListMax> enemy_conditions{};
    unsigned enemy_count = 0, hero_count = 0;
    std::array<Hero, radial_psynergy::kCasters> heroes{};
    bool operator==(const Snapshot&) const = default;
};

// False when the open picker does not say yet what to show.
inline bool read_picker(const battle::Battle& now, Picker& picker, Action& action) {
    const auto& open = opening::current;
    const auto& rows = list::current;
    Picker next;
    next.back = open.back;
    next.actor = picker.actor;
    if (open.kind == Kind::Target) {
        if (open.cursor == battle::hp::kNoUnit) return false;
        next.layout = open.cursor < battle::hp::kPartyUnits ? Layout::AllyTarget : Layout::EnemyTarget;
        next.action = action;
        next.aimed = open.aimed != opening::kNoAim;
        // Range markers without a centre are a whole group's: any of its units stands for it.
        const bool group = battle::preview.units && battle::preview.center == battle::hp::kNoUnit;
        for (unsigned i = 0; next.layout == Layout::EnemyTarget && i < now.count; ++i) {
            const auto& enemy = now.enemies[i];
            if (!enemy.unit) continue;
            next.targets[i] = group ? enemy.unit : enemy.target;
            if (now.selected == int(i)) next.marks[i] |= Cursor;
            if (now.affected_rows & (1 << i)) next.marks[i] |= Affected;
            if (open.aimed == enemy.unit || open.aimed == opening::kWholeGroup) next.marks[i] |= Aimed;
        }
        picker = next;
        return true;
    }
    if (rows.opening != open.id) return false;
    next.actor = rows.list.actor;
    next.cursor = rows.cursor;
    switch (open.kind) {
    case Kind::Command:
        next.layout = rows.list.actor < 0 ? Layout::Opening : Layout::Command;
        next.commands = std::min<unsigned>(rows.list.count, next.icons.size());
        std::copy_n(rows.list.ids.begin(), next.commands, next.lines.begin());
        next.icons = rows.list.commands;
        break;
    case Kind::Status:
        next.layout = Layout::Status;
        if (rows.cursor >= 0) next.actor = rows.list.ids[rows.cursor];
        break;
    case Kind::SwitchReserve: next.layout = Layout::Reserve; break;
    default: next.layout = Layout::List;
    }
    if (next.layout != Layout::Status && next.layout != Layout::Reserve && rows.cursor >= 0)
        action = {open.kind, rows.list.ids[rows.cursor], rows.list.summon_table};
    picker = next;
    return true;
}

// The Status page takes the menu panel away before it waits, and returns to this menu.
inline bool opening_status(const Picker& picker) {
    constexpr unsigned kStatus = 7;
    return picker.layout == Layout::Opening && picker.cursor >= 0 && picker.icons[picker.cursor] == kStatus;
}

inline std::string action_name(gba::GbaBus& bus, const Action& action) {
    switch (action.kind) {
    case Kind::Closed: return {};
    case Kind::Command: return companion_party::command_name(bus, action.id);
    case Kind::Item: return companion_party::item_name(action.id & random_weapons::kItemMask);
    case Kind::Summon:
        return companion_party::ability_name(bus, bus.read16(action.summon_table + action.id * list::kSummonRecordSize));
    default: return companion_party::ability_name(bus, action.id);
    }
}

inline void read_hero(gba::GbaBus& bus, unsigned id, Hero& hero) {
    const auto* game = party_window_fade::game;
    const auto record = game->hero_records + id * game->hero_record_size;
    hero.id = static_cast<int>(id);
    for (unsigned j = 0; j + 1 < hero.name.size(); ++j) {
        hero.name[j] = static_cast<char>(bus.read8(record + j));
        if (!hero.name[j]) break;
    }
    hero.stats = {bus.read16(record + game->hp_offset), bus.read16(record + 0x34),
                  static_cast<std::int16_t>(bus.read16(record + radial_psynergy::kPp)), bus.read16(record + 0x36)};
    hero.conditions = row_facts::conditions(bus, record);
}

// The formation the battle draws, which can be shorter than the party.
inline void read_heroes(gba::GbaBus& bus, std::uint32_t context, Snapshot& snapshot) {
    for (int i = 0; i < battle_retarget::kListMax && snapshot.hero_count < kFormation; ++i) {
        const unsigned id = bus.read16(context + battle_retarget::kPartyList + 2 * i);
        if (id == 0xFF) break;
        if (id >= radial_psynergy::kCasters) continue; // 0xFE is an empty place
        read_hero(bus, id, snapshot.heroes[snapshot.hero_count++]);
    }
}

// Status: its list's heroes (The Lost Age's reserve too), each tapped by its row.
inline void status_heroes(gba::GbaBus& bus, Snapshot& snapshot) {
    const auto& picker = snapshot.picker;
    for (const auto& row : picker.rows) {
        if (snapshot.hero_count == snapshot.heroes.size()) break;
        auto& hero = snapshot.heroes[snapshot.hero_count];
        read_hero(bus, row.id, hero);
        hero.target = static_cast<int>(snapshot.hero_count);
        if (picker.cursor == hero.target) hero.marks = Cursor;
        ++snapshot.hero_count;
    }
}

// The tap key and marks of each hero card in an ally pick, as the enemies have in theirs.
inline void mark_heroes(Snapshot& snapshot) {
    if (snapshot.picker.layout != Layout::AllyTarget) return;
    const auto& open = opening::current;
    const auto& preview = battle::preview;
    for (unsigned i = 0; i < snapshot.hero_count; ++i) {
        auto& hero = snapshot.heroes[i];
        const unsigned id = static_cast<unsigned>(hero.id);
        if (preview.group || (battle::candidates >> id & 1u)) hero.target = hero.id;
        if (open.cursor == hero.id) hero.marks |= Cursor;
        // Group healing marks the whole formation: underline only who would recover.
        const bool heals = preview.healing ? hero.stats[0] > 0 && hero.stats[0] < hero.stats[1] : true;
        if ((preview.group && !preview.healing) || ((preview.units >> id & 1u) && heals)) hero.marks |= Affected;
        if (open.aimed == hero.id || open.aimed == opening::kWholeGroup) hero.marks |= Aimed;
    }
}

inline std::uint32_t psynergy_text() {
    const auto* sheet = run_sheet::state.game;
    return sheet && sheet->psynergy ? sheet->psynergy->description_text : 0;
}

inline int psynergy_icon(gba::GbaBus& bus, unsigned ability) {
    const auto* game = radial_psynergy::game;
    if (!game || !ability || ability >= game->ability_count) return -1;
    const auto at = radial_psynergy::ability(ability) + radial_psynergy::kIconOffset;
    const unsigned icon = game->icon_halfword ? bus.read16(at) : bus.read8(at);
    return icon < game->icon_count ? static_cast<int>(icon) : 0; // as the games' icon routines do
}

// The open list's rows, with what the stock picker draws for each (facts.md T3.c2).
inline void read_rows(gba::GbaBus& bus, const companion_battle_art::Source& source, Picker& picker) {
    picker.rows.clear();
    picker.detail.clear();
    picker.classes = {-1, -1};
    const auto& open = list::current;
    const auto& list = open.list;
    picker.list_kind = list.kind;
    picker.summon_table = list.summon_table;
    const auto& facts = row_facts::facts;
    const bool known = facts.opening == open.opening && facts.kind == list.kind && facts.actor == list.actor;
    const auto* game = radial_psynergy::game;
    const auto descriptions = psynergy_text();
    const auto line = [](std::uint32_t base, unsigned id) { return base ? base + id : 0u; };
    for (unsigned i = 0; i < list.count; ++i) {
        Row row;
        row.id = list.ids[i];
        switch (list.kind) {
        case Kind::Psynergy: {
            const unsigned ability = row.id & 0x3fffu;
            row.text = line(descriptions, ability);
            row.icon = psynergy_icon(bus, ability);
            if (!game || ability >= game->ability_count || list.actor < 0) break;
            row.value = bus.read8(radial_psynergy::ability(ability) + radial_psynergy::kCostOffset);
            const auto pp = static_cast<std::int16_t>(bus.read16(radial_psynergy::record(list.actor) + radial_psynergy::kPp));
            if (row.value > pp) row.colour = Red;
            break;
        }
        case Kind::Item: {
            const unsigned item = row.id & random_weapons::kItemMask;
            const auto* sheet = run_sheet::state.game;
            const auto* equipment = sheet ? sheet->equipment : nullptr;
            row.value = static_cast<int>(random_weapons::item_count(row.id));
            if (row.id & random_weapons::kEquipped) row.flags |= Equipped;
            if (row.id & 0x400) row.flags |= Broken | Refused;
            const auto refusal = known && i < facts.rows ? facts.refusals[i] : row_facts::kUnknown;
            if (refusal != row_facts::kUnknown && refusal) row.flags |= Refused;
            if (refusal == 2) row.flags |= Unusable;
            // As the stock list: refused yellow, else broken red.
            if (row.flags & Refused) row.colour = (refusal != row_facts::kUnknown && refusal) ? Yellow : Red;
            if (equipment && item <= equipment->last_item) {
                if (source.item_icons)
                    row.icon = bus.read16(equipment->item_table + item * random_weapons::kRecordSize + 6);
                row.text = line(equipment->description_text, item);
            }
            if (refusal == 2 && source.item_unusable) row.text = source.item_unusable;
            break;
        }
        case Kind::Djinn: {
            const auto word = known && i < facts.rows ? facts.words[i] : 0;
            row.text = line(descriptions, row.id); // the name line's offset is the description's
            if (!known || i >= facts.rows) break;
            row.icon = static_cast<int>((word >> 8) & 0xfu);
            const unsigned turns = (word >> 17) & 0x1fu;
            if (turns) row.value = static_cast<int>(turns);
            if (turns) row.flags |= Recovering, row.colour = Yellow;
            else if (word & 0x10000u) row.flags |= Standby, row.colour = Red;
            else row.flags |= Set;
            if ((word & 0x10000u) && !turns && source.djinn_ready) row.text = source.djinn_ready;
            if (facts.queued[i]) {
                row.flags |= Queued;
                if (source.djinn_queued) row.text = source.djinn_queued;
            }
            break;
        }
        case Kind::Summon: {
            const auto record = list.summon_table + row.id * list::kSummonRecordSize;
            const unsigned ability = bus.read16(record);
            row.text = line(descriptions, ability);
            row.icon = psynergy_icon(bus, ability);
            for (unsigned e = 0; e < 4; ++e) {
                row.extra[e] = bus.read8(record + 4 + e);
                if (known && facts.counts[e] >= 0 && row.extra[e] > facts.counts[e]) row.colour = Red;
            }
            break;
        }
        case Kind::SwitchReserve: {
            const auto record = radial_psynergy::record(row.id);
            row.extra = {bus.read16(record + 0x38), bus.read16(record + 0x34),
                         static_cast<std::int16_t>(bus.read16(record + radial_psynergy::kPp)), bus.read16(record + 0x36)};
            break;
        }
        default: break;
        }
        picker.rows.push_back(row);
    }
    if (list.kind == Kind::Summon && known) picker.detail.assign(facts.counts.begin(), facts.counts.end());
    const auto& compared = row_facts::comparison;
    if (list.kind == Kind::Djinn && known && open.cursor >= 0 && unsigned(open.cursor) < facts.rows &&
        !facts.queued[open.cursor] && compared.valid && compared.opening == open.opening &&
        compared.actor == list.actor && compared.word == facts.words[open.cursor] &&
        compared.epoch == g_runtime_state_epoch) {
        picker.classes = compared.classes;
        picker.detail.push_back(open.cursor);
        picker.detail.insert(picker.detail.end(), compared.before.begin(), compared.before.end());
        picker.detail.insert(picker.detail.end(), compared.after.begin(), compared.after.end());
    }
}

// The Status list's heroes as rows, and the cursor hero's page as the stock page draws it
// (facts.md T3.c1). The Lost Age's A pages, Psynergy, Djinn and Items, follow in the same words.
inline void read_status(gba::GbaBus& bus, const companion_battle_art::Source& source, Picker& picker) {
    picker.rows.clear();
    picker.detail.clear();
    const auto& open = list::current;
    picker.list_kind = open.list.kind;
    for (unsigned i = 0; i < open.list.count; ++i) {
        Row row;
        row.id = open.list.ids[i];
        picker.rows.push_back(row);
    }
    if (picker.actor < 0) return;
    const auto record = radial_psynergy::record(static_cast<unsigned>(picker.actor));
    auto& words = picker.detail;
    words = {source.class_names ? int(bus.read8(record + 0x129)) : -1, bus.read8(record + 0x0f),
             static_cast<int>(bus.read32(record + 0x124)), bus.read16(record + 0x3c), bus.read16(record + 0x3e),
             bus.read16(record + 0x40), bus.read8(record + 0x42)};
    // The Djinn row is drawn when 0x08077290(-1) / 0x080AD250 is nonzero: it sums the
    // Djinn totals (+0x118..) over the party.
    const auto* game = party_window_fade::game;
    const unsigned joined = bus.read8(game->joined);
    unsigned party_djinn = 0;
    for (unsigned id = 0; id < radial_psynergy::kCasters; ++id)
        for (unsigned e = 0; (joined >> id & 1u) && e < 4; ++e) party_djinn += bus.read8(radial_psynergy::record(id) + 0x118 + e);
    const auto& levels = row_facts::levels;
    const bool known = levels.opening == open.opening && levels.hero == picker.actor && levels.epoch == g_runtime_state_epoch;
    for (unsigned e = 0; e < 4; ++e)
        words.insert(words.end(), {known ? levels.values[e] : -1,
                                   static_cast<std::int16_t>(bus.read16(record + 0x48 + 4 * e)),
                                   static_cast<std::int16_t>(bus.read16(record + 0x4a + 4 * e)),
                                   party_djinn ? int(bus.read8(record + 0x11c + e)) : -1,
                                   party_djinn ? int(bus.read8(record + 0x118 + e)) : -1});
    if (!source.pages) {
        words.insert(words.end(), {-1, -1, -1});
        return;
    }
    std::vector<int> psynergy, djinn, items;
    companion_party::Status status;
    companion_party::read_psynergy(bus, record, status);
    const auto* abilities = radial_psynergy::game;
    for (const unsigned id : status.psynergy) {
        if (!id) break;
        const int cost = id < abilities->ability_count ? bus.read8(radial_psynergy::ability(id) + radial_psynergy::kCostOffset) : -1;
        psynergy.insert(psynergy.end(), {int(id), psynergy_icon(bus, id), cost});
    }
    if (save_editor::state.game) {
        namespace djinn_record = companion_party::djinn;
        const auto recovery = djinn_record::recovering(bus);
        for (unsigned e = 0; e < djinn_record::kElements; ++e) {
            const auto group = djinn_record::read(bus, record, e, recovery);
            for (auto bits = group.owned; bits; bits &= bits - 1) {
                const unsigned index = std::countr_zero(bits), bit = 1u << index;
                const int state = group.recovering & bit ? DjinniRecovering : group.set & bit ? DjinniSet : DjinniStandby;
                djinn.insert(djinn.end(), {int(e * djinn_record::kNameStride + index), state});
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
        const int flags = (word & random_weapons::kEquipped ? Equipped : 0) | (word & 0x400 ? Broken : 0);
        items.insert(items.end(), {int(word), icon, int(random_weapons::item_count(word)), flags});
    }
    words.insert(words.end(), {int(psynergy.size() / 3), int(djinn.size() / 2), int(items.size() / 4)});
    words.insert(words.end(), psynergy.begin(), psynergy.end());
    words.insert(words.end(), djinn.begin(), djinn.end());
    words.insert(words.end(), items.begin(), items.end());
}

// The class name, labels and names that go with the Status words.
inline void status_names(gba::GbaBus& bus, const companion_battle_art::Source& source, const std::vector<int>& words,
                         std::vector<std::string>& names) {
    if (words.size() < kStatusWords) return;
    names.push_back(words[0] >= 0 ? companion_party::recovery_description(bus, source.class_names, words[0]) : "");
    for (const unsigned label : kStatusLabels)
        names.push_back(source.status_labels ? companion_party::recovery_description(bus, source.status_labels, label)
                                             : std::string());
    const int psynergy = std::max(0, words[kStatusWords - 3]), djinn = std::max(0, words[kStatusWords - 2]),
              items = std::max(0, words[kStatusWords - 1]);
    if (words.size() < kStatusWords + 3u * psynergy + 2u * djinn + 4u * items) return;
    auto at = words.begin() + kStatusWords;
    for (int i = 0; i < psynergy; ++i, at += 3) names.push_back(companion_party::ability_name(bus, *at));
    for (int i = 0; i < djinn; ++i, at += 2) names.push_back(companion_party::ability_name(bus, 300 + *at));
    for (int i = 0; i < items; ++i, at += 4) names.push_back(companion_party::item_name(*at & random_weapons::kItemMask));
}

inline std::string row_name(gba::GbaBus& bus, const Picker& picker, const Row& row) {
    switch (picker.list_kind) {
    case Kind::Psynergy: return companion_party::ability_name(bus, row.id & 0x3fffu);
    case Kind::Item: return companion_party::item_name(row.id & random_weapons::kItemMask);
    case Kind::Djinn: return companion_party::ability_name(bus, row.id);
    case Kind::Summon:
        return companion_party::ability_name(bus, bus.read16(picker.summon_table + row.id * list::kSummonRecordSize));
    case Kind::SwitchReserve: {
        std::string name;
        const auto record = radial_psynergy::record(row.id);
        for (unsigned j = 0; j < 15; ++j) {
            const char c = static_cast<char>(bus.read8(record + j));
            if (!c) break;
            name += c;
        }
        return tracker_text::utf8(name.c_str());
    }
    default: return {};
    }
}

inline bool send(gba::GbaBus& bus, const Snapshot& now, const companion_battle_art::Source& source) {
    const auto& picker = now.picker;
    CompanionBattleRows commands, enemies, heroes, rows, detail;
    std::vector<std::string> texts;
    for (unsigned i = 0; i < picker.commands; ++i) {
        commands.names.push_back(companion_party::command_name(bus, picker.lines[i]));
        commands.values.push_back(picker.icons[i]);
    }
    // Per enemy: the target a touch asks for, the marks, HP and maximum (-1 when hidden).
    for (unsigned i = 0; i < now.enemy_count; ++i) {
        const auto& enemy = now.enemies[i];
        enemies.names.push_back(tracker_text::utf8(enemy.name.data()));
        enemies.values.insert(enemies.values.end(), {picker.targets[i], picker.marks[i], enemy.current, enemy.maximum});
        enemies.values.insert(enemies.values.end(), now.enemy_conditions[i].begin(), now.enemy_conditions[i].end());
    }
    // Per hero: the character, HP, maximum, PP, maximum, tap key, marks, conditions.
    for (unsigned i = 0; i < now.hero_count; ++i) {
        const auto& hero = now.heroes[i];
        heroes.names.push_back(tracker_text::utf8(hero.name.data()));
        heroes.values.insert(heroes.values.end(),
            {hero.id, hero.stats[0], hero.stats[1], hero.stats[2], hero.stats[3], hero.target, hero.marks});
        heroes.values.insert(heroes.values.end(), hero.conditions.begin(), hero.conditions.end());
    }
    for (const auto& row : picker.rows) {
        if (picker.layout == Layout::Status) break; // its rows are the heroes
        rows.names.push_back(row_name(bus, picker, row));
        texts.push_back(companion_party::recovery_description(bus, row.text, 0));
        rows.values.insert(rows.values.end(), {int(row.id), row.icon, row.value, row.colour, int(row.flags)});
        rows.values.insert(rows.values.end(), row.extra.begin(), row.extra.end());
    }
    detail.values = picker.detail;
    for (const int id : picker.classes)
        if (id >= 0) detail.names.push_back(companion_party::recovery_description(bus, source.class_names, id));
    if (picker.layout == Layout::Status) status_names(bus, source, picker.detail, detail.names);
    const bool list = picker.layout == Layout::List;
    // Reserve: the action is the outgoing hero's name.
    const bool reserve = picker.layout == Layout::Reserve && picker.actor >= 0;
    Row outgoing;
    outgoing.id = reserve ? static_cast<unsigned>(picker.actor) : 0u;
    return android_set_battle_panel({int(now.active ? picker.layout : Layout::Closed), now.opening, now.message,
                                     picker.back, picker.actor, picker.cursor, picker.aimed,
                                     list ? int(picker.list_kind) : 0},
                                    reserve ? row_name(bus, picker, outgoing) : action_name(bus, picker.action),
                                    commands, enemies, heroes, rows, texts, detail);
}

// At VBlank, after the snapshots the panel's older pages show.
inline void sample(gba::GbaBus& bus, std::uint32_t context_slot, std::uint32_t enemy_slot,
                   const companion_battle_art::Source& source) {
    if (companion_party::djinn::moving) return; // a Djinn comparison holds a toggled record
    const unsigned view = android_companion_view();
    if (!view || !party_window_fade::game || !radial_psynergy::game || !list::menus_read(view)) return;
    companion_battle_art::publish(bus, source);
    row_facts::item_refusal = source.item_refusal; // for the frame hook
    row_facts::element_level = source.element_level;
    list::status_labels = source.status_labels != 0; // else Status stays the stock page
    static Picker picker;
    static Action action;
    static Snapshot last;
    static unsigned read = 0, shown = 0;
    static unsigned long long epoch = 0;
    static int owner = 0; // the opening the hero and action were last read in
    if (read != view || epoch != g_runtime_state_epoch) {
        // The game runs on without the panel. Only the opening still open since
        // the last read keeps its hero and action.
        const auto& open = opening::current;
        const bool same = owner && epoch == g_runtime_state_epoch && open.epoch == epoch && open.id == owner;
        const int actor = same ? picker.actor : -1;
        if (!same) action = {};
        picker = {};
        picker.actor = actor;
    }
    owner = 0;
    read = view;
    epoch = g_runtime_state_epoch;

    const bool held = battle_clear_top::hold(bus.read16(0x04000000u), bus.read16(0x04000008u), bus.vram_ptr()).choosing;
    const auto now = battle::read(bus, context_slot, enemy_slot);
    Snapshot snapshot;
    snapshot.active = now.active;
    if (now.active) {
        const auto& open = opening::current;
        // A state loaded inside a frame wait reaches VBlank before the hook that drops the old opening.
        const bool live = open.epoch == g_runtime_state_epoch;
        snapshot.opening = live ? open.id : 0;
        snapshot.message = live && open.kind == Kind::Message;
        if (snapshot.opening && !snapshot.message) {
            if (!read_picker(now, picker, action)) snapshot.opening = 0; // the rows on screen are not its own
            else if (picker.layout == Layout::List || picker.layout == Layout::Reserve) read_rows(bus, source, picker);
            else if (picker.layout == Layout::Status) read_status(bus, source, picker);
            owner = snapshot.opening;
        } else if (snapshot.message || (list::stock.view == view && list::stock.epoch == g_runtime_state_epoch) ||
                   (!held && !opening_status(picker))) {
            picker = {};
        }
        snapshot.picker = picker;
        snapshot.enemies = now.enemies;
        snapshot.enemy_count = now.count;
        const auto base = bus.read32(enemy_slot);
        for (unsigned i = 0; i < now.count; ++i) {
            const auto unit = now.enemies[i].unit;
            snapshot.enemy_conditions[i].fill(-1);
            if (unit && battle::battle_block(base, battle::kSlots * battle::hp::kUnitStride))
                snapshot.enemy_conditions[i] =
                    row_facts::conditions(bus, base + (unit - battle::hp::kFirstEnemy) * battle::hp::kUnitStride);
        }
        for (auto& enemy : snapshot.enemies) enemy.unit = enemy.target = 0; // the picker has them
        if (picker.layout == Layout::Status) status_heroes(bus, snapshot);
        else read_heroes(bus, bus.read32(context_slot), snapshot);
        mark_heroes(snapshot);
    } else {
        picker = {};
        action = {};
    }
    if (snapshot == last && shown == view) return;
    if (send(bus, snapshot, source)) {
        last = snapshot;
        shown = view;
    }
}

} // namespace gsr::companion_battle_panel
