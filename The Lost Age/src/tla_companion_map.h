#pragma once
#include "../../shared_game/companion_map.h"
#include "tla_flat_map.h"

namespace gsr::companion_map::tla {
// The stock chart offsets the two northern travel regions before scaling
// world coordinates. Foot and ship positions use the same projection.
inline Point project(int x, int z) {
    if (z <= 0x727) {
        if (x <= 0x2EDF) {
            x += 65;
            z += 0x7AE;
        } else {
            x -= 0x273;
            z += 0x17C4;
        }
    }
    return {x * 853 / 16384 - 269, z * 640 / 16384 - 112};
}
inline bool load(const gba::GbaBus& bus, Chart& chart) {
    const auto* rom = bus.rom_ptr();
    const auto size = bus.rom_size();
    std::size_t at;
    std::uint32_t offset;
    if (!tla_rom::asset_offset(rom, size, tla_flat_map::kFile, &at) ||
        !tla_rom::word(rom, size, 0x08000000u + at, &offset) ||
        offset > size - at || !chart.set_palette(rom, size, at + offset, 240)) return false;
    chart.tiles = tla_flat_map::unpack_rows(rom, size);
    return !chart.tiles.empty();
}
// The pickup addresses the matching room block's rows by actor slot 0x40 + row
// (080CCEC8). The field loader creates at most sixteen of these actors (080CEC34).
inline void chest_actors(gba::GbaBus& bus, unsigned field, unsigned room, std::vector<ChestActor>& out) {
    const auto* rom = bus.rom_ptr();
    const auto bytes = bus.rom_size();
    std::size_t at = treasure_tracker::game->reward_table;
    if (!rom || !at) return;
    while (at + 4 <= bytes) {
        const unsigned header = Chamber::half(rom + at), gate = Chamber::half(rom + at + 2);
        if (!(header & 0x4000)) return;
        const bool here = (header & 0x3FFF) == room && (gate == 0xFFFF || !read_flag(bus.ewram_ptr(), gate));
        at += 4;
        for (unsigned row = 0; at + 2 <= bytes; ++row, at += 8) {
            const unsigned kind = Chamber::half(rom + at);
            if (!kind || (kind & 0x4000)) break;
            if (at + 8 > bytes) return;
            if (here && row < 16 && (kind == 0x80 || kind == 0x81)) {
                const unsigned actor = bus.read32(field + 0x14 + 4 * (0x40 + row));
                if (actor) out.push_back({unsigned(Chamber::half(rom + at + 4)), actor});
            }
        }
        if (here) return;
    }
}
inline const Game& profile() {
    // Daila's main road goes around the flooded ground east of the shop.
    static constexpr Point gate[] = {{256, 489}, {256, 510}};
    static constexpr Point sanctum[] = {{278, 489}, {406, 489}, {406, 470}, {438, 466}, {438, 374},
        {342, 374}, {342, 343}, {290, 343}, {290, 294}, {278, 294}, {278, 280}, {250, 280},
        {250, 169}, {256, 167}, {256, 125}};
    static constexpr Point inn[] = {{256, 489}, {216, 489}, {216, 448}};
    static constexpr Point gear[] = {{312, 456}, {376, 456}, {376, 448}};
    static constexpr Point stall[] = {{256, 489}, {278, 489}, {278, 463}, {312, 463}, {312, 456}, {312, 454}};
    static constexpr Point aisle[] = {{230, 373}, {230, 327}};
    static constexpr Point lobby[] = {{557, 500}, {557, 487}, {503, 487}, {503, 469}, {487, 467}};
    static constexpr Point weapons[] = {{110, 782}, {110, 775}, {135, 775}, {135, 749}, {200, 749}, {200, 743}};
    static constexpr Point armor[] = {{110, 782}, {110, 775}, {88, 775}, {88, 759}};
    static constexpr TownMap daila{10, {{(12 << 16) | 1, 7, sanctum, aisle},
        {(11 << 16) | 5, 5, inn, lobby}, {(11 << 16) | 6, 6, gear, weapons},
        {(11 << 16) | 6, 6, gear, armor}, {-1, 0, stall, {}}, {-1, 0, gate, {}}}};
    static const Game game{tla_flat_map::kWidth, tla_flat_map::kHeight,
        0x0300006Cu, 0x18A, 0x02000454u,
        tla_rom::version() == tla_rom::Version::English ? 0xE58u : 0x1025u,
        0x8682, project, load, chest_actors, TLA_ROM(0x08680000u), DoorGrid::SeparateHeight, daila,
        0x020004B6u, 0x02000000u + tla_flat_map::kFileSwitch};
    return game;
}
inline void update(gba::GbaBus& bus) {
    sample(bus, profile());
}
}
