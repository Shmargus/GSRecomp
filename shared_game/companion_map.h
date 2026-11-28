// Android exploration companion. Sample on the emulation thread, before the
// optional GPU field capture. Never run the guest map menu to obtain a chart.
#pragma once
#include "android_display.h"
#include "companion_treasure.h"
#include "companion_field_map.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "runtime_bus_bridge.h"
#include "treasure_tracker.h"
#include <chrono>

namespace gsr::companion_map {
struct Chart {
    std::vector<std::uint8_t> tiles; // 8x8 tiles, 8 bits per pixel
    std::vector<std::uint16_t> palette;
    bool set_palette(const std::uint8_t* rom, std::size_t bytes, std::size_t at, unsigned colors) {
        if (at > bytes || colors * 2u > bytes - at) return false;
        palette.resize(colors);
        for (unsigned i = 0; i < colors; ++i)
            palette[i] = rom[at + 2 * i] | (rom[at + 2 * i + 1] << 8);
        palette[0] = 0; // Both stock loaders clear the backdrop after DMA.
        return true;
    }
};
struct Game {
    int width, height;
    unsigned field_slot, scene_offset, actor_slot, area_text;
    unsigned stock_bg1;
    Point (*project)(int x, int z);
    bool (*load)(const gba::GbaBus&, Chart&);
    unsigned ship_flag = 0;
    unsigned alternate_chart = 0; // only meaningful while the stock chart is open
};

inline std::string area_name(const gba::GbaBus& bus, unsigned room, unsigned door, unsigned base) {
    const auto& g = *treasure_tracker::game;
    bool found = false;
    const auto id = treasure_tracker::entrance_location(g, bus.rom_ptr(), bus.rom_size(), room, door, &found);
    if (found) {
        const auto& text = *tracker_text::config;
        mods::TextEncoder decoder({bus.rom_ptr(), bus.rom_size()}, text.text_table, text.tree_table);
        std::string name;
        if (decoder.decode(base + id, &name)) return tracker_text::utf8(name);
    }
    return {};
}

inline bool ram_record(unsigned p, unsigned bytes) {
    return !(p & 3u) && p >= 0x02000000u && p <= 0x02040000u - bytes;
}

inline Point actor_position(gba::GbaBus& bus, const Game& game, unsigned field, bool local) {
    const bool sailing = game.ship_flag && bus.read16(game.ship_flag);
    const unsigned slot = sailing ? 8 : bus.read32(game.actor_slot);
    if (slot >= 192) return {};
    const unsigned actor = bus.read32(field + 0x14 + 4 * slot);
    if (!ram_record(actor, 0x14)) return {};
    const auto x = static_cast<std::int32_t>(bus.read32(actor + 8));
    const auto z = static_cast<std::int32_t>(bus.read32(actor + 16));
    if (!local) return {x >> 16, z >> 16};
    const auto height = static_cast<std::int32_t>(bus.read32(actor + 12));
    // Scripted arrivals can leave an allocated, unplaced actor at the origin.
    if (x == 0 && height == 0 && z == 0 && bus.read8(actor + 4) == 0) return {};
    return {x >> 16, static_cast<int>((std::int64_t(z) - height) >> 16)};
}

inline Point party_marker(gba::GbaBus& bus, const Game& game, unsigned field) {
    const auto* io = bus.io().raw();
    const unsigned display = io[0] | (io[1] << 8);
    const bool terrain = (display & 0x0C87u) == 0x0C02u; // mode 2, both affine layers, not blanked
    const bool stock = display == 0x1340 && (io[10] | io[11] << 8) == game.stock_bg1;
    if (!terrain && !stock) return {};
    // The stock map substitutes a fixed cursor when the current location is
    // hidden. Its alternate zoom chart in Age has a different coordinate space.
    if (read_flag(bus.ewram_ptr(), 0x11C) ||
        (stock && game.alternate_chart && bus.read16(game.alternate_chart))) return {};
    const Point at = actor_position(bus, game, field, false);
    if (at.x < 0) return {};
    const Point p = game.project(at.x, at.y);
    return p.x >= 0 && p.x < game.width && p.y >= 0 && p.y < game.height ? p : Point{};
}

inline MapImage world_image(const gba::GbaBus& bus, const Game& game) {
    Chart chart;
    if (!game.load(bus, chart) || chart.tiles.size() != std::size_t(game.width * game.height)) return {};
    MapImage image{game.width, game.height};
    image.pixels.reserve(chart.tiles.size());
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const int tile = (y / 8) * (image.width / 8) + x / 8;
            const auto ink = chart.tiles[tile * 64 + (y & 7) * 8 + (x & 7)];
            if (ink >= chart.palette.size()) return {};
            image.pixels.push_back(chart.palette[ink]);
        }
    }
    return image;
}

