// Read the same live actors, event rows and ground cells that the field updates
// when a puzzle is solved. Sampling is read-only and has no save-slot lifetime.
#pragma once
#include "companion_doorways.h"
#include "gba_bus.h"
#include <optional>

namespace gsr::companion_map {
struct FieldHint {
    const char* action = nullptr;
    Point landmark; // field x, z minus height
    std::vector<Point> walk{};
};

struct FieldObject {
    Point ground;
    int height = 0;
    Point landmark() const { return {ground.x, ground.y - height}; }
    FieldHint hint(const char* action) const {
        return ground.x < 0 ? FieldHint{} : FieldHint{action, landmark()};
    }
};

struct PuzzleFloor {
    // A room script can place platforms and obstructions before it stamps
    // the terrain, or weaken a floor without changing its height.
    unsigned first_platform = 0, platforms = 0;
    int platform_height = 0;
    unsigned first_obstacle = 0, obstacles = 0;
    unsigned first_crack = 0, cracks = 0, first_weak_flag = 0;
    const char* hop = "Hop to the marked tile";
};

enum class FieldAbility : unsigned { Whirlwind = 0x4e, Pound = 0x86, Move = 0x8c };

struct PuzzleGround {
    const std::uint8_t *cells, *heights, *terrain;
    const std::uint8_t* surface(int cell) const {
        return terrain + 4 * (heights ? heights[cell] : cells[4 * cell + 3]);
    }
    unsigned event(int cell) const { return cells[cell * 4 + 2]; }
};

struct FieldPuzzle {
    gba::GbaBus& bus;
    unsigned field;
    int entrance;
    Point party;
    int height;
    DoorGrid layout;
    const std::vector<Doorway>& doors;
    const Chamber& chamber;

    bool flag(unsigned id) const { return read_flag(bus.ewram_ptr(), id); }

    FieldObject object(unsigned slot) const {
        if (slot >= 192 || !ram_block(field, 0x18 + slot * 4, 4)) return {};
        const unsigned at = bus.read32(field + 0x14 + slot * 4);
        if (!ram_block(at, 0x14, 4)) return {};
        const Point ground{std::int16_t(bus.read16(at + 10)), std::int16_t(bus.read16(at + 18))};
        if ((!ground.x && !ground.y) || ground.x < 0 || ground.x >= 2048 ||
            ground.y < 0 || ground.y >= 2048) return {};
        return {ground, std::int16_t(bus.read16(at + 14))};
    }

    // Both Psynergy dispatchers match the actor form of event kind 5, the
    // ability byte and the flag sense (Seal 0808E50C, Age 080CE36C).
    // Preserve row priority when a script assigns a second action to an actor.
    struct Event { unsigned gate; bool enabled; };
    std::optional<Event> event(unsigned mask, unsigned value, unsigned id) const {
        if (!ram_block(field, 0x14, 4)) return {};
        unsigned at = bus.read32(field + 0x10);
        std::optional<Event> disabled;
        for (; ram_block(at, 12, 4); at += 12) {
            const unsigned type = bus.read32(at);
            if (type == 0xffffffffu) break;
            if ((type & mask) != value || bus.read8(at + 4) != id) continue;
            const unsigned gate = bus.read16(at + 6);
            if (gate == 0xffff || flag(gate) == bool(gate & 0x1000)) return Event{gate, true};
            disabled = Event{gate, false};
        }
        return disabled;
    }

    struct Interaction : Event {
        FieldObject target;
        FieldHint next(const char* action, FieldHint after = {}) const {
            return enabled ? target.hint(action) : after;
        }
    };
    std::optional<Interaction> interaction(unsigned slot, FieldAbility spell) const {
        // Bit 7 makes an event room-wide, even if it also names an actor.
        auto row = event(0xff9f, (unsigned(spell) << 8) | 0x15, slot);
        if (!row) return {};
        return Interaction{*row, object(slot)};
    }

