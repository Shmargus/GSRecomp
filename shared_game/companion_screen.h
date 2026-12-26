// The second screen's game half (engine companion_bridge.h): what a second
// touch display shows of the loaded file, one copy for both games.
//
//   - The party in order: name, class, level, HP/PP, Djinn set per element,
//     items, and the battle sprite's first frame as a picture.
//   - Every Djinni held: name, element, who holds it, set or on standby.
//   - The party's field Psynergy (radial_psynergy.h's list) and, where the
//     games' own menu routines can be used (field_use.h), its healing
//     Psynergy and which items can be used outside battle.
//   - Coins, and whether the player has control in the field: taps wait for
//     that, as the L/R shortcuts do.
//
// Runs on the emulation thread on entry to the game's frame routine, right
// after save_editor.h, where calling the game is safe. Does nothing unless a
// second screen is showing. A tapped field Psynergy is cast by the radial
// menu's next field poll (radial_psynergy::request_external_cast); heals and
// items run here through field_use.h.
//
// Character record (0x14C bytes, both games), beyond save_editor.h's fields:
//   +0x34 max HP  +0x36 max PP  +0x38 HP  +0x3A PP  (enemy_hp_bar, radial)
//   +0x108 Djinn set, u32 per element (the Djinn screen's totals OR both)
//   +0x129 class                                    (save_files_picker)
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "companion_bridge.h"
#include "djinn_tracker.h"
#include "field_use.h"
#include "gs_text_encode.h"
#include "kana_text.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "run_sheet.h"
#include "runtime_bus_bridge.h"
#include "save_editor.h"

