// The field Djinn menu gives once or gives in both directions, then rebuilds both heroes.
#pragma once
#include "android_display.h"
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

inline bool transfer(gba::GbaBus& bus, const CompanionPartyRequest& r) {
    const auto* g = save_editor::state.game;
    if (!g || !run_sheet::state.game || r.member == r.target) return false;
    const auto& profile = radial::game->djinn;
    const auto capacity = (profile.list_count - kStandbyList) / 4;
    if (bus.read32(profile.list_count) > capacity) return false;
    const auto recovery = recovering(bus);
    if (!holds(bus, r.member, r.offered, recovery)) return false;
    if (r.returned < 0) {
        if (owned_count(bus, r.member) <= owned_count(bus, r.target)) return false;
    } else if (!holds(bus, r.target, r.returned, recovery)) return false;

    const std::array<int, 2> owners{r.member, r.target};
    std::array<Status, 2> before{}, after{};
    std::array<std::array<std::uint8_t, radial::kRecordSize>, 2> originals;
    auto* ram = bus.ewram_ptr();
    for (unsigned i = 0; i < owners.size(); ++i) {
        const auto record = radial::record(owners[i]);
        read_status(bus, record, before[i]);
        std::copy_n(ram + (record - 0x02000000u), originals[i].size(), originals[i].begin());
    }
    auto* list = ram + (kStandbyList - 0x02000000u);
    const std::vector<std::uint8_t> old_list(list, list + 4 * (capacity + 1));
    const auto move = [&](int from, int to, int word) {
        const auto id = unsigned(word) >> 2;
        std::uint32_t result;
        return gbarecomp::guest_call(profile.transfer | 1u, from, id / kNameStride, id % kNameStride, to, &result) &&
               result == 0;
    };
    moving = true;
    bool ok = move(r.member, r.target, r.offered) &&
              (r.returned < 0 || move(r.target, r.member, r.returned));
    for (int who : owners)
        ok = ok && gbarecomp::guest_call(g->items->stats_pc | 1u, who, 0, 0, 0, nullptr);
    if (ok)
        for (unsigned i = 0; i < owners.size(); ++i) read_status(bus, radial::record(owners[i]), after[i]);

    // Confirm only the outcome the player saw, even when a second input arrives at the field poll.
    static CompanionPartyRequest preview;
    static decltype(before) old_status, new_status;
    if (r.confirm) {
        ok = ok && preview.ticket == r.ticket && preview.field == r.field && preview.member == r.member &&
             preview.target == r.target && preview.offered == r.offered && preview.returned == r.returned &&
             before == old_status && after == new_status;
        preview = {};
    }
    if (!ok || !r.confirm) {
        for (unsigned i = 0; i < owners.size(); ++i)
            std::copy(originals[i].begin(), originals[i].end(), ram + (radial::record(owners[i]) - 0x02000000u));
        std::copy(old_list.begin(), old_list.end(), list);
    }
    moving = false;
    if (ok && !r.confirm) {
        preview = r;
        old_status = before;
        new_status = after;
        android_set_djinn_preview(r.field, r.ticket, {changes(bus, before[0], after[0]), changes(bus, before[1], after[1])});
    }
    return ok;
}
} // namespace gsr::companion_party::djinn