inline void sample(gba::GbaBus& bus, const Game& game) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    if (now < next || !treasure_tracker::game || !tracker_text::config) return;
    next = now + std::chrono::milliseconds(100);
    const unsigned room_at = 0x02000000u + treasure_tracker::game->current_room;
    const unsigned room = bus.read16(room_at), door = bus.read16(room_at + 2);
    const unsigned field = bus.read32(game.field_slot);
    const bool field_ready = ram_record(field, 0x314);
    const unsigned map = bus.read16(room_at + 8);
    const bool world = room == 2 && map == 2 && field_ready &&
        bus.read8(field + game.scene_offset) == 3;
    // A zeroed save on the title/naming screens still has a room-table entry.
    const bool located = field_ready && (room || door || map) && room != 0xFFFF &&
                         (room != 2 || world);
    static unsigned last_key = 0;
    static bool had_location = false;
    static std::string area;
    const unsigned key = (room << 16) | door;
    if (located != had_location || (located && key != last_key)) {
        area = located ? area_name(bus, room, door, game.area_text) : "";
        last_key = key;
        had_location = located;
    }
    companion_treasure::publish(located && map != 1);
    Point marker;
    const MapImage* art = nullptr;
    static const MapImage* sent = nullptr;
    static bool changed = false;
    if (located && room > 2 && room == map && bus.read8(field + game.scene_offset) == 2) {
        // Weather can change the BG registers between VBlank and the visible field.
        const auto* io = bus.io().raw();
        const auto* ppu = gbarecomp::active_ppu();
        constexpr auto middle = gba::GbaPpu::kScreenHeight / 2;
        if (ppu && ppu->latched_native_line_io_valid()[middle])
            io = ppu->latched_native_line_io() + middle * gba::GbaPpu::kLineIoBytes;
        Chamber chamber{field_game_profile(), bus.ewram_ptr(), io, bus.vram_ptr(), bus.pal_ptr()};
        static MapImage floor, scratch;
        if (chamber.draw(actor_position(bus, game, field, true), scratch, marker)) {
            if (floor != scratch) {
                std::swap(floor, scratch);
                changed = true;
            }
            art = &floor;
        }
    } else if (world) {
        marker = party_marker(bus, game, field);
        if (marker.x >= 0) {
            static const MapImage chart = world_image(bus, game);
            if (!chart.pixels.empty()) art = &chart;
        }
    }
    static unsigned sent_key = 0;
    static Point last;
    static std::string last_area;
    const char* label = area.empty() ? gbarecomp::ui_text("Unknown area") : area.c_str();
    if (!changed && sent == art && sent_key == key && last.x == marker.x &&
        last.y == marker.y && last_area == label) return;
    if (android_set_map(label, key, marker.x, marker.y, art ? art->width : 0, art ? art->height : 0,
                        art && (changed || art != sent) ? art->pixels.data() : nullptr)) {
        changed = false;
        sent = art;
        sent_key = key;
        last_area = label;
        last = marker;
    }
}
} // namespace gsr::companion_map
