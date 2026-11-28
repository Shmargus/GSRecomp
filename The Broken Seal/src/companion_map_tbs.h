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
// The field's constructor pairs each spawned chest with the interaction ID
// at +4 in one of ten 8-byte object records (0808E9CE, lookup 0808EC14).
inline void chest_actors(gba::GbaBus& bus, unsigned field, unsigned, std::vector<ChestActor>& out) {
    unsigned event = bus.read32(field + 0x10);
    for (unsigned n = 0; n < 512 && ram_record(event, 12); ++n, event += 12) {
        const unsigned type = bus.read32(event);
        if (type == 0xFFFFFFFFu) break;
        if ((type & 0x1FF) != 0x13) continue; // actor interaction, chest subtype
        const unsigned kind = bus.read32(event + 8) >> 20;
        if (kind != 1 && kind != 2) continue; // item or coins
        const unsigned id = bus.read16(event + 4), flag = bus.read16(event + 6);
        for (unsigned i = 0; i < 10; ++i) {
            const unsigned object = field + 0x11C + i * 8;
            if (bus.read8(object + 4) != id) continue;
            const unsigned actor = bus.read32(object);
            if (ram_record(actor, 0x14) && std::none_of(out.begin(), out.end(), [=](ChestActor c) {
                    return c.actor == actor && c.flag == flag;
                })) out.push_back({flag, actor});
        }
    }
}
inline const Game& profile() {
    static const Game game{240, 160, gs::ram(0x03001EBCu), 0x19E, 0x02000434u,
        gs::rom_version() == gs::RomVersion::Usa ? 0x99Bu : 0xBDFu, 0x0682,
        project, load, chest_actors, gs::rom(0x08320000u), DoorGrid::PackedHeight};
    return game;
}
inline void update(gba::GbaBus& bus) {
    sample(bus, profile());
}
}