namespace gsr::companion_screen {

namespace cp = gbarecomp::companion;
namespace rp = radial_psynergy;
using gbarecomp::ui_text;

constexpr std::uint32_t kMaxHp = 0x34u, kMaxPp = 0x36u, kHp = 0x38u, kDjinnSet = 0x108u, kClass = 0x129u;
constexpr unsigned kElements = save_editor::kElements;
// The screen asks ten times a second: once every six frames.
constexpr unsigned kEvery = 6;
// A tap is taken at the next frame. One that waited longer (the game was
// paused) is dropped. A chosen wait, not a game timing.
constexpr std::int64_t kTapLifeMs = 400;

struct Spell {
    unsigned id = 0, cost = 0;
    std::string name;
    bool heal = false;
};

struct State {
    std::span<const int> hero_sprites;  // battle sprite per hero id, -1 none
    unsigned tick = 0;
    std::map<unsigned, std::string> class_names;
    // Rebuilt only when the party or what it has learned changes.
    std::vector<std::uint16_t> learned;
    std::vector<Spell> spells;
};
inline State state;

// After save_editor, run_sheet, radial_psynergy and djinn_tracker: their
// tables say where everything is.
inline void install(std::span<const int> hero_sprites) { state.hero_sprites = hero_sprites; }

// --- names --------------------------------------------------------------------
inline std::string hero_name(gba::GbaBus& b, unsigned id) {
    return run_sheet::hero_name(b, *run_sheet::state.game, id);
}
inline std::string spell_name(gba::GbaBus& b, unsigned id) { return rom_utf8(rp::name_of(b, id)); }
// The save editor's lists, which this same thread fills.
inline std::string item_name(unsigned id) {
    const auto& names = save_editor::state.names;
    const auto at = std::lower_bound(names.begin(), names.end(), id,
                                     [](const auto& entry, unsigned want) { return entry.first < want; });
    return at != names.end() && at->first == id ? at->second : "#" + std::to_string(id);
}
inline const std::string& class_name(gba::GbaBus& b, unsigned id) {
    const auto [at, added] = state.class_names.try_emplace(id);
    if (added && b.rom_ptr()) {
        const random_weapons::Game& ig = *save_editor::state.game->items;
        mods::TextEncoder text({b.rom_ptr(), b.rom_size()}, ig.text_table, ig.tree_table);
        std::string raw;
        if (text.decode(run_sheet::state.game->class_name_text + id, &raw)) at->second = rom_utf8(raw);
    }
    return at->second;
}

// --- pictures -----------------------------------------------------------------
inline void publish_hero(gba::GbaBus& b, unsigned id) {
    const std::string key = "hero:" + std::to_string(id);
    if (id >= state.hero_sprites.size() || state.hero_sprites[id] < 0 || !djinn_tracker::game ||
        cp::has_picture(key))
        return;
    djinn_tracker::Picture pic;
    if (djinn_tracker::decode(b.rom_ptr(), b.rom_size(), *djinn_tracker::game,
                              static_cast<unsigned>(state.hero_sprites[id]), pic))
        cp::publish_picture(key, pic.width, pic.height, pic.pixels);
}

inline void publish_icon(gba::GbaBus& b, const rp::Entry& entry) {
    std::vector<std::uint32_t> argb;
    for (const std::uint8_t index : entry.pixels) {
        const unsigned c = b.read16(rp::game->icon_palette + index * 2u);
        const auto channel = [&](unsigned shift) { return (c >> shift & 31u) << 3 | (c >> shift & 31u) >> 2; };
        argb.push_back(index ? 0xFF000000u | channel(0) << 16 | channel(5) << 8 | channel(10) : 0u);
    }
    cp::publish_picture("psy:" + std::to_string(entry.id), 16, 16, argb);
}

// --- Psynergy -----------------------------------------------------------------
inline void refresh_spells(gba::GbaBus& b, const std::vector<unsigned>& party) {
    std::vector<std::uint16_t> learned;
    for (const unsigned who : party) {
        learned.push_back(static_cast<std::uint16_t>(who));
        for (unsigned i = 0; i < rp::kAbilitySlots; ++i)
            learned.push_back(b.read16(rp::record(who) + rp::kAbilities + i * 4u) & rp::kIdMask);
    }
    if (learned == state.learned) return;
    state.learned = std::move(learned);
    state.spells.clear();
    const auto add = [&](const std::vector<unsigned>& ids, bool heal) {
        for (const unsigned id : ids) {
            const rp::Entry entry = rp::entry(b, id);
            publish_icon(b, entry);
            state.spells.push_back({id, entry.cost, rom_utf8(entry.name), heal});
        }
    };
    add(rp::castable(b), false);
    if (field_use::ready(b))
        add(rp::learned(b, [&](unsigned id) { return field_use::field_heal(b, id); }), true);
}

// Who casts a heal: a member standing who knows it and has the most PP, when
// that is enough. -1 when nobody can.
inline int heal_caster(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned id) {
    int best = -1;
    unsigned best_pp = 0;
    for (const unsigned who : party) {
        const unsigned pp = b.read16(rp::record(who) + rp::kPp);
        if (b.read16(rp::record(who) + kHp) == 0u || pp < field_use::cost(b, id) || !rp::knows(b, who, id)) continue;
        if (best < 0 || pp > best_pp) { best = static_cast<int>(who); best_pp = pp; }
    }
    return best;
}

inline bool can_cast(gba::GbaBus& b, const std::vector<unsigned>& party, const Spell& spell) {
    if (spell.heal) return heal_caster(b, party, spell.id) >= 0;
    const int who = rp::caster(b, spell.id);
    return who >= 0 && b.read16(rp::record(static_cast<unsigned>(who)) + rp::kPp) >= spell.cost;
}

// --- taps -----------------------------------------------------------------------
// Runs `act(target)` and reports how it went: "Cure - Garet: +13 HP (Mia)".
template <class Act>
void act_and_report(gba::GbaBus& b, const std::string& what, unsigned target, const std::string& by, Act act) {
    const bool all = target == field_use::kAllTargets;
    const auto stat = [&](std::uint32_t at) { return all ? 0 : int(b.read16(rp::record(target) + at)); };
    const int hp = stat(kHp), pp = stat(rp::kPp);
    const field_use::Outcome o = act(target);
    const std::string head = all ? what : what + " - " + hero_name(b, target);
    if (!o.did) {
        cp::report(false, head + ": " + ui_text(o.reason == field_use::kTargetDown ? "Downed."
                                                : o.reason == field_use::kHpFull   ? "HP is already full."
                                                : o.reason == field_use::kPpFull   ? "PP is already full."
                                                                                   : "No effect."));
        return;
    }
    std::string gain;
    if (const int more = stat(kHp) - hp; !all && hp == 0 && more > 0) gain = std::string(": ") + ui_text("Revived.");
    else if (more > 0) gain = ": +" + std::to_string(more) + " " + ui_text("HP");
    else if (const int more_pp = stat(rp::kPp) - pp; more_pp > 0)
        gain = ": +" + std::to_string(more_pp) + " " + ui_text("PP");
    cp::report(true, head + gain + (by.empty() ? "" : " (" + by + ")"));
}

// The target a tap named: a party member, or everyone when the effect is for
// the whole party. False for anyone else.
inline bool pick_target(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned ability, unsigned& target) {
    if (field_use::whole_party(b, ability)) { target = field_use::kAllTargets; return true; }
    return std::find(party.begin(), party.end(), target) != party.end();
}

inline void heal(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned arg) {
    const unsigned id = arg & 0xFFFFu;
    unsigned target = arg >> 16;
    if (!field_use::field_heal(b, id) || !pick_target(b, party, id, target)) return;
    const int caster = heal_caster(b, party, id);
    if (caster < 0) { cp::report(false, spell_name(b, id) + ": " + ui_text("Nobody has enough PP.")); return; }
    const auto by = static_cast<unsigned>(caster);
    act_and_report(b, spell_name(b, id), target, hero_name(b, by),
                   [&](unsigned to) { return field_use::cast(b, party, id, by, to); });
}

inline void use_item(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned arg) {
    const unsigned slot = arg & 0xFu, user = arg >> 4 & 0xFu, shown = arg >> 12 & random_weapons::kItemMask;
    unsigned target = arg >> 8 & 0xFu;
    if (slot >= random_weapons::kItemSlots || std::find(party.begin(), party.end(), user) == party.end()) return;
    const unsigned item =
        b.read16(rp::record(user) + random_weapons::kItems + slot * 2u) & random_weapons::kItemMask;
    if (item != shown) { cp::report(false, ui_text("That item moved. Try again.")); return; }
    const unsigned ability = field_use::item_use(b, item);
    if (!ability || !pick_target(b, party, ability, target)) return;
    act_and_report(b, item_name(item), target, {},
                   [&](unsigned to) { return field_use::use(b, party, slot, user, to, ability); });
}

inline void take_taps(gba::GbaBus& b, const std::vector<unsigned>& party) {
    const std::int64_t now = cp::now_ms();
    for (const cp::GameAction& tap : cp::take_game_actions()) {
        const auto arg = static_cast<unsigned>(tap.arg);
        if (now - tap.at_ms > kTapLifeMs) continue;
        if (!rp::field_ready()) cp::report(false, ui_text("Wait until you can walk around."));
        else if (tap.kind == cp::kCast) rp::request_external_cast(arg);
        else if (!field_use::ready(b)) continue;
        else if (tap.kind == cp::kHeal) heal(b, party, arg);
        else if (tap.kind == cp::kUseItem) use_item(b, party, arg);
    }
}

// --- the snapshot ---------------------------------------------------------------
// Just enough JSON for CompanionView.java. A list or object is written as
// its members, each followed by a comma; close() drops the last one.
struct Json {
    std::string out;
    void key(const char* name) { if (*name) { out += '"'; out += name; out += "\":"; } }
    void number(const char* name, std::uint32_t v) { key(name); out += std::to_string(v) + ','; }
    void flag(const char* name, bool v) { key(name); out += v ? "true," : "false,"; }
    void string(const char* name, const std::string& v) { key(name); cp::append_string(out, v); out += ','; }
    void open(const char* name, char bracket) { key(name); out += bracket; }
    void close(char bracket) {
        if (out.back() == ',') out.pop_back();
        out += bracket;
        out += ',';
    }
};

inline void write_hero(Json& j, gba::GbaBus& b, unsigned id) {
    const save_editor::Game& g = *save_editor::state.game;
    const std::uint32_t rec = rp::record(id);
    j.open("", '{');
    j.number("id", id);
    j.string("n", hero_name(b, id));
    j.string("cls", class_name(b, b.read8(rec + kClass)));
    j.number("lv", b.read8(rec + g.level_offset));
    j.number("hp", b.read16(rec + kHp));
    j.number("mhp", b.read16(rec + kMaxHp));
    j.number("pp", b.read16(rec + rp::kPp));
    j.number("mpp", b.read16(rec + kMaxPp));
    j.open("items", '[');
    for (unsigned slot = 0; slot < random_weapons::kItemSlots; ++slot) {
        const std::uint16_t word = b.read16(rec + random_weapons::kItems + slot * 2u);
        const unsigned item = word & random_weapons::kItemMask;
        if (!item) continue;
        const unsigned use = field_use::ready(b) ? field_use::item_use(b, item) : 0u;
        j.open("", '{');
        j.number("s", slot);
        j.number("id", item);
        j.string("n", item_name(item));
        j.number("c", save_editor::count_of(word));
        j.flag("eq", word & random_weapons::kEquipped);
        j.flag("use", use != 0u);
        j.flag("all", use && field_use::whole_party(b, use));
        j.close('}');
    }
    j.close(']');
    j.close('}');
}

inline void write_djinn(Json& j, gba::GbaBus& b, const std::vector<unsigned>& party) {
    const save_editor::Game& g = *save_editor::state.game;
    for (unsigned e = 0; e < kElements; ++e)
        for (unsigned i = 0; i < g.djinn_per_element; ++i)
            for (const unsigned id : party) {
                const std::uint32_t rec = rp::record(id) + e * 4u;
                if (!(b.read32(rec + g.djinn_owned) >> i & 1u)) continue;
                j.open("", '{');
                j.number("e", e);
                j.string("n", save_editor::state.djinn_names[e * g.djinn_per_element + i]);
                j.number("by", id);
                j.flag("set", b.read32(rec + kDjinnSet) >> i & 1u);
                j.close('}');
                break;
            }
}

// Emulation thread, on entry to the frame routine.
inline void frame() {
    gba::GbaBus* bus = gbarecomp::active_bus();
    if (!cp::showing() || !bus || !bus->rom_ptr() || !rp::game || save_editor::state.djinn_names.empty()) return;
    gba::GbaBus& b = *bus;
    const std::vector<unsigned> party = rp::party(b);
    take_taps(b, party);
    if (++state.tick % kEvery) return;
    if (party.empty()) { cp::publish_game("null"); return; }  // no file loaded yet
    refresh_spells(b, party);

    Json j;
    j.open("", '{');
    j.number("coins", b.read32(save_editor::state.game->coins));
    j.flag("field", rp::field_ready());
    j.open("party", '[');
    for (const unsigned id : party) {
        publish_hero(b, id);
        write_hero(j, b, id);
    }
    j.close(']');
    j.open("djinn", '[');
    write_djinn(j, b, party);
    j.close(']');
    j.open("psy", '[');
    for (const Spell& spell : state.spells) {
        j.open("", '{');
        j.number("id", spell.id);
        j.string("n", spell.name);
        j.number("pp", spell.cost);
        j.flag("ok", can_cast(b, party, spell));
        j.flag("heal", spell.heal);
        j.flag("all", spell.heal && field_use::whole_party(b, spell.id));
        j.close('}');
    }
    j.close(']');
    j.close('}');
    j.out.pop_back();  // the comma after the whole
    cp::publish_game(std::move(j.out));
}

}  // namespace gsr::companion_screen
