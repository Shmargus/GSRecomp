// Read the adjoining field directly from the verified cartridge. Getters in
// the room overlay can depend on the entrance and the current story flags.
// Run those small lookups on private memory, without starting a field script.
#pragma once
#include "companion_doorways.h"
#include "companion_pack_explorer.h"
#include "dry_run.h"
#include "rom_unpack.h"
#include <span>
#include <array>
#include <deque>
#include <functional>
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
    bool scripted = false; // a type-2 icon: its handler picks the exit route (Age Yallam, icon 125)
    int other = -1;        // a scripted icon's landing by its other route (both stored by a position compare, F10)
    Point other_spawn;     // the world spawn of that route: the party lands by the route whose spawn is on its side
    bool by_z = false;     // Age chooser 0200B654: route r1 when the party's z < the icon's (Seal helper not decoded)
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

// The cartridge's town service module, its exit routine and where a door handler reads the
// event that ran it (facts F8, C0028). Export slots: 1 shop (r0 shop, r1 keeper), 2 Sanctum (r0 priest),
// 3 inn (r0 inn, r1 keeper), `second_inn` an inn whose keeper is the talk event's actor. `flag` is the
// story-flag getter, `exit_target` where the exit routine's stub leads. A profile gives `shops` (mapped
// per revision), the slots, `field`, `event_id` and `flag`; ChamberReader finds `exports`, `exit` and
// `exit_target` in the cartridge's code and uses the module only where that code matches.
struct ServiceModule {
    unsigned exports = 0, shops = 0, shop_count = 0, second_inn = 0, exit = 0, field = 0, event_id = 0;
    unsigned flag = 0, exit_target = 0;
};
enum class Service { Sanctum, Inn, Weapons, Armor, Items, Shop };
// A keeper and where the party talks to it: two tiles in front along its facing quarter
// (0 east, 1 south, 2 west, 3 north), or the counter trigger that brings it, projected (x, z - ground).
struct Keeper {
    Service kind;
    Point stop;
    int facing;
};
using ScriptedDoors = std::vector<std::pair<unsigned, unsigned>>; // event id, route

