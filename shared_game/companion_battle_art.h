// Android battle panel art, read from the player's cartridge: the heroes'
// portraits and the command icons. A picture that does not decode is left out.
#pragma once

#include "android_display.h"
#include "gba_bus.h"
#include "radial_psynergy.h"
#include "world_map_source.h"
#include <array>
#include <cstdint>
#include <vector>

namespace gsr::companion_battle_art {

struct Source {
    std::uint32_t assets;      // the asset pointer table
    std::uint32_t obj_palette; // 224 colours
    unsigned portraits, commands; // indices of the assets that hold them
};

inline constexpr unsigned kPortraitSide = 32, kIconSide = 24;

// A container starts with the offsets of its entries, from its own start.
struct Container {
    std::uint32_t start = 0, rom_end = 0;
    unsigned count = 0;

    Container(gba::GbaBus& bus, const Source& source, unsigned index) {
        rom_end = 0x08000000u + static_cast<std::uint32_t>(bus.rom_size());
        const auto asset = bus.read32(source.assets + 4 * index);
        if (asset < 0x08000000u || asset >= rom_end || rom_end - asset < 2 || (asset & 1u)) return;
        const unsigned first = bus.read16(asset);
        if ((first & 1u) || first > 512 || rom_end - asset < first) return;
        start = asset;
        count = first / 2;
    }
    // Zero without an entry of at least `bytes`.
    std::uint32_t entry(gba::GbaBus& bus, unsigned i, unsigned bytes) const {
        if (i >= count) return 0;
        const unsigned offset = bus.read16(start + 2 * i);
        const unsigned size = rom_end - start;
        return offset < 2 * count || offset > size || size - offset < bytes ? 0 : start + offset;
    }
};

inline std::uint16_t colour(gba::GbaBus& bus, std::uint32_t palette, unsigned index) {
    return index ? bus.read16(palette + 2 * index) | 0x8000u : 0;
}

inline CompanionBattleArt portraits(gba::GbaBus& bus, const Source& source) {
    CompanionBattleArt art;
    const Container faces(bus, source, source.portraits);
    constexpr unsigned kPaletteBytes = 0x20;
    for (unsigned id = 0; id < radial_psynergy::kCasters; ++id) {
        const auto entry = faces.entry(bus, id == 7 ? 8 : id, kPaletteBytes + 1); // entry 7 is Alex
        std::array<std::uint8_t, kPortraitSide * kPortraitSide> pixels{};
        if (!entry || !radial_psynergy::decode_icon(bus, entry + kPaletteBytes, pixels, faces.rom_end)) continue;
        art.ids.push_back(static_cast<int>(id));
        for (const auto index : pixels) art.pixels.push_back(colour(bus, entry, index));
    }
    return art;
}

inline CompanionBattleArt icons(gba::GbaBus& bus, const Source& source) {
    CompanionBattleArt art;
    const Container pictures(bus, source, source.commands);
    constexpr unsigned kTiles = 4, kBytes = kTiles * kTiles * 64, kColours = 224;
    std::vector<std::uint8_t> tiles;
    for (unsigned id = 0; id < pictures.count; ++id) {
        const auto entry = pictures.entry(bus, id, 1);
        if (!entry) continue;
        const auto at = entry - 0x08000000u;
        if (!gbarecomp::lz_decompress(bus.rom_ptr() + at, bus.rom_size() - at, &tiles, kBytes) ||
            tiles.size() != kBytes) continue;
        std::vector<std::uint16_t> picture;
        bool drawn = false, valid = true;
        for (unsigned y = 0; y < kIconSide; ++y)
            for (unsigned x = 0; x < kIconSide; ++x) {
                const unsigned index = tiles[(y / 8 * kTiles + x / 8) * 64 + y % 8 * 8 + x % 8];
                valid &= index < kColours;
                drawn |= index != 0;
                picture.push_back(valid ? colour(bus, source.obj_palette, index) : 0);
            }
        if (!valid || !drawn) continue;
        art.ids.push_back(static_cast<int>(id));
        art.pixels.insert(art.pixels.end(), picture.begin(), picture.end());
    }
    return art;
}

// Once for each companion view.
inline void publish(gba::GbaBus& bus, const Source& source) {
    static unsigned shown = 0;
    const unsigned view = android_companion_view();
    if (shown == view) return;
    if (android_set_battle_art(portraits(bus, source), icons(bus, source))) shown = view;
}

} // namespace gsr::companion_battle_art