    std::optional<PuzzleGround> ground() const {
        const auto* layer = chamber.record(chamber.profile.layer_record_addr);
        const bool separate = layout == DoorGrid::SeparateHeight;
        const unsigned grid = Chamber::word(layer + (separate ? 0x30 : 0x2c));
        const unsigned heights = separate ? Chamber::word(layer + 0x34) : 0;
        constexpr int cells = 128 * 128;
        if (!ram_block(grid, cells * 4, 4) || (separate && !ram_block(heights, cells, 4))) return {};
        return PuzzleGround{chamber.record(grid), separate ? chamber.record(heights) : nullptr,
                            chamber.record(0x0202c000)};
    }

    // The room script chooses the fall or pickup that advances the story.
    // The running field supplies its availability, tile and elevation.
    FieldHint ground_event(unsigned kind, unsigned id, const char* action) const {
        auto row = event(0x1f, kind, id);
        auto floor = ground();
        if (!row || !row->enabled || !floor) return {};
        Point nearest;
        int best = 2048 * 2048 * 2;
        for (int cell = 0; cell < 128 * 128; ++cell) {
            if (floor->event(cell) != id) continue;
            Point at = doorway_position(cell, floor->surface(cell), layout);
            if (!chamber.rect.contains(at.x, at.y) || chamber.excluded(at.x, at.y)) continue;
            const int dx = at.x - party.x, dy = at.y - (party.y - height);
            if (dx * dx + dy * dy < best) {
                best = dx * dx + dy * dy;
                nearest = at;
            }
        }
        return nearest.x < 0 ? FieldHint{} : FieldHint{action, nearest};
    }

