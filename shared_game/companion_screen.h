// The companion screen's game half (engine companion_bridge.h): what the
// AYN Thor's bottom screen shows of the loaded file, one copy for both games.
//
//   - The party in order: name, class, level, HP/PP, Djinn set per element.
//   - Each hero's items: name, count, equipped.
//   - Every Djinni held: name, element, who holds it, set or on standby.
//   - The party's field Psynergy (radial_psynergy.h's list: icon, name, PP
//     cost, whether the best caster has the PP), tapped to cast.
//   - Coins, and whether the player has control in the field (casting
//     waits for that, as L/R shortcuts do).
//   - Each hero's picture: the battle sprite's first frame (64x64, colour
//     stream codec 0 in the field sprite records, OBJ colours), published
//     once as picture "hero:<id>".
//   - Healing Psynergy the party can cast outside battle, and which items
//     can be used there; a tap on a hero casts or uses it through the
//     games' own menu routines (field_use.h). Each outcome is reported back
//     as "fx" (a counter and a line of text).
//
// Read once every few frames on the emulation thread, on entry to the game's
// frame routine (as save_editor.h, where calling the game is safe), and
// published as JSON. A tap to cast reaches the radial menu's next field poll
// (radial_psynergy::external_cast), the game's own shortcut cast.
//
// Character record (0x14C bytes, both games, measured where noted):
//   +0x00 name (14 bytes)     +0x0F level           (save_editor)
//   +0x34 max HP  +0x36 max PP  +0x38 HP  +0x3A PP     (enemy_hp_bar, radial)
//   +0xD8 15 item halfwords: id | 0x200 equipped | (count - 1) << 11
//   +0xF8 Djinn held, u32 per element (djinn_tracker)
//   +0x108 Djinn set, u32 per element (the Djinn screen's totals OR both)
//   +0x129 class                                       (save_files_picker)
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "companion_bridge.h"
#include "field_use.h"
#include "gs_text_encode.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "run_sheet.h"
#include "runtime_bus_bridge.h"
#include "save_editor.h"

