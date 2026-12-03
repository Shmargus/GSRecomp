// Read the adjoining field directly from the verified cartridge. Getters in
// the room overlay can depend on the entrance and the current story flags.
// Run those small lookups on private memory, without starting a field script.
#pragma once
#include "companion_doorways.h"
#include "dry_run.h"
#include "rom_unpack.h"
#include <span>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <tuple>

namespace gsr::companion_map {
struct ChamberPreview {
    MapImage image;
    std::vector<Doorway> doors;
};

struct WorldConnection {
    int event, landing;
    Point trigger;
    Point spawn;
    int sprite = -1;
};

// A ship uses the interaction layer of the field sheet. The camera box
// distinguishes separate channels that share a room number.
struct SeaFloor {
    Chamber::Rect bounds{};
    Point spawn;
    std::vector<std::uint8_t> cells;
    std::array<int, 256> exits{};
    std::array<std::optional<unsigned>, 256> scripts{};
};

class ChamberReader {
    using Bytes = std::span<const std::uint8_t>;
    Bytes rom;
    const std::uint8_t* iwram;
    unsigned files, rooms, location, live_room;
    bool age;
    std::vector<std::uint8_t> ram;
    static constexpr unsigned overlay = 0x8000, cells = 128 * 128;
    unsigned overlay_size = 0;

    Bytes bytes(unsigned at, unsigned n) const {
        return at <= rom.size() && n <= rom.size() - at ? rom.subspan(at, n) : Bytes{};
    }
    unsigned word(unsigned at) const {
        const auto data = bytes(at, 4);
        return data.empty() ? 0 : Chamber::word(data.data());
    }
    unsigned file(unsigned id) const { return word(files + 4 * id) - 0x08000000u; }
    bool unpack(unsigned at, std::vector<std::uint8_t>& out, unsigned limit) const {
        return at < rom.size() && rom_unpack(rom.data() + at, rom.size() - at, &out, limit);
    }
    static void put_half(std::uint8_t* dst, unsigned value) {
        dst[0] = value;
        dst[1] = value >> 8;
    }
    bool load_overlay(unsigned room, unsigned entry) {
        auto row = bytes(rooms + room * 8, 8);
        std::vector<std::uint8_t> data;
        if (row.empty() || !unpack(file(Chamber::half(row.data())), data, 0x8000) || data.size() < 40) return false;
        // The loader rebases paired Thumb BL halfwords after decompression
        // (Seal 08002D5C, Age 080130D0). Flag-dependent getters call out
        // through these veneers.
        for (unsigned i = 2; i + 2 <= data.size(); i += 2) {
            const unsigned hi = Chamber::half(data.data() + i - 2), lo = Chamber::half(data.data() + i);
            if ((hi >> 11) != 30 || (lo >> 11) != 31) continue;
            const unsigned delta = (((hi & 2047) << 11) | (lo & 2047)) - i / 2;
            put_half(data.data() + i - 2, 0xf000 | ((delta >> 11) & 2047));
            put_half(data.data() + i, 0xf800 | (delta & 2047));
        }
        std::copy(data.begin(), data.end(), ram.begin() + overlay);
        overlay_size = data.size();
        for (unsigned at : {location, location + 8}) {
            put_half(ram.data() + at, room);
            put_half(ram.data() + at + 2, entry);
        }
        return true;
    }
    unsigned table(unsigned export_slot) const {
        gbarecomp::DryRunBus scratch(ram.data(), iwram, rom.data(), rom.size(), 4096, false);
        armv4t::CPUState cpu{};
        cpu.cpsr.mode = unsigned(armv4t::Mode::System);
        cpu.thumb = cpu.cpsr.t = true;
        cpu.R[13] = 0x03007d00;
        cpu.R[14] = 1;
        cpu.R[15] = 0x02008000 + export_slot * 8;
        if (!gbarecomp::dry_run(cpu, scratch, 8192, [](const auto& c) { return c.R[15] == 0; })) return 0;
        return cpu.R[0];
    }
    const std::uint8_t* row_at(unsigned address, unsigned size) const {
        const unsigned offset = address - 0x02008000u;
        if (offset <= overlay_size && size <= overlay_size - offset) return ram.data() + overlay + offset;
        auto data = bytes(address - 0x08000000u, size);
        return data.empty() ? nullptr : data.data();
    }

