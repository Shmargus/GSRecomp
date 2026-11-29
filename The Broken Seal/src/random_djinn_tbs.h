// Random Djinn, The Broken Seal's places (rules: shared_game/random_djinn.h,
// one copy with The Lost Age).
//
// Measured, verified ROM (FACTS.md "Random Djinn"):
// - join 0x080955B0(r0, element, index): with flag 0x16E (the Djinn lesson)
//   set it only sets the Djinni's flag; otherwise it calls the grant through
//   the veneer 0x08077288 at 0x080955E6 (return 0x080955EA), plays the
//   element's scene and shows the message 0x08015358(recipient, element,
//   index). It is the grant's only caller in the ROM.
// - grant 0x0807A0F4(element, index): flag 0x30 + element*20 + index tested
//   with 0x08079338 at 0x0807A11C (return 0x0807A120), set with 0x08079358
//   at 0x0807A194 (return 0x0807A198).
// - Flags from byte 0x02000040; party records 0x02000500 + id*0x14C, owned
//   bits +0xF8 (FACTS.md "Djinn Tracker").
// - The look (FACTS.md "Random Djinn"): join's caller 0x08095778
//   finds the map Djinni among actors 8..0x41 (0x0808D394) by halfword +2 ==
//   0x30 + element*20 + index. Actor context [0x03001EBC] (+0x14 + 4*id),
//   sprite at actor +0x50, primary layer +0x28; Djinni sprites 90..93,
//   records 0x08185024 + id*20 (layer reload 0x0800B868, animation start
//   0x0800B9F8). Fights: 0x08091F14 stores 0x12C + n as the pending Djinni
//   and calls 0x0808B074(n) at 0x08091F48 (return 0x08091F4C); (set, index)
//   at 0x0809D8B0 + 4n, sets 100..103 by element, one Djinni enemy each.
// Flint is appended to the old 27-spot pool to preserve the other draws.
#pragma once
#include "../../shared_game/random_djinn.h"
#include "random_psynergy_tbs.h"
#include "rom_version.h"

namespace gsr::random_djinn::tbs {

inline constexpr Djinni kFlint{0, 0};

inline const Game& game() {
    static const std::vector<Djinni> djinn = [] {
        std::vector<Djinni> out;
        for (std::uint8_t e = 0; e < 4; ++e)
            for (std::uint8_t i = 0; i < 7; ++i)
                if (e != 0 || i != 0) out.push_back({e, i});
        out.push_back(kFlint);
        return out;
    }();
    static const Game g{
        &random_psynergy::tbs::game(),
        GS_ROM(0x080955B0u), GS_ROM(0x080955EAu), GS_ROM(0x0807A0F4u),
        GS_ROM(0x08079338u), GS_ROM(0x0807A120u), GS_ROM(0x08079358u), GS_ROM(0x0807A198u),
        0x02000500u, 0x14Cu, 4,
        djinn.data(), static_cast<int>(djinn.size()),
        gs::ram(0x03001EBCu), 8, 0x41, GS_ROM(0x08185024u), {90, 91, 92, 93},
        GS_ROM(0x0808B074u), GS_ROM(0x08091F4Cu), 0, true,
    };
    return g;
}

inline const StoryRoutines& story_routines() {
    static const StoryRoutines routines{
        GS_ROM(0x0807A1B4u), GS_ROM(0x0807A458u), GS_ROM(0x0807A350u),
        GS_ROM(0x0807A3A8u), GS_ROM(0x08077428u),
    };
    return routines;
}

inline bool flint_collected_elsewhere(const gba::GbaBus& bus, std::uint32_t seed) {
    const auto& g = game();
    const auto& target = targets(g, seed);
    // The appended slot is Flint; the source with that destination is unique.
    const auto source = std::find(target.begin(), target.end(), g.count - 1);
    return gsr::read_flag(bus.ewram_ptr(), flag_of(g.djinn[source - target.begin()]));
}

inline void on_entry(std::uint32_t pc, std::uint32_t* r,
                     bool (*scene_loaded)(const gba::GbaBus&, std::string_view)) {
    random_djinn::on_entry(game(), pc, r);

    const std::uint32_t caller = r[14] & ~1u;
    // The lesson's first flag clear is after every scripted use of Flint.
    // Both return addresses are identical in all supported overlays.
    const bool flint_end = pc == GS_ROM(0x08079374u) && r[0] == kLessonFlag &&
        caller == 0x0200A230u;
    const bool flint_start = pc == story_routines().give && r[0] == 0 && r[1] == 0 &&
        r[2] == 0 && caller == 0x02009D28u;
    if (flint_start || flint_end) {
        auto* bus = gbarecomp::active_bus();
        random_psynergy::Config config;
        if (!bus || !enabled(game(), &config) || !scene_loaded(*bus, "overlay_rom_77a7c8")) return;
        const int owner = owner_of(game(), *bus, kFlint);
        if (flint_start) {
            // A player who postponed the lesson may already have the real
            // Flint. The scripted demonstration starts with Isaac.
            if (owner > 0)
                gbarecomp::guest_call(GS_ROM(0x0807A498u) | 1u, owner, kFlint.element,
                                      kFlint.index, 0, nullptr);
        } else if (owner >= 0) {
            const bool temporary = !flint_collected_elsewhere(*bus, config.seed);
            const auto reward = given_for(game(), *bus, config.seed, kFlint, temporary);
            finish_lesson(game(), story_routines(), *bus, owner, kFlint, reward, temporary);
        }
        return;
    }

    // Mia's rescue awards and sets Fizz directly, then rebuilds her stats.
    // The scene sets Fizz's location flag separately, just as a shuffled
    // field pickup keeps its original location flag.
    const std::uint32_t grant = story_routines().give;
    static const std::uint32_t set = GS_ROM(0x0807A2E4u);
    if ((pc != grant && pc != set) || r[0] != 3u || r[1] != 1u || r[2] != 0u)
        return;
    static const std::uint32_t grant_return = gs::ovl("rom_7ac2d8", 0x0200CBE2u);
    constexpr std::uint32_t kSetReturnOffset = 10u;  // same in all supported revisions
    static Djinni reward{1, 0};
    if (pc == grant && caller == grant_return) {
        reward = {1, 0};
        gba::GbaBus* bus = gbarecomp::active_bus();
        if (bus && enabled(game()) && scene_loaded(*bus, "overlay_rom_7ac2d8"))
            reward = story_reward(game(), *bus, reward);
    } else if (pc != set || caller != grant_return + kSetReturnOffset) {
        return;
    }
    r[1] = reward.element;
    r[2] = reward.index;
    if (pc == set) reward = {1, 0};
}
inline void frame() { random_djinn::frame(game()); }

}  // namespace gsr::random_djinn::tbs