namespace gsr::companion_screen {

struct Game {
    const save_editor::Game* editor;  // records, names, coins, Djinn
    std::uint32_t class_name_text;     // class names: this + class
    const char* const* hero_names;     // when a record has no name yet
    unsigned hero_name_count;
    std::uint32_t sprite_records;      // field sprite records (20 bytes each)
    std::uint32_t obj_palette;         // the common OBJ colours
    const int* hero_sprites;           // battle sprite per hero id, -1 none
    unsigned hero_sprite_count;
    const field_use::Game* use;        // null: no heals or items here
};

constexpr std::uint32_t kMaxHp = 0x34u, kMaxPp = 0x36u, kHp = 0x38u, kPp = 0x3Au;
constexpr std::uint32_t kDjinnSet = 0x108u, kClass = 0x129u;
constexpr unsigned kElements = 4;
// Publish every few guest frames: often enough for HP bars in battle, rare
// enough to cost nothing.
constexpr unsigned kEvery = 6;
// A tap waits this long for the next field poll, then is dropped (so a tap
// during a battle never casts after it).
constexpr std::int64_t kTapLifeMs = 400;

struct State {
    const Game* game = nullptr;
    unsigned tick = 0;
    std::map<unsigned, std::string> item_names, class_names;
    std::vector<std::string> djinn_names;
    // The Psynergy list, rebuilt only when the party's abilities change.
    std::uint64_t psynergy_key = ~0ull;
    std::vector<radial_psynergy::Entry> psynergy;
    std::vector<radial_psynergy::Entry> heals;
    std::array<std::uint16_t, 16> palette{};
    unsigned pictures_done = 0;  // bit id: hero picture published (or none)
    unsigned fx_seq = 0;
    bool fx_ok = false;
    std::string fx_text;
};
inline State state;

inline void install(const Game& g) { state.game = &g; }

inline void append_string(std::string& out, const std::string& text) {
    out += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    out += '"';
}

inline std::string decoded(gba::GbaBus& b, std::uint32_t line) {
    const random_weapons::Game& ig = *state.game->editor->items;
    if (!b.rom_ptr()) return {};
    mods::TextEncoder text({b.rom_ptr(), b.rom_size()}, ig.text_table, ig.tree_table);
    std::string raw;
    if (!text.decode(line, &raw, 60)) return {};
    return run_sheet::clean(raw);
}

inline const std::string& item_name(gba::GbaBus& b, unsigned id) {
    auto it = state.item_names.find(id);
    if (it == state.item_names.end()) {
        std::string name = decoded(b, state.game->editor->items->item_name_text + id);
        if (name.empty()) name = "#" + std::to_string(id);
        it = state.item_names.emplace(id, std::move(name)).first;
    }
    return it->second;
}

inline const std::string& class_name(gba::GbaBus& b, unsigned id) {
    auto it = state.class_names.find(id);
    if (it == state.class_names.end())
        it = state.class_names.emplace(id, decoded(b, state.game->class_name_text + id)).first;
    return it->second;
}

inline std::string hero_name(gba::GbaBus& b, std::uint32_t record, unsigned id) {
    std::string name;
    for (std::uint32_t i = 0; i < 14u; ++i) {
        const std::uint8_t c = b.read8(record + i);
        if (c == 0) break;
        if (c < 0x20u) { name.clear(); break; }
        name += static_cast<char>(c);
    }
    if (!name.empty()) return run_sheet::clean(name);
    return id < state.game->hero_name_count ? state.game->hero_names[id] : std::to_string(id);
}

// --- pictures ---------------------------------------------------------------
// Frame 0 of a codec-0 field sprite: the colour stream itself (0 ends it,
// above 0xDF skips that many minus 0xDF clear pixels, else an OBJ colour).
inline bool sprite_picture(gba::GbaBus& b, unsigned sprite, int& w, int& h, std::vector<std::uint32_t>& argb) {
    const Game& g = *state.game;
    const std::uint32_t rec = g.sprite_records + sprite * 20u;
    w = b.read8(rec);
    h = b.read8(rec + 1u);
    const std::uint32_t frames = b.read32(rec + 0xCu);
    if (!w || !h || w > 128 || h > 128 || b.read8(rec + 0xAu) != 0u || (frames >> 24) != 0x08u) return false;
    std::uint32_t at = b.read32(frames);
    if ((at >> 24) != 0x08u) return false;
    argb.assign(static_cast<std::size_t>(w) * h, 0u);
    std::size_t p = 0;
    for (unsigned guard = 0; guard < 4u * argb.size() && p < argb.size(); ++guard) {
        const unsigned v = b.read8(at++);
        if (!v) break;
        if (v > 0xDFu) { p += v - 0xDFu; continue; }
        const unsigned c = b.read16(g.obj_palette + v * 2u) & 0x7FFFu;
        const unsigned r = c & 31u, gr = (c >> 5) & 31u, bl = (c >> 10) & 31u;
        argb[p++] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((gr << 3) | (gr >> 2)) << 8) |
                    ((bl << 3) | (bl >> 2));
    }
    return true;
}

inline void publish_pictures(gba::GbaBus& b, const std::vector<unsigned>& party) {
    const Game& g = *state.game;
    if (!b.rom_ptr() || !g.hero_sprites) return;
    for (const unsigned id : party) {
        if (id >= 8u || (state.pictures_done >> id) & 1u) continue;
        state.pictures_done |= 1u << id;
        if (id >= g.hero_sprite_count || g.hero_sprites[id] < 0) continue;
        int w = 0, h = 0;
        std::vector<std::uint32_t> argb;
        if (sprite_picture(b, static_cast<unsigned>(g.hero_sprites[id]), w, h, argb))
            gbarecomp::companion::publish_picture("hero:" + std::to_string(id), w, h, std::move(argb));
    }
}