    // Both field constructors try a flagged, 24-byte entrance row. Age
    // also has six-byte arrivals and four-byte camera boxes in its map file.
    bool placement(unsigned entry, Bytes spots, const std::uint8_t* heights, unsigned ground,
                   Point& arrival, Chamber::Rect& rect, Point& ground_spawn) const {
        const unsigned first = table(1);
        const auto* start = row_at(first, 24);
        if (!start) return false;
        const auto* selected = start;
        bool matched = false;
        for (unsigned at = first; const auto* row = row_at(at, 24); at += 24) {
            const unsigned id = Chamber::half(row), flag = Chamber::half(row + 2);
            if (id == 0xffff) break;
            if (id == entry && (flag == 0xffff || read_flag(ram.data(), flag))) {
                selected = row;
                matched = true;
                break;
            }
        }
        if (!matched && spots.size() >= 6) {
            for (unsigned at = Chamber::half(spots.data()); at + 6 <= spots.size() && spots[at] != 255; at += 6) {
                if (spots[at] != entry) continue;
                const int x = Chamber::half(spots.data() + at + 1), z = Chamber::half(spots.data() + at + 3);
                if (x >= 2048 || z >= 2048) return false;
                const unsigned cell = (z / 16) * 128 + x / 16;
                const unsigned height = heights[(cell + ground) % cells];
                const auto surface = doorway_position(cell, ram.data() + 0x2c000 + 4 * height, DoorGrid::SeparateHeight);
                ground_spawn = {x, z};
                arrival = {x, z + surface.y - ((z / 16) * 16 + 8)};
                if (!(spots[at + 5] & 0x20)) {
                    for (unsigned box = Chamber::half(spots.data() + 4); box + 4 <= spots.size() && spots[box] != 255; box += 4) {
                        Chamber::Rect bounds{16 * spots[box], 16 * spots[box + 1], 16 * spots[box + 2], 16 * spots[box + 3]};
                        if (x >= bounds.left && x <= bounds.right && arrival.y >= bounds.top && arrival.y <= bounds.bottom) {
                            rect.left = std::max(rect.left, bounds.left);
                            rect.top = std::max(rect.top, bounds.top);
                            rect.right = std::min(rect.right, bounds.right);
                            rect.bottom = std::min(rect.bottom, bounds.bottom);
                            break;
                        }
                    }
                }
                return true;
            }
        }
        auto coord = [&](int at) { return int(std::int16_t(Chamber::half(selected + at))); };
        if (matched) ground_spawn = {coord(4), coord(8)};
        arrival = {coord(4), coord(8) - coord(6)};
        if (coord(14) != -1) rect.left = coord(14);
        if (coord(16) != -1) rect.top = coord(16);
        if (coord(18) != -1) rect.right = coord(18);
        if (coord(20) != -1) rect.bottom = coord(20);
        return true;
    }
    template <typename Section>
    bool load_terrain(const Section& section) {
        std::vector<std::uint8_t> data;
        // The atlas is stored as plain halfwords or as cumulative XORs,
        // with the high and low bytes optionally split into two planes.
        if (!section(0x24, data, 0x8001) || data.empty() || !(data.size() & 1) || data[0] > 2) return false;
        auto* atlas = ram.data() + 0x20000;
        std::fill_n(atlas, 0x8000, 0);
        const unsigned words = data.size() / 2;
        unsigned previous = 0;
        for (unsigned i = 0; i < words; ++i) {
            const unsigned value = data[0] == 1
                ? data[1 + i] * 256 + data[1 + words + i]
                : Chamber::half(data.data() + 1 + 2 * i);
            previous = data[0] ? previous ^ value : value;
            put_half(atlas + 2 * i, previous);
        }
        if (!section(0x28, data, 1024)) return false;
        std::fill_n(ram.begin() + 0x2c000, 1024, 0);
        std::copy(data.begin(), data.end(), ram.begin() + 0x2c000);
        if (!section(0x2c, data, 4 * cells) || data.size() != 4 * cells) return false;
        auto* grid = ram.data() + 0x10000;
        unsigned next = 0;
        for (unsigned i = 0; i < cells; ++i) {
            unsigned id = Chamber::half(data.data() + cells * 2 + 2 * i);
            if ((id & 4095) == 4095) {
                id = (id & 0xf000) | next;
                if (next < 4095) ++next;
            }
            put_half(grid + 4 * i, id);
            grid[4 * i + 2] = data[i];
            grid[4 * i + 3] = data[cells + i];
        }
        return true;
    }

