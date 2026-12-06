// Android Map companion. Sample on the emulation thread, before the
// optional GPU field capture. Never run the guest map menu to obtain a chart.
#pragma once
#include "android_display.h"
#include "companion_battle_opening.h"
#include "companion_journal.h"
#include "companion_treasure.h"
#include "companion_junctions.h"
#include "companion_field_puzzle.h"
#include "companion_sea_passage.h"
#include "companion_town_map.h"
#include "companion_world_route.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "runtime_bus_bridge.h"
#include "treasure_tracker.h"
#include <chrono>
#include <numbers>
#include <optional>
#include <tuple>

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
// A reward the field placed: its actor, or where the game keeps no actor for it (a Seal jar or barrel
// tile), `at` (raw x/z) and the floor `height` it is searched from.
struct ChestActor { unsigned flag, actor; Point at{}; int height = 0; };
struct WorldEntrance {
    unsigned room, door, visit_id; // native world-chart location, which can differ from the room key
    std::span<const Point> approach; // from the town gate to the walk-on trigger, in world units
};
struct WorldPieceChange { unsigned gate, cell, piece; };
struct RoadAtlas {
    unsigned directory_file;
    std::span<const WorldPieceChange> changes;
};
struct Game {
    int width, height;
    unsigned field_slot, scene_offset, actor_slot, area_text;
    unsigned stock_bg1;
    Point (*project)(int x, int z);
    bool (*load)(const gba::GbaBus&, Chart&);
    void (*chest_actors)(gba::GbaBus&, unsigned field, unsigned room, std::vector<ChestActor>&);
    unsigned file_table;
    DoorGrid door_grid;
    ServiceModule services; // towns' keepers and scripted doors (companion_chamber_preview.h)
    std::span<const WorldEntrance> entrances;
    // A town reached by a scripted world event has no walk-on cell to aim for: its gate on the world,
    // and the room key that gate lands in (-1: none).
    Point town_trigger;
    int town_landing = -1;
    gbarecomp::WorldMapSource& (*world_source)();
    RoadAtlas roads;
    // The field's actor list (`standing_tiles`): the RAM word that holds it (0: not read) and a record's size.
    unsigned actor_list, actor_record;
    unsigned world_icons = 0;
    std::span<const PuzzleCrossing> puzzles{};
    // A stock window (menu, dialogue, portrait) is up: its art can replace the field's tiles and colours.
    bool (*window_open)(gba::GbaBus&) = nullptr;
    unsigned ship_flag = 0;
    unsigned alternate_chart = 0; // only meaningful while the stock chart is open
    const std::uint8_t* (*foot_masks)(const gba::GbaBus&) = nullptr;
    int (*mask_set)(std::uint8_t) = nullptr;
    unsigned sailing_sine = 0, travel_mode = 0;
    int (*icon_radius)(const gba::GbaBus&, unsigned sprite) = nullptr;
    Point (*mooring)(gba::GbaBus&) = nullptr; // saved 16.16 world coordinates
    bool (*can_board)(gba::GbaBus&, Point, Point, int) = nullptr;
    bool (*can_fly)(gba::GbaBus&) = nullptr;
    int (*party_pp)(gba::GbaBus&) = nullptr; // current PP summed over the joined party (flight range)
    const SeaPassage* sea_passage = nullptr;
};

inline bool aboard(gba::GbaBus& bus, const Game& game) { return game.ship_flag && bus.read16(game.ship_flag); }

// Ship, helm, wings and mooring, read once per sample for every travel decision.
// Seal has no ship: it stays ashore with no mooring and no wings.
struct TravelState {
    bool aboard = false;
    int helm = 0;   // field travel mode while aboard: 7 at the helm, 8 airborne
    bool wings = false;
    Point mooring;  // saved 16.16 world position while ashore
    int range = 0;  // flight in world units the party's PP lasts (C0062)
    static TravelState read(gba::GbaBus& bus, const Game& game) {
        TravelState s;
        s.aboard = companion_map::aboard(bus, game);
        s.helm = s.aboard ? bus.read8(game.travel_mode) : 0;
        if (!game.mooring || game.sailing_sine + 2048u > bus.rom_size()) return s;
        s.mooring = game.mooring(bus);
        s.wings = game.can_fly && game.can_fly(bus);
        // 2 units a frame; the first PP goes 41 frames after take-off, then one every 10 frames
        // (C0062: 20 * PP + 62 from the helm). Airborne, the next drain may be one frame away:
        // 20 * (PP - 1) holds at the helm and in the air alike, so a take-off keeps the route.
        if (s.wings && game.party_pp) s.range = std::max(0, 20 * game.party_pp(bus) - 20);
        return s;
    }
    WorldTravel as(Travel mode) const { return {mode, mode == Travel::Walk ? mooring : Point{}, wings, range}; }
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

// Where the field's spawn record placed the party (x, z - height); none while no field holds one.
inline Point spawn_point(gba::GbaBus& bus, const Game& game) {
    const unsigned field = bus.read32(game.field_slot);
    if (!ram_record(field, 4)) return {};
    const unsigned spawn = bus.read32(field);
    if (!ram_record(spawn, 24) || bus.read16(spawn) != bus.read32(game.actor_slot)) return {};
    auto integer = [&](unsigned at) { return int(std::int16_t(bus.read16(spawn + at + 2))); };
    return {integer(8), integer(16) - integer(12)};
}
inline Point actor_position(gba::GbaBus& bus, unsigned actor, bool local) {
    if (!ram_record(actor, 0x14)) return {};
    const auto x = static_cast<std::int32_t>(bus.read32(actor + 8));
    const auto z = static_cast<std::int32_t>(bus.read32(actor + 16));
    if (!local) return {x >> 16, z >> 16};
    const auto height = static_cast<std::int32_t>(bus.read32(actor + 12));
    // Scripted arrivals can leave an allocated, unplaced actor at the origin.
    if (x == 0 && height == 0 && z == 0 && bus.read8(actor + 4) == 0) return {};
    return {x >> 16, static_cast<int>((std::int64_t(z) - height) >> 16)};
}

inline unsigned party_actor(gba::GbaBus& bus, const Game& game, unsigned field, bool sailing) {
    const unsigned slot = sailing ? 8 : bus.read32(game.actor_slot);
    return slot < 192 ? bus.read32(field + 0x14 + 4 * slot) : 0;
}

// The 16px tiles of the drawn floor the party's `leader` cannot walk into for a standing actor. The stock
// field step (Seal 0800EBEC, Age 08027064) runs through the 64 records of `game.actor_list`: one in use
// (+0 not zero) with the solid bit (+0x59 bit 0), other than the leader, stops the leader when the point
// 4px ahead of it comes within (leader +0x20 - 2) + (actor +0x20 - 2) of the actor's x, height, z (Seal
// 0800EBA0, Age 08026F80). A tile counts when one of its four 8px walk cells, on its own ground, is that
// close to an actor; the party's own tile never does.
inline std::bitset<128 * 128> standing_tiles(gba::GbaBus& bus, const Game& game, const Chamber& chamber,
                                             unsigned leader) {
    std::bitset<128 * 128> tiles;
    const auto [grid, heights, terrain] = floor_planes(chamber, game.door_grid);
    if (!grid || !game.actor_list || !ram_record(leader, 0x5c)) return tiles;
    const unsigned list = bus.read32(game.actor_list);
    const int own = bus.read16(leader + 0x20) - 2;
    auto integer = [&](unsigned at) { return static_cast<std::int32_t>(bus.read32(at)) >> 16; };
    for (unsigned i = 0; i < 64; ++i) {
        const unsigned actor = list + i * game.actor_record;
        if (actor == leader || !ram_record(actor, 0x5c) || !bus.read32(actor) || !(bus.read8(actor + 0x59) & 1))
            continue;
        const int reach = own + bus.read16(actor + 0x20) - 2;
        const int x = integer(actor + 8), y = integer(actor + 12), z = integer(actor + 16);
        if (reach <= 0 || reach > 64) continue; // field radii are a few px; a larger one is no actor we know
        for (int cz = std::max(0, (z - reach) / 8); cz <= std::min(255, (z + reach) / 8); ++cz)
            for (int cx = std::max(0, (x - reach) / 8); cx <= std::min(255, (x + reach) / 8); ++cx) {
                const int dx = cx * 8 + 4 - x, dz = cz * 8 + 4 - z;
                const int dy = y - ground_level(grid, heights, terrain, game.door_grid, cx * 8 + 4, cz * 8 + 4);
                if (dx * dx + dy * dy + dz * dz < reach * reach) tiles.set(cz / 2 * 128 + cx / 2);
            }
    }
    const Point party = actor_position(bus, leader, false);
    if (party.x >= 0 && party.y >= 0 && party.x < 2048 && party.y < 2048) tiles.reset(party.y / 16 * 128 + party.x / 16);
    return tiles;
}

// Room and ground-grid component stay the same when the party returns to
// the junction by a different entrance. Keep routes distinct on scripted tiles.
struct DoorHistory {
    DoorTrail trail;
    std::map<int, std::vector<std::pair<unsigned, int>>> walks;