// --- heals ---------------------------------------------------------------------
// The party's healing Psynergy for outside battle, each once, in id order.
inline std::vector<radial_psynergy::Entry> build_heals(gba::GbaBus& b) {
    std::vector<radial_psynergy::Entry> out;
    const radial_psynergy::Game* rg = radial_psynergy::game;
    if (!rg || !state.game->use || !field_use::ready(b)) return out;
    std::vector<unsigned> ids;
    for (const unsigned who : radial_psynergy::party(b))
        for (unsigned i = 0; i < radial_psynergy::kAbilitySlots; ++i) {
            const unsigned id = b.read16(radial_psynergy::record(who) + radial_psynergy::kAbilities + i * 4u) &
                                radial_psynergy::kIdMask;
            if (field_use::field_heal(b, id)) ids.push_back(id);
        }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    const unsigned icon_count = rg->icon_count_routine ? radial_psynergy::guest(rg->icon_count_routine)
                                                       : rg->icon_count;
    for (const unsigned id : ids) {
        radial_psynergy::Entry e;
        e.id = id;
        e.cost = field_use::cost(b, id);
        e.name = radial_psynergy::name_of(b, id);
        unsigned icon = rg->icon_halfword ? b.read16(radial_psynergy::ability(id) + radial_psynergy::kIconOffset)
                                          : b.read8(radial_psynergy::ability(id) + radial_psynergy::kIconOffset);
        if (icon >= icon_count) icon = 0;
        if (!radial_psynergy::decode_icon(b, b.read32(rg->icons + icon * 4u), e.pixels)) e.pixels.fill(0);
        out.push_back(std::move(e));
    }
    return out;
}

// Who casts `id`: a member standing who knows it and has the PP, the most
// PP first. -1 when nobody can.
inline int heal_caster(gba::GbaBus& b, unsigned id) {
    const unsigned need = field_use::cost(b, id);
    int best = -1;
    unsigned best_pp = 0;
    for (const unsigned who : radial_psynergy::party(b)) {
        if (!radial_psynergy::knows(b, who, id)) continue;
        const std::uint32_t rec = radial_psynergy::record(who);
        const unsigned pp = b.read16(rec + kPp);
        if (b.read16(rec + kHp) == 0u || pp < need) continue;
        if (best < 0 || pp > best_pp) { best = static_cast<int>(who); best_pp = pp; }
    }
    return best;
}

// The Psynergy list again when the party's learned abilities change.
inline void refresh_psynergy(gba::GbaBus& b) {
    const radial_psynergy::Game* rg = radial_psynergy::game;
    if (!rg) return;
    std::uint64_t key = 1469598103934665603ull;
    const auto mix = [&](std::uint64_t v) { key = (key ^ v) * 1099511628211ull; };
    for (const unsigned who : radial_psynergy::party(b)) {
        mix(who + 1);
        for (unsigned i = 0; i < radial_psynergy::kAbilitySlots; ++i)
            mix(b.read16(radial_psynergy::record(who) + radial_psynergy::kAbilities + i * 4u) &
                radial_psynergy::kIdMask);
    }
    if (key == state.psynergy_key) return;
    state.psynergy_key = key;
    state.psynergy = radial_psynergy::build(b);
    state.heals = build_heals(b);
    for (int i = 0; i < 16; ++i) state.palette[i] = b.read16(rg->icon_palette + i * 2u);
}

