// Android battle panel art, read from the player's cartridge: the heroes'
// portraits, the command icons and the item, Psynergy and status icons. A
// picture that does not decode is left out, and so is a table whose address
// the running language does not give.
#pragma once

#include "android_companion.h"
#include "gba_bus.h"
#include "radial_psynergy.h"
#include "world_map_source.h"
#include <array>
#include <cstdint>
#include <vector>

namespace gsr::companion_battle_art {

// Per title. Fields after `commands` are zero where the running language's are unknown.
struct Source {
    std::uint32_t assets;      // the asset pointer table
    std::uint32_t obj_palette; // 224 colours
    unsigned portraits, commands; // indices of the assets that hold them
    std::uint32_t item_icons = 0;   // u32 pointers to packed 16 x 16 icons, by item record +6
    unsigned item_icon_count = 0;
    std::uint32_t status_icons = 0; // u32 pointers, by condition icon id
    std::uint32_t item_refusal = 0; // the game's (actor, item word) battle-use check
    // Text lines: class name 0, "Ready to summon.", "Cannot use the same Djinni twice.",
    // "Cannot be used during battle."
    std::uint32_t class_names = 0, djinn_ready = 0, djinn_queued = 0, item_unusable = 0;
    // Status page: the element level routine (hero, element), the text line of its first
    // label ("Attack", 0 where unmeasured: no labels), and whether A cycles Psynergy, Djinn and
    // Items pages (The Lost Age).
    std::uint32_t element_level = 0, status_labels = 0;
    bool pages = false;
    bool exp_cap = false; // the Status page shows at most 7 digits of Exp (The Broken Seal)
};

inline constexpr unsigned kPortraitSide = 32, kIconSide = 24, kSmallIconSide = 16, kStatusIcons = 19;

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

// Packed 16 x 16 icons from a pointer table, each id below `count`, in a 16-colour palette.
inline CompanionBattleArt packed(gba::GbaBus& bus, std::uint32_t table, unsigned count, std::uint32_t palette) {
    CompanionBattleArt art;
    const auto rom_end = 0x08000000u + static_cast<std::uint32_t>(bus.rom_size());
    if (!table || !palette || table < 0x08000000u || table >= rom_end || rom_end - table < 4 * count) return art;
    for (unsigned id = 0; id < count; ++id) {
        const auto at = bus.read32(table + 4 * id);
        std::array<std::uint8_t, kSmallIconSide * kSmallIconSide> pixels{};
        if (at < 0x08000000u || at >= rom_end || !radial_psynergy::decode_icon(bus, at, pixels, rom_end)) continue;
        art.ids.push_back(static_cast<int>(id));
        for (const auto index : pixels) art.pixels.push_back(colour(bus, palette, index & 0xfu));
    }
    return art;
}

// Once for each companion view.
inline void publish(gba::GbaBus& bus, const Source& source) {
    static CompanionSent<> shown;
    const unsigned view = android_companion_view();
    if (shown.served(view)) return;
    const auto* game = radial_psynergy::game;
    // The text's element orbs are drawn in the first 16 OBJ colours, not the window's.
    std::vector<std::uint16_t> orb_colours;
    for (unsigned i = 0; source.obj_palette && i < 16; ++i) orb_colours.push_back(colour(bus, source.obj_palette, i));
    // Item and status icons take the first 16 OBJ colours; Psynergy its runner's palette.
    if (android_set_battle_art(portraits(bus, source), icons(bus, source),
                               packed(bus, source.item_icons, source.item_icon_count, source.obj_palette),
                               game ? packed(bus, game->icons, game->icon_count, game->icon_palette) : CompanionBattleArt{},
                               packed(bus, source.status_icons, kStatusIcons, source.obj_palette), orb_colours))
        shown.sent({}, view);
}

} // namespace gsr::companion_battle_art
