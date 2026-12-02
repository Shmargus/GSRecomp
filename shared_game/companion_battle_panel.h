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
using opening::Kind;

// Shared with CompanionBattlePanel.java.
enum class Layout { Closed, Round, Opening, Command, List, EnemyTarget, Party };
enum EnemyMark { Cursor = 1, Affected = 2, Aimed = 4 };

// The row last highlighted before a target pick, for the name of the action.
struct Action {
    Kind kind = Kind::Closed;
    unsigned id = 0;
    std::uint32_t summon_table = 0;
    bool operator==(const Action&) const = default;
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
    bool operator==(const Picker&) const = default;
};

struct Hero {
    std::array<char, 13> name{};
    int id = -1;
    std::array<int, 4> stats{}; // HP, maximum HP, PP, maximum PP
    bool poisoned = false;
    bool operator==(const Hero&) const = default;
};

struct Snapshot {
    bool active = false, message = false;
    int opening = 0;
    Picker picker;
    std::array<battle::Enemy, battle_retarget::kListMax> enemies{};
    unsigned enemy_count = 0, hero_count = 0;
    std::array<Hero, 4> heroes{};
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
        next.layout = open.cursor < battle::hp::kPartyUnits ? Layout::Party : Layout::EnemyTarget;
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
    case Kind::SwitchReserve: next.layout = Layout::Party; break;
    default: next.layout = Layout::List;
    }
    if (next.layout != Layout::Party && rows.cursor >= 0)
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

// The formation the battle draws, which can be shorter than the party.
inline void read_heroes(gba::GbaBus& bus, std::uint32_t context, Snapshot& snapshot) {
    const auto* game = party_window_fade::game;
    for (int i = 0; i < battle_retarget::kListMax && snapshot.hero_count < snapshot.heroes.size(); ++i) {
        const unsigned id = bus.read16(context + battle_retarget::kPartyList + 2 * i);
        if (id == 0xFF) break;
        if (id >= radial_psynergy::kCasters) continue; // 0xFE is an empty place
        const auto record = game->hero_records + id * game->hero_record_size;
        auto& hero = snapshot.heroes[snapshot.hero_count++];
        hero.id = static_cast<int>(id);
        for (unsigned j = 0; j + 1 < hero.name.size(); ++j) {
            hero.name[j] = static_cast<char>(bus.read8(record + j));
            if (!hero.name[j]) break;
        }
        hero.stats = {bus.read16(record + game->hp_offset), bus.read16(record + 0x34),
                      static_cast<std::int16_t>(bus.read16(record + radial_psynergy::kPp)), bus.read16(record + 0x36)};
        hero.poisoned = bus.read8(record + companion_party::kPoisonOffset) != 0;
    }
}

inline bool send(gba::GbaBus& bus, const Snapshot& now) {
    const auto& picker = now.picker;
    CompanionBattleRows commands, enemies, heroes;
    for (unsigned i = 0; i < picker.commands; ++i) {
        commands.names.push_back(companion_party::command_name(bus, picker.lines[i]));
        commands.values.push_back(picker.icons[i]);
    }
    // Per enemy: the target a touch asks for, the marks, HP and maximum (-1 when hidden).
    for (unsigned i = 0; i < now.enemy_count; ++i) {
        const auto& enemy = now.enemies[i];
        enemies.names.push_back(tracker_text::utf8(enemy.name.data()));
        enemies.values.insert(enemies.values.end(), {picker.targets[i], picker.marks[i], enemy.current, enemy.maximum});
    }
    // Per hero: the character, HP, maximum, PP, maximum, whether poisoned.
    for (unsigned i = 0; i < now.hero_count; ++i) {
        const auto& hero = now.heroes[i];
        heroes.names.push_back(tracker_text::utf8(hero.name.data()));
        heroes.values.insert(heroes.values.end(),
            {hero.id, hero.stats[0], hero.stats[1], hero.stats[2], hero.stats[3], hero.poisoned});
    }
    return android_set_battle_panel({int(now.active ? picker.layout : Layout::Closed), now.opening, now.message,
                                     picker.back, picker.actor, picker.cursor, picker.aimed},
                                    action_name(bus, picker.action), commands, enemies, heroes);
}

// At VBlank, after the snapshots the panel's older pages show.
inline void sample(gba::GbaBus& bus, std::uint32_t context_slot, std::uint32_t enemy_slot,
                   const companion_battle_art::Source& source) {
    const unsigned view = android_companion_view();
    if (!view || !party_window_fade::game || !radial_psynergy::game || !list::menus_read(view)) return;
    companion_battle_art::publish(bus, source);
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
            owner = snapshot.opening;
        } else if (snapshot.message || (list::stock.view == view && list::stock.epoch == g_runtime_state_epoch) ||
                   (!held && !opening_status(picker))) {
            picker = {};
        }
        snapshot.picker = picker;
        snapshot.enemies = now.enemies;
        snapshot.enemy_count = now.count;
        for (auto& enemy : snapshot.enemies) enemy.unit = enemy.target = 0; // the picker has them
        read_heroes(bus, bus.read32(context_slot), snapshot);
    } else {
        picker = {};
        action = {};
    }
    if (snapshot == last && shown == view) return;
    if (send(bus, snapshot)) {
        last = snapshot;
        shown = view;
    }
}

} // namespace gsr::companion_battle_panel