    std::span<const std::pair<unsigned, int>> walked_from(int landing) const {
        const auto it = walks.find(landing);
        if (it == walks.end()) return {};
        return it->second;
    }
    int source = -1, arrival = -1;
    bool unloaded = false;
    int spawn_key = -1;
    unsigned long long spawn_epoch = 0, spawn_frames = 0;
    bool spawn_battle = false;
    Point spawn_at, spawn_live;

    // Where the party entered the room it is in, followed every VBlank, attached or not. The spawn
    // record names it, but a random battle's return to the field writes it where the party stood
    // (Seal Altmiller): a placement after a battle is no arrival. Any other placement is: a new room
    // or entry, a loaded state, the field rebuilt by Retreat (even at the same spot).
    void track_arrival(int key, Point live) {
        if (spawn_frames != companion_battle_opening::battle_frames) spawn_battle = true;
        spawn_frames = companion_battle_opening::battle_frames;
        const bool placed = live.x >= 0 && (live.x != spawn_live.x || live.y != spawn_live.y);
        if (key != spawn_key || spawn_epoch != g_runtime_state_epoch) {
            spawn_key = key;
            spawn_epoch = g_runtime_state_epoch;
            spawn_at = live;
            spawn_battle = false;
        } else if (placed) {
            if (!spawn_battle || spawn_at.x < 0) spawn_at = live;
            spawn_battle = false;
        }
        spawn_live = live;
    }
    Threshold departure{};
    int observed_key = -1;
    std::vector<ChestMark> observed;
    unsigned long long epoch = 0, revision = 0;

    void sync(gba::GbaBus& bus, bool title = false) {
        if (trail.restore(bus, title || epoch != g_runtime_state_epoch)) {
            source = arrival = observed_key = -1;
            walks.clear();
            ++revision;
        }
        if (epoch != g_runtime_state_epoch) scripted_key = -1; // a load is no crossing
        epoch = g_runtime_state_epoch;
    }

    void observe(int key, const std::vector<ChartChest>& chests, const MapImage& image, const ChestCatalog& catalog) {
        if (observed_key != key) {
            observed_key = key;
            observed.clear();
        }
        for (const auto& chest : chests) {
            const unsigned flag = catalog.treasures[chest.number - 1].flag;
            if (std::none_of(observed.begin(), observed.end(), [flag](const auto& mark) { return mark.flag == flag; }))
                observed.push_back({flag, chest.pin.x * 256 / image.width, chest.pin.y * 256 / image.height});
        }
    }

    // The scripted doors of the room the Map last drew, by event id (`ChamberReader::scripted_doors`),
    // and the thresholds it drew for their routes; where it last saw the party there (raw x/z).
    int scripted_key = -1;
    ScriptedDoors scripted;
    std::vector<Doorway> scripted_cells;
    Point last_party;

    void drawn(int key, const ScriptedDoors& doors, const std::vector<Doorway>& drawn_doors, Point party) {
        scripted_key = key;
        last_party = party;
        scripted = doors;
        scripted_cells.clear();
        for (const auto& d : drawn_doors)
            if (std::any_of(doors.begin(), doors.end(), [&](const auto& e) { return e.second == d.route; }))
                scripted_cells.push_back(d);
    }
    // A scripted door's accepted event (type 2) is dispatched without the lookup `departing` follows. The
    // first placed sample in another room takes the departure from the last drawn room's scripted
    // threshold whose cartridge route leads here, the one nearest where the Map last saw the party
    // when several do (Age Loho room 266: routes 6, 8 and 9 land at (267,6)); `arrived` then confirms it.
    void infer(gba::GbaBus& bus, const Game& game, int key) {
        const int from = std::exchange(scripted_key, -1); // one try per drawn room
        if (from < 0 || key == from || scripted_cells.empty() || !treasure_tracker::game) {
            if (key == from) scripted_key = from;
            return;
        }
        const unsigned room = unsigned(from) >> 16, entry = from & 0xffff;
        ChamberReader reader(bus, game.file_table, treasure_tracker::game->room_records,
                             treasure_tracker::game->current_room, game.door_grid);
        std::optional<Threshold> found;
        long best = 0;
        bool tied = false;
        for (const auto& d : scripted_cells) {
            if (reader.destination(room, entry, d.route, false) != key) continue;
            if (found && found->route == d.route && found->first_cell == d.first_cell) continue;
            const long dx = d.first_cell % 128 * 16 + 8 - last_party.x, dz = d.first_cell / 128 * 16 + 8 - last_party.y;
            const long distance = dx * dx + dz * dz;
            if (found && distance == best) tied = true;
            if (found && distance >= best) continue;
            found = Threshold{room, d.route, d.first_cell};
            best = distance;
            tied = false;
        }
        if (!found || tied) return;
        source = from;
        arrival = -1;
        unloaded = true;
        departure = *found;
    }

    // Both fields can dispatch a walk-on event and unload before the next
    // VBlank. Capture the accepted event here and confirm the live arrival
    // before marking either side. A scripted door (type 2) takes the route its
    // handler passes to the exit routine; one the cartridge dispatches without
    // this lookup is inferred on arrival (`infer`).
    void departing(gba::GbaBus& bus, const Game& game, unsigned event) {
        sync(bus);
        const unsigned type = ram_record(event, 12) ? bus.read32(event) & 15 : 0;
        if ((type != 1 && type != 2) || !treasure_tracker::game) return;
        const unsigned field = bus.read32(game.field_slot);
        if (!ram_record(field, 0x314) || bus.read8(field + game.scene_offset) != 2) return;
        const unsigned room_at = 0x02000000u + treasure_tracker::game->current_room;
        const unsigned room = bus.read16(room_at);
        if (room <= 2 || room != bus.read16(room_at + 8)) return;
        unsigned route = bus.read16(event + 8);
        if (type == 2) {
            const auto door = std::find_if(scripted.begin(), scripted.end(), [&](const auto& d) {
                return d.first == bus.read8(event + 4);
            });
            if (scripted_key != int((room << 16) | bus.read16(room_at + 2)) || door == scripted.end()) return;
            route = door->second;
        }
        source = int((room << 16) | bus.read16(room_at + 2));
        arrival = -1;
        unloaded = false;
        const unsigned grid = bus.read32(field_game_profile().layer_record_addr +
                                         (game.door_grid == DoorGrid::PackedHeight ? 0x2c : 0x30));
        int first = -1;
        if (ram_record(grid, 128 * 128 * 4)) {
            const Point party = actor_position(bus, party_actor(bus, game, field, aboard(bus, game)), false);
            first = crossed_threshold(bus.ewram_ptr() + (grid - 0x02000000u), party, bus.read8(event + 4));
        }
        departure = {room, route, first};
    }

