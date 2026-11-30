// Walking on the world map samples a four-world-unit square in the tile's
// collision mask (Seal 08012204, Age 0802DAC0). Both games try the upper
// layer first and admit surface kinds 5 through 12 for a party on foot.
#pragma once
#include "companion_field_map.h"
#include "../engine/src/runtime/world_map_source.h"
namespace gsr::companion_map {
struct WorldFootpath {
    const gbarecomp::WorldMapSource& map;
    const std::uint8_t* masks;
    bool event_walls;
    int (*mask_set)(std::uint8_t) = nullptr;

    int surface(int x, int z) const {
        const int side = map.side_tiles();
        if (x < 0 || z < 0 || x >= side * 16 || z >= side * 16) return -1;
        const int cell = z / 32 * (side / 2) + x / 32;
        if (event_walls && map.cell_events()[cell] == 255) return -1;
        const int at = (z / 16) * side + x / 16;
        const auto* local_masks = masks + (mask_set ? mask_set(map.cell_attributes()[cell]) * 4096 : 0);
        for (int layer : {1, 0}) {
            const unsigned tile = map.tiles()[layer * side * side + at];
            const unsigned byte = local_masks[layer * 2048 + tile * 8 + ((z / 4) & 3) * 2 + ((x / 8) & 1)];
            const unsigned surface = (byte >> (x & 4 ? 4 : 0)) & 15;
            if (surface) return surface;
        }
        return 7;
    }
    bool passable(int x, int z) const {
        const int kind = surface(x, z);
        return kind >= 5 && kind <= 12;
    }
    bool step(Point from, Point to) const {
        return passable(to.x, to.y) && passable((from.x + to.x) / 2, (from.y + to.y) / 2) &&
            (from.x == to.x || from.y == to.y || (passable(to.x, from.y) && passable(from.x, to.y)));
    }
};
} // namespace gsr::companion_map
