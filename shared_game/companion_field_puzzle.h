// Read the same live actors, event rows and ground cells that the field updates
// when a puzzle is solved. Sampling is read-only and has no save-slot lifetime.
#pragma once
#include "companion_doorways.h"
#include "gba_bus.h"
#include <optional>

namespace gsr::companion_map {
// The field's actor in table `slot` (the field record's +0x14 words); 0 past the table's 192 slots.
inline unsigned field_actor(gba::GbaBus& bus, unsigned field, unsigned slot) {
    return slot < 192 ? bus.read32(field + 0x14 + 4 * slot) : 0;
}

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
        const unsigned at = field_actor(bus, field, slot);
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

    // The party's walk to the doorway (`floor_walk`) on the ground the room script left: its
    // platforms, obstacles and cracks (`PuzzleWalk`). The line ends at the next decision: a hop or a
    // fresh crack needs a different input from following the ground to the doorway.
    FieldHint doorway(unsigned route, const char* action, const PuzzleFloor& rules = {}) const {
        const auto [door, ambiguous] = return_door(doors, route);
        const auto floor = ground();
        if (!door || ambiguous || !floor || party.x < 0 || party.y < 0 ||
            party.x >= 2048 || party.y >= 2048) return {};
        constexpr int cells = 128 * 128;
        if (door->first_cell < 0 || door->first_cell >= cells) return {};
        FieldHint hint{action, {chamber.origin.x + door->pin.x * chamber.scale, chamber.origin.y + door->pin.y * chamber.scale}};
        auto tile = [](Point at) { return (at.y / 16) * 128 + at.x / 16; };
        std::bitset<cells> solid, platforms, cracks;
        for (unsigned i = 0; i < rules.platforms; ++i) {
            const auto obj = object(rules.first_platform + i);
            if (obj.ground.x >= 0 && obj.height + rules.platform_height == height) platforms.set(tile(obj.ground));
        }
        for (unsigned i = 0; i < rules.obstacles; ++i) {
            const auto obj = object(rules.first_obstacle + i);
            if (obj.ground.x >= 0 && obj.height == height) solid.set(tile(obj.ground));
        }
        // A weakened crack gives way under a second step: the walk keeps off it, except the one underfoot.
        for (int cell = 0; rules.cracks && cell < cells; ++cell) {
            const unsigned event = floor->event(cell);
            if (event < rules.first_crack || event - rules.first_crack >= rules.cracks) continue;
            if (!flag(rules.first_weak_flag + event - rules.first_crack)) cracks.set(cell);
            else if (cell != tile(party)) solid.set(cell);
        }
        const PuzzleWalk puzzle{&solid, &platforms, &cracks, height, rules.hop != nullptr};
        auto walk = floor_walk(chamber, layout, party, height, {.door_cell = door->first_cell}, doors, nullptr, &puzzle);
        if (walk.walk.empty()) return hint;
        hint.walk = std::move(walk.walk);
        hint.landmark = hint.walk.back();
        if (walk.stop != WalkStop::Goal) hint.action = walk.stop == WalkStop::Hop ? rules.hop : "Cross the marked crack";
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
