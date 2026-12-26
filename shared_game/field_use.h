// Healing Psynergy and items outside the menu, both games: the second
// screen's (companion_screen.h) "Cure on Garet" or "Herb on Ivan", done by
// the games' own field-menu routines, so every effect, cost and limit is the
// game's.
//
// Measured in the USA ROMs (The Broken Seal / The Lost Age):
//   - The effect routine (0x080A9F10 / 0x081007F8) takes (ability, caster,
//     target, from_item). It applies the ability's field effect to the
//     target (9 = the whole party): HP and PP heals scaled by the caster's
//     elemental power unless from_item, revival, curing, stat boosts. It
//     returns -1 when nothing happened (target down, HP already full ...),
//     with the reason's message number in the menu workspace.
//   - The Items menu's use (0x080A9E48 / 0x08100738) takes (slot, user,
//     target): the item in the user's slot, its use ability (item record
//     +0x28) through the effect routine with from_item set, then the item
//     used up or kept as the item says. -1 as above.
//   - The Psynergy menu, after a cast that did something: PP change
//     (0x08077120 / 0x080AD0C8)(caster, -cost), stat refresh (0x08077010 /
//     0x080AD008)(caster), the effect's sound (0x080AA460 / 0x08100D58)
//     (ability); after one that did nothing, sound 0x72 (0x080F9010 /
//     0x081C0010).
//   - Both routines read the menu's workspace through one IWRAM word
//     (0x03001F2C / 0x030000DC), 0 while the menu is closed: the party
//     (u16 ids at +0x208 / +0x204, count byte +0x219 / +0x215) and the
//     message number (+0x25A / +0x25E). So a zeroed workspace from the
//     game's own allocator (0x08004938 / 0x08014D78, freed by 0x08002DF0 /
//     0x08013164) stands in for the call.
//   - That allocator is a pair of stacks: IWRAM first (its top word at
//     0x03001E54 / 0x03000004, up to 0x030077FF / 0x03006FBF), EWRAM when
//     IWRAM is full (0x03001E50 / 0x03000000, up to 0x02040000), 0 when both
//     are. Freeing a block puts its stack's top back to it, so the block must
//     be the last one taken: it is freed before anything else allocates.
//   - Ability records: target byte +0 (2 = an ally), +1 bit 0x40 = usable
//     outside battle, range +8 (0xFF = the whole party), PP cost +9.
//   - Message numbers when nothing happened: see Reason.
//
// Other revisions keep these only if their code is the same: each routine's
// first bytes are checked against the USA ROM's, and the feature stays off
// when any differ.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "gba_bus.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "runtime.h"

