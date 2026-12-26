// The room or world map behind an open menu, in a savestate, both games.
//
// A menu writes its tiles and colours over the room's, so the console's memory
// alone cannot show the room in the expanded margins any more. The runners
// keep that picture themselves (build_room_vram, WorldMarginHold); without it
// a state made with a menu open showed garbage around the menu, or black on
// the world map, when a newly started game loaded it. These read and write it
// for the state's host section (engine snapshot.h HostSection).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "field_scene.h"
#include "snapshot.h"

namespace gsr::room_behind_menu {

using gbarecomp::debug::SnapshotReader;
using gbarecomp::debug::SnapshotWriter;

// Raise when the layout below, or a game's own part, changes. A state with
// another version loads without this picture.
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kTileBytes = 0x10000;    // the background tile area
constexpr std::size_t kColours = 256;          // the background colours
constexpr std::size_t kEwramBytes = 0x40000, kIwramBytes = 0x8000;
// The world map's tile table (both games' WorldMapLayout), which menus reuse.
constexpr std::size_t kWorldTableOffset = 0x10000, kWorldTableBytes = 0x10000;

inline void write_tiles(SnapshotWriter& w, const std::vector<std::uint8_t>& tiles) {
    w.bytes(tiles.data(), kTileBytes);
}
inline void read_tiles(SnapshotReader& r, std::vector<std::uint8_t>* tiles) {
    tiles->resize(kTileBytes);
    r.bytes(tiles->data(), kTileBytes);
}
inline void write_colours(SnapshotWriter& w, const std::vector<std::uint16_t>& colours) {
    for (std::size_t i = 0; i < kColours; ++i) w.u16(colours[i]);
}
inline void read_colours(SnapshotReader& r, std::vector<std::uint16_t>* colours) {
    colours->resize(kColours);
    for (std::uint16_t& c : *colours) c = r.u16();
}

// The world map as last drawn without a menu; null writes "none". The scene
// goes in as the registers it was read from, never as the struct itself.
template <class Capture>
void write_world(SnapshotWriter& w, const Capture* world) {
    const bool held = world && world->valid && world->ewram.size() == kEwramBytes &&
                      world->vram.size() >= 0x18000u && world->io.size() == 0x400u &&
                      world->oam.size() == 0x400u && world->pal.size() == 0x400u;
    w.boolean(held);
    if (!held) return;
    w.u64(world->scene.frame);
    w.bytes(world->vram.data(), 0x18000u);
    w.bytes(world->io.data(), 0x400u);
    w.bytes(world->oam.data(), 0x400u);
    w.bytes(world->pal.data(), 0x400u);
    for (int y = 0; y < FieldScene::kRows; ++y) {
        w.boolean(world->scene.row_io_valid[y]);
        w.bytes(world->scene.row_io[y].data(), FieldScene::kLineIoBytes);
        w.boolean(world->scene.row_affine_valid[y]);
        for (std::int32_t v : world->scene.row_affine[y]) w.u32(static_cast<std::uint32_t>(v));
    }
    w.bytes(world->ewram.data() + kWorldTableOffset, kWorldTableBytes);
}

// Null when there is none. `ewram` holds only the tile table until
// complete_world has put the loaded game's memory around it.
template <class Capture>
std::shared_ptr<Capture> read_world(SnapshotReader& r) {
    if (!r.boolean()) return nullptr;
    auto world = std::make_shared<Capture>();
    const std::uint64_t frame = r.u64();
    const auto part = [&](std::vector<std::uint8_t>* out, std::size_t size) {
        out->resize(size);
        r.bytes(out->data(), size);
    };
    part(&world->vram, 0x18000u);
    part(&world->io, 0x400u);
    part(&world->oam, 0x400u);
    part(&world->pal, 0x400u);
    std::vector<std::uint8_t> row_io(FieldScene::kRows * FieldScene::kLineIoBytes);
    std::array<bool, FieldScene::kRows> row_io_valid{}, row_affine_valid{};
    std::vector<std::int32_t> row_affine(FieldScene::kRows * 4u);
    for (int y = 0; y < FieldScene::kRows; ++y) {
        row_io_valid[y] = r.boolean();
        r.bytes(row_io.data() + y * FieldScene::kLineIoBytes, FieldScene::kLineIoBytes);
        row_affine_valid[y] = r.boolean();
        for (int k = 0; k < 4; ++k) row_affine[y * 4 + k] = static_cast<std::int32_t>(r.u32());
    }
    part(&world->ewram, kWorldTableBytes);
    if (!r.ok()) return nullptr;
    field_scene_capture(&world->scene, frame, world->io.data(), world->oam.data(),
                        world->pal.data(), row_io.data(), row_io_valid.data(),
                        row_affine.data(), row_affine_valid.data());
    if (!world->scene.valid || !world->scene.supported) return nullptr;
    return world;
}

// Once the state is in place: the memory the map is drawn from is the loaded
// game's, except the tile table, which the open menu may have written over.
template <class Capture>
void complete_world(Capture& world, const std::uint8_t* ewram, const std::uint8_t* iwram,
                    const std::uint8_t* rom, std::size_t rom_bytes) {
    const std::vector<std::uint8_t> table = std::move(world.ewram);
    world.ewram.assign(ewram, ewram + kEwramBytes);
    std::copy(table.begin(), table.end(), world.ewram.begin() + kWorldTableOffset);
    world.iwram.assign(iwram, iwram + kIwramBytes);
    world.rom = rom;
    world.rom_bytes = rom_bytes;
    world.valid = true;
}

}  // namespace gsr::room_behind_menu