class ChamberReader {
    using Bytes = std::span<const std::uint8_t>;
    Bytes rom;
    const std::uint8_t* iwram;
    unsigned files, rooms, location, live_room;
    bool age;
    std::vector<std::uint8_t> ram;
    static constexpr unsigned overlay = 0x8000, cells = 128 * 128;
    unsigned overlay_size = 0, loaded = ~0u;
    ServiceModule module;
    bool routes_stored = false; // scripted doors leave their route in the field's slot (`stores_route` confirms it where known)
    // The live room's grid, atlas and terrain (0x10000-0x2c400 of `ram`), kept before another room's
    // load overwrites them there: a later draw of the live room reads them back.
    std::vector<std::uint8_t> live_planes;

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
        if (room == loaded) { // dry runs leave the pack as loaded; only the entrance changes
            for (unsigned at : {location, location + 8}) put_half(ram.data() + at + 2, entry);
            return true;
        }
        loaded = ~0u;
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
        loaded = room;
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
    bool active(unsigned gate) const {
        return gate == 0xffff || read_flag(ram.data(), gate) == bool(gate & 0x1000);
    }
    // The found module (F8) holds on this cartridge (a translation patch or hack may report the
    // same revision with other code): each export it follows is an `ldr r4,[pc]; bx r4` stub into the
    // module, the exit routine's stub (when found) leads to its target, and the flag getter reads the bank.
    // Where an `ldr r4,[pc]; bx r4` stub at `at` leads; 0 when it is none.
    unsigned stub(unsigned at) const {
        const auto b = bytes(at - 0x08000000u, 8);
        return b.size() == 8 && Chamber::half(b.data()) == 0x4c00 && Chamber::half(b.data() + 2) == 0x4720
            ? Chamber::word(b.data() + 4) : 0u;
    }
    bool genuine() const {
        for (unsigned slot : {1u, 2u, 3u, module.second_inn})
            if (slot && stub(module.exports + 8 * slot) - module.exports >= 0x10000) return false;
        if (module.exit && stub(module.exit & ~1u) != module.exit_target) return false;
        return reads_bank();
    }
    // Finds the module's exports and exit routine in the cartridge's code, once per ROM for the process.
    // It relies on what both English cartridges show and the module's linking implies for every revision
    // (non-English is unseen: no dump in ROMs/; the revisions' configs place the module elsewhere, Seal
    // German at 080B2600): a module starts with its export run of `ldr r4,[pc]; bx r4` stubs, the module
    // that reads the shop table holds the table's address in its literal pools (4-aligned words), and the
    // exit routine (`stores_route`) is reached through one stub. Exports: the nearest run start below
    // those literals of at least 4 stubs (shorter runs also occur), all literals in one module, else 0 (no
    // module). Exit: the one stub whose Thumb target stores the route; none or several leave it 0 and
    // scripted doors follow their own stubs (`exit_call`).
    void locate() {
        struct Found { unsigned exports = 0, exit = 0, exit_target = 0; };
        static std::map<std::pair<const std::uint8_t*, std::size_t>, Found> found;
        auto [it, fresh] = found.try_emplace({rom.data(), rom.size()});
        if (fresh) {
            std::vector<unsigned> literals, runs; // runs: starts of stub runs long enough for the slots
            std::map<unsigned, bool> routes;      // stub target -> stores the route
            unsigned exits = 0;
            const unsigned slots = std::max(4u, module.second_inn + 1);
            for (unsigned at = 0x08000000u; at - 0x08000000u + 4 <= rom.size(); at += 4) {
                if (word(at - 0x08000000u) == module.shops) literals.push_back(at);
                const unsigned to = stub(at);
                if (!to) continue;
                if (!stub(at - 8)) {
                    unsigned n = 1;
                    while (n < slots && stub(at + 8 * n)) ++n;
                    if (n == slots) runs.push_back(at);
                }
                if (!(to & 1) || !module.field) continue;
                auto [route, tried] = routes.try_emplace(to);
                if (tried) route->second = stores_route(to);
                if (route->second && !exits++) it->second.exit = at + 1, it->second.exit_target = to;
            }
            if (exits != 1) it->second.exit = it->second.exit_target = 0;
            for (const unsigned literal : literals) {
                const auto above = std::upper_bound(runs.begin(), runs.end(), literal);
                const unsigned start = above == runs.begin() || literal - above[-1] >= 0x10000 ? 0 : above[-1];
                if (!start || (it->second.exports && start != it->second.exports)) {
                    it->second.exports = 0;
                    break;
                }
                it->second.exports = start;
            }
        }
        module.exports = it->second.exports;
        module.exit = it->second.exit;
        module.exit_target = it->second.exit_target;
    }
    // The flag getter's literal pool names the story-flag bank.
    bool reads_bank() const {
        for (unsigned at = module.flag & ~3u; at < (module.flag & ~3u) + 0x20; at += 4)
            if (word(at - 0x08000000u) == 0x02000000u + kFlagBank) return true;
        return false;
    }
    // The exit routine only stores its route (F10): its body at `exit_target` is `strh r0` to
    // [field] + event_id + 4, then `bx lr` (Seal loads the field from a literal, Age builds its
    // address). Then a route a pack stores there itself is an exit too (scripted world icons).
    bool stores_route(unsigned target) const {
        std::array<unsigned, 8> r{};
        std::bitset<8> field; // r[i] is an offset from the field record's address
        for (unsigned at = (target & ~1u) - 0x08000000u, n = 0; n < 12; ++n, at += 2) {
            const auto b = bytes(at, 4);
            if (b.empty()) return false;
            const unsigned op = Chamber::half(b.data()), d = op & 7, s = (op >> 3) & 7;
            if ((op >> 11) == 9) r[(op >> 8) & 7] = word(((at + 4) & ~3u) + (op & 255) * 4),
                                 field[(op >> 8) & 7] = false;
            else if ((op >> 11) == 4) r[(op >> 8) & 7] = op & 255, field[(op >> 8) & 7] = false;
            else if ((op >> 11) == 0 && !field[s]) r[d] = r[s] << ((op >> 6) & 31), field[d] = false;
            else if ((op >> 11) == 13 && !field[s] && r[s] + ((op >> 6) & 31) * 4 == module.field) r[d] = 0, field[d] = true;
            else if ((op >> 9) == 12 && !(field[s] && field[(op >> 6) & 7]))
                field[d] = field[s] || field[(op >> 6) & 7], r[d] = r[s] + r[(op >> 6) & 7];
            else return (op >> 11) == 16 && d == 0 && field[s] && r[s] + ((op >> 6) & 31) * 2 == module.event_id + 4 &&
                        Chamber::half(b.data() + 2) == 0x4770;
        }
        return false;
    }
    // A handler's call that leaves its route: a store to the slot itself (pc 0), the module's exit
    // routine, else (no module verified) a call whose stub leads to such a route store.
    std::map<unsigned, bool> exit_stubs;
    bool exit_call(unsigned pc) {
        if (!pc || module.exit) return !pc || pc == (module.exit & ~1u);
        auto [it, fresh] = exit_stubs.try_emplace(pc);
        if (fresh) it->second = stub(pc) && stores_route(stub(pc));
        return it->second;
    }

