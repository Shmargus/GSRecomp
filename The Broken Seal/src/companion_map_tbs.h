#pragma once
#include "world_map_source.h"
#include "../../shared_game/companion_map.h"
#include "../../shared_game/rom_unpack.h"
#include "rom_version.h"
#include "companion_goma.h"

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
// Every reward is a search event (type & 15 == 3; bits 4-8 hold the container, the treasure
// list's sub-type). The field's constructor pairs each spawned chest with the interaction ID
// at +4 in one of ten 8-byte object records (0808E9CE, lookup 0808EC14). A jar, barrel or box
// has no actor: it is the tiles carrying that ID in the ground grid, standing above the floor
// it is searched from, the highest ground next to it below its top.
inline void chest_actors(gba::GbaBus& bus, unsigned field, unsigned, std::vector<ChestActor>& out) {
    const unsigned grid_at = bus.read32(field_game_profile().layer_record_addr + 0x2c);
    const auto* grid = ram_record(grid_at, 128 * 128 * 4) ? bus.ewram_ptr() + (grid_at - 0x02000000u) : nullptr;
    unsigned event = bus.read32(field + 0x10);
    for (unsigned n = 0; n < 512 && ram_record(event, 12); ++n, event += 12) {
        const unsigned type = bus.read32(event);
        if (type == 0xFFFFFFFFu) break;
        if ((type & 15) != 3) continue; // search interaction
        const unsigned kind = bus.read32(event + 8) >> 20;
        if (kind != 1 && kind != 2) continue; // item or coins
        const unsigned id = bus.read16(event + 4), flag = bus.read16(event + 6);
        bool spawned = false;
        for (unsigned i = 0; i < 10; ++i) {
            const unsigned object = field + 0x11C + i * 8;
            if (bus.read8(object + 4) != id) continue;
            const unsigned actor = bus.read32(object);
            if (!ram_record(actor, 0x14)) continue;
            spawned = true;
            if (std::none_of(out.begin(), out.end(), [=](ChestActor c) {
                    return c.actor == actor && c.flag == flag;
                })) out.push_back({flag, actor});
        }
        if (spawned || !grid || std::any_of(out.begin(), out.end(), [=](ChestActor c) { return c.flag == flag; }))
            continue;
        // A sheet the room shares with its neighbours can carry the same ID in several groups:
        // the reward is the first one inside this chamber.
        const auto room = Chamber{field_game_profile(), bus.ewram_ptr(), nullptr, nullptr, nullptr}.room_rect();
        std::bitset<128 * 128> seen;
        for (int cell = 0; cell < 128 * 128; ++cell) {
            if (grid[4 * cell + 2] != id || seen[cell]) continue;
            std::vector<int> group;
            threshold_cells(grid, cell, seen, group);
            Point at{0, 0};
            for (int c : group) at = {at.x + c % 128 * 16 + 8, at.y + c / 128 * 16 + 8};
            at = {at.x / int(group.size()), at.y / int(group.size())};
            auto ground = [&](int c) {
                const auto* terrain = bus.ewram_ptr() + 0x2c000u + 4u * grid[4 * c + 3];
                return c / 128 * 16 + 8 - doorway_position(c, terrain, DoorGrid::PackedHeight).y;
            };
            const int top = ground(cell);
            int floor = top;
            for (int c : group)
                for (int next : {c - 1, c + 1, c - 128, c + 128})
                    if (next >= 0 && next < 128 * 128 && grid[4 * next + 2] != id && ground(next) < top &&
                        (floor == top || ground(next) > floor)) floor = ground(next);
            if (!room.contains(at.x, at.y - floor)) continue;
            out.push_back({flag, 0, at, floor});
            break;
        }
    }
}
inline const Game& profile() {
    static constexpr Point sanctum[] = {{216, 322}, {64, 322}, {64, 294}};
    static constexpr Point inn[] = {{267, 322}, {216, 322}, {216, 312}};
    static constexpr Point gear[] = {{267, 322}, {267, 211}, {296, 211}, {296, 200}};
    static constexpr Point items[] = {{344, 359}, {344, 311}, {360, 311},
        {360, 262}, {376, 262}, {376, 248}};
    static constexpr Point gate[] = {{267, 322}, {267, 359}, {344, 359}, {400, 359}, {400, 472}};
    static constexpr Point aisle[] = {{199, 246}, {199, 234}, {225, 234}, {225, 158}, {199, 158}};
    static constexpr Point lobby[] = {{720, 782}, {720, 751}, {695, 751}, {696, 727}};
    static constexpr Point weapons[] = {{144, 492}, {144, 457}, {200, 457}, {200, 423}};
    static constexpr Point armor[] = {{144, 492}, {144, 457}, {88, 457}, {88, 423}};
    static constexpr Point supplies[] = {{624, 236}, {624, 205}, {632, 205}, {632, 167}};
    static constexpr TownMap vault{20, {{(9 << 16) | 10, 11, sanctum, aisle},
        {(21 << 16) | 7, 7, inn, lobby}, {(21 << 16) | 9, 9, gear, weapons},
        {(21 << 16) | 9, 9, gear, armor}, {(21 << 16) | 8, 8, items, supplies}, {-1, 0, gate, {}}}};
    // Both walks start at Vault's south gate. The eastern road crosses the
    // river below the mountains and the narrow bridge west of Goma.
    static constexpr Point lunpa[] = {{5848, 1612}, {5912, 1612}, {5912, 1424}, {5998, 1338},
        {5998, 1304}, {5914, 1220}, {5860, 1220}, {5861, 1185}};
    static constexpr Point goma[] = {{5848, 1612}, {5912, 1612}, {6100, 1612}, {6164, 1548},
        {6268, 1548}, {6280, 1536}, {6280, 1416}, {6296, 1399}, {6296, 1378}, {6310, 1364},
        {6310, 1324}, {6408, 1325}, {6424, 1325}, {6424, 1311}};
    static constexpr WorldEntrance entrances[] = {{106, 1, 35, lunpa}, {25, 1, 6, goma}};
    // World entry overlay: until flag 090A, install piece 108 at cell 3B.
    static constexpr WorldPieceChange changes[] = {{0x090a, 0x3b, 0x108}};
    static const Game game{240, 160, gs::ram(0x03001EBCu), 0x19E, 0x02000434u,
        gs::rom_version() == gs::RomVersion::Usa ? 0x99Bu : 0xBDFu, 0x0682,
        project, load, chest_actors, gs::rom(0x08320000u), DoorGrid::PackedHeight, vault, entrances,
        {5848, 1596}, false, []() -> gbarecomp::WorldMapSource& { static WorldMapSource source; source.keep_events(); return source; },
        {0xd4, changes}, 0, puzzles};
    return game;
}
inline void update(gba::GbaBus& bus) {
    sample(bus, profile());
}
}