    // The exit list groups packed destinations by source room. The first
    // matching trigger (or wildcard) whose optional flag is clear wins.
    int exit_from_table(unsigned exits, unsigned room, unsigned trigger, bool preview_fallback) const {
        bool here = false;
        int fallback = -1;
        for (unsigned at = exits; const auto* row = row_at(at, 4); at += 4) {
            const unsigned value = Chamber::word(row);
            if (value < 0x1000) {
                if (here || value == 0x1ff) break;
                here = value == room;
                continue;
            }
            unsigned flag = 0;
            if (value & (1u << 28)) {
                at += 4;
                const auto* gate = row_at(at, 4);
                if (!gate) return -1;
                flag = Chamber::word(gate);
            }
            if (!here) continue;
            const unsigned target = value & 0xfff, route = (value >> 20) & 255;
            if (fallback < 0) fallback = (target & 511) << 16;
            if ((route == trigger || route == 255) &&
                (!flag || (age && flag == 0xffffffffu) || !read_flag(ram.data(), flag)))
                return (target << 16) | ((value >> 12) & 255);
        }
        return preview_fallback ? fallback : -1;
    }

    bool sheet(unsigned room, std::array<unsigned, 6>& assets) const {
        // Asset 3 exports the field loader. Its literal pool names the
        // map-file bundles and their base index in this cartridge revision.
        const unsigned loader = (word(file(3) + (age ? 0x10c : 0x12c)) & ~3u) - 0x08000000u;
        const unsigned bundles = word(loader - (age ? 8 : 0x16c)) - 0x08000000u;
        const unsigned base = word(loader - (age ? 4 : 0x164));
        if (base > 0xffff) return false;
        const unsigned map = Chamber::half(rom.data() + rooms + room * 8 + 4);
        const auto bundle = bytes(bundles + map * 12, 12);
        if (bundle.empty()) return false;
        for (unsigned i = 0; i < assets.size(); ++i)
            assets[i] = file(base + Chamber::half(bundle.data() + 2 * i));
        return true;
    }
    bool section(unsigned chart, unsigned index, std::vector<std::uint8_t>& data, unsigned limit) const {
        const auto header = bytes(chart, age ? 64 : 60);
        if (header.empty()) return false;
        const unsigned offset = Chamber::word(header.data() + index);
        return offset && offset < rom.size() - chart && unpack(chart + offset, data, limit);
    }

public:
    ChamberReader(const gba::GbaBus& bus, unsigned file_table, unsigned room_table, unsigned room_at, DoorGrid layout)
        : rom(bus.rom_ptr(), bus.rom_size()), iwram(bus.iwram_ptr()), files(file_table - 0x08000000u),
          rooms(room_table), location(room_at), live_room(Chamber::half(bus.ewram_ptr() + room_at)),
          age(layout == DoorGrid::SeparateHeight),
          ram(bus.ewram_ptr(), bus.ewram_ptr() + 0x40000) {}

    // The party's room draws from its loaded sheet, which scripts change without flags.
    bool live(unsigned room) const { return room == live_room; }

    int destination(unsigned room, unsigned entry, unsigned trigger, bool preview_fallback = true) {
        if (!load_overlay(room, entry)) return -1;
        return exit_from_table(table(2), room, trigger, preview_fallback);
    }

