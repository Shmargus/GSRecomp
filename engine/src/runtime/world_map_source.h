// world_map_source.h -- Whole world maps, unpacked host-side.
//
// The game keeps only a 512x512-pixel ring of the world map in memory, refilled
// in 256-pixel pieces around the camera, so it guarantees about 128 map pixels
// either side of it. That is exactly what the console's L-button zoom-out
// needs; the expanded view needs more, and past the ring the game's memory
// holds leftover pieces. This unpacks every piece the same way the game does -- piece table and directory from the game's own
// state, compressed bytes from the cartridge, tile entries from the game's own
// table -- so the renderer can draw the margins from the real world.
//
// Each frame the pieces the game itself has loaded are compared with what this
// unpacked; any difference and the map is not used that frame.
#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gbarecomp {

struct WorldMapLayout {
    std::uint32_t map_number_addr;
    std::uint32_t state_pointer_addr;
    std::uint32_t directory_offset;
    std::uint32_t grid_offset;
    std::uint32_t slot_offset;
    std::uint32_t entry_table_addr;
    std::uint32_t ring_addr;
    int grid_side;
    unsigned second_layer_ids;
    bool zero_offset_is_empty = false;
    // A second map number showing the same world (0: none).
    unsigned second_map_number = 0;
};

// The game's own decompressor, the ARM routine at ROM 0x08001B70 (see
// world_map_source.cpp). False on a malformed stream or past `max_bytes`.
bool lz_decompress(const std::uint8_t* src, std::size_t avail,
                   std::vector<std::uint8_t>* out, std::size_t max_bytes);

class WorldMapSource {
public:
    explicit WorldMapSource(WorldMapLayout layout) : layout_(layout) {}

    int side_tiles() const { return layout_.grid_side * 32; }

    // Reads the world-map state from `ewram` (GBA 0x02000000) and `iwram`
    // (0x03000000), decoding pieces from `rom` (0x08000000). Safe to call
    // every frame; outside the world map it just returns false.
    bool update(const std::uint8_t* ewram, std::size_t ewram_bytes,
                const std::uint8_t* iwram, std::size_t iwram_bytes,
                const std::uint8_t* rom, std::size_t rom_bytes);

    bool valid() const { return valid_; }
    // Changes whenever tiles() changes, so a caller uploads only then.
    std::uint32_t generation() const { return generation_; }
    // side_tiles() wide, 2 * side_tiles() tall: BG3's world (the game's first
    // layer), then BG2's. One affine tile index per byte, exactly what the
    // console's map would hold there.
    const std::vector<std::uint8_t>& tiles() const { return used().tiles; }
    // side_tiles() / 2 square, one byte per 16-pixel cell of the first layer:
    // the top byte of the cell's word, which the game keeps per-cell
    // attributes in (The Lost Age reads its climate there). Follows tiles().
    const std::vector<std::uint8_t>& cell_attributes() const { return used().attributes; }

    // Call after every successful update(). Cutscenes and the pause menu
    // reuse the tile table at 0x02010000 while the screen still shows the
    // world, and refill it over several frames, so the map built from memory
    // can be partly wrong. `agreement(tiles)` is how much of a map the screen
    // shows (world_map_agreement: 0..100, negative when it cannot be told).
    // The map from the game's memory is used unless the one used before it
    // matches the screen better. Equal says nothing about the margins, which
    // are refilled last: then the map from memory must also have stayed the
    // same since the previous checked frame. Decided anew each frame, so one
    // bad frame never holds back the right map.
    template <typename Agreement>
    void match_screen(Agreement&& agreement) {
        const int live = agreement(std::as_const(live_.tiles));
        const bool settled = live >= 0 && checked_key_ == live_.key;
        checked_key_ = live >= 0 ? live_.key : 0;
        bool kept = false;
        if (!kept_.tiles.empty() && !(settled && live == 100)) {
            const int before = agreement(std::as_const(kept_.tiles));
            kept = before > live || (before == live && !settled);
        }
        if (kept != use_kept_) {
            use_kept_ = kept;
            ++generation_;
        }
    }

private:
    struct Map {
        std::uint64_t key = 0;  // of the game memory it was built from
        std::vector<std::uint8_t> tiles;
        std::vector<std::uint8_t> attributes;
    };
    const Map& used() const { return use_kept_ ? kept_ : live_; }

    WorldMapLayout layout_;

    const std::vector<std::uint8_t>* piece(std::uint32_t directory,
                                           unsigned id,
                                           const std::uint8_t* rom,
                                           std::size_t rom_bytes);

    bool valid_ = false;
    std::uint32_t generation_ = 0;
    Map live_;               // from the game's memory as it is now
    Map kept_;               // the map used before live_ was built
    bool use_kept_ = false;
    std::uint64_t checked_key_ = 0;  // live_'s at the last checked frame
    std::uint32_t cached_directory_ = 0;
    // Decoded pieces, 1024 bytes each (16x16 cells of 4 bytes), by id.
    std::unordered_map<unsigned, std::vector<std::uint8_t>> pieces_;
    bool reported_mismatch_ = false;
};

}  // namespace gbarecomp
