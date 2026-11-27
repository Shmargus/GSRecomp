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
inline void update(gba::GbaBus& bus) {
    static const Game game{tla_flat_map::kWidth, tla_flat_map::kHeight,
        0x0300006Cu, 0x18A, 0x02000454u,
        tla_rom::version() == tla_rom::Version::English ? 0xE58u : 0x1025u,
        0x8682, project, load, 0x020004B6u, 0x02000000u + tla_flat_map::kFileSwitch};
    sample(bus, game);
}
}