    // An arrival or a chest in this room still waits for its place on the chart. A reward outside the
    // chamber's `rect` never gets one (a sheet the room shares with its neighbours): it waits for nothing.
    bool pending(gba::GbaBus& bus, const Game& game, unsigned field, int key, const ChestCatalog& catalog,
                 Chamber::Rect rect) const {
        namespace tt = treasure_tracker;
        if (arrival == key) return true;
        const int place = tt::current_place.load(std::memory_order_relaxed);
        if (place < 0) return false;
        std::vector<ChestActor> actors;
        game.chest_actors(bus, field, unsigned(key) >> 16, actors);
        return std::any_of(actors.begin(), actors.end(), [&](const auto& chest) {
            const int number = catalog.number(chest.flag);
            const Point lifted = chest.actor ? actor_position(bus, chest.actor, true)
                                             : Point{chest.at.x, chest.at.y - chest.height};
            return number && tt::all[number - 1].place == unsigned(place) && rect.contains(lifted.x, lifted.y) &&
                   (observed_key != key || std::none_of(observed.begin(), observed.end(),
                        [&](const auto& mark) { return mark.flag == chest.flag; }));
        });
    }

    bool arrived(gba::GbaBus& bus, const Game& game, int key, bool field_ready, bool dungeon, bool world) {
        if (arrival != key) arrival = -1;
        if (source < 0 && field_ready && (dungeon || world)) infer(bus, game, key);
        if (source < 0) return false;
        if (!field_ready) unloaded = true;
        if ((!dungeon && !world) || (key == source && !unloaded)) return false;
        if (departure.first_cell >= 0) {
            trail.mark(bus, departure);
            auto& exits = walks[source];
            const auto edge = std::pair{departure.route, departure.first_cell};
            if (std::find(exits.begin(), exits.end(), edge) == exits.end()) exits.push_back(edge);
            if (source == observed_key) {
                const int anchor = trail.number(departure);
                for (const auto& chest : observed)
                    if (!read_flag(bus.ewram_ptr(), chest.flag)) trail.remember(bus, anchor, chest);
            }
        }
        observed_key = -1;
        source = -1;
        scripted_key = -1; // the departed room's doors are spent
        arrival = dungeon ? key : -1;
        return true;
    }

    void entered(gba::GbaBus& bus, const Game& game, int key, const std::vector<Doorway>& doors) {
        if (arrival != key) return;
        const unsigned room = unsigned(key) >> 16, route = unsigned(key) & 0xffff;
        const auto [back, ambiguous] = return_door(doors, route);
        if (!back) return; // The new field may still be placing its actors.
        arrival = -1;
        if (ambiguous) return;
        // A one-way arrival beside another exit leaves that exit unexplored.
        ChamberReader reader(bus, game.file_table, treasure_tracker::game->room_records,
                             treasure_tracker::game->current_room, game.door_grid);
        if (reader.destination(room, route, route) == int((departure.room << 16) | departure.route))
            trail.mark(bus, {room, route, back->first_cell});
    }
};

inline DoorHistory door_history;

// The Map snapshot as a sample builds it. Pin actions: doorways are 16-bit routes; chests use
// companion_treasure::key.
struct MapPins : CompanionMapSnapshot {
    enum { WorldEntrancePin = 5, Guide = 8, ChestBearing = 16, GuidedExit = 32 };

    void add_doors(const std::vector<Doorway>& doors, unsigned room, const DoorHistory& history) {
        for (const auto& d : doors) {
            const bool used = history.trail.contains({room, d.route, d.first_cell});
            const int kind = (d.entrance ? 2 : 1) + (used ? 2 : 0);
            markers.insert(markers.end(), {d.pin.x, d.pin.y, kind, int(d.route)});
            const char* name = d.entrance ? "Entrance" : used ? "Crossed" : "Unexplored";
            labels.emplace_back(gbarecomp::ui_text(name)); // the pin kind marks a crossed entrance
        }
    }

    bool has_action(int action) const {
        for (std::size_t i = 3; i < markers.size(); i += 4)
            if (markers[i] == action) return true;
        return false;
    }

    // Pins and returns the on-chart rewards `catalog` lists; `sighted` gets every on-chart reward, whatever the
    // "chests only" option, for the trail to remember.
    std::vector<ChartChest> sample_chests(gba::GbaBus& bus, const Game& game, unsigned field, unsigned room,
                                          const Chamber& chamber, const MapImage& image, const ChestCatalog& catalog,
                                          std::vector<ChartChest>& sighted) {
        namespace tt = treasure_tracker;
        std::vector<ChartChest> chests;
        const int place = tt::current_place.load(std::memory_order_relaxed);
        if (place < 0) return chests;
        const bool contents = gbarecomp::game_option_get(tt::kContentsKey, 0) != 0;
        std::vector<ChestActor> actors;
        game.chest_actors(bus, field, room, actors);
        for (const auto& chest : actors) {
            const Point lifted = chest.actor ? actor_position(bus, chest.actor, true)
                                             : Point{chest.at.x, chest.at.y - chest.height};
            const Point pin = chamber.chart_point(lifted, image);
            if (pin.x < 0) continue;
            const int number = ChestCatalog{catalog.treasures, catalog.ram}.number(chest.flag);
            if (!number || tt::all[number - 1].place != unsigned(place)) continue;
            const Point at = chest.actor ? actor_position(bus, chest.actor, false) : chest.at;
            sighted.push_back({number, pin, at, at.y - lifted.y});
            if (!tt::listed(tt::all[number - 1], catalog.chests_only)) continue;
            chests.push_back(sighted.back());
            markers.insert(markers.end(), {pin.x, pin.y, 0, companion_treasure::key(number)});
            labels.push_back(companion_treasure::label(number, contents));
        }
        return chests;
    }
};

// The live header offers route pickers. An open picker publishes Back followed
// by destination rows. All actions use the chart-keyed doorway request queue.
struct MapGuide {
    // Sanctum..Shop follow `Service`; Shop is a keeper selling several kinds. GateTown is the town
    // behind the scripted world gate as a whole (`Game::town_landing`).
    enum { Open = -2, Close = -3, Stop = -4, Chests = -5, Unexplored = -6, Services = 3 << 16, Sanctum, Inn, Weapons, Armor, Items, Shop, TownGate, GateTown };
    static constexpr const char* services[] = {"Sanctum", "Inn", "Weapons", "Armor", "Items", "Shop", "Town gate"};
    struct Picker {
        int action;
        RouteKind kind;
        const char *title, *finding, *empty;
    };
    static constexpr Picker pickers[] = {
        {Open, RouteKind::Junction, "Junctions", "Finding junctions...", "No reachable junctions"},
        {Chests, RouteKind::Chest, "Chests", "Finding chests...", "No reachable unopened chests"},
        {Unexplored, RouteKind::Doorway, "Unexplored", "Finding doorways...", "No reachable unexplored doorways"}
    };
    DungeonRoutes routes;
    ChamberCache chamber_cache; // chambers and pictures the picker search drew
    const Picker* picker = &pickers[0];
    RouteDestination selected{};
    // Keep picker action IDs stable as the search restarts from another entrance.
    std::map<Threshold, int> door_numbers;
    int reached = 0, live_key = -1, next_number = 0;
    // Pickers whose finished search found nothing from `empty_key`, by index in `pickers`.
    int empty_key = -1;
    unsigned empty = 0;
    bool choosing = false, show_contents = false, refresh_pictures = false, live_chests_only = false;
    bool recheck = false; // a goal kept across a load, until the search from the loaded room finds it
    std::vector<int> live_chests;
    std::vector<Threshold> live_doors;
    std::array<std::uint8_t, 512> flags{};
    std::vector<std::string> names, chambers;

    // Takes another guide's picker or route. What came back empty here stays: its own inputs decide
    // when to offer it again.
    void take(MapGuide&& other) {
        other.empty = empty;
        other.empty_key = empty_key;
        other.empty_inputs = std::move(empty_inputs);
        *this = std::move(other);
    }

    // Ends any picker or route.
    void reset() { take(MapGuide{}); }

    void follow(const RouteDestination& dest) {
        selected = dest;
        choosing = false;
        reached = 0;
    }

    void choose(int action) {
        for (const auto& menu : pickers) {
            if (action != menu.action) continue;
            if (picker != &menu) live_key = -1;
            picker = &menu;
            choosing = true;
            return;
        }
        if (action == Close && selected.number) {
            choosing = false;
        } else if (action == Close || action == Stop) {
            reset();
        } else if (action < Unexplored && choosing) {
            for (const auto& dest : routes.choices) {
                if (action != Unexplored - dest.number) continue;
                follow(dest);
                break;
            }
        }
    }

