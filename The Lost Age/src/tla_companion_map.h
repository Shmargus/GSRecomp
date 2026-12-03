#pragma once
#include "world_map_source.h"
#include "../../shared_game/companion_map.h"
#include "tla_flat_map.h"
#include "tla_companion_dehkan.h"
#include "tla_companion_sea.h"
#include "tla_world_climates.h"
#include "../../shared_game/radial_psynergy.h"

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
// Asset 2 in each climate record supplies the two 2 KiB foot-collision
// masks. The field only holds the climate currently around Felix.
inline const std::uint8_t* foot_masks(const gba::GbaBus& bus) {
    static const auto masks = [&] {
        std::vector<std::uint8_t> result, decoded;
        for (unsigned set = 0; set < TlaWorldClimates::kSets; ++set) {
            std::uint32_t file;
            std::size_t offset;
            const auto* rom = bus.rom_ptr();
            const auto bytes = bus.rom_size();
            if (!tla_rom::word(rom, bytes, TLA_ROM(0x0802ED34u) + set * 36 + 8, &file) ||
                !tla_rom::asset_offset(rom, bytes, file, &offset) ||
                !rom_unpack(rom + offset, bytes - offset, &decoded, 4096) || decoded.size() != 4096)
                return std::vector<std::uint8_t>{};
            result.insert(result.end(), decoded.begin(), decoded.end());
        }
        return result;
    }();
    return masks.empty() ? nullptr : masks.data();
}
// The world icon handler (0200B81A) compares Manhattan distance with
// the scaled radii of both sprites. The walking party contributes 6 units.
// Icon creation scales its sprite by 3/4 and takes its radius from byte 9
// of the sprite record (08023282). Round up for the integer route grid.
inline int icon_radius(const gba::GbaBus& bus, unsigned sprite) {
    const unsigned id = sprite & 0xfff;
    const unsigned offset = TLA_ROM(0x08300000u) - 0x08000000u + (id < 0x2cc ? id : 0) * 20 + 9;
    return offset < bus.rom_size() ? 6 + ((bus.rom_ptr()[offset] >> 1) * 3 + 3) / 4 : 12;
}
// World entry restores slot 8 from the save (02008DCA..02008E22).
inline Point mooring(gba::GbaBus& bus) {
    if (!read_flag(bus.ewram_ptr(), 0x8de) || read_flag(bus.ewram_ptr(), 0x109) ||
        bus.read16(0x020004b6u)) return {};
    const int x = std::int32_t(bus.read32(0x020004b8u));
    const int z = std::int32_t(bus.read32(0x020004bcu));
    return x > 0 && z >= 0 ? Point{x, z} : Point{};
}
// World setup (080CB05C) enables the wings with flag 08DF and a
// joined Hover caster. The flight handler (0802907E) also needs party PP
// to gain altitude. Use the saved party so this works inside a passage.
inline bool can_fly(gba::GbaBus& bus) {
    if (!read_flag(bus.ewram_ptr(), 0x8df) || !radial_psynergy::game) return false;
    bool hover = false, power = false;
    for (const auto who : radial_psynergy::party(bus)) {
        hover |= radial_psynergy::knows(bus, who, 0x99);
        power |= bus.read16(radial_psynergy::record(who) + radial_psynergy::kPp) != 0;
    }
    return hover && power;
}
// A queues world event FB. It accepts the ship as the talk target, or a
// squared horizontal distance <= 255 with the fixed-point delta shifted
// before squaring. Replay the target picker so nearby actors, facing, and
// height are resolved just as they are on the player's next A press.
inline bool can_board(gba::GbaBus& bus, Point ship, Point from, int facing) {
    const int dx = (from.x - ship.x) >> 16, dz = (from.y - ship.y) >> 16;
    if (std::abs(dx) > 44 || std::abs(dz) > 44) return false;
    const bool alongside = dx * dx + dz * dz <= 255;
    if (bus.read16(0x02000420u) != 2) {
        // While choosing a passage exit indoors, the world actors are unloaded.
        // Plan a face-on approach on level ground within the picker's 32 units.
        const int x = (from.x - ship.x) / 65536, z = (from.y - ship.y) / 65536;
        return alongside || x * x + z * z < 32 * 32;
    }
    if (bus.read8(0x02000452u) != 1) return false;
    const unsigned field = bus.read32(0x0300006cu);
    if (!ram_record(field, 0x314)) return false;
    const unsigned hull = bus.read32(field + 0x14 + 8 * 4);
    if (!ram_record(hull, 0x5a) || int(bus.read32(hull + 8)) != ship.x ||
        int(bus.read32(hull + 16)) != ship.y) return false;
    if (alongside) return true;
    const unsigned slot = bus.read32(0x02000454u);
    if (slot >= 192) return false;
    const unsigned actor = bus.read32(field + 0x14 + 4 * slot);
    if (!ram_record(actor, 0x14)) return false;
    gbarecomp::DryRunBus scratch(&bus, 8192, false);
    scratch.write32(actor + 8, from.x);
    scratch.write32(actor + 16, from.y);
    scratch.write16(actor + 6, facing);
    armv4t::CPUState cpu{};
    cpu.cpsr.mode = unsigned(armv4t::Mode::System);
    cpu.thumb = cpu.cpsr.t = true;
    cpu.R[0] = slot;
    cpu.R[13] = 0x03007d00;
    cpu.R[14] = 1;
    cpu.R[15] = TLA_ROM(0x080CD91Cu);
    return gbarecomp::dry_run(cpu, scratch, 16384, [](const auto& c) { return c.R[15] == 0; }) && cpu.R[0] == 8;
}
// The pickup addresses the matching room block's rows by actor slot 0x40 + row
// (080CCEC8). The field loader creates at most sixteen of these actors (080CEC34), one for each
// unopened reward of any kind (0x80/0x81 chest, 2 jar, 3 barrel, 0x83 ground, ...), at the position
// the row's +2 word keys in the room's list (080CA9CC); a key the room does not list gets no actor.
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
            if (here && row < 16) {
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
    static constexpr Point shrine[] = {{10144, 8330}, {10168, 8354}, {10200, 8354}, {10213, 8341},
        {10324, 8341}, {10332, 8333}, {10360, 8333}, {10381, 8354}, {10423, 8354}, {10423, 8349}};
    // The southern road circles the mountain wall and crosses the river west of the temple.
    static constexpr Point temple[] = {{10144, 8330}, {10144, 8354}, {10112, 8386}, {10112, 8454},
        {10070, 8496}, {9936, 8496}, {9894, 8538}, {9816, 8538}, {9729, 8623}, {9729, 8632},
        {9724, 8739}, {9716, 8747}, {9716, 8784}, {9760, 8828}, {9760, 8859}, {9823, 8859},
        {9844, 8838}, {9844, 8826}, {9957, 8713}, {10003, 8713}, {10070, 8646}, {10097, 8646},
        {10126, 8618}, {10137, 8618}, {10137, 8589}};
    static constexpr WorldEntrance entrances[] = {{21, 1, 4, temple}, {23, 3, 90, shrine}};
    // World entry applies these story-dependent replacements to the identity
    // grid (02008E82..02008EC6). Each source coordinate selects a 16-cell piece.
    static constexpr WorldPieceChange changes[] = {
        {0x190f, 18 * 32 + 21, 15 * 32}, {0x1a21, 16 * 32 + 13, 14 * 32},
        {0x1a21, 16 * 32 + 14, 14 * 32 + 1}
    };
    static const Game game{tla_flat_map::kWidth, tla_flat_map::kHeight,
        0x0300006Cu, 0x18A, 0x02000454u,
        tla_rom::version() == tla_rom::Version::English ? 0xE58u : 0x1025u,
        0x8682, project, load, chest_actors, TLA_ROM(0x08680000u), DoorGrid::SeparateHeight, daila, entrances,
        {10147, 8304}, true, []() -> gbarecomp::WorldMapSource& { static WorldMapSource source; source.keep_events(); return source; },
        {0x197, changes}, TLA_ROM(0x080F1140u), puzzles,
        0x020004B6u, 0x02000000u + tla_flat_map::kFileSwitch, foot_masks, TlaWorldClimates::set_of,
        0x20a8, 0x02000452u, icon_radius, mooring, can_board, can_fly, &sea::passage}; // Sine asset and field travel mode (7 at the helm, 8 airborne).
    return game;
}
inline void update(gba::GbaBus& bus) {
    sample(bus, profile());
}
}