inline void append_psynergy(std::string& out, gba::GbaBus& b) {
    out += "\"pal\":[";
    for (int i = 0; i < 16; ++i) {
        if (i) out += ',';
        out += std::to_string(state.palette[i]);
    }
    out += "],\"psy\":[";
    bool first = true;
    for (const radial_psynergy::Entry& e : state.psynergy) {
        if (!first) out += ',';
        first = false;
        const int who = radial_psynergy::caster(b, e.id);
        const unsigned pp = who >= 0 ? b.read16(radial_psynergy::record(static_cast<unsigned>(who)) + kPp) : 0u;
        out += "{\"id\":" + std::to_string(e.id) + ",\"n\":";
        append_string(out, run_sheet::clean(e.name));
        out += ",\"pp\":" + std::to_string(e.cost) + ",\"ok\":" + (pp >= e.cost ? "true" : "false");
        out += ",\"by\":" + std::to_string(who) + ",\"px\":\"";
        static const char kHex[] = "0123456789abcdef";
        for (const std::uint8_t p : e.pixels) out += kHex[p & 0xF];
        out += "\"}";
    }
    out += "],\"heal\":[";
    first = true;
    for (const radial_psynergy::Entry& e : state.heals) {
        if (!first) out += ',';
        first = false;
        const int who = heal_caster(b, e.id);
        out += "{\"id\":" + std::to_string(e.id) + ",\"n\":";
        append_string(out, run_sheet::clean(e.name));
        out += ",\"pp\":" + std::to_string(e.cost) + ",\"ok\":" + (who >= 0 ? "true" : "false");
        out += ",\"by\":" + std::to_string(who) + ",\"all\":";
        out += field_use::whole_party(b, e.id) ? "true" : "false";
        out += ",\"px\":\"";
        static const char kHex[] = "0123456789abcdef";
        for (const std::uint8_t p : e.pixels) out += kHex[p & 0xF];
        out += "\"}";
    }
    out += ']';
}

inline std::string short_name(gba::GbaBus& b, unsigned id) {
    if (!state.game || id >= static_cast<unsigned>(state.game->editor->items->heroes)) return "?";
    return hero_name(b, state.game->editor->items->records + id * state.game->editor->items->record_size, id);
}

inline void report(bool ok, std::string text) {
    state.fx_ok = ok;
    state.fx_text = std::move(text);
    ++state.fx_seq;
}

// What happened to `target` between `before` and now, for the report.
struct Vitals { unsigned hp = 0, pp = 0; };
inline Vitals vitals(gba::GbaBus& b, unsigned id) {
    const std::uint32_t rec = radial_psynergy::record(id);
    return {b.read16(rec + kHp), b.read16(rec + kPp)};
}

inline std::string outcome_text(gba::GbaBus& b, const field_use::Outcome& o, const std::string& what,
                                unsigned target, const Vitals& before) {
    const std::string who = target == field_use::kAllTargets ? std::string("the party") : short_name(b, target);
    if (!o.ran) return what + ": the game did not answer";
    if (!o.did) {
        switch (o.message) {
        case 2: return who + " is down";
        case 4: return who + "'s HP is already full";
        case 7: return who + "'s PP is already full";
        default: return what + " had no effect on " + who;
        }
    }
    if (target == field_use::kAllTargets) return what + " on the party";
    const Vitals now = vitals(b, target);
    std::string text = what + " on " + who;
    if (before.hp == 0 && now.hp > 0) return text + ": revived";
    if (now.hp > before.hp) text += ": +" + std::to_string(now.hp - before.hp) + " HP";
    else if (now.pp > before.pp) text += ": +" + std::to_string(now.pp - before.pp) + " PP";
    return text;
}

inline bool in_party(const std::vector<unsigned>& party, unsigned id) {
    return std::find(party.begin(), party.end(), id) != party.end();
}

inline void heal(gba::GbaBus& b, unsigned packed) {
    const unsigned id = packed & 0xFFFFu, target = (packed >> 16) & 0xFFu;
    const std::vector<unsigned> party = radial_psynergy::party(b);
    if (!field_use::field_heal(b, id)) return;
    const std::string what = run_sheet::clean(radial_psynergy::name_of(b, id));
    const bool all = field_use::whole_party(b, id);
    if (!all && !in_party(party, target)) return;
    const int caster = heal_caster(b, id);
    if (caster < 0) { report(false, "Nobody has the PP for " + what); return; }
    const unsigned to = all ? field_use::kAllTargets : target;
    const Vitals before = all ? Vitals{} : vitals(b, to);
    const field_use::Outcome o = field_use::cast(b, party, id, static_cast<unsigned>(caster), to);
    report(o.did, outcome_text(b, o, what, to, before) +
                      (o.did ? " (" + short_name(b, static_cast<unsigned>(caster)) + ")" : ""));
}