    FieldHint doorway(unsigned route, const char* action, const PuzzleFloor& rules = {}) const {
        const auto [door, ambiguous] = return_door(doors, route);
        const auto floor = ground();
        if (!door || ambiguous || !floor || party.x < 0 || party.y < 0 ||
            party.x >= 2048 || party.y >= 2048) return {};
        constexpr int side = 128, cells = side * side;
        const int end = door->first_cell;
        if (end < 0 || end >= cells) return {};
        FieldHint hint{action, {chamber.origin.x + door->pin.x * chamber.scale, chamber.origin.y + door->pin.y * chamber.scale}};
        auto tile = [](int x, int z) { return (z / 16) * side + x / 16; };
        std::bitset<cells> solid, platforms;
        for (unsigned i = 0; i < rules.platforms; ++i) {
            const auto obj = object(rules.first_platform + i);
            if (obj.ground.x >= 0 && obj.height + rules.platform_height == height)
                platforms.set(tile(obj.ground.x, obj.ground.y));
        }
        for (unsigned i = 0; i < rules.obstacles; ++i) {
            const auto obj = object(rules.first_obstacle + i);
            if (obj.ground.x >= 0 && obj.height == height) solid.set(tile(obj.ground.x, obj.ground.y));
        }
        auto level = [&](int x, int z) {
            const int cell = tile(x, z);
            return platforms[cell] ? height : floor_height(floor->surface(cell), x % 16, z % 16, layout);
        };
        auto jump = [&](int cell) { return (floor->cells[cell * 4 + (floor->heights ? 3 : 1)] & 0x80) != 0; };

        // The two halves of a sloped tile can meet different ledges. Sample
        // the same four quadrants as retain_walkable. A hop covers one empty
        // tile between marked lips or a scripted platform and its bank.
        constexpr int width = side * 2;
        auto node = [](int x, int z) { return (z / 8) * width + x / 8; };
        auto position = [](int n) -> Point { return {n % width * 8 + 4, n / width * 8 + 4}; };
        const int start = node(party.x, party.y);
        std::bitset<cells> thresholds;
        std::vector<int> group;
        threshold_cells(floor->cells, end, thresholds, group);
        std::bitset<width * width> seen;
        std::vector<std::uint16_t> previous(width * width), open{std::uint16_t(start)};
        seen.set(start);
        int finish = -1;
        for (std::size_t i = 0; i < open.size(); ++i) {
            const int from = open[i];
            const auto [x, z] = position(from);
            if (thresholds[tile(x, z)]) { finish = from; break; }
            for (Point d : {Point{8, 0}, {0, -8}, {-8, 0}, {0, 8}}) {
                int nx = x + d.x, nz = z + d.y;
                if (nx < 0 || nx >= 2048 || nz < 0 || nz >= 2048) continue;
                int cell = tile(nx, nz);
                if (solid[cell]) continue;
                if (level(nx, nz) < height - 8 || floor->event(cell) == 255) {
                    if (!rules.hop || cell == tile(x, z)) continue;
                    nx = x + 4 * d.x;
                    nz = z + 4 * d.y;
                    if (nx < 0 || nx >= 2048 || nz < 0 || nz >= 2048) continue;
                    cell = tile(nx, nz);
                    const int lip = tile(x, z);
                    if (!(jump(lip) && jump(cell)) && !platforms[lip] && !platforms[cell]) continue;
                } else if (std::abs(level(x + d.x / 2, z + d.y / 2) - height) > 8) continue;
                const unsigned event = floor->event(cell);
                const int to = node(nx, nz);
                if (seen[to] || solid[cell] || level(nx, nz) != height || event == 255 ||
                    !chamber.rect.contains(nx, nz - height) || chamber.excluded(nx, nz - height)) continue;
                if (cell != tile(x, z) && event >= rules.first_crack && event - rules.first_crack < rules.cracks &&
                    flag(rules.first_weak_flag + event - rules.first_crack)) continue;
                seen.set(to);
                previous[to] = std::uint16_t(from);
                open.push_back(std::uint16_t(to));
            }
        }
        if (finish < 0) return hint;
        std::vector<Point> path;
        for (int at = finish; at != start; at = previous[at]) path.push_back(position(at));
        path.push_back(position(start));
        std::reverse(path.begin(), path.end());

        // End the line at the next decision. A hop or a fresh crack needs a
        // different input from following the ground to the doorway.
        hint.walk.push_back({party.x, party.y - height});
        for (std::size_t i = 1; i < path.size(); ++i) {
            auto [x, z] = path[i];
            const auto before = path[i - 1];
            const unsigned event = floor->event(tile(x, z));
            const bool hop = std::abs(x - before.x) + std::abs(z - before.y) == 32;
            const bool crack = tile(x, z) != tile(before.x, before.y) && event >= rules.first_crack &&
                               event - rules.first_crack < rules.cracks;
            hint.landmark = {x, z - height};
            hint.walk.push_back(hint.landmark);
            if (hop || crack) {
                hint.action = hop ? rules.hop : "Cross the marked crack";
                break;
            }
        }
        return hint;
    }

    // An actor can still accept a spell after the party has found another
    // way around it. First try walking to the intended threshold on this
    // side. Once the event closes, admit the newly opened hops as well.
    template<class Blocked>
    FieldHint crossing(unsigned route, const char* onward, unsigned slot, FieldAbility spell,
                       Blocked blocked, const char* hop = "Hop to the marked tile") const {
        auto row = interaction(slot, spell);
        if (!row || (row->enabled && row->target.ground.x < 0)) return {};
        auto exit = doorway(route, onward, {.first_obstacle = slot, .obstacles = unsigned(row->enabled),
                                            .hop = row->enabled ? nullptr : hop});
        if (!exit.action || !row->enabled || !exit.walk.empty()) return exit;
        return blocked(row->target);
    }
};

// Unassisted puzzle doorways are surveyed connections between disconnected
// pieces of ground. Detailed clues apply only going toward one world exit.
struct PuzzlePassage { int back, onward; };
struct PuzzleCrossing {
    unsigned room, route;
    const PuzzlePassage* passage = nullptr;
    FieldHint (*hint)(const FieldPuzzle&) = nullptr;
};
} // namespace gsr::companion_map
