// The party carries the digest of its last marked doorway. The companion
// file and save states carry the crossed thresholds and the chests seen there.
// Copies and branches share older marks without changing each other's trail.
#pragma once
#include "gba_bus.h"
#include "save_files.h"
#include "sha1.h"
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
    using Digest = decltype(gba::Sha1Digest::bytes);
    using Node = std::array<std::uint8_t, save_files::kDoorTrailRecordBytes>;
    static constexpr Digest root{};
    Digest tip{}, loaded{};
    // Discovery order gives each chamber a stable number across save/load.
    std::map<Threshold, int> crossed;
    std::map<int, std::vector<ChestMark>> sightings;
    using Record = std::array<unsigned, 3>;
    static constexpr unsigned chest_tag = 0x8000; // outside the cartridge room range

    static unsigned half(const std::uint8_t* p) { return p[0] | unsigned(p[1]) << 8; }

    void append(gba::GbaBus& bus, Record record) {
        auto* ref = bus.ewram_ptr() + offset;
        // Leave another mod's data alone if it uses this padding.
        if (!std::equal(tag.begin(), tag.end(), ref) &&
            !std::all_of(ref, ref + tag.size() + tip.size(), [](auto b) { return b == 0; })) return;
        Node node{};
        std::copy(tip.begin(), tip.end(), node.begin());
        auto* field = node.data() + tip.size();
        for (unsigned value : record) {
            *field++ = std::uint8_t(value);
            *field++ = std::uint8_t(value >> 8);
        }
        if (!bus.save().add_extension_record(node.data())) return;
        tip = loaded = gba::sha1(node.data(), node.size()).bytes;
        std::copy(tag.begin(), tag.end(), ref);
        std::copy(tip.begin(), tip.end(), ref + tag.size());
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

    bool restore(gba::GbaBus& bus, bool force) {
        const auto* ref = bus.ewram_ptr() + offset;
        Digest id{};
        if (std::equal(tag.begin(), tag.end(), ref)) std::copy_n(ref + tag.size(), id.size(), id.begin());
        if (!force && id == loaded) return false;
        loaded = id;
        crossed.clear();
        sightings.clear();
        tip = root;
        if (id == root) return true;
        // Predecessors are stored before their children, even after a state
        // import. Ignore an incomplete trail (for example a .sav copied alone).
        std::vector<Record> chain;
        const auto& save = bus.save();
        for (auto end = save.extension_size(); end >= save.extension_base_size() + sizeof(Node); end -= sizeof(Node)) {
            const auto* node = save.extension_data() + end - sizeof(Node);
            if (gba::sha1(node, sizeof(Node)).bytes != id) continue;
            const auto* door = node + id.size();
            chain.push_back({half(door), half(door + 2), half(door + 4)});
            std::copy_n(node, id.size(), id.begin());
            if (id == root) {
                for (auto it = chain.rbegin(); it != chain.rend(); ++it) restore_record(*it);
                tip = loaded;
                return true;
            }
        }
        crossed.clear();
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