inline void use_item(gba::GbaBus& b, unsigned packed) {
    const unsigned slot = packed & 0xFu, user = (packed >> 4) & 0xFu, target = (packed >> 8) & 0xFu;
    const unsigned expected = (packed >> 12) & 0x1FFu;
    const std::vector<unsigned> party = radial_psynergy::party(b);
    if (slot >= random_weapons::kItemSlots || !in_party(party, user)) return;
    const std::uint32_t rec = radial_psynergy::record(user);
    const unsigned item = b.read16(rec + random_weapons::kItems + slot * 2u) & random_weapons::kItemMask;
    if (item != expected) { report(false, "That item moved; try again"); return; }
    const unsigned use = field_use::item_use(b, item);
    if (!use) return;
    const bool all = field_use::whole_party(b, use);
    if (!all && !in_party(party, target)) return;
    const unsigned to = all ? field_use::kAllTargets : target;
    const Vitals before = all ? Vitals{} : vitals(b, to);
    const std::string what = item_name(b, item);
    const field_use::Outcome o = field_use::use(b, party, slot, user, to, use);
    report(o.did, outcome_text(b, o, what, to, before));
}

// Taps waiting for the game: casts go to the radial menu's next field poll;
// heals and items run here, while the player has control in the field.
inline void take_taps() {
    gba::GbaBus* b = gbarecomp::active_bus();
    const std::int64_t now = gbarecomp::companion::now_ms();
    for (const auto& a : gbarecomp::companion::take_game_actions()) {
        if (now - a.at_ms > kTapLifeMs) continue;
        if (!radial_psynergy::field_ready()) {
            if (a.kind != gbarecomp::companion::kCast) report(false, "Wait until you can walk around");
            continue;
        }
        if (a.kind == gbarecomp::companion::kCast) {
            radial_psynergy::request_external_cast(static_cast<unsigned>(a.arg));
        } else if (b && state.game->use && field_use::ready(*b) && radial_psynergy::game) {
            if (a.kind == gbarecomp::companion::kHeal) heal(*b, static_cast<unsigned>(a.arg));
            else if (a.kind == gbarecomp::companion::kUseItem) use_item(*b, static_cast<unsigned>(a.arg));
        }
    }
}