    enum class ChestSource { None, Map, Journal };
    // The one intake for a chosen chest (companion_treasure::key). A Journal row hands over the
    // Journal's own search (`journal`, asked from the Journal page); a Chests row or pin shown on
    // the Map (`on_map`) uses this picker's destination, or the chest in view, `chests`.
    ChestSource start_chest(int chest_key, int key, bool on_map, const std::vector<ChartChest>& chests,
                            MapGuide* journal) {
        const int number = companion_treasure::number(chest_key);
        if (!number) return ChestSource::None;
        auto choice = [&](const MapGuide& guide) -> std::optional<RouteDestination> {
            for (const auto& dest : guide.routes.choices)
                if (dest.number == number) return dest;
            return std::nullopt;
        };
        // A Journal row names a chest in the party's place; a Map row or pin may lie beyond a doorway.
        const int place = treasure_tracker::current_place.load(std::memory_order_relaxed);
        if (journal && treasure_tracker::all[number - 1].place == unsigned(place)) {
            if (const auto dest = choice(*journal)) {
                take(std::move(*journal));
                follow(*dest);
                return ChestSource::Journal;
            }
        }
        if (!on_map) return ChestSource::None;
        auto dest = picker->kind == RouteKind::Chest ? choice(*this) : std::nullopt;
        for (const auto& chest : chests)
            if (!dest && chest.number == number) dest = RouteDestination{number, key, 0, {}};
        if (!dest) return ChestSource::None;
        choose(Chests);
        follow(*dest);
        return ChestSource::Map;
    }

    static std::string junction(int number) {
        return std::string(gbarecomp::ui_text("Junction")) + " " + std::to_string(number);
    }

    std::string destination_name(int number, int ordinal = 0) const {
        if (picker->kind == RouteKind::Junction) return junction(number);
        if (picker->kind == RouteKind::Doorway) {
            std::string name = gbarecomp::ui_text("Doorway");
            if (ordinal) name += " " + (ordinal <= 26 ? std::string(1, char('A' + ordinal - 1)) : std::to_string(ordinal));
            return name;
        }
        auto label = companion_treasure::label(number, show_contents);
        return ordinal ? std::to_string(ordinal) + ". " + label : label;
    }

    std::string finish_exit(const Threshold& departure) {
        if (picker->kind != RouteKind::Doorway || !selected.number || selected.target_door != departure) return {};
        auto name = destination_name(selected.number, selected.ordinal);
        *this = {};
        return name;
    }

    void route_actions(CompanionMapSnapshot& menu) const {
        menu.add(Stop, gbarecomp::ui_text("End route"));
        if (picker->kind == RouteKind::Chest) menu.add(Chests, gbarecomp::ui_text("Change chest"));
        if (picker->kind == RouteKind::Doorway) menu.add(Unexplored, gbarecomp::ui_text("Change exit"));
    }

    // What a search that came back empty ran on: the room's doorways, the trail, its chests, the flags
    // and the Journal's chests-only option.
    // Until one changes, its picker stays an empty line; another picker's search leaves it alone.
    struct SearchInputs {
        std::vector<Threshold> doors;
        int next = 0;
        std::vector<int> chests;
        std::array<std::uint8_t, 512> flags{};
        bool chests_only = false;
        bool operator==(const SearchInputs&) const = default;
    };
    SearchInputs empty_inputs;

    static SearchInputs inputs_of(gba::GbaBus& bus, int key, const std::vector<Doorway>& doors, const DoorTrail& trail,
                                  const std::vector<ChartChest>& chests, const ChestCatalog& catalog) {
        SearchInputs now;
        for (const auto& d : doors)
            if (!d.unreached) now.doors.push_back({unsigned(key) >> 16, d.route, d.first_cell});
        now.next = trail.next_number();
        for (const auto& chest : chests) now.chests.push_back(chest.number);
        std::copy_n(bus.ewram_ptr() + kFlagBank, now.flags.size(), now.flags.begin());
        now.chests_only = catalog.chests_only;
        return now;
    }

    void find_routes(gba::GbaBus& bus, const Game& game, int key, const std::vector<Doorway>& doors,
                     const DoorTrail& trail, const std::vector<ChartChest>& chests, const MapImage& image,
                     const ChestCatalog& catalog, int here, bool contents, int goal) {
        const auto kind = picker->kind;
        const unsigned room = unsigned(key) >> 16;
        std::vector<int> visible_chests;
        if (kind == RouteKind::Chest) {
            for (const auto& chest : chests) visible_chests.push_back(chest.number);
        }
        std::vector<Threshold> visible;
        // The party stepping onto another floor of the room changes which doorways it reaches.
        for (const auto& d : doors)
            if (!d.unreached) visible.push_back({room, d.route, d.first_cell});
        const auto* bank = bus.ewram_ptr() + kFlagBank;
        const bool restart = key != live_key || visible != live_doors || next_number != trail.next_number() ||
                             visible_chests != live_chests || contents != show_contents ||
                             catalog.chests_only != live_chests_only ||
                             !std::equal(flags.begin(), flags.end(), bank);
        if (!restart && !routes.searching(goal)) return;

        ChamberReader reader(bus, game.file_table, treasure_tracker::game->room_records,
                             treasure_tracker::game->current_room, game.door_grid, game.services);
        if (restart) {
            routes.start(reader, trail, key, doors);
            if (kind == RouteKind::Chest) routes.add_chests(chests, image, key, 0, {}, here);
            if (kind == RouteKind::Doorway) routes.add_unexplored(trail, doors, image, key, 0, {}, door_numbers, true);
            names.clear();
            chambers.clear();
            refresh_pictures = choosing;
            live_chests = std::move(visible_chests);
            show_contents = contents;
            live_chests_only = catalog.chests_only;
            live_key = key;
            live_doors = std::move(visible);
            next_number = trail.next_number();
            std::copy_n(bank, flags.size(), flags.begin());
        }
        chamber_cache.validate(bank, door_history.revision);
        if (routes.searching(goal)) routes.advance(reader, chamber_cache, trail, kind, catalog, door_numbers);
    }

    // Draws the party's walk on this floor (raw x/z, live `height`) to `goal` into `pins.walk`, ending at `pin`.
    static FloorWalk draw_walk(const Chamber& chamber, const MapImage& image, DoorGrid layout, Point party, int height,
                               const FloorGoal& goal, const std::vector<Doorway>& doors, Point pin, MapPins& pins) {
        auto walk = floor_walk(chamber, layout, party, height, goal, doors);
        for (Point p : walk.walk) append_walk_point(pins.walk, chamber.chart_point(p, image));
        if (!walk.walk.empty()) append_walk_point(pins.walk, pin);
        if (walk.press.x && walk.press.y) {
            // A slope the straight press does not climb or descend: one cue line naming the diagonal.
            constexpr const char* hold[] = {"Hold up-left on the slope", "Hold up-right on the slope",
                                            "Hold down-left on the slope", "Hold down-right on the slope"};
            if (!pins.caption.empty()) pins.caption += "\n";
            pins.caption += gbarecomp::ui_text(hold[(walk.press.y > 0) * 2 + (walk.press.x > 0)]);
        }
        return walk;
    }

    static void doorway_step(int first_cell, const std::vector<Doorway>& doors, const std::string& name, MapPins& pins,
                             const Chamber& chamber, const MapImage& image, DoorGrid layout, Point party, int height,
                             bool puzzle = false) {
        pins.step = name;
        pins.caption.clear();
        pins.add(Stop, gbarecomp::ui_text("End route"));
        const auto door = std::find_if(doors.begin(), doors.end(), [=](auto& d) { return d.first_cell == first_cell; });
        if (door != doors.end()) {
            const auto index = door - doors.begin();
            pins.markers[4 * index + 2] |= MapPins::Guide | MapPins::GuidedExit;
            pins.labels[index] = gbarecomp::ui_text(puzzle ? "Puzzle doorway" : "Next doorway");
            const auto walk = draw_walk(chamber, image, layout, party, height, {.door_cell = first_cell}, doors, door->pin, pins);
            if (walk.walk.empty() && !walk.off_floor) pins.caption = gbarecomp::ui_text("No route yet");
        } else {
            pins.caption = gbarecomp::ui_text("Explore this floor");
        }
    }