    // Called with the world overlay loaded. The same source entrance can
    // have several placements. The first story-enabled row wins.
    std::map<int, Point> world_placements() const {
        std::map<int, Point> result;
        for (unsigned at = table(1); const auto* row = row_at(at, 24); at += 24) {
            const int id = Chamber::half(row), flag = Chamber::half(row + 2);
            if (id == 0xffff) break;
            if (flag == 0xffff || read_flag(ram.data(), flag))
                result.try_emplace(id, Point{Chamber::half(row + 4), Chamber::half(row + 8)});
        }
        return result;
    }

    // A world icon is an actor. Contact dispatches its event number, which
    // selects the exit row. The placement used on leaving town is independent.
    std::vector<WorldConnection> world_connections(unsigned icons, unsigned entry, std::map<int, Point>& spawns) {
        std::vector<WorldConnection> result;
        spawns.clear();
        if (!load_overlay(2, entry)) return result;
        const unsigned exits = table(2), objects = age ? icons : table(3);
        const unsigned stride = age ? 20 : 24;
        const unsigned events = table(4);
        struct Icon { Point at; int sprite; };
        std::map<int, Icon> actors;
        for (unsigned i = 0; i < 128; ++i) {
            const auto* row = row_at(objects + i * stride, stride);
            if (!row || (age ? !row[0] : Chamber::half(row) == 0xffff)) break;
            const unsigned flag = Chamber::half(row + (age ? 10 : 2));
            if ((age && row[1] == 15) ||
                (flag != 0xffff && read_flag(ram.data(), flag) != bool(flag & 0x1000))) continue;
            const Point center = age ? Point{Chamber::half(row + 4), Chamber::half(row + 6)}
                                     : Point{Chamber::integer(row + 8), Chamber::integer(row + 16)};
            if (center.x > 0 && center.y > 0) actors.emplace(i + (age ? 100 : 108),
                Icon{center, age ? int(Chamber::half(row + 2)) : -1});
        }
        spawns = world_placements();
        std::set<int> seen;
        for (unsigned at = events; const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event);
            if (type == 0xffffffff) break;
            const int id = Chamber::half(event + 4);
            const unsigned gate = Chamber::half(event + 6), route = Chamber::half(event + 8);
            if ((type & 15) != 1 || (gate != 0xffff && read_flag(ram.data(), gate) != bool(gate & 0x1000)) ||
                !seen.insert(id).second) continue;
            const int landing = exit_from_table(exits, 2, route, false);
            if (landing < (3 << 16)) continue;
            const auto actor = actors.find(id);
            const auto spawn = spawns.find(route);
            if (actor != actors.end() || spawn != spawns.end())
                result.push_back({id, landing, actor == actors.end() ? Point{} : actor->second.at,
                                  spawn == spawns.end() ? Point{} : spawn->second,
                                  actor == actors.end() ? -1 : actor->second.sprite});
        }
        return result;
    }