// Emulation thread, on entry to the frame routine.
inline void frame() {
    State& s = state;
    gba::GbaBus* b = gbarecomp::active_bus();
    if (!s.game || !b) return;
    take_taps();
    if (++s.tick % kEvery) return;
    const save_editor::Game& g = *s.game->editor;
    const random_weapons::Game& ig = *g.items;
    const auto record = [&](unsigned id) { return ig.records + id * ig.record_size; };
    if (s.djinn_names.empty() && b->rom_ptr()) {
        for (unsigned e = 0; e < kElements; ++e)
            for (unsigned i = 0; i < g.djinn_per_element; ++i) {
                std::string name = decoded(*b, g.djinn_name_text + e * 20u + i);
                if (name.empty()) name = std::string(save_editor::kElementNames[e]) + " " + std::to_string(i + 1);
                s.djinn_names.push_back(std::move(name));
            }
    }
    refresh_psynergy(*b);
    const bool usable = s.game->use && field_use::ready(*b);

    std::string out;
    out.reserve(8192);
    out += "{\"coins\":" + std::to_string(b->read32(g.coins));
    out += ",\"field\":";
    out += radial_psynergy::field_ready() ? "true" : "false";
    out += ",\"fx\":{\"n\":" + std::to_string(s.fx_seq) + ",\"ok\":" + (s.fx_ok ? "true" : "false") + ",\"t\":";
    append_string(out, s.fx_text);
    out += '}';
    out += ",\"party\":[";
    const std::vector<unsigned> party = radial_psynergy::game ? radial_psynergy::party(*b)
                                                              : std::vector<unsigned>{};
    publish_pictures(*b, party);
    bool first = true;
    for (const unsigned id : party) {
        if (id >= static_cast<unsigned>(ig.heroes)) continue;
        const std::uint32_t rec = record(id);
        if (!first) out += ',';
        first = false;
        out += "{\"id\":" + std::to_string(id) + ",\"n\":";
        append_string(out, hero_name(*b, rec, id));
        if (gbarecomp::companion::has_picture("hero:" + std::to_string(id)))
            out += ",\"pic\":\"hero:" + std::to_string(id) + "\"";
        out += ",\"cls\":";
        append_string(out, class_name(*b, b->read8(rec + kClass)));
        out += ",\"lv\":" + std::to_string(b->read8(rec + g.level_offset));
        out += ",\"exp\":" + std::to_string(b->read32(rec + g.exp_offset));
        out += ",\"hp\":" + std::to_string(b->read16(rec + kHp));
        out += ",\"mhp\":" + std::to_string(b->read16(rec + kMaxHp));
        out += ",\"pp\":" + std::to_string(b->read16(rec + kPp));
        out += ",\"mpp\":" + std::to_string(b->read16(rec + kMaxPp));
        out += ",\"dj\":[";
        for (unsigned e = 0; e < kElements; ++e) {
            if (e) out += ',';
            const std::uint32_t held = b->read32(rec + g.djinn_owned + e * 4u);
            const std::uint32_t set = b->read32(rec + kDjinnSet + e * 4u) & held;
            out += "[" + std::to_string(__builtin_popcount(set)) + "," +
                   std::to_string(__builtin_popcount(held)) + "]";
        }
        out += "],\"items\":[";
        bool first_item = true;
        for (unsigned slot = 0; slot < random_weapons::kItemSlots; ++slot) {
            const std::uint16_t word = b->read16(rec + random_weapons::kItems + slot * 2u);
            const unsigned item = word & random_weapons::kItemMask;
            if (!item) continue;
            if (!first_item) out += ',';
            first_item = false;
            const unsigned use = usable ? field_use::item_use(*b, item) : 0u;
            out += "{\"s\":" + std::to_string(slot) + ",\"u\":" + (use ? "true" : "false");
            if (use) out += std::string(",\"all\":") + (field_use::whole_party(*b, use) ? "true" : "false");
            out += ",\"id\":" + std::to_string(item) + ",\"n\":";
            append_string(out, item_name(*b, item));
            out += ",\"c\":" + std::to_string(save_editor::count_of(word));
            out += ",\"eq\":";
            out += (word & random_weapons::kEquipped) ? "true" : "false";
            out += '}';
        }
        out += "]}";
    }
    out += "],\"djinn\":[";
    first = true;
    for (unsigned e = 0; e < kElements; ++e)
        for (unsigned i = 0; i < g.djinn_per_element; ++i)
            for (const unsigned id : party) {
                if (id >= static_cast<unsigned>(ig.heroes)) continue;
                const std::uint32_t rec = record(id);
                if (!((b->read32(rec + g.djinn_owned + e * 4u) >> i) & 1u)) continue;
                const bool set = (b->read32(rec + kDjinnSet + e * 4u) >> i) & 1u;
                if (!first) out += ',';
                first = false;
                out += "{\"e\":" + std::to_string(e) + ",\"n\":";
                const std::size_t at = e * g.djinn_per_element + i;
                append_string(out, at < s.djinn_names.size() ? s.djinn_names[at] : std::to_string(i + 1));
                out += ",\"by\":" + std::to_string(id) + ",\"set\":" + (set ? "true" : "false") + '}';
                break;
            }
    out += "],\"per\":" + std::to_string(g.djinn_per_element) + ',';
    append_psynergy(out, *b);
    out += '}';
    gbarecomp::companion::publish_game(std::move(out));
}

}  // namespace gsr::companion_screen