namespace gsr::field_use {

struct Signature {
    std::uint32_t address;
    std::uint32_t first_words[2];  // the routine's first eight bytes
};

struct Game {
    std::uint32_t workspace_slot;           // IWRAM word, 0 while the menu is closed
    std::uint32_t list, count, message;     // workspace offsets
    std::uint32_t allocate, release;        // the game's heap
    std::uint32_t apply;                    // (ability, caster, target, from_item)
    std::uint32_t use_item;                 // (slot, user, target)
    std::uint32_t pp_change;                // (who, delta)
    std::uint32_t refresh;                  // (who)
    std::uint32_t effect_sound;             // (ability)
    std::uint32_t sound;                    // (id)
    const random_weapons::Game* items;      // the item table
    std::span<const Signature> signatures;
};

constexpr std::uint32_t kWorkspaceBytes = 0x400u;
constexpr unsigned kAllTargets = 9u;
constexpr unsigned kFieldUsable = 0x40u, kWholeParty = 0xFFu;
constexpr unsigned kRangeOffset = 8u, kItemUse = 0x28u;
constexpr unsigned kRefusedSound = 0x72u;

inline const Game* game = nullptr;
inline bool checked = false, usable = false;

inline void install(const Game& g) { game = &g; checked = false; }

// Installed, and the loaded ROM has the measured code at every routine.
inline bool ready(gba::GbaBus& b) {
    if (!game || !radial_psynergy::game) return false;
    if (!checked && b.rom_ptr()) {
        checked = true;
        usable = std::all_of(game->signatures.begin(), game->signatures.end(), [&](const Signature& s) {
            return b.read32(s.address) == s.first_words[0] && b.read32(s.address + 4u) == s.first_words[1];
        });
        if (!usable) std::fprintf(stderr, "[field_use] not the USA ROM's code; heals and items off\n");
    }
    return usable;
}

using radial_psynergy::ability;

// A party member may cast or receive it outside battle.
inline bool field_heal(gba::GbaBus& b, unsigned id) {
    return id && id < radial_psynergy::game->ability_count &&
           b.read8(ability(id)) == radial_psynergy::kTargetAlly &&
           (b.read8(ability(id) + 1u) & kFieldUsable) != 0u;
}
inline bool whole_party(gba::GbaBus& b, unsigned id) { return b.read8(ability(id) + kRangeOffset) == kWholeParty; }
inline unsigned cost(gba::GbaBus& b, unsigned id) { return b.read8(ability(id) + radial_psynergy::kCostOffset); }

// The item's use ability, 0 when it has none usable outside battle.
inline unsigned item_use(gba::GbaBus& b, unsigned item) {
    if (!item || item > game->items->last_item) return 0;
    const unsigned use = b.read16(game->items->item_table + item * random_weapons::kRecordSize + kItemUse) &
                         radial_psynergy::kIdMask;
    if (!use || use >= radial_psynergy::game->ability_count) return 0;
    return (b.read8(ability(use) + 1u) & kFieldUsable) ? use : 0u;
}

// Why nothing happened: the menu's message numbers, the same in both games.
enum Reason : unsigned { kTargetDown = 2, kHpFull = 4, kPpFull = 7 };

struct Outcome {
    bool ran = false;         // the routine returned
    bool did = false;         // and something happened
    unsigned reason = 0;      // Reason when nothing did, or another number
};

// A whole workspace inside IWRAM or EWRAM, where the allocator hands them out.
inline bool in_ram(std::uint32_t block) {
    const std::uint32_t end = block + kWorkspaceBytes;
    return (block >= 0x02000000u && end <= 0x02040000u) || (block >= 0x03000000u && end <= 0x03008000u);
}

inline bool call(std::uint32_t pc, std::uint32_t r0, std::uint32_t r1, std::uint32_t r2,
                 std::uint32_t r3, std::uint32_t* result) {
    return gbarecomp::guest_call(pc | 1u, r0, r1, r2, r3, result);
}

// Runs `routine(r0..r3)` with a stand-in menu workspace holding `party`.
inline Outcome with_workspace(gba::GbaBus& b, const std::vector<unsigned>& party, std::uint32_t routine,
                              std::uint32_t r0, std::uint32_t r1, std::uint32_t r2, std::uint32_t r3) {
    Outcome out;
    std::uint32_t block = 0;
    if (!call(game->allocate, kWorkspaceBytes, 0, 0, 0, &block) || !in_ram(block)) {
        std::fprintf(stderr, "[field_use] no workspace: the game's allocator gave 0x%08X\n", block);
        return out;
    }
    for (std::uint32_t i = 0; i < kWorkspaceBytes; i += 4u) b.write32(block + i, 0u);
    for (std::uint32_t i = 0; i < party.size(); ++i)  // at most 8: radial_psynergy::party
        b.write16(block + game->list + i * 2u, static_cast<std::uint16_t>(party[i]));
    b.write8(block + game->count, static_cast<std::uint8_t>(party.size()));
    const std::uint32_t saved = b.read32(game->workspace_slot);
    b.write32(game->workspace_slot, block);
    std::uint32_t result = 0;
    out.ran = call(routine, r0, r1, r2, r3, &result);
    out.did = out.ran && result != 0xFFFFFFFFu;
    if (!out.ran)
        std::fprintf(stderr, "[field_use] 0x%08X(%u, %u, %u) did not return\n", routine, r0, r1, r2);
    out.reason = b.read16(block + game->message);
    b.write32(game->workspace_slot, saved);
    std::uint32_t ignored = 0;
    call(game->release, block, 0, 0, 0, &ignored);
    return out;
}

// A healing Psynergy cast as the Psynergy menu does it.
inline Outcome cast(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned id, unsigned caster,
                    unsigned target) {
    Outcome out = with_workspace(b, party, game->apply, id, caster, target, 0u);
    std::uint32_t ignored = 0;
    if (out.did) {
        call(game->pp_change, caster, static_cast<std::uint32_t>(-static_cast<int>(cost(b, id))), 0, 0, &ignored);
        call(game->refresh, caster, 0, 0, 0, &ignored);
        call(game->effect_sound, id, 0, 0, 0, &ignored);
    } else if (out.ran) {
        call(game->sound, kRefusedSound, 0, 0, 0, &ignored);
    }
    return out;
}

// An item used as the Items menu does it.
inline Outcome use(gba::GbaBus& b, const std::vector<unsigned>& party, unsigned slot, unsigned user,
                   unsigned target, unsigned use_ability) {
    Outcome out = with_workspace(b, party, game->use_item, slot, user, target, 0u);
    std::uint32_t ignored = 0;
    if (out.did) call(game->effect_sound, use_ability, 0, 0, 0, &ignored);
    else if (out.ran) call(game->sound, kRefusedSound, 0, 0, 0, &ignored);
    return out;
}

}  // namespace gsr::field_use