    // Read the same event/exit tables as a walking entrance, on the layer
    // addressed by the field boat. A live chart includes script-stamped rocks.
    template<class ScriptExit>
    bool sea_floor(unsigned room, unsigned entry, ScriptExit scripted_exit, SeaFloor& floor) {
        if (!load_overlay(room, entry)) return false;
        std::array<unsigned, 6> assets;
        if (!sheet(room, assets)) return false;
        const auto header = bytes(assets[0], 64);
        if (header.empty()) return false;
        std::vector<std::uint8_t> spots, heights, grid;
        if (!section(assets[0], 0x3c, spots, 0x2000) ||
            !section(assets[0], 0x30, heights, cells) || heights.size() != cells) return false;
        Point arrival;
        floor.bounds = {0, 0, 8 * header[2], 8 * header[3]};
        if (!placement(entry, spots, heights.data(), 0, arrival, floor.bounds, floor.spawn) || floor.spawn.x < 0)
            return false;
        const unsigned origin = header[20] / 2 + 128 * (header[21] / 2);
        const int width = (floor.bounds.right + 15) / 16, height = (floor.bounds.bottom + 15) / 16;
        if (floor.bounds.left < 0 || floor.bounds.top < 0 || width <= 0 || width > 128 || height <= 0 || origin + (height - 1) * 128 + width > cells) return false;
        if (!section(assets[0], 0x2c, grid, 4 * cells) || grid.size() != 4 * cells) return false;
        floor.cells.resize(width * height);
        for (int z = 0; z < height; ++z) for (int x = 0; x < width; ++x) {
            const unsigned tile = origin + z * 128 + x;
            floor.cells[z * width + x] = grid[tile];
        }
        const unsigned exits = table(2);
        for (unsigned at = table(4); const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event);
            if (type == 0xffffffffu) break;
            const auto gate = Chamber::half(event + 6);
            const unsigned id = event[4];
            const bool active = gate == 0xffff || read_flag(ram.data(), gate) == bool(gate & 0x1000);
            int route = -1;
            if ((type & 15) == 1 && active) route = Chamber::half(event + 8);
            if ((type & 15) == 2) {
                floor.scripts[id] = gate;
                if (active) route = scripted_exit(id);
            }
            if (route >= 0) floor.exits[id] = std::max(0, exit_from_table(exits, room, route, false));
        }
        return true;
    }

    bool draw(unsigned room, unsigned entry, ChamberPreview& preview, bool routing = false, unsigned puzzle_route = 0,
              std::span<const std::pair<unsigned, int>> observed = {}) {
        if (!load_overlay(room, entry)) return false;
        std::array<unsigned, 6> assets;
        if (!sheet(room, assets)) return false;
        const unsigned chart = assets[0];
        const auto header = bytes(chart, age ? 64 : 60);
        if (header.empty()) return false;
        auto section = [&](unsigned index, std::vector<std::uint8_t>& data, unsigned limit) {
            return this->section(chart, index, data, limit);
        };
        std::vector<std::uint8_t> data, palette, spots;
        if (!unpack(assets[1], palette, 512) || palette.size() < 2) return false;
        palette.resize(512);
        palette[0] = palette[1] = 0;
        std::vector<std::uint8_t> tiles(96 * 1024);
        for (unsigned i = 0; i < 4; ++i) {
            if (!unpack(assets[i + 2], data, 0x4000)) return false;
            std::copy(data.begin(), data.end(), tiles.begin() + (i + 1) * 0x4000);
        }
        // The party's loaded sheet already includes script changes to tiles
        // and walk-on triggers. Its grid covers the other chambers on it too.
        const auto& profile = field_game_profile();
        const auto* layer = ram.data() + (profile.layer_record_addr - 0x02000000u);
        const unsigned ground = header[12] / 2 + 128 * (header[13] / 2);
        if (ground >= cells) return false;
        const unsigned height_grid = age ? Chamber::word(layer + 0x34) : 0;
        const bool resident = room == live_room &&
            Chamber::word(layer + (age ? 0x30 : 0x2c)) == profile.id_grid_addr + 4 * ground &&
            (!age || ram_record(height_grid, cells));
        if (!resident && !load_terrain(section)) return false;
        auto* grid = ram.data() + 0x10000;
        std::vector<std::uint8_t> heights;
        if (age) {
            if (resident) {
                const auto* plane = ram.data() + (height_grid - 0x02000000u);
                heights.assign(plane, plane + cells);
            } else if (!section(0x30, heights, cells) || heights.size() != cells) return false;
        }
        if (age && !section(0x3c, spots, 0x2000)) spots.clear();
        std::array<std::uint8_t, 0x58> io{};
        if (section(age ? 0x38 : 0x34, data, 0x200) && data.size() >= 4 && Chamber::half(data.data()) != 0xffff)
            std::copy_n(data.begin(), 4, io.begin() + 0x50);
        Chamber chamber{profile, ram.data(), io.data(), tiles.data(), palette.data()};
        chamber.use_stream = false;
        auto& rect = chamber.rect;
        rect = {0, 0, 8 * header[2], 8 * header[3]};
        Point arrival, spawn;
        const unsigned height_offset = resident ? 0 : ground;
        if (!placement(entry, spots, heights.data(), height_offset, arrival, rect, spawn)) return false;
        rect.left = std::max(0, std::min(rect.left, rect.right - 240));
        rect.top = std::max(0, std::min(rect.top, rect.bottom - 160));
        if (rect.right <= rect.left || rect.bottom <= rect.top || rect.right > 2048 || rect.bottom > 2048) return false;
        chamber.camera = {std::clamp(arrival.x - 120, rect.left, std::max(rect.left, rect.right - 240)),
                          std::clamp(arrival.y - 96, rect.top, std::max(rect.top, rect.bottom - 160))};
        std::array<Chamber::Layer, 3> layers;
        unsigned count = 0;
        bool scenery = false;
        for (int i = 0; i < 3; ++i) {
            const auto* settings = header.data() + 12 + 8 * i;
            if (header[4 + i] > 3 || header[7 + i] > 3) continue;
            if (settings[2] != 16 || settings[3] != 16 || settings[4] || settings[5]) { scenery = true; continue; }
            layers[count++] = {3 - i, header[4 + i] | (header[7 + i] << 2), settings[0] * 8, settings[1] * 8};
        }
        if (!count) return false;
        std::sort(layers.begin(), layers.begin() + count, [](auto a, auto b) { return a.order() < b.order(); });
        Point ignored;
        if (!chamber.render(arrival, layers.data(), count, scenery, preview.image, ignored)) return false;
        // Give the doorway sampler the tile and height planes in ground-layer coordinates.
        if (ground) {
            std::rotate(grid, grid + 4 * ground, grid + 4 * cells);
            if (age && height_offset) std::rotate(heights.begin(), heights.begin() + height_offset, heights.end());
        }
        preview.doors = doorways(chamber, preview.image, age ? DoorGrid::SeparateHeight : DoorGrid::PackedHeight,
                                 table(4), grid, age ? heights.data() : nullptr, arrival, entry);
        if (routing) {
            retain_walkable(preview.doors, grid, age ? heights.data() : nullptr,
                            ram.data() + 0x2c000, age ? DoorGrid::SeparateHeight : DoorGrid::PackedHeight,
                            spawn, rect, puzzle_route, observed);
        }
        return true;
    }
};