    // The last walk of a town service, in the keeper's room: to the keeper's stop. `party`: raw x/z on
    // live `height`. True when the party is on the sampled floor and no walk reaches the stop: the
    // caption is "No route yet".
    static bool service_walk(int service, const Keeper& keeper, DoorGrid layout, Point party, int height,
                             const Chamber& chamber, const MapImage& floor, const std::vector<Doorway>& doors,
                             MapPins& pins) {
        const bool sideways = keeper.facing % 2 == 0; // the keeper faces east or west
        const bool arrived = Arrival::at_service({party.x, party.y - height}, keeper.stop, sideways);
        pins.step = gbarecomp::ui_text(services[service - Sanctum]);
        pins.caption.clear();
        if (arrived) {
            pins.bearing = CompanionMapSnapshot::Arrived;
            // The party talks facing the keeper: against the keeper's own facing.
            constexpr const char* face[] = {"Face left", "Face up", "Face right", "Face down"};
            pins.caption = gbarecomp::ui_text(face[keeper.facing]);
            pins.caption += " (A)";
        }
        pins.add(Stop, gbarecomp::ui_text("End route"));
        const auto walk = draw_walk(chamber, floor, layout, party, height, {.at = keeper.stop, .projected = true},
                                    doors, chamber.chart_point(keeper.stop, floor), pins);
        const bool stuck = !arrived && walk.walk.empty() && !walk.off_floor;
        if (stuck) pins.caption = gbarecomp::ui_text("No route yet");
        return stuck;
    }

    // Finishes a goal the party has reached. Returns the junction it stands at.
    int settle(unsigned room, const std::vector<Doorway>& doors, const DoorTrail& trail) {
        const int here = junction_number(room, doors, trail);
        const auto kind = picker->kind;
        if (selected.number) {
            namespace tt = treasure_tracker;
            // A chest goal also ends when the Journal's "chests only" no longer lists it (a jar, say).
            if ((kind == RouteKind::Chest && (tt::is_taken(selected.number - 1) ||
                    !tt::listed(tt::all[selected.number - 1], gbarecomp::game_option_get(tt::kChestsOnlyKey, 0) != 0))) ||
                (kind == RouteKind::Doorway && (trail.contains(selected.target_door) ||
                    // A load can put the party at the chosen doorway's own entrance: it is explored.
                    std::any_of(doors.begin(), doors.end(), [&](const Doorway& d) {
                        return d.entrance && selected.target_door == Threshold{room, d.route, d.first_cell}; }))))
                *this = {};
            else if (kind == RouteKind::Junction && selected.number == here) {
                reached = here;
                selected = {};
            }
        }
        return here;
    }

    void update(gba::GbaBus& bus, const Game& game, int key, const std::vector<Doorway>& doors,
                const DoorTrail& trail, MapPins& pins, const std::vector<ChartChest>& chests,
                const MapImage& image, const ChestCatalog& catalog, const std::string& current_area,
                const Chamber& chamber, Point party, int height) {
        const unsigned room = unsigned(key) >> 16;
        const auto kind = picker->kind;
        const int here = settle(room, doors, trail);
        // While comparing destinations, keep searching beyond the active goal.
        const int goal = choosing ? 0 : selected.number;
        if (reached != here) reached = 0;
        auto& caption = pins.caption;
        caption.clear();
        if (here && reached) {
            pins.step = junction(here);
            pins.bearing = CompanionMapSnapshot::Arrived;
        } else if (here) caption = junction(here);
        if (empty_key != key) empty = 0;
        else if (empty && inputs_of(bus, key, doors, trail, chests, catalog) != empty_inputs) empty = 0;
        if (!choosing && !goal) {
            // A picker whose search came back empty here shows that line in its place.
            for (std::size_t i = 0; i < std::size(pickers); ++i) {
                const auto& menu = pickers[i];
                if (doors.empty() && (menu.kind != RouteKind::Chest || chests.empty())) continue;
                if (!(empty & (1u << i))) pins.add(menu.action, gbarecomp::ui_text(menu.title));
                else caption += (caption.empty() ? "" : "\n") + std::string(gbarecomp::ui_text(menu.empty));
            }
            return;
        }

        const bool contents = kind == RouteKind::Chest && gbarecomp::game_option_get(treasure_tracker::kContentsKey, 0) != 0;
        if (kind == RouteKind::Chest && goal) {
            for (std::size_t i = 0; i < chests.size(); ++i) {
                if (chests[i].number != goal) continue;
                if (show_contents != contents) live_key = -1;
                show_contents = contents;
                recheck = false;
                // A walk on the party's floor replaces the straight bearing; a chest the party is off the floor of keeps it.
                const auto walk = draw_walk(chamber, image, game.door_grid, party, height,
                                            {.at = chests[i].at, .height = chests[i].height}, doors, chests[i].pin, pins);
                pins.markers[4 * (doors.size() + i) + 2] |= MapPins::Guide | (walk.off_floor ? MapPins::ChestBearing : 0);
                if (walk.walk.empty() && !walk.off_floor) caption = gbarecomp::ui_text("No route yet");
                pins.step = destination_name(goal, chests.size() > 1 ? int(i + 1) : 0);
                route_actions(pins);
                return;
            }
        }
        find_routes(bus, game, key, doors, trail, chests, image, catalog, here, contents, goal);
        while (names.size() < routes.choices.size()) {
            const auto& dest = routes.choices[names.size()];
            auto name = destination_name(dest.number, dest.ordinal);
            if (dest.picture < 0 || dest.picture == int(chambers.size())) {
                auto area = area_name(bus, unsigned(dest.location) >> 16, dest.location & 0xffff, game.area_text);
                if (dest.picture >= 0) {
                    if (dest.junction) {
                        if (area == current_area) area.clear();
                        if (!area.empty()) area += ", ";
                        area += junction(dest.junction);
                    }
                    if (!area.empty()) area += "\n";
                    chambers.push_back(area + gbarecomp::ui_text("Doorways left") + " " + std::to_string(dest.distance));
                } else if (!area.empty()) name = area + ", " + name;
            }
            names.push_back(std::move(name));
        }
        if (choosing) {
            if (selected.number) pins.step = destination_name(selected.number, selected.ordinal);
            pins.add(Close, gbarecomp::ui_text("Back"));
            caption = gbarecomp::ui_text(!selected.number ? picker->title :
                                         kind == RouteKind::Chest ? "Change chest" : "Change exit");
            pins.chambers = chambers;
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto& dest = routes.choices[i];
                const int action = kind == RouteKind::Chest ? companion_treasure::key(dest.number) : Unexplored - dest.number;
                if (dest.picture >= 0) {
                    pins.add(action, names[i]);
                    int flags = dest.number == selected.number ? CompanionMapSnapshot::Current : 0;
                    if (kind == RouteKind::Chest) flags |= CompanionMapSnapshot::Chest;
                    pins.chamber_pins.insert(pins.chamber_pins.end(),
                        {dest.picture, dest.picture_pin.x, dest.picture_pin.y, dest.ordinal, flags});
                } else {
                    pins.add(action, names[i] + "\n" +
                                  gbarecomp::ui_text("Doorways left") + " " + std::to_string(dest.distance));
                }
            }
            if (names.empty()) caption = gbarecomp::ui_text(routes.searching() ? picker->finding : picker->empty);
            if (names.empty() && !routes.searching() && !selected.number) {
                // Nothing to choose: leave the page and offer the empty line instead of the button.
                empty |= 1u << (picker - pickers);
                empty_key = key;
                empty_inputs = inputs_of(bus, key, doors, trail, chests, catalog);
                choosing = false;
                // The ordinary actions in this same sample, not the picker's Back.
                pins.actions.clear();
                pins.action_labels.clear();
                update(bus, game, key, doors, trail, pins, chests, image, catalog, current_area, chamber, party, height);
            }
            return;
        }
        route_actions(pins);
        for (const auto& dest : routes.choices) {
            if (dest.number != goal) continue;
            pins.step = destination_name(goal, dest.ordinal);
            caption = gbarecomp::ui_text("Doorways left") + std::string(" ") + std::to_string(dest.distance);
            recheck = false;
            for (std::size_t i = 0; i < doors.size(); ++i) {
                if (dest.first_door != Threshold{room, doors[i].route, doors[i].first_cell}) continue;
                pins.markers[4 * i + 2] |= MapPins::Guide;
                if (kind != RouteKind::Junction) pins.markers[4 * i + 2] |= MapPins::GuidedExit;
                pins.labels[i] = gbarecomp::ui_text(kind == RouteKind::Doorway && dest.distance == 1 ? "Cross doorway" : "Next doorway");
                const auto walk = draw_walk(chamber, image, game.door_grid, party, height,
                                            {.door_cell = doors[i].first_cell}, doors, doors[i].pin, pins);
                if (walk.walk.empty() && !walk.off_floor) caption = gbarecomp::ui_text("No route yet");
                break;
            }
            return;
        }
        // A goal kept across a load that the finished search from the loaded room does not find ends.
        if (recheck && !routes.searching()) {
            reset();
            pins.actions.clear();
            pins.action_labels.clear();
            update(bus, game, key, doors, trail, pins, chests, image, catalog, current_area, chamber, party, height);
            return;
        }
        pins.step = destination_name(goal, selected.ordinal);
        caption = gbarecomp::ui_text(routes.searching() ? picker->finding : "No crossed route");
    }
};

