// Read the same joined flags, display order and character records as the field menu.
#pragma once
#include "android_display.h"
#include "party_window_fade.h"
#include "tracker_text.h"
#include <array>
#include <bit>
#include <chrono>

namespace gsr::companion_party {
struct Member {
    std::array<char, 13> name{}; // 12 cartridge bytes plus a terminator
    std::array<int, 4> stats{}; // current HP, maximum HP, current PP, maximum PP
    bool operator==(const Member&) const = default;
};

struct Party {
    std::array<Member, 8> members{};
    unsigned count = 0;
    bool operator==(const Party&) const = default;
};

inline void sample(gba::GbaBus& bus, std::uint32_t map_number) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const auto* game = party_window_fade::game;
    if (!game || now < next) return;
    next = now + std::chrono::milliseconds(100);

    Party party;
    // The title screen can retain the previous game's character records.
    unsigned joined = bus.read16(map_number) == 1 ? 0 : bus.read8(game->joined);
    const unsigned count = std::popcount(joined);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned id = bus.read8(game->order + i);
        if (id >= party.members.size() || !(joined & (1u << id))) continue;
        joined &= ~(1u << id);
        const auto record = game->hero_records + id * game->hero_record_size;
        auto& member = party.members[party.count++];
        for (unsigned j = 0; j + 1 < member.name.size(); ++j) {
            member.name[j] = static_cast<char>(bus.read8(record + j));
            if (!member.name[j]) break;
        }
        member.stats = {bus.read16(record + game->hp_offset), bus.read16(record + 0x34),
                        bus.read16(record + 0x3A), bus.read16(record + 0x36)};
    }

    static Party last;
    if (party == last) return;
    std::vector<std::string> names;
    std::vector<int> stats;
    for (unsigned i = 0; i < party.count; ++i) {
        const auto& member = party.members[i];
        names.push_back(tracker_text::utf8(member.name.data()));
        stats.insert(stats.end(), member.stats.begin(), member.stats.end());
    }
    if (android_set_party(names, stats)) last = party;
}
} // namespace gsr::companion_party