// Draws of other chambers for one flag bank and trail revision. A chamber's
// doors depend on its entrance, the story flags and the walked trail, so a
// changed bank or revision drops every entry. The live room is drawn afresh.
// Routing reads use only the door list; picker reads keep the picture.
class ChamberCache {
    using Key = std::tuple<unsigned, unsigned, bool, unsigned, std::vector<std::pair<unsigned, int>>>;
    std::map<Key, std::optional<ChamberPreview>> entries;
    std::array<std::uint8_t, 512> flags{};
    unsigned long long revision = 0;
    ChamberPreview live;

public:
    void validate(const std::uint8_t* bank, unsigned long long trail_revision) {
        if (trail_revision == revision && std::equal(flags.begin(), flags.end(), bank)) return;
        entries.clear();
        std::copy_n(bank, flags.size(), flags.begin());
        revision = trail_revision;
    }
    // Null when the chamber cannot be drawn. Sets `drew` when the read was not cached.
    const ChamberPreview* draw(ChamberReader& reader, bool& drew, unsigned room, unsigned entry, bool routing = false,
                               unsigned puzzle_route = 0, std::span<const std::pair<unsigned, int>> observed = {}) {
        if (reader.live(room)) {
            drew = true;
            live = {};
            return reader.draw(room, entry, live, routing, puzzle_route, observed) ? &live : nullptr;
        }
        auto [it, fresh] = entries.try_emplace(Key{room, entry, routing, puzzle_route, {observed.begin(), observed.end()}});
        if (fresh) {
            drew = true;
            ChamberPreview preview;
            if (reader.draw(room, entry, preview, routing, puzzle_route, observed)) {
                if (routing) preview.image = {};
                it->second = std::move(preview);
            }
        }
        return it->second ? &*it->second : nullptr;
    }
};
} // namespace gsr::companion_map