    // With the overlay loaded: the calls a pack handler makes into ROM, (pc, r0, r1), an unknown
    // argument as ~0u, each with the story flags read on its path. PackExplorer takes both outcomes
    // of every story test, as the probe does (F8); the paths depend on the cartridge alone, so they
    // are kept for the process, and `holds` checks a call's flags against the current bank.
    struct Call {
        unsigned pc, r0, r1;
        PackExplorer::Flags flags;
        bool operator==(const Call&) const = default;
    };
    bool holds(const Call& call) const {
        return std::all_of(call.flags.begin(), call.flags.end(), [&](const auto& f) { return read_flag(ram.data(), f.first) == f.second; });
    }
    const std::vector<Call>& calls(unsigned handler, unsigned event) {
        static std::map<std::array<unsigned, 5>, std::vector<Call>> explored;
        const unsigned room = Chamber::half(ram.data() + location), entry = Chamber::half(ram.data() + location + 2);
        auto [it, fresh] = explored.try_emplace({room, entry, handler, event, unsigned(age)});
        if (!fresh) return it->second;
        PackExplorer explorer(rom, {ram.data() + overlay, overlay_size});
        explorer.flag_read = module.flag;
        auto know = [&](unsigned at, unsigned value, unsigned bytes) {
            for (unsigned k = 0; k < bytes; ++k) explorer.known[at + k] = std::uint8_t(value >> (8 * k));
        };
        for (unsigned at : {location, location + 8}) {
            know(0x02000000u + at, room, 2);
            know(0x02000002u + at, entry, 2);
        }
        // A door handler reads the event that ran it from the field record (F8), seeded here.
        constexpr unsigned stand_in = 0x02030000u;
        if (module.field) {
            know(module.field, stand_in, 4);
            know(stand_in + module.event_id, event, 2);
        }
        if (routes_stored) explorer.route_slot = stand_in + module.event_id + 4;
        explorer.explore(handler, event, [&](const PackExplorer::Call& c) {
            const Call call{c.pc, c.unknown[0] ? ~0u : c.r[0], c.unknown[1] ? ~0u : c.r[1], c.flags};
            if (std::find(it->second.begin(), it->second.end(), call) == it->second.end()) it->second.push_back(call);
        });
        return it->second;
    }
    // With the overlay loaded: the routes each active scripted door (event type&15 == 2) passes
    // to the exit routine, or leaves in its route slot (`routes_stored`), under the current story flags.
    ScriptedDoors loaded_scripts() {
        ScriptedDoors doors;
        if (!module.exit && !routes_stored) return doors;
        for (unsigned at = table(4); const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event), handler = Chamber::word(event + 8);
            if (type == 0xffffffffu) break;
            if ((type & 15) != 2 || handler - 0x02008000u >= overlay_size || !active(Chamber::half(event + 6)))
                continue;
            for (const auto& call : calls(handler, event[4])) {
                const std::pair door{unsigned(event[4]), call.r0};
                if (exit_call(call.pc) && call.r0 < 256 && holds(call) &&
                    std::find(doors.begin(), doors.end(), door) == doors.end()) doors.push_back(door);
            }
        }
        return doors;
    }
    // Ground height at raw (x, z) on `room`'s map sheet, rotated as `draw` rotates it.
    // Empty when the sheet does not load.
    std::function<int(int, int)> sheet_ground(unsigned room) const {
        std::array<unsigned, 6> assets;
        if (!sheet(room, assets)) return {};
        const auto header = bytes(assets[0], age ? 64 : 60);
        std::vector<std::uint8_t> terrain, plane;
        if (header.empty() || !section(assets[0], 0x28, terrain, 1024)) return {};
        terrain.resize(1024);
        if (age ? !section(assets[0], 0x30, plane, cells) || plane.size() != cells
                : !section(assets[0], 0x2c, plane, 4 * cells) || plane.size() != 4 * cells) return {};
        if (!age) plane.erase(plane.begin(), plane.begin() + cells);
        plane.resize(cells);
        const unsigned ground = header[12] / 2 + 128 * (header[13] / 2);
        const DoorGrid layout = age ? DoorGrid::SeparateHeight : DoorGrid::PackedHeight;
        return [terrain = std::move(terrain), plane = std::move(plane), ground, layout](int x, int z) {
            if (x < 0 || z < 0 || x >= 2048 || z >= 2048) return 0;
            const unsigned index = plane[(z / 16 * 128 + x / 16 + ground) % cells];
            return floor_height(terrain.data() + 4 * index, x % 16, z % 16, layout);
        };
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
    // `atlas_too`: also the tile atlas, which only a picture needs.
    template <typename Section>
    bool load_terrain(const Section& section, bool atlas_too = true) {
        std::vector<std::uint8_t> data;
        // The atlas is stored as plain halfwords or as cumulative XORs,
        // with the high and low bytes optionally split into two planes.
        if (atlas_too) {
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
    ChamberReader(const gba::GbaBus& bus, unsigned file_table, unsigned room_table, unsigned room_at, DoorGrid layout,
                  const ServiceModule& services = {})
        : rom(bus.rom_ptr(), bus.rom_size()), iwram(bus.iwram_ptr()), files(file_table - 0x08000000u),
          rooms(room_table), location(room_at), live_room(Chamber::half(bus.ewram_ptr() + room_at)),
          age(layout == DoorGrid::SeparateHeight),
          ram(bus.ewram_ptr(), bus.ewram_ptr() + 0x40000), module(services) {
        // Elsewhere the field record keeps its layout (inferred: the same RAM code across revisions),
        // so scripted doors still read their route slot; the exit routine's body confirms it where known.
        // The flag getter, mapped per revision, stays where its own code reads the bank: door paths keep their flags.
        if (module.shops) locate();
        if (module.shops && (!module.exports || !genuine()))
            module = {.field = module.field, .event_id = module.event_id, .flag = reads_bank() ? module.flag : 0};
        routes_stored = module.field && (!module.exit || stores_route(module.exit_target));
    }

    // The party's room draws from its loaded sheet, which scripts change without flags.
    bool live(unsigned room) const { return room == live_room; }

    int destination(unsigned room, unsigned entry, unsigned trigger, bool preview_fallback = true) {
        if (!load_overlay(room, entry)) return -1;
        return exit_from_table(table(2), room, trigger, preview_fallback);
    }

    // The town byte of a room record (F8): rooms of one town share it.
    unsigned town(unsigned room) const {
        const auto row = bytes(rooms + (room & 511) * 8, 8);
        return row.empty() ? ~0u : row[2];
    }
    // Every exit row of `room` entered by `entry` whose story flag lets it lead on, as target keys.
    // The survey walks these rather than `leads`: a door the explorer cannot follow to its exit
    // call still has its row here.
    std::vector<int> exits(unsigned room, unsigned entry) {
        std::vector<int> result;
        if (!load_overlay(room, entry)) return result;
        bool here = false;
        for (unsigned at = table(2); const auto* row = row_at(at, 4); at += 4) {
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
                if (!gate) break;
                flag = Chamber::word(gate);
            }
            if (here && (!flag || (age && flag == 0xffffffffu) || !read_flag(ram.data(), flag)))
                result.push_back(int(((value & 0xfff) << 16) | ((value >> 12) & 255)));
        }
        return result;
    }
    // Where the active doors of `room` entered by `entry` lead: its walk-on events (type&15 == 1)
    // and scripted doors through the exit list, as the field takes them.
    std::vector<int> leads(unsigned room, unsigned entry) {
        std::vector<int> result;
        if (!load_overlay(room, entry)) return result;
        const unsigned exits = table(2);
        auto add = [&](unsigned route) {
            const int to = exit_from_table(exits, room, route, false);
            if (to >= 0 && std::find(result.begin(), result.end(), to) == result.end()) result.push_back(to);
        };
        for (unsigned at = table(4); const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event);
            if (type == 0xffffffffu) break;
            if ((type & 15) == 1 && active(Chamber::half(event + 6))) add(Chamber::half(event + 8));
        }
        for (const auto& [event, route] : loaded_scripts()) add(route);
        return result;
    }
    // Whether `room`'s pack can call a service `keepers` reads: its veneers hold the address of export
    // slot 1 (shop), 2 (Sanctum), 3 (inn) or `second_inn`; other slots are no town's (Seal Altmiller Cave).
    bool calls_services(unsigned room) {
        if (!module.exports || !load_overlay(room, 0)) return false;
        for (unsigned at = 0; at + 4 <= overlay_size; at += 4) {
            const unsigned offset = (Chamber::word(ram.data() + overlay + at) & ~1u) - module.exports, slot = offset / 8;
            if (offset < 0x80 && offset % 8 == 0 && slot && (slot <= 3 || slot == module.second_inn)) return true;
        }
        return false;
    }
    // Where `entry` places the party in `room`, projected (x, z - height): the pack's flagged
    // entrance row, else (Age) the map file's six-byte arrival, as `placement` reads them.
    std::optional<Point> arrival(unsigned room, unsigned entry) {
        if (!load_overlay(room, entry)) return {};
        for (unsigned at = table(1); const auto* row = row_at(at, 24); at += 24) {
            const unsigned id = Chamber::half(row), flag = Chamber::half(row + 2);
            if (id == 0xffff) break;
            auto coord = [&](int at) { return int(std::int16_t(Chamber::half(row + at))); };
            if (id == entry && (flag == 0xffff || read_flag(ram.data(), flag))) return Point{coord(4), coord(8) - coord(6)};
        }
        std::array<unsigned, 6> assets;
        std::vector<std::uint8_t> spots;
        if (!age || !sheet(room, assets) || !section(assets[0], 0x3c, spots, 0x2000) || spots.size() < 6) return {};
        for (unsigned at = Chamber::half(spots.data()); at + 6 <= spots.size() && spots[at] != 255; at += 6) {
            if (spots[at] != entry) continue;
            const int x = Chamber::half(spots.data() + at + 1), z = Chamber::half(spots.data() + at + 3);
            const auto ground = sheet_ground(room);
            return Point{x, z - (ground ? ground(x, z) : 0)};
        }
        return {};
    }
    ScriptedDoors scripted_doors(unsigned room, unsigned entry) {
        return load_overlay(room, entry) ? loaded_scripts() : ScriptedDoors{};
    }
    // The keepers a talk event (type&15 == 0) of `room` entered by `entry` serves through the
    // service module under the current story flags (Imil's weapons shop opens with flag 0x881), or
    // flags a reachable counter trigger sets (Loho's merchant, flag 0x320), at
    // the object row of the actor slot the call names: party sprites (< 8) keep their slot, the
    // other rows are numbered from 8 (F8).
    std::vector<Keeper> keepers(unsigned room, unsigned entry) {
        std::vector<Keeper> result;
        if (!module.exports || !load_overlay(room, entry)) return result;
        const unsigned objects = table(3), events = table(4);
        std::function<int(int, int)> ground;
        // A keeper whose talk needs a flag (`needs`: the talk event's gate, the call's path) that a walk-on
        // trigger (type&15 == 2) gated on the flag's opposite brings about, running a move script (in the
        // pack) on the keeper's slot, comes to the counter there: the party talks from that trigger's tile
        // nearest the talk event's own actor, facing it (Loho's merchant, flag 0x320; the triggers that send
        // it back are gated like the talk). Read from the sheet's interaction bytes, as `load_terrain` places
        // them. A counter serves the talk actor nearest it: Loho's merchant comes to two, its shop counter
        // and the inn's, where the party talks to actor 9 (the inn's talk event, speaking through slot 8).
        // Elsewhere the stop stays at the slot the call names: a Seal talk event's id is not always its
        // keeper's object slot (Altin's item shop, event id 17, keeper slot 16).
        std::vector<std::uint8_t> plane;
        unsigned base = 0;
        auto quarter = [](Point d) { return std::abs(d.x) >= std::abs(d.y) ? (d.x >= 0 ? 0 : 2) : (d.y >= 0 ? 1 : 3); };
        // The object row of `actor`: its spawn and facing quarter.
        auto row_of = [&](unsigned actor) -> std::optional<std::pair<Point, int>> {
            for (unsigned i = 0, npc = 8; i < 128; ++i) {
                const auto* row = row_at(objects + 24 * i, 24);
                if (!row || Chamber::half(row) == 0xffff) break;
                const unsigned sprite = Chamber::half(row);
                if ((sprite < 8 ? sprite : npc++) != actor) continue;
                return std::pair{Point{Chamber::integer(row + 8), Chamber::integer(row + 16)},
                                 int(((Chamber::half(row + 20) + 0x2000) >> 14) & 3)};
            }
            return {};
        };
        auto counters = [&](unsigned actor, unsigned talk, Point spawn, const PackExplorer::Flags& needs) {
            const auto talker = row_of(talk);
            const Point near = talker ? talker->first : spawn;
            std::vector<std::pair<Point, int>> found;
            for (unsigned at = events; const auto* event = row_at(at, 12); at += 12) {
                const unsigned type = Chamber::word(event), handler = Chamber::word(event + 8), gate = Chamber::half(event + 6);
                if (type == 0xffffffffu) break;
                if ((type & 15) != 2 || handler - 0x02008000u >= overlay_size || gate == 0xffff ||
                    std::find(needs.begin(), needs.end(), std::pair{gate & 0xfffu, !(gate & 0x1000)}) == needs.end()) continue;
                const auto& made = calls(handler, event[4]);
                if (std::none_of(made.begin(), made.end(), [&](const Call& c) {
                        return c.pc != (module.exit & ~1u) && c.r0 == actor && c.r1 - 0x02008000u < overlay_size;
                    })) continue;
                std::array<unsigned, 6> assets;
                if (plane.empty() && sheet(room, assets)) {
                    const auto header = bytes(assets[0], age ? 64 : 60);
                    if (header.empty() || !section(assets[0], 0x2c, plane, 4 * cells) || plane.size() < cells) plane.clear();
                    else base = header[12] / 2 + 128 * (header[13] / 2);
                }
                if (plane.empty()) break;
                Point best{-1, -1};
                for (unsigned i = 0; i < cells; ++i) {
                    const Point tile{int(i % 128) * 16 + 8, int(i / 128) * 16 + 8};
                    if (plane[(i + base) % cells] == event[4] &&
                        (best.x < 0 || std::hypot(tile.x - near.x, tile.y - near.y) < std::hypot(best.x - near.x, best.y - near.y)))
                        best = tile;
                }
                if (best.x < 0) continue;
                const double own = std::hypot(best.x - near.x, best.y - near.y);
                bool other = false;
                for (unsigned at2 = events; const auto* e = row_at(at2, 12); at2 += 12) {
                    if (Chamber::word(e) == 0xffffffffu) break;
                    if ((Chamber::word(e) & 15) || Chamber::word(e + 8) - 0x02008000u >= overlay_size || e[4] == talk) continue;
                    if (const auto row = row_of(e[4]); row && std::hypot(best.x - row->first.x, best.y - row->first.y) < own)
                        other = true;
                }
                if (!other) found.push_back({best, quarter({best.x - near.x, best.y - near.y})});
            }
            return found;
        };
        for (unsigned at = events; const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event), handler = Chamber::word(event + 8);
            if (type == 0xffffffffu) break;
            if ((type & 15) || handler - 0x02008000u >= overlay_size) continue;
            for (const auto& call : calls(handler, event[4])) {
                const auto& [pc, r0, r1, flags] = call;
                const unsigned slot = (pc - module.exports) / 8;
                if (pc < module.exports || pc % 8 || slot >= 16) continue;
                Service kind;
                unsigned actor;
                if (slot == 1 && r0 < module.shop_count) {
                    const auto record = bytes(module.shops - 0x08000000u + r0 * 0x42 + 0x40, 1);
                    if (record.empty() || record[0] > 3) continue;
                    kind = std::array{Service::Items, Service::Weapons, Service::Armor, Service::Shop}[record[0]];
                    actor = r1;
                } else if (slot == 2) kind = Service::Sanctum, actor = r0;
                else if (slot == 3) kind = Service::Inn, actor = r1;
                else if (slot && slot == module.second_inn) kind = Service::Inn, actor = event[4];
                else continue;
                auto needs = flags;
                if (const unsigned gate = Chamber::half(event + 6); gate != 0xffff) needs.push_back({gate & 0xfffu, bool(gate & 0x1000)});
                if (const auto row = row_of(actor)) {
                    const auto& [spawn, facing] = *row;
                    // A need unmet now still offers the keeper while a counter trigger can bring it about.
                    if (!std::all_of(needs.begin(), needs.end(), [&](const auto& need) {
                            return read_flag(ram.data(), need.first) == need.second ||
                                   !counters(actor, event[4], spawn, {need}).empty();
                        })) continue;
                    constexpr Point step[] = {{32, 0}, {0, 32}, {-32, 0}, {0, -32}};
                    auto spots = counters(actor, event[4], spawn, needs);
                    if (spots.empty()) spots.push_back({{spawn.x + step[facing].x, spawn.y + step[facing].y}, facing});
                    if (!ground) ground = sheet_ground(room);
                    for (const auto& [at, faces] : spots) {
                        const Keeper keeper{kind, {at.x, at.y - (ground ? ground(at.x, at.y) : 0)}, faces};
                        if (std::none_of(result.begin(), result.end(), [&](const Keeper& k) {
                                return k.kind == kind && k.stop.x == keeper.stop.x && k.stop.y == keeper.stop.y; }))
                            result.push_back(keeper);
                    }
                }
            }
        }
        return result;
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
        const auto scripts = loaded_scripts();
        std::set<int> seen;
        for (unsigned at = events; const auto* event = row_at(at, 12); at += 12) {
            const unsigned type = Chamber::word(event);
            if (type == 0xffffffff) break;
            const int id = Chamber::half(event + 4);
            const unsigned gate = Chamber::half(event + 6);
            unsigned route = Chamber::half(event + 8);
            // A scripted icon takes the first route its handler passes to the exit routine or stores
            // in the route slot (`loaded_scripts`); `other` keeps the second.
            const auto script = std::find_if(scripts.begin(), scripts.end(), [&](const auto& s) { return int(s.first) == id; });
            if ((type & 15) == 2 && script != scripts.end()) route = script->second;
            else if ((type & 15) != 1) continue;
            if ((gate != 0xffff && read_flag(ram.data(), gate) != bool(gate & 0x1000)) ||
                !seen.insert(id).second) continue;
            const int landing = exit_from_table(exits, 2, route, false);
            if (landing < (3 << 16)) continue;
            const auto actor = actors.find(id);
            const auto spawn = spawns.find(route);
            if (actor != actors.end() || spawn != spawns.end())
                result.push_back({id, landing, actor == actors.end() ? Point{} : actor->second.at,
                                  spawn == spawns.end() ? Point{} : spawn->second,
                                  actor == actors.end() ? -1 : actor->second.sprite, (type & 15) == 2});
            if ((type & 15) == 2 && !result.empty() && result.back().event == id) result.back().by_z = age;
            if ((type & 15) == 2 && !result.empty() && result.back().event == id)
                for (auto s = script + 1; s != scripts.end(); ++s)
                    if (int(s->first) == id) {
                        result.back().other = exit_from_table(exits, 2, s->second, false);
                        if (const auto at = spawns.find(s->second); at != spawns.end()) result.back().other_spawn = at->second;
                        break;
                    }
        }
        // A scripted icon landing where a walk-on icon lands adds no place. Where only a terrain event gives
        // that landing and its other route lands elsewhere (Seal 130 and 47, Bilibin), it stays: the router
        // folds the terrain event into it (`terrain_alias`), keeping the other landing for the road search.
        auto gives = [&](int landing, bool walk_on) {
            return std::any_of(result.begin(), result.end(), [&](const auto& d) {
                return !d.scripted && d.landing == landing && (!walk_on || d.trigger.x >= 0);
            });
        };
        std::erase_if(result, [&](const WorldConnection& c) {
            return c.scripted && gives(c.landing, false) && (gives(c.landing, true) || c.other < 0 || gives(c.other, false));
        });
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

    // What a walk on a room's floor reaches from `from` (raw x/z; unset: where the entrance puts the
    // party): its doors, each with the walking steps (8px cells) to where its walk-on fires, and for
    // each projected stop whether a walk ends within 24 px of it, as `floor_walk` ends one.
    struct FloorWalks {
        Point from;
        std::span<const Point> stops;
        std::vector<Doorway> doors;
        std::vector<int> steps;
        std::vector<bool> reached;
    };
    // False when the room's floor or the start does not load.
    bool floor(unsigned room, unsigned entry, FloorWalks& walks) {
        ChamberPreview preview;
        return draw(room, entry, preview, true, 0, {}, &walks);
    }

    bool draw(unsigned room, unsigned entry, ChamberPreview& preview, bool routing = false, unsigned puzzle_route = 0,
              std::span<const std::pair<unsigned, int>> observed = {}, FloorWalks* walks = nullptr) {
        if (!load_overlay(room, entry)) return false;
        const auto scripted = loaded_scripts();
        std::array<unsigned, 6> assets;
        if (!sheet(room, assets)) return false;
        const unsigned chart = assets[0];
        const auto header = bytes(chart, age ? 64 : 60);
        if (header.empty()) return false;
        auto section = [&](unsigned index, std::vector<std::uint8_t>& data, unsigned limit) {
            return this->section(chart, index, data, limit);
        };
        std::vector<std::uint8_t> data, palette, spots, tiles;
        // A floor walk draws no picture: no palette, tiles or atlas.
        if (!walks) {
            if (!unpack(assets[1], palette, 512) || palette.size() < 2) return false;
            palette.resize(512);
            palette[0] = palette[1] = 0;
            tiles.resize(96 * 1024);
            for (unsigned i = 0; i < 4; ++i) {
                if (!unpack(assets[i + 2], data, 0x4000)) return false;
                std::copy(data.begin(), data.end(), tiles.begin() + (i + 1) * 0x4000);
            }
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
            (!age || ram_block(height_grid, cells, 4));
        if (!resident && live_planes.empty()) live_planes.assign(ram.begin() + 0x10000, ram.begin() + 0x2c400);
        else if (resident && !live_planes.empty()) std::copy(live_planes.begin(), live_planes.end(), ram.begin() + 0x10000);
        if (!resident && !load_terrain(section, !walks)) return false;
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
        if (walks) {
            // The whole chamber, framed as `render` frames it before it crops to what the picture shows.
            chamber.origin = {rect.left, rect.top};
            while (std::max(rect.right - rect.left, rect.bottom - rect.top) > 256 * chamber.scale) chamber.scale *= 2;
            preview.image.width = (rect.right - rect.left + chamber.scale - 1) / chamber.scale;
            preview.image.height = (rect.bottom - rect.top + chamber.scale - 1) / chamber.scale;
        } else if (!chamber.render(arrival, layers.data(), count, scenery, preview.image, ignored)) return false;
        // Give the doorway sampler the tile and height planes in ground-layer coordinates.
        if (ground) {
            std::rotate(grid, grid + 4 * ground, grid + 4 * cells);
            if (age && height_offset) std::rotate(heights.begin(), heights.begin() + height_offset, heights.end());
        }
        preview.doors = doorways(chamber, preview.image, age ? DoorGrid::SeparateHeight : DoorGrid::PackedHeight,
                                 table(4), grid, age ? heights.data() : nullptr, arrival, entry, scripted);
        bool walked = true;
        if (routing) {
            const auto layout = age ? DoorGrid::SeparateHeight : DoorGrid::PackedHeight;
            const auto* plane = age ? heights.data() : nullptr;
            const auto* terrain = ram.data() + 0x2c000;
            const Point start = walks && walks->from.x >= 0 ? walks->from : spawn;
            const auto ice = sliding_tiles(chamber, grid, table(4)); // as the live walker slides
            retain_walkable(preview.doors, grid, plane, terrain, layout, start, rect, puzzle_route, observed, &ice);
            if (walks) walked = walk_from(*walks, preview.doors, grid, plane, terrain, layout, start, rect, &ice);
        }
        // The party's resident grid was rotated in this copy: put it back for the next draw.
        if (resident && ground) std::rotate(grid, grid + 4 * (cells - ground), grid + 4 * cells);
        return walked;
    }
    static bool walk_from(FloorWalks& walks, const std::vector<Doorway>& doors, const std::uint8_t* grid,
                          const std::uint8_t* heights, const std::uint8_t* terrain, DoorGrid layout, Point start,
                          Chamber::Rect rect, const std::bitset<128 * 128>* sliding) {
        if (start.x < 0 || start.y < 0 || start.x >= 2048 || start.y >= 2048) return false;
        constexpr int side = 256;
        const auto blocked = door_thresholds(grid, doors, start);
        std::vector<int> parents;
        const auto reached = walk_floor(grid, heights, terrain, layout, start, rect, &parents, &blocked, sliding);
        walks.doors = doors;
        walks.steps.clear();
        for (const auto& door : doors) {
            std::vector<int> group;
            std::bitset<128 * 128> checked;
            threshold_cells(grid, door.first_cell, checked, group);
            int best = -1;
            threshold_approaches(grid, heights, terrain, layout, group, reached, [&](int cell) {
                int steps = 0;
                for (int at = cell; at >= 0 && (best < 0 || steps < best); at = parents[at]) ++steps;
                if (best < 0 || steps < best) best = steps;
            });
            walks.steps.push_back(best);
        }
        walks.reached.assign(walks.stops.size(), false);
        for (std::size_t i = 0; i < walks.stops.size(); ++i) {
            const Point stop = walks.stops[i];
            for (int z = 0; z < side && !walks.reached[i]; ++z)
                for (int x = std::max(0, stop.x / 8 - 3); x <= std::min(side - 1, stop.x / 8 + 3); ++x) {
                    if (!reached[z * side + x]) continue;
                    const int cx = x * 8 + 4, cz = z * 8 + 4;
                    const int dy = cz - ground_level(grid, heights, terrain, layout, cx, cz) - stop.y;
                    if ((cx - stop.x) * (cx - stop.x) + dy * dy <= 24 * 24) { walks.reached[i] = true; break; }
                }
        }
        return true;
    }
};

// The party's town and its keepers, read from the cartridge once per town and flag bank (F8).
// A town is the rooms sharing the party's room town byte that its exit rows reach. A room whose
// doors, as entered, all lead into one other town belongs to that town (Seal's Sanctum shared by
// Vale, Vault, Bilibin, Xian and Altin). A group of rooms without a keeper is no town. Scripted
// doors are kept for any room read.
// "As entered" is by the floor: of a room holding several buildings (Age room 58, the Sanctum of
// Yallam by entry 4, Apojii by 5 and Mikasalla), only the doors and keepers the party walks to
// from where its entrance puts it count.
class TownServices {
    struct Reach { std::vector<int> leads; std::vector<Keeper> keepers; bool walked = false; };
    // A walked floor, kept across flag banks while its inputs (active doors' destinations, keeper
    // stops) stay the same: the floor itself changes with no story flag.
    struct Walked { std::vector<int> doors; std::vector<Point> stops; std::vector<int> leads; std::vector<bool> reached; };
    std::map<int, Walked> walked;
    std::map<int, std::vector<Keeper>> members; // by key
    std::map<int, Point> arrivals;              // of member keys whose room holds a keeper
    std::map<int, ScriptedDoors> scripts;       // by key, any room
    std::map<int, Reach> reaches;               // by key, any room read
    std::map<unsigned, bool> packs;             // rooms whose pack calls the service module
    std::array<std::uint8_t, 512> flags{};
    unsigned id = ~0u, kinds = 0;
    unsigned party = ~0u; // `room_town`
    int outside = -1; // the last key surveyed outside any town
    int street = -1;  // the member that names the town: its street (own town byte, a door onto the world)

    void validate(const std::uint8_t* bank) {
        if (std::equal(flags.begin(), flags.end(), bank)) return;
        std::copy_n(bank, flags.size(), flags.begin());
        members.clear();
        arrivals.clear();
        scripts.clear();
        reaches.clear();
        id = ~0u;
        kinds = 0;
        outside = -1;
        street = -1;
    }
    bool serving(ChamberReader& reader, unsigned room) {
        auto [it, fresh] = packs.try_emplace(room);
        if (fresh) it->second = reader.calls_services(room);
        return it->second;
    }
    // Where the doors of `key` lead and the keepers it holds. The floor is walked (a draw: the costly
    // read) for a room with keepers, keeping those the party walks to, and when `doors` asks for the
    // doors it walks to; a floor that does not load keeps every active door and keeper.
    const Reach& reach(ChamberReader& reader, int key, bool doors = false) {
        auto [it, fresh] = reaches.try_emplace(key);
        const unsigned room = unsigned(key) >> 16, entry = key & 65535;
        auto& r = it->second;
        if (fresh) {
            if (serving(reader, room)) r.keepers = reader.keepers(room, entry);
            r.leads = reader.leads(room, entry);
        }
        if (r.walked || (r.keepers.empty() && !doors)) return r;
        r.walked = true;
        std::vector<Point> stops;
        for (const auto& k : r.keepers) stops.push_back(k.stop);
        auto same = [](const std::vector<Point>& a, const std::vector<Point>& b) {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](Point p, Point q) { return p.x == q.x && p.y == q.y; });
        };
        auto& memo = walked[key];
        if (memo.reached.size() != stops.size() || memo.doors != r.leads || !same(memo.stops, stops)) {
            ChamberReader::FloorWalks walks{.stops = stops};
            if (!reader.floor(room, entry, walks)) {
                walked.erase(key);
                return r;
            }
            memo = {r.leads, stops, {}, walks.reached};
            for (const auto& door : walks.doors) {
                const int to = reader.destination(room, entry, door.route, false);
                if (to >= 0 && std::find(memo.leads.begin(), memo.leads.end(), to) == memo.leads.end()) memo.leads.push_back(to);
            }
        }
        r.leads = memo.leads;
        for (std::size_t i = r.keepers.size(); i-- > 0;)
            if (!memo.reached[i]) r.keepers.erase(r.keepers.begin() + i);
        return r;
    }
    // The other town every door of `key` the party walks to leads into, or `own`. A door onto the
    // world chart votes for `own` (the world room's byte is no town), so a room reaching both the world
    // and another town keeps its own byte. The floor is walked only when the active doors vote for
    // more than one town.
    unsigned identity(ChamberReader& reader, int key, unsigned own) {
        auto towns = [&](const Reach& r) {
            std::set<unsigned> found;
            for (const int to : r.leads)
                if ((to >> 16) == 2) found.insert(own);
                else if ((to >> 16) != (key >> 16)) found.insert(reader.town(to >> 16));
            return found;
        };
        auto found = towns(reach(reader, key));
        if (found.size() > 1) found = towns(reach(reader, key, true));
        return found.size() == 1 ? *found.begin() : own;
    }
    bool keeps(ChamberReader& reader, unsigned town) {
        for (unsigned room = 0; room < 512; ++room)
            if (reader.town(room) == town && serving(reader, room)) return true;
        return false;
    }

