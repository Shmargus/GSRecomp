// The party carries the digest of its last marked doorway. The save's trail
// file (engine gba/save_trail.h) and save states carry the crossed thresholds
// and the chests seen there. Copies and branches share older marks without
// changing each other's trail.
#pragma once
#include "gba_bus.h"
#include <algorithm>
#include <array>
#include <compare>
#include <map>
#include <vector>

namespace gsr::companion_map {
struct Threshold {
    unsigned room, route;
    int first_cell;
    auto operator<=>(const Threshold&) const = default;
};

// The flag is the cartridge pickup flag. Coordinates are fractions of the
// observed chamber chart, used only for the destination thumbnail.
struct ChestMark {
    unsigned flag;
    int x, y;
};

class DoorTrail {
    // Padding after all eight hero records (Seal 0x500, Age 0x520, stride
    // 0x14c), inside the checksummed first payload in both games.
    static constexpr unsigned offset = 0xf80;
    static constexpr std::array<std::uint8_t, 4> tag{'D', 'T', 'R', '1'};
    using Digest = gba::SaveTrail::Id;
    static constexpr Digest root{};
    // `apart` is a trail whose records were missing when the party marked a
    // doorway again. It joins this one once they are here.
    struct Reference {
        Digest tip{}, apart{};
        bool operator==(const Reference&) const = default;
    };
    static constexpr unsigned reference_bytes = tag.size() + 2 * sizeof(Digest);
    Reference held{};
    Digest tip{}; // the record that the marks below end with
    // Discovery order gives each chamber a stable number across save/load.
    std::map<Threshold, int> crossed;
    std::map<int, std::vector<ChestMark>> sightings;
    using Record = std::array<unsigned, 3>;
    static constexpr unsigned chest_tag = 0x8000; // outside the cartridge room range

    static unsigned half(const std::uint8_t* p) { return p[0] | unsigned(p[1]) << 8; }

    static bool tagged(gba::GbaBus& bus) {
        return std::equal(tag.begin(), tag.end(), bus.ewram_ptr() + offset);
    }

    static Reference read(gba::GbaBus& bus) {
        Reference ref;
        if (!tagged(bus)) return ref;
        const auto* at = bus.ewram_ptr() + offset + tag.size();
        std::copy_n(at, ref.tip.size(), ref.tip.begin());
        std::copy_n(at + ref.tip.size(), ref.apart.size(), ref.apart.begin());
        return ref;
    }

    void write(gba::GbaBus& bus) const {
        auto* at = std::copy(tag.begin(), tag.end(), bus.ewram_ptr() + offset);
        at = std::copy(held.tip.begin(), held.tip.end(), at);
        std::copy(held.apart.begin(), held.apart.end(), at);
    }

    void append(gba::GbaBus& bus, Record record) {
        const auto* ref = bus.ewram_ptr() + offset;
        // Leave another mod's data alone if it uses this padding.
        if (!tagged(bus) && !std::all_of(ref, ref + reference_bytes, [](auto b) { return b == 0; })) return;
        gba::SaveTrail::Payload payload;
        auto* field = payload.data();
        for (unsigned value : record) {
            *field++ = std::uint8_t(value);
            *field++ = std::uint8_t(value >> 8);
        }
        const auto id = bus.save().trail().add(tip, payload);
        if (!id) return;
        // Continuing without the party's own trail: keep its name.
        if (held.tip != tip && (held.apart == root || held.apart == tip)) held.apart = held.tip;
        held.tip = tip = *id;
        write(bus);
    }

    // Oldest first. Empty for a trail that is missing records, for example
    // when a .sav was copied alone.
    static std::vector<Record> chain(gba::GbaBus& bus, Digest id) {
        std::vector<Record> records;
        while (id != root) {
            const auto* node = bus.save().trail().find(id);
            if (!node) return {};
            std::copy_n(node, id.size(), id.begin());
            const auto* door = node + id.size();
            records.push_back({half(door), half(door + 2), half(door + 4)});
        }
        std::reverse(records.begin(), records.end());
        return records;
    }

    // Older records are (room, route, cell). A tagged record instead holds
    // (pickup flag, earlier doorway number, thumbnail position). Only a new
    // threshold advances the doorway numbering used by junction routes.
    void restore_record(Record record) {
        const auto [room, route, cell] = record;
        if (room & chest_tag) {
            if (route && route < unsigned(next_number()))
                sightings[int(route)].push_back({room & ~chest_tag, int(cell & 255), int(cell >> 8)});
        } else {
            crossed.emplace(Threshold{room, route, int(cell)}, next_number());
        }
    }

public:
    int number(Threshold door) const {
        const auto it = crossed.find(door);
        return it == crossed.end() ? 0 : it->second;
    }
    int next_number() const { return int(crossed.size()) + 1; }
    bool contains(Threshold door) const { return crossed.contains(door); }

    // A new game clears the party but not this padding.
    static void forget(gba::GbaBus& bus) {
        if (tagged(bus)) std::fill_n(bus.ewram_ptr() + offset, reference_bytes, std::uint8_t(0));
    }

    bool restore(gba::GbaBus& bus, bool force) {
        const Reference ref = read(bus);
        if (!force && ref == held) return false;
        held = ref;
        tip = root;
        crossed.clear();
        sightings.clear();
        const auto own = chain(bus, held.tip), apart = chain(bus, held.apart);
        if (!apart.empty()) tip = held.apart;
        else if (!own.empty()) tip = held.tip;
        for (const auto& record : apart.empty() ? own : apart) restore_record(record);
        if (apart.empty() || own.empty()) return true;
        // Both trails are here. Add the later one's marks after the earlier.
        held = {tip, root};
        std::vector<Threshold> doors; // numbered as they were on their own
        for (const auto& [room, route, cell] : own) {
            if (!(room & chest_tag)) {
                doors.push_back({room, route, int(cell)});
                mark(bus, doors.back());
            } else if (route && route <= doors.size()) {
                remember(bus, number(doors[route - 1]), {room & ~chest_tag, int(cell & 255), int(cell >> 8)});
            }
        }
        write(bus);
        return true;
    }

    void mark(gba::GbaBus& bus, Threshold door) {
        if (!crossed.emplace(door, next_number()).second) return;
        append(bus, {door.room, door.route, unsigned(door.first_cell)});
    }

    const std::vector<ChestMark>& chests(int anchor) const {
        static const std::vector<ChestMark> empty;
        const auto it = sightings.find(anchor);
        return it == sightings.end() ? empty : it->second;
    }

    void remember(gba::GbaBus& bus, int anchor, ChestMark chest) {
        if (anchor <= 0 || anchor > 0xffff || chest.flag >= 0x1000) return;
        auto& marks = sightings[anchor];
        for (const auto& mark : marks) if (mark.flag == chest.flag) return;
        marks.push_back(chest);
        append(bus, {chest_tag | chest.flag, unsigned(anchor), unsigned(chest.y * 256 + chest.x)});
    }
};
} // namespace gsr::companion_map
