#pragma once
#include "../../shared_game/companion_map.h"
#include "../../shared_game/rom_unpack.h"
#include "rom_version.h"

namespace gsr::companion_map::tbs {
// The R chart maps the eastern 4096 world units onto its 240 columns.
inline Point project(int x, int z) {
    return {(x - 4096) * 240 / 4096, z * 160 / 4096};
}
inline bool load(const gba::GbaBus& bus, Chart& chart) {
    const auto* rom = bus.rom_ptr();
    const auto size = bus.rom_size();
    const auto entry = gs::rom(0x08320000u) - 0x08000000u + 4u * 0x1B;
    if (entry + 4 > size) return false;
    const auto at = (rom[entry] | rom[entry + 1] << 8 | rom[entry + 2] << 16 |
                    std::uint32_t(rom[entry + 3]) << 24) - 0x08000000u;
    constexpr unsigned palette_bytes = 224 * 2;
    if (!chart.set_palette(rom, size, at, 224)) return false;
    return rom_unpack(rom + at + palette_bytes, size - at - palette_bytes, &chart.tiles, 240 * 160);
}
inline void update(gba::GbaBus& bus) {
    static const Game game{240, 160, gs::ram(0x03001EBCu), 0x19E, 0x02000434u,
        gs::rom_version() == gs::RomVersion::Usa ? 0x99Bu : 0xBDFu, 0x0682, project, load};
    sample(bus, game);
}
}