public:
    // The town entering by `key` puts the party in: the one other town its active doors the party walks
    // to lead into (Age room 58 by entry 4 is Yallam's, though the room's byte says Mikasalla; Lunpa's
    // Sanctum entered from the Suhalla Gate, (105,10), is the Gate's), else its room's own byte. A room
    // with a walked door onto the world keeps its own byte (Age North Osenia Islet (133,1), 36, though
    // a house door enters Daila's shared room 11).
    unsigned town_of(ChamberReader& reader, int key) {
        return identity(reader, key, reader.town(unsigned(key) >> 16));
    }
    // `make()` returns a ChamberReader; it is called only when the cache cannot answer.
    template<class Make>
    void survey(int key, const std::uint8_t* bank, Make make) {
        validate(bank);
        if (key >= 0 && members.contains(key)) party = id;
        if (key < 0 || members.contains(key) || key == outside) return;
        auto reader = make();
        const unsigned town = party = town_of(reader, key);
        members.clear();
        arrivals.clear();
        id = ~0u;
        kinds = 0;
        outside = key;
        street = -1;
        // A town with no service pack of its own still serves the keepers its entrance holds (the
        // Suhalla Gate's priest at (105,10)).
        if (!keeps(reader, town) && reach(reader, key).keepers.empty()) return;
        id = town;
        outside = -1;
        std::deque<int> queue{key};
        std::set<int> seen{key};
        bool street_outdoors = false;
        while (!queue.empty() && members.size() < 96) {
            const int at = queue.front();
            queue.pop_front();
            auto& keepers = members[at];
            const auto& r = reach(reader, at);
            // The town is named by its street, the first member with a door onto the world, not by the
            // room the survey starts in (Imil's Sanctum is "Imil Sanctum").
            const bool outdoors = std::any_of(r.leads.begin(), r.leads.end(), [](int to) { return (to >> 16) == 2; });
            if (reader.town(at >> 16) == town && (street < 0 || (outdoors && !street_outdoors)))
                street = at, street_outdoors = outdoors;
            keepers = r.keepers;
            if (!keepers.empty())
                if (const auto arrival = reader.arrival(at >> 16, at & 65535)) arrivals[at] = *arrival;
            for (const auto& keeper : keepers) kinds |= 1u << int(keeper.kind);
            for (const int to : reader.exits(at >> 16, at & 65535)) {
                if ((to >> 16) == 2 || !seen.insert(to).second) continue;
                const unsigned own = reader.town(to >> 16);
                if (own == town || identity(reader, to, own) == town) queue.push_back(to);
            }
        }
    }
    unsigned town() const { return id; }
    // The town of the room last surveyed: the surveyed town of a member, else `town_of` its key, kept
    // whether or not a town was surveyed (a revision without the service module surveys none).
    unsigned room_town() const { return party; }
    int named() const { return street; }
    bool contains(int key) const { return members.contains(key); }
    bool offers(Service kind) const { return kinds & (1u << int(kind)); }
    // The keeper of `kind` a member key's room holds, if any.
    const Keeper* keeper(int key, Service kind) const {
        const auto it = members.find(key);
        if (it == members.end()) return nullptr;
        for (const auto& k : it->second) if (k.kind == kind) return &k;
        return nullptr;
    }
    // How far from the keeper of `kind` entering by member `key` puts the party. One room can hold
    // several buildings (Vault's shops): the entrance nearest the keeper is its door. Unknown: far.
    double distance(int key, Service kind) const {
        const auto* k = keeper(key, kind);
        const auto at = arrivals.find(key);
        if (!k || at == arrivals.end()) return 1e9;
        return std::hypot(at->second.x - k->stop.x, at->second.y - k->stop.y);
    }
    template<class Make>
    const ScriptedDoors& scripted(int key, const std::uint8_t* bank, Make make) {
        validate(bank);
        auto [it, fresh] = scripts.try_emplace(key);
        if (fresh) it->second = make().scripted_doors(key >> 16, key & 65535);
        return it->second;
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
