// The field Djinn menu gives once or gives in both directions, then rebuilds both heroes.
#pragma once
#include "android_companion.h"
#include "challenge_mode.h"
#include "companion_party_djinn.h"
#include "companion_party_status.h"

namespace gsr::companion_party::djinn {

inline bool holds(gba::GbaBus& bus, unsigned who, int word, const Masks& recovery) {
    const unsigned id = static_cast<unsigned>(word) >> 2;
    const unsigned element = id / kNameStride, index = id % kNameStride;
    if (element >= kElements || index >= save_editor::state.game->djinn_per_element) return false;
    const auto live = read(bus, radial::record(who), element, recovery);
    const auto bit = 1u << index;
    return (live.owned & bit) && !(live.recovering & bit) && (word & 3) == int(bool(live.set & bit));
}

inline int owned_count(gba::GbaBus& bus, unsigned who) {
    const auto at = radial::record(who) + save_editor::state.game->djinn_count;
    int count = 0;
    for (unsigned e = 0; e < kElements; ++e) count += bus.read8(at + e);
    return count;
}

// Stock Djinn Give without a trade: only to a hero holding fewer Djinn. A Challenge file follows its
// titles' Djinn menu give checks: TBS keeps the picks' totals within one after the move
// (runner_ram_code.cpp), TLA lets a left-out hero hand over or take any number (tla_new_game.cpp).
inline bool gives_one_way(gba::GbaBus& bus, unsigned from, unsigned to) {
    const auto* rules = challenge::game;
    if (rules && challenge::current().size) {
        if (companion_party::profile->balanced_djinn_give) {
            unsigned ids[8];
            int totals[8], n = 0, giver = -1, taker = -1;
            for (unsigned id = 0; id < unsigned(rules->heroes) && n < 8; ++id) {
                if (!challenge::joined(bus, id)) continue;
                if (id == from) giver = n;
                if (id == to) taker = n;
                // As the Seal menu's count (0x080AE7FC): owned or set bits, not the count bytes.
                const auto record = radial::record(id);
                int total = 0;
                for (unsigned e = 0; e < kElements; ++e)
                    total += __builtin_popcount((bus.read32(record + save_editor::state.game->djinn_owned + e * 4) |
                                                 bus.read32(record + save_editor::state.game->djinn_owned + 16 + e * 4)) &
                                                0xFFFFFu);
                ids[n] = id;
                totals[n++] = total;
            }
            return challenge::djinn_give_balanced(ids, totals, n, giver, taker);
        }
        if (challenge::excluded(from) || challenge::excluded(to)) return true;
    }
    return owned_count(bus, from) > owned_count(bus, to);
}

inline std::string difference(std::string from, const std::string& to) {
    if (from != to) from += " → " + to;
    return from;
}

inline std::string changes(gba::GbaBus& bus, const Status& before, const Status& after) {
    const auto class_base = run_sheet::state.game->class_name_text;
    auto text = difference(command_name(bus, class_base + before.character_class),
                           command_name(bus, class_base + after.character_class));
    const auto pair = [](const Status& s, int i) {
        return std::to_string(s.stats[i]) + "/" + std::to_string(s.stats[i + 1]);
    };
    for (int i : {0, 2})
        text += std::string("\n") + gbarecomp::ui_text(i == 0 ? "HP" : "PP") + " " +
                difference(pair(before, i), pair(after, i));
    constexpr const char* labels[] = {"Attack", "Defense", "Agility", "Luck"};
    for (unsigned i = 0; i < before.combat_stats.size(); ++i)
        text += std::string("\n") + gbarecomp::ui_text(labels[i]) + " " +
                difference(std::to_string(before.combat_stats[i]), std::to_string(after.combat_stats[i]));

    text += std::string("\n") + gbarecomp::ui_text("Psynergy");
    const auto heading_end = text.size();
    const auto append = [&](const auto& spells, const auto& other, const char* sign) {
        for (auto id : spells) {
            if (!id) break;
            if (std::find(other.begin(), other.end(), id) == other.end())
                text += "\n" + std::string(sign) + " " + ability_name(bus, id);
        }
    };
    append(before.psynergy, after.psynergy, "−");
    append(after.psynergy, before.psynergy, "+");
    if (text.size() == heading_end) text += std::string(" · ") + gbarecomp::ui_text("Unchanged");
    return text;
}

// The moves and both rebuilds. The Party preview owner (companion_party_actions.cpp) saves both
// records and the standby list first, holds `moving` and puts them back after a preview or a failure.
inline bool transfer(gba::GbaBus& bus, const Action& r) {
    const auto* g = save_editor::state.game;
    if (!g || !run_sheet::state.game || r.member == r.target) return false;
    const auto& profile = companion_party::profile->djinn;
    const auto capacity = (profile.list_count - kStandbyList) / 4;
    if (bus.read32(profile.list_count) > capacity) return false;
    const auto recovery = recovering(bus);
    if (!holds(bus, r.member, r.offered, recovery)) return false;
    if (r.returned < 0) {
        if (!gives_one_way(bus, r.member, r.target)) return false;
    } else if (!holds(bus, r.target, r.returned, recovery)) return false;

    const auto move = [&](int from, int to, int word) {
        const auto id = unsigned(word) >> 2;
        std::uint32_t result;
        return gbarecomp::guest_call(profile.transfer | 1u, from, id / kNameStride, id % kNameStride, to, &result) &&
               result == 0;
    };
    bool ok = move(r.member, r.target, r.offered) &&
              (r.returned < 0 || move(r.target, r.member, r.returned));
    for (int who : {r.member, r.target})
        ok = ok && gbarecomp::guest_call(g->items->stats_pc | 1u, who, 0, 0, 0, nullptr);
    return ok;
}
} // namespace gsr::companion_party::djinn