inline Point party_marker(gba::GbaBus& bus, const Game& game, unsigned actor) {
    const auto* io = bus.io().raw();
    const unsigned display = io[0] | (io[1] << 8);
    const bool terrain = (display & 0x0C87u) == 0x0C02u; // mode 2, both affine layers, not blanked
    const bool stock = display == 0x1340 && (io[10] | io[11] << 8) == game.stock_bg1;
    if (!terrain && !stock) return {};
    // The stock map substitutes a fixed cursor when the current location is
    // hidden. Its alternate zoom chart in Age has a different coordinate space.
    if (read_flag(bus.ewram_ptr(), 0x11C) ||
        (stock && game.alternate_chart && bus.read16(game.alternate_chart))) return {};
    const Point at = actor_position(bus, actor, false);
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

} // namespace gsr::companion_map
#include "companion_destination_router.h"
namespace gsr::companion_map {
inline void sample(gba::GbaBus& bus, const Game& game) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now = Clock::now();
    const unsigned view = android_companion_view();
    static unsigned polled = 0, shown = 0;
    // A pending Map or Journal request is answered at once, before it expires.
    const bool due = now >= next || (view && view != polled) || android_peek_request(CompanionRequest::Map).opening ||
                     android_peek_request(CompanionRequest::Journal).opening;
    if (treasure_tracker::game) {
        const unsigned at = 0x02000000u + treasure_tracker::game->current_room;
        // The built field's room and entry: a battle requests its own room and back (Seal 510/232).
        door_history.track_arrival(int((unsigned(bus.read16(at + 8)) << 16) | bus.read16(at + 10)), spawn_point(bus, game));
    }
    // A stock window (menu, dialogue, portrait) can load its art over the field's tiles and colours
    // (Status: BG palettes 0-1 and char block 0, T15). Each call is one guest frame (VBlank): count the
    // frames since a window was last up, and have the live floor retaken once they settle.
    constexpr int kWindowSettleFrames = 30; // as the game's own room copy (tla_gpu_field.cpp)
    static int window_frames = kWindowSettleFrames;
    static bool window_retake = false;
    static unsigned long long window_epoch = 0;
    if (window_epoch != g_runtime_state_epoch || (game.window_open && game.window_open(bus))) {
        // A load can land while a window's art is still in video memory: it settles like a window.
        window_epoch = g_runtime_state_epoch;
        window_frames = 0;
        window_retake = true;
    } else if (window_frames < kWindowSettleFrames) {
        ++window_frames;
    }
    if ((!due && door_history.source < 0) || !treasure_tracker::game || !tracker_text::config) return;
    const unsigned room_at = 0x02000000u + treasure_tracker::game->current_room;
    const unsigned room = bus.read16(room_at), door = bus.read16(room_at + 2);
    const unsigned field = bus.read32(game.field_slot);
    const bool field_ready = ram_record(field, 0x314);
    const unsigned map = bus.read16(room_at + 8);
    const bool world = room == 2 && map == 2 && field_ready &&
        bus.read8(field + game.scene_offset) == 3;
    const unsigned key = (room << 16) | door;
    // The title and naming screens leave a room whose entrance names location 0 or 1,
    // "Title screen" or "(Clear data)". Places start at 2, "World Map".
    static unsigned titled_key = ~0u;
    static bool titled = false;
    if (key != titled_key) {
        bool found = false;
        titled = treasure_tracker::entrance_location(*treasure_tracker::game, bus.rom_ptr(), bus.rom_size(),
                                                     room, door, &found) < 2 && found;
        titled_key = key;
    }
    // A zeroed save on the title/naming screens still has a room-table entry.
    const bool located = field_ready && (room || door || map) && room != 0xFFFF &&
                         (room != 2 || world) && !titled;
    const bool dungeon = located && room > 2 && room == map && bus.read8(field + game.scene_offset) == 2;
    static MapGuide guide;
    static DestinationRouter router;
    // Journal browses reachable chests without replacing the player's active Map route.
    static std::optional<MapGuide> journal;
    static RouteDestination journal_chest{};
    static bool open_chest_map = false;
    static std::string crossed_exit;
    static unsigned long long trail_revision = 0;
    static bool check_target = false;
    static bool landing = false; // a load whose first place is still to come
    const bool title = !room && !map;
    door_history.sync(bus, title);
    if (trail_revision != door_history.revision) {
        // A load rebuilds what the trail fed; the player's goal stays while it still resolves
        // (below for a place; `settle` drops a taken chest or a crossed doorway). The title clears all.
        MapGuide kept;
        DestinationRouter goal;
        const bool cleared = title || titled;
        // A chest or doorway goal stays only while the search from the loaded room finds it; the world chart has none.
        if (!cleared && !world && guide.selected.number && guide.picker->kind != RouteKind::Junction) {
            kept.picker = guide.picker;
            kept.selected = guide.selected;
            kept.door_numbers = std::move(guide.door_numbers);
            kept.recheck = true;
        }
        if (!cleared) {
            goal.target = router.target;
            goal.target_name = std::move(router.target_name);
            // A load back into the room the party had reached keeps the arrival.
            goal.arrived = router.arrived && router.here == int(key);
            goal.here = router.here;
            goal.goal_town = router.goal_town;
            goal.goal_event = router.goal_event;
        }
        check_target = goal.target != 0;
        guide = std::move(kept);
        router = std::move(goal);
        journal.reset();
        journal_chest = {};
        open_chest_map = false;
        crossed_exit.clear();
        trail_revision = door_history.revision;
        landing = true;
    }
    // The first place a load reaches (past any battle) decides a kept goal: the world chart has none, a room
    // keeps it for the search's recheck, attached or not.
    if (landing && (world || dungeon)) {
        if (world && guide.recheck) guide.reset();
        landing = false;
    }
    const bool crossed = door_history.arrived(bus, game, int(key), field_ready, dungeon, world);
    if (!due && !crossed) return;
    polled = view;
    next = now + std::chrono::milliseconds(100);
    static unsigned last_key = 0;
    static bool had_location = false;
    static std::string area;
    static int browsing = -1; // packed room and entrance on the far side
    static ChamberPreview preview;
    static std::string preview_area;
    static unsigned long long epoch = 0;
    const bool moved = crossed || located != had_location || key != last_key || epoch != g_runtime_state_epoch;
    epoch = g_runtime_state_epoch;
    if (moved || room != map) browsing = -1;
    if (moved) {
        guide.choosing = false;
        router.picker = false;
        crossed_exit = crossed ? guide.finish_exit(door_history.departure) : "";
    }
    static bool unnamed = false;
    if (located != had_location || (located && key != last_key)) {
        unnamed = true;
        last_key = key;
        had_location = located;
    }
    // Without a view, only record what a later one cannot rebuild.
    if (view && std::exchange(unnamed, false)) area = located ? area_name(bus, room, door, game.area_text) : "";
    // The party's town, before a goal or the picker is placed against it.
    if (dungeon && (view || router.target)) router.survey(bus, game, int(key));
    if (view && (dungeon || world)) {
        router.refresh(bus, game, world ? door : 1, world);
        // A place kept across a load ends when the loaded world no longer lists it; a service, once its
        // own town has been surveyed under the loaded flags (`settled`).
        if (check_target && router.gone(dungeon)) router.select(0);
        check_target = check_target && !router.settled(dungeon);
    } else if (dungeon || world) {
        if (world) router.entrance = int(door);
        // A place kept across a load resolves against the loaded flags before arrival is judged.
        if (check_target) {
            router.refresh(bus, game, world ? door : 1, world);
            if (router.gone(dungeon)) router.select(0);
            check_target = !router.settled(dungeon);
        }
        if (router.target) {
            // Arrival by a place's area name needs the name: read once per room while a place is chosen.
            if (!world && std::exchange(unnamed, false)) area = located ? area_name(bus, room, door, game.area_text) : "";
            router.locate(game, int(key), world, area);
        }
    }
    companion_journal::take_request(); // Chests only first: the catalog below reads it
    const ChestCatalog catalog{treasure_tracker::all, bus.ewram_ptr(),
                               gbarecomp::game_option_get(treasure_tracker::kChestsOnlyKey, 0) != 0};
    const TravelState travel = dungeon || world ? TravelState::read(bus, game) : TravelState{};
    // What stays off the chart is looked for as the party or camera moves, and now and then at rest.
    static Clock::time_point next_record{};
    static std::array<int, 5> drawn{};
    bool record = !view && dungeon &&
                  // Every reward kind waits for its sighting; "chests only" filters only what is shown.
                  door_history.pending(bus, game, field, int(key), ChestCatalog{catalog.treasures, catalog.ram},
                                       Chamber{field_game_profile(), bus.ewram_ptr(), nullptr, nullptr, nullptr}.room_rect());
    if (record) {
        const Point at = actor_position(bus, party_actor(bus, game, field, travel.aboard), true);
        const auto camera = field_game_profile().camera_addr;
        const std::array<int, 5> framing{int(key), at.x, at.y, int(bus.read32(camera)), int(bus.read32(camera + 4))};
        record = framing != drawn || now >= next_record;
        drawn = framing;
        if (record) next_record = {}; // until the drawing succeeds
    }
    const bool browse_treasure = view && dungeon && android_browsing_treasure();
    if (!browse_treasure) journal.reset();
    std::span<const RouteDestination> destinations;
    Point marker;
    MapPins pins;
    static MapPins last; // the snapshot last sent; a load changes its id with nothing visible
    const MapImage* art = nullptr;
    static const MapImage* sent = nullptr;
    static bool changed = false;
    static std::string notice;
    // Requests name the snapshot they were made on: the published key, the state and the view.
    static int snapshot = 0;
    static std::tuple<int, unsigned long long, unsigned> snapshot_of{};
    const auto snapshot_id = [&](int published) {
        const std::tuple of{published, g_runtime_state_epoch, view};
        if (!snapshot || of != snapshot_of) {
            snapshot_of = of;
            snapshot = snapshot % 0x7fffffff + 1;
        }
        return snapshot;
    };
    const auto request = android_take_request(CompanionRequest::Map);
    const int route = request.action;
    if (!dungeon) browsing = -1;
    if (moved || !dungeon || shown != view) notice.clear();
    // A negative published key identifies a preview, including a route that
    // circles back to the live chamber. Reject input from a replaced chart.
    const int source = browsing >= 0 ? ~browsing : int(key);
    const bool asked = request.opening && !moved && request.opening == snapshot_id(source);
    // A chest key shown on the published Map, started once this sample knows the chests.
    bool chest_on_map = false;
    bool handled = false;
    if ((dungeon || world) && browsing < 0 && asked && request.value == source && last.location == source) {
        const bool listed = std::find(last.actions.begin(), last.actions.end(), route)
                            != last.actions.end();
        if (listed || (world && last.has_action(route))) {
            router.in_town = !world && router.town_here(int(key)); // the picker's own context
            handled = router.choose(route);
            if (handled && router.target && !router.picker && route != MapGuide::Close) guide.reset();
        }
    }
    if (!handled && dungeon && asked && request.value == source && last.location == source) {
        notice.clear();
        const bool listed = std::find(last.actions.begin(), last.actions.end(), route)
                            != last.actions.end();
        if (companion_treasure::number(route))
            chest_on_map = listed || last.has_action(route);
        else if (listed) guide.choose(route);
        else if (route == 0) browsing = -1;
        else if (last.has_action(route)) {
            ChamberReader reader(bus, game.file_table, treasure_tracker::game->room_records,
                                 treasure_tracker::game->current_room, game.door_grid, game.services);
            const int from = browsing >= 0 ? browsing : int(key);
            const int to = reader.destination(from >> 16, from & 0xffff, route);
            ChamberPreview next_chamber;
            if (to >= 0 && (to >> 16) == 2) next_chamber.image = world_image(bus, game);
            else if (to >= 0 && !reader.draw(to >> 16, to & 0xffff, next_chamber)) next_chamber = {};
            if (!next_chamber.image.pixels.empty()) {
                browsing = to;
                preview = std::move(next_chamber);
                preview_area = area_name(bus, to >> 16, to & 0xffff, game.area_text);
                changed = true;
            } else {
                // Say which part is missing: where the doorway leads, or that place's chart.
                notice = gbarecomp::ui_text(to < 0 ? "No destination for this doorway" : "No chart of the next room");
            }
        }
    }
    const unsigned actor = dungeon || world ? party_actor(bus, game, field, travel.aboard) : 0;
    // The party still walks the drawn room, previewed or undrawn (detached, nothing to record):
    // `infer` needs where it last stood there.
    if (dungeon && door_history.scripted_key == int(key)) door_history.last_party = actor_position(bus, actor, false);
    if (view && browsing >= 0 && !browse_treasure) {
        art = &preview.image;
        pins.add_doors(preview.doors, unsigned(browsing) >> 16, door_history);
    } else if (dungeon && (view || record)) {
        // Weather can change the BG registers between VBlank and the visible field.
        const auto* io = bus.io().raw();
        const auto* ppu = gbarecomp::active_ppu();
        constexpr auto middle = gba::GbaPpu::kScreenHeight / 2;
        if (ppu && ppu->latched_native_line_io_valid()[middle])
            io = ppu->latched_native_line_io() + middle * gba::GbaPpu::kLineIoBytes;
        Chamber chamber{field_game_profile(), bus.ewram_ptr(), io, bus.vram_ptr(), bus.pal_ptr()};
        static MapImage floor, scratch;
        static int floor_key = 0, floor_scale = 2;
        static unsigned long long floor_epoch = 0;
        static Point floor_origin, floor_camera;
        // Nothing the floor holds is taken while a window is up or settling: a room or a load it has not
        // drawn yet waits (no picture, as in a fade).
        const bool settled = window_frames >= kWindowSettleFrames;
        const bool fresh = int(key) != floor_key || floor_epoch != g_runtime_state_epoch;
        Point feet = actor_position(bus, actor, true);
        if ((settled || !fresh) && chamber.draw(feet, scratch, marker)) {
            // Ice: walks turn only where a slide stops (one table per room, read each sample).
            static std::bitset<128 * 128> ice;
            if (const auto planes = floor_planes(chamber, game.door_grid); planes.grid && ram_record(field + 0x10, 4))
                ice = sliding_tiles(chamber, planes.grid, Chamber::word(chamber.record(field + 0x10)));
            else ice.reset();
            chamber.sliding = &ice;
            // Walks keep off the tiles of actors standing in the party's way (each sample: they move).
            static std::bitset<128 * 128> standing;
            standing = standing_tiles(bus, game, chamber, actor);
            chamber.standing = &standing;
            // Mid-slide the party cannot turn: the walk runs on along its way since the last sample.
            static Point last_at;
            static unsigned last_key = ~0u;
            const Point moved_to = actor_position(bus, actor, false);
            const int dx = moved_to.x - last_at.x, dz = moved_to.y - last_at.y;
            if (key == last_key && (dx || dz))
                chamber.heading = std::abs(dx) >= std::abs(dz) ? Point{(dx > 0) - (dx < 0), 0} : Point{0, (dz > 0) - (dz < 0)};
            last_at = moved_to;
            last_key = key;
            // Animated tiles repaint up to 3% of the pixels every sample (Daila, T2.c2). Keep the drawn
            // art still within a room unless its framing moved, a quarter of it was repainted (a fade),
            // or the camera moved, which streams in terrain the map data does not hold.
            const bool reframed = fresh || chamber.origin.x != floor_origin.x ||
                                  chamber.origin.y != floor_origin.y || floor.width != scratch.width ||
                                  floor.height != scratch.height || chamber.scale != floor_scale;
            std::size_t differ = 0;
            if (!reframed)
                for (std::size_t i = 0; i < scratch.pixels.size(); ++i) differ += floor.pixels[i] != scratch.pixels[i];
            const bool streamed = chamber.camera.x != floor_camera.x || chamber.camera.y != floor_camera.y;
            if (settled && (reframed || window_retake || differ * 4 > scratch.pixels.size() || (differ && streamed))) {
                // After a window, the field is retaken once as it is: what changed under it shows, nothing it drew stays.
                window_retake = false;
                std::swap(floor, scratch);
                floor_key = int(key);
                floor_epoch = g_runtime_state_epoch;
                floor_scale = chamber.scale;
                floor_origin = chamber.origin;
                floor_camera = chamber.camera;
                changed = true;
            } else if (reframed) {
                // Under a window the held picture keeps its own framing (the window's art can move the cave
                // crop): pins and the party marker follow it.
                chamber.origin = floor_origin;
                chamber.scale = floor_scale;
                // On a doorway the feet can sit on the far edge of the last tile (Chamber::draw).
                if (feet.x == chamber.rect.right) --feet.x;
                if (feet.y == chamber.rect.bottom) --feet.y;
                marker = chamber.chart_point(feet, floor);
            }
            art = &floor;
            const auto slot = bus.read32(game.actor_slot);
            const auto& scripted = router.scripted_doors(bus, game, int(key));
            const Point arrived_at = door_history.spawn_key == int(key) ? door_history.spawn_at : Point{};
            auto doors = doorways(chamber, floor, game.door_grid, field, arrived_at, door, scripted);
            door_history.drawn(int(key), scripted, doors, actor_position(bus, actor, false));
            door_history.entered(bus, game, int(key), doors);
            pins.add_doors(doors, room, door_history);
            std::vector<ChartChest> sighted;
            const auto chests = pins.sample_chests(bus, game, field, room, chamber, floor, catalog, sighted);
            door_history.observe(int(key), sighted, floor, catalog);
            if (!view) {
                next_record = now + std::chrono::milliseconds(500);
                guide.settle(room, doors, door_history.trail);
                return;
            }
            // The Journal and the guide offer, and search beyond, only the live doorways the party's floor reaches.
            const Point at = actor_position(bus, actor, false);
            if (const auto planes = floor_planes(chamber, game.door_grid); planes.grid) {
                auto reachable = doors;
                retain_walkable(reachable, planes.grid, planes.heights, planes.terrain, game.door_grid, at,
                                chamber.rect, 0, door_history.walked_from(int(key)), chamber.sliding);
                for (auto& d : doors)
                    d.unreached = std::none_of(reachable.begin(), reachable.end(),
                                               [&](const Doorway& r) { return r.first_cell == d.first_cell; });
            }
            if (browse_treasure) {
                if (!journal) journal.emplace().choose(MapGuide::Chests);
                journal->find_routes(bus, game, int(key), doors, door_history.trail, chests, floor, catalog,
                                     junction_number(room, doors, door_history.trail),
                                     gbarecomp::game_option_get(treasure_tracker::kContentsKey, 0) != 0, 0);
                destinations = journal->routes.choices;
            }
            const bool journal_asked = journal && asked && request.value == int(key);
            if (chest_on_map || journal_asked) {
                const auto from = guide.start_chest(route, int(key), chest_on_map, chests,
                                                    journal_asked ? &*journal : nullptr);
                if (from != MapGuide::ChestSource::None) router.select(0);
                if (from == MapGuide::ChestSource::Journal) {
                    journal_chest = guide.selected;
                    browsing = -1;
                    journal.reset();
                    destinations = {};
                    open_chest_map = true;
                }
            }
            if (router.picker) router.choices(pins, router.town_here(int(key)));
            else if (router.target) {
                router.field(bus, game, int(key), field, slot, actor,
                             chamber, floor, doors, area, travel, pins);
            } else {
                guide.update(bus, game, int(key), doors, door_history.trail, pins, chests, floor, catalog, area,
                             chamber, at, at.y - actor_position(bus, actor, true).y);
                if (!guide.choosing) router.button(pins);
            }
        } else if (!fresh && !settled && !floor.pixels.empty()) {
            art = &floor; // a window hid the field's layers: its room's picture stays, without overlays
        }
    } else if (view && world) {
        marker = party_marker(bus, game, actor);
        if (marker.x >= 0) {
            static MapImage chart;
            if (chart.pixels.empty()) chart = world_image(bus, game); // retried until the ROM's chart decodes
            if (!chart.pixels.empty()) art = &chart;
            if (art && router.picker) router.choices(pins, false);
            else if (art) {
                const Point fixed{std::int32_t(bus.read32(actor + 8)), std::int32_t(bus.read32(actor + 16))};
                router.world(bus, game, fixed, travel.aboard ? int(bus.read16(actor + 6)) : -1, travel, pins);
            }
        }
    }
    if (!view) return;
    if (companion_journal::publish(located && map != 1, int(key), destinations, journal_chest, open_chest_map))
        open_chest_map = false;
    // Keep the Map preview until Journal starts a route. A new view gets the live room, which this
    // sample built, with a snapshot its Journal taps can name.
    if (browse_treasure && browsing >= 0) {
        if (shown == view) return;
        browsing = -1;
    }
    if (router.target || guide.selected.number || router.picker) crossed_exit.clear();
    else if (!crossed_exit.empty() && browsing < 0 && !guide.choosing) {
        auto& caption = pins.caption;
        pins.step = crossed_exit;
        pins.bearing = CompanionMapSnapshot::Arrived;
        caption = gbarecomp::ui_text("Crossed") + (caption.empty() ? "" : "\n" + caption);
    }
    if (!notice.empty()) pins.caption = notice + (pins.caption.empty() ? "" : "\n" + pins.caption);
    const int shown_key = browsing >= 0 ? ~browsing : int(key);
    // The field actor stores facing at +6 as a clockwise 16-bit turn from east.
    const int facing = marker.x >= 0 ? bus.read16(actor + 6) : -1;
    const auto& name = browsing >= 0 ? preview_area : area;
    pins.area = !name.empty() ? name : located ? gbarecomp::ui_text("Unknown area") : "";
    pins.location = shown_key;
    pins.snapshot = snapshot_id(shown_key);
    pins.x = marker.x;
    pins.y = marker.y;
    pins.facing = facing;
    pins.width = art ? art->width : 0;
    pins.height = art ? art->height : 0;
    const bool fresh = shown != view;
    const bool send_pictures = guide.choosing && !router.picker && pins.actions.size() > 1 &&
                               (fresh || guide.refresh_pictures || pins.actions != last.actions);
    if (pins == last && shown == view && !send_pictures && !changed && sent == art) return;
    if (android_set_map_panel(pins, art && (fresh || changed || art != sent) ? art->pixels.data() : nullptr,
                              send_pictures ? &guide.routes.pictures : nullptr)) {
        shown = view;
        guide.refresh_pictures = false;
        last = std::move(pins);
        changed = false;
        sent = art;
    }
}
} // namespace gsr::companion_map
