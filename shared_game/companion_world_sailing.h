// World movement uses the terrain underfoot and the Lost Age's native heading probes.
#pragma once
#include "companion_world_walk.h"
#include <cmath>
#include <numbers>

namespace gsr::companion_map {
enum class Travel { Walk, Sail, Fly };
inline constexpr Point world_directions[] = {{8, 0}, {8, 8}, {0, 8}, {-8, 8},
                                              {-8, 0}, {-8, -8}, {0, -8}, {8, -8}};

// The Lost Age uses the same climate masks for the hull and for Felix.
// Angles use the cartridge's 1024-entry signed Q14 sine table (08002096).
struct WorldMovement {
    const WorldFootpath& ground;
    const std::uint8_t* sine;
    static int octant(Point from, Point to) {
        const double angle = std::atan2(to.y - from.y, to.x - from.x);
        return (int(std::lround(angle / (std::numbers::pi / 4))) + 8) % 8;
    }
    int component(int angle) const {
        const auto* p = sine + 2 * (((unsigned(angle) + 32) >> 6) & 1023);
        return std::int16_t(p[0] | p[1] << 8);
    }
    Point ahead(Point fixed, int angle, int units) const {
        return {(fixed.x + units * 4 * component(angle + 0x4000)) >> 16,
                (fixed.y + units * 4 * component(angle)) >> 16};
    }
    static Point fixed(Point p) { return {p.x * 65536, p.y * 65536}; }
    bool water(Point p) const {
        const int kind = ground.surface(p.x, p.y);
        return (kind >= 1 && kind <= 4) || kind == 6;
    }
    // At cruising height (at least four units), 08028AAC derives the
    // flight collision class from the surface under the hull each frame.
    // 0802DBD0 then tests each probe against that class.
    static bool flies_over(int from, int to) {
        if (from <= 0 || to <= 0) return false;
        if (from <= 3) return to <= 6;
        if (from == 4) return to <= 8 || to == 10;
        if (from <= 6) return to <= 8;
        return (to >= 4 && to <= 8) || to == 10;
    }
    // The surface helm at 08028534 probes eight units forward, both 1/16
    // turns and both 1/8 turns. Only plot headings the hull can hold.
    bool clear(Point from, int angle, bool flying = false) const {
        const int below = ground.surface(from.x, from.y);
        if (below < 1 || below > (flying ? 12 : 6)) return false;
        for (int offset : {0, -0x1000, 0x1000, -0x2000, 0x2000}) {
            const Point probe = ahead(fixed(from), angle + offset, 8);
            if (flying ? !flies_over(below, ground.surface(probe.x, probe.y)) : !water(probe)) return false;
        }
        return true;
    }
    // 080279B0 tests the foot eight units ahead and a twelfth of a
    // turn to either side. A boardable cell can sit just beyond the bank.
    bool walk(Point from, Point to, int angle) const {
        if (!ground.step(from, to)) return false;
        if (!sine) return true;
        const Point mid{(from.x + to.x) / 2, (from.y + to.y) / 2};
        for (Point p : {from, mid, to}) for (int offset : {0, -0x1555, 0x1555}) {
            const Point probe = ahead(fixed(p), angle + offset, 8);
            if (!ground.passable(probe.x, probe.y)) return false;
        }
        return true;
    }
    // Join a jump to the walking grid with the same footprint as a road edge.
    bool walk_line(Point from, Point to) const {
        const int dx = to.x - from.x, dz = to.y - from.y;
        const int steps = (std::max(std::abs(dx), std::abs(dz)) + 7) / 8;
        if (!steps) return ground.passable(from.x, from.y);
        const int angle = octant(from, to) * 0x2000;
        Point prev = from;
        for (int i = 1; i <= steps; ++i) {
            const Point next{from.x + dx * i / steps, from.y + dz * i / steps};
            if (!walk(prev, next, angle)) return false;
            prev = next;
        }
        return true;
    }
    // World event FC (020086D0) tests 24 units along the ship's facing.
    // Its two adjustments at +4 affect height, which foot collision ignores.
    Point landing(Point ship_fixed, int angle) const {
        const int kind = ground.surface(ship_fixed.x >> 16, ship_fixed.y >> 16);
        if (kind < 1 || kind > 12) return {};
        const Point shore = ahead(ship_fixed, angle, 24);
        if (!ground.passable(shore.x, shore.y) || !ground.passable(shore.x + 6, shore.y) ||
            !ground.passable(shore.x - 6, shore.y)) return {};
        const int cell = shore.y / 32 * (ground.map.side_tiles() / 2) + shore.x / 32;
        if (kind <= 3 && !(ground.map.cell_attributes()[cell] & 0x40)) return {};
        return shore;
    }
    // Coalesce only blocks surrounded on all sides by clear open sea.
    // Coasts, river mouths and flight over land keep the fine grid.
    struct OpenSea {
        std::vector<std::uint8_t> water_blocks, open_blocks;
        bool open_sea(const WorldFootpath& ground, Point p) {
            const int width = ground.map.side_tiles() / 2, x = p.x / 32, z = p.y / 32;
            if (x <= 0 || z <= 0 || x >= width - 1 || z >= width - 1) return false;
            if (open_blocks.empty()) {
                open_blocks.resize(width * width);
                water_blocks.resize(width * width);
            }
            auto& open = open_blocks[z * width + x];
            if (!open) {
                open = 2;
                for (int row = z - 1; row <= z + 1; ++row) for (int col = x - 1; col <= x + 1; ++col) {
                    auto& water = water_blocks[row * width + col];
                    if (!water) {
                        water = ground.map.cell_events()[row * width + col] ? 1 : 2;
                        for (int j = 0; j < 32 && water == 2; j += 4) for (int i = 0; i < 32; i += 4) {
                            const int kind = ground.surface(col * 32 + i, row * 32 + j);
                            if (kind < 1 || kind > 4) { water = 1; break; }
                        }
                    }
                    if (water == 1) { open = 1; return false; }
                }
            }
            return open == 2;
        }
        Point water_node(const WorldFootpath& ground, Point p) {
            return open_sea(ground, p) ? Point{p.x / 32 * 32 + 12, p.y / 32 * 32 + 12} : p;
        }
    };
    template<class Move>
    void connections(Point p, Travel mode, bool wings, OpenSea& sea, Move move) const {
        const bool fly = mode == Travel::Fly;
        if (fly || wings) move(p, fly ? Travel::Sail : Travel::Fly, 40);
        if (fly && !wings) return;
        auto steer = [&](Point to) {
            to = sea.water_node(ground, to);
            const int dx = std::abs(to.x - p.x), dz = std::abs(to.y - p.y);
            const int longest = std::max(dx, dz);
            // Penalize sustained flight slightly so an equal sea course saves PP.
            move(to, mode, ((10 + int(fly)) * longest + 4 * std::min(dx, dz)) / 8);
        };
        if (sea.open_sea(ground, p)) {
            const Point corner{p.x / 32 * 32, p.y / 32 * 32};
            for (int z = -4; z <= 36; z += 8) for (int x = -4; x <= 36; x += 8)
                if (x == -4 || x == 36 || z == -4 || z == 36) steer({corner.x + x, corner.y + z});
            return;
        }
        for (int i = 0; i < 8; ++i) {
            const int angle = i * 0x2000;
            if (!fly) {
                const Point jump = landing(fixed(p), angle);
                if (jump.x >= 0 && walk_line(jump, {jump.x / 8 * 8 + 4, jump.y / 8 * 8 + 4}))
                    move(jump, Travel::Walk, 40, angle);
            }
            const Point d = world_directions[i];
            const Point next{p.x + d.x, p.y + d.y};
            const Point mid{p.x + d.x / 2, p.y + d.y / 2};
            if (clear(p, angle, fly) && clear(mid, angle, fly) && clear(next, angle, fly))
                steer(next);
        }
    }
};
} // namespace gsr::companion_map
