// Android battle panel: what each picker row and unit shows beyond its name.
// Facts that need the picker's stack or a game routine are read by the frame
// hook (emulation thread) and kept here; the VBlank sampler only reads them.
#pragma once

#include "android_display.h"
#include "companion_battle_list.h"
#include "companion_icons.h"
#include "companion_party_djinn.h"
#include "gba_bus.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "runtime.h"
#include "save_editor.h"
#include <array>
#include <cstdint>

namespace gsr::companion_battle_rows {

namespace list = companion_battle_list;
namespace radial = radial_psynergy;
using companion_battle_opening::Kind;

// --- conditions ---------------------------------------------------------------
// The stock Status page's icons for a record (companion_icons.h, shared with Party).
using companion_icons::kConditions;
using companion_icons::Conditions;
using companion_icons::conditions;

// --- facts read in the frame hook ---------------------------------------------
// The game's item check (Seal 0x08025180, Age 0x080499B4): 2 = not in battle,
// another nonzero value refuses. Zero when the running language's is unknown.
inline std::uint32_t item_refusal = 0;
inline constexpr std::uint8_t kUnknown = 0xff;

struct Facts {
    int opening = 0, actor = -1;
    Kind kind = Kind::Closed;
    std::array<int, 4> counts{-1, -1, -1, -1}; // Summon: Djinn on standby per element, -1 unread
    unsigned rows = 0;
    std::array<std::uint32_t, list::kDjinnSlots> words{}; // Djinn entry words; Item bag words
    std::array<bool, list::kDjinnSlots> queued{};          // Djinn already chosen this turn
    std::array<std::uint8_t, random_weapons::kItemSlots> refusals{}; // the item check per row, kUnknown unread
};
inline Facts facts;

// The Djinn picker's comparison for its cursor row: the class and HP, PP,
// Attack, Defense, Agility and Luck before and after setting or unsetting it.
struct Comparison {
    int opening = 0, actor = -1;
    std::uint32_t word = 0;
    unsigned long long epoch = 0;
    bool valid = false;
    std::array<int, 2> classes{};
    std::array<int, 6> before{}, after{};
};
inline Comparison comparison;

inline std::array<int, 6> stats(gba::GbaBus& bus, std::uint32_t record) {
    return {static_cast<std::int16_t>(bus.read16(record + 0x38)), static_cast<std::int16_t>(bus.read16(record + 0x3a)),
            bus.read16(record + 0x3c), bus.read16(record + 0x3e), bus.read16(record + 0x40), bus.read8(record + 0x42)};
}

// The stock recipe (Seal 0x08022B44, Age 0x080464DC): toggle the Djinni on the
// live record, recompute, read, then put the record back byte for byte.
// Per opening (stats change between turns); a failed one is tried again.
inline void compare(gba::GbaBus& bus, int opening, int actor, std::uint32_t word) {
    if (comparison.valid && comparison.opening == opening && comparison.actor == actor && comparison.word == word &&
        comparison.epoch == g_runtime_state_epoch) return;
    comparison = {opening, actor, word, g_runtime_state_epoch};
    const auto* g = save_editor::state.game;
    const unsigned element = (word >> 8) & 0xf, index = word & 0xff;
    if (!g || !g->items || !g->items->stats_pc || !g->djinni_unset_pc || !radial::game->djinn.set ||
        element >= 4 || index >= g->djinn_per_element) return;
    // The stock pickers show no comparison for a recovering Djinni.
    if ((companion_party::djinn::recovering(bus)[element] >> index) & 1u) return;
    constexpr unsigned kClass = 0x129;
    const auto record = radial::record(static_cast<unsigned>(actor));
    auto* hero = bus.ewram_ptr() + (record - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> saved;
    std::copy_n(hero, saved.size(), saved.begin());
    comparison.classes[0] = bus.read8(record + kClass);
    comparison.before = stats(bus, record);
    const bool set = (bus.read32(record + g->djinn_owned + 16 + 4 * element) >> index) & 1u;
    std::uint32_t changed = 0;
    companion_party::djinn::moving = true; // no sampler publishes the toggled record
    if (gbarecomp::guest_call((set ? g->djinni_unset_pc : radial::game->djinn.set) | 1u, actor, element, index, 0,
                              &changed) && changed &&
        gbarecomp::guest_call(g->items->stats_pc | 1u, actor, 0, 0, 0, nullptr)) {
        comparison.classes[1] = bus.read8(record + kClass);
        comparison.after = stats(bus, record);
        comparison.valid = true;
    }
    std::copy(saved.begin(), saved.end(), hero);
    companion_party::djinn::moving = false;
}

// The Status page's element levels for its cursor hero, from the game's routine
// (hero, element) (Seal 0x0807987C, Age 0x080B0028, facts.md T3.c1), which only
// reads the record. Zero when the running language's is unknown.
inline std::uint32_t element_level = 0;
struct Levels {
    int opening = 0, hero = -1;
    unsigned long long epoch = 0;
    std::array<int, 4> values{-1, -1, -1, -1}; // -1 unread
};
inline Levels levels;

inline void read_levels(gba::GbaBus& bus, int opening, int hero) {
    if (levels.opening == opening && levels.hero == hero && levels.epoch == g_runtime_state_epoch) return;
    levels = {opening, hero, g_runtime_state_epoch};
    for (unsigned e = 0; e < 4; ++e) {
        std::uint32_t level = 0;
        if (gbarecomp::guest_call(element_level | 1u, static_cast<std::uint32_t>(hero), e, 0, 0, &level))
            levels.values[e] = static_cast<int>(level);
    }
}

// The same levels outside battle, per joined hero, read at the field poll (poll_field) and kept
// with the loaded state and the hero record's bytes they were read from: a changed record reads
// -1 (unread) until the next poll.
struct FieldLevels {
    unsigned long long epoch = 0;
    std::array<std::uint8_t, radial_psynergy::kRecordSize> record{};
    std::array<int, 4> values{-1, -1, -1, -1};
    bool read = false;
};
inline std::array<FieldLevels, radial_psynergy::kCasters> field_levels;

inline bool same_record(gba::GbaBus& bus, const FieldLevels& kept, unsigned hero) {
    const auto at = radial_psynergy::record(hero);
    for (unsigned i = 0; i < kept.record.size(); ++i)
        if (kept.record[i] != bus.read8(at + i)) return false;
    return kept.read && kept.epoch == g_runtime_state_epoch;
}

inline void read_field_levels(gba::GbaBus& bus) {
    const auto* game = radial_psynergy::game;
    if (!element_level || !game) return;
    const unsigned joined = bus.read8(game->joined);
    for (unsigned hero = 0; hero < field_levels.size(); ++hero) {
        auto& kept = field_levels[hero];
        if (!(joined >> hero & 1u) || same_record(bus, kept, hero)) continue;
        kept = {g_runtime_state_epoch};
        const auto at = radial_psynergy::record(hero);
        for (unsigned i = 0; i < kept.record.size(); ++i) kept.record[i] = bus.read8(at + i);
        for (unsigned e = 0; e < 4; ++e) {
            std::uint32_t level = 0;
            if (gbarecomp::guest_call(element_level | 1u, hero, e, 0, 0, &level)) kept.values[e] = static_cast<int>(level);
        }
        kept.read = true;
    }
}

inline std::array<int, 4> field_level(gba::GbaBus& bus, unsigned hero) {
    if (hero >= field_levels.size() || !same_record(bus, field_levels[hero], hero)) return {-1, -1, -1, -1};
    return field_levels[hero].values;
}

// After the list frame, with the picker's stack still in sp.
inline void frame() {
    const auto& open = list::current;
    if (open.opening && open.list.kind == Kind::Status && open.cursor >= 0 && element_level && android_companion_view())
        if (auto* bus = gbarecomp::active_bus()) read_levels(*bus, open.opening, open.list.ids[open.cursor]);
    if (!open.opening || open.list.actor < 0 || open.list.actor >= int(radial::kCasters)) {
        facts = {};
        return;
    }
    // Other waits of the same picker (teardown, a target pick) have another stack.
    static unsigned seen = 0;
    if (list::served == seen) return;
    seen = list::served;
    auto* bus = gbarecomp::active_bus();
    if (!bus) return;
    const auto sp = g_cpu.R[13];
    Facts next;
    next.opening = open.opening;
    next.actor = open.list.actor;
    next.kind = open.list.kind;
    const bool same = facts.opening == next.opening && facts.kind == next.kind && facts.actor == next.actor;
    switch (next.kind) {
    case Kind::Summon: {
        const auto counts = bus->read32(sp + 0x54);
        if (counts >= 0x02000000u && counts <= 0x02040000u - 4)
            for (unsigned e = 0; e < 4; ++e) next.counts[e] = bus->read8(counts + e);
        break;
    }
    case Kind::Djinn: {
        const auto entries = bus->read32(sp + 0x38);
        next.rows = std::min<unsigned>(open.list.count, list::kDjinnSlots);
        if (entries < 0x02000000u || entries > 0x02040000u - 4 * next.rows || (entries & 3u)) {
            next.rows = 0;
            break;
        }
        const auto slot = list::scripted_slot;
        const auto block = slot ? bus->read32(slot) : 0;
        const bool chosen = block >= 0x02000000u && block <= 0x02040000u - 0x104;
        for (unsigned i = 0; i < next.rows; ++i) {
            next.words[i] = bus->read32(entries + 4 * i);
            for (unsigned n = 0; chosen && n < 8 && !next.queued[i]; ++n)
                next.queued[i] = bus->read32(block + 0xe4 + 4 * n) == next.words[i];
        }
        // A Djinni chosen this turn has no comparison, as in the stock picker.
        if (android_companion_view() && open.cursor >= 0 && unsigned(open.cursor) < next.rows &&
            !next.queued[open.cursor])
            compare(*bus, next.opening, next.actor, next.words[open.cursor]);
        break;
    }
    case Kind::Item: {
        next.rows = std::min<unsigned>(open.list.count, random_weapons::kItemSlots);
        next.refusals.fill(kUnknown);
        for (unsigned i = 0; i < next.rows; ++i) {
            next.words[i] = open.list.ids[i];
            // One call per row while the bag is unchanged.
            if (same && i < facts.rows && facts.words[i] == next.words[i]) next.refusals[i] = facts.refusals[i];
            std::uint32_t result = 0;
            if (next.refusals[i] == kUnknown && item_refusal && android_companion_view() &&
                gbarecomp::guest_call(item_refusal | 1u, next.actor, next.words[i], 0, 0, &result))
                next.refusals[i] = static_cast<std::uint8_t>(std::min<std::uint32_t>(result, kUnknown - 1));
        }
        break;
    }
    default: break;
    }
    facts = next;
}

} // namespace gsr::companion_battle_rows
