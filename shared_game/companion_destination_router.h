// Destination lifetime belongs to the play session. Field, road and counter
// views project the same choice and discard only their directions on a crossing.
#pragma once
#include "game_options.h"
#include <deque>
#include <set>

namespace gsr::companion_map {
struct DestinationRouter {
    static constexpr int first_place = 4 << 16;
    struct Place {
        int action, landing;
        std::string name;
        Point trigger, spawn, actor;
        TownMap::Walk surveyed{};
        bool named_area = false;
        int contact_radius = 12;
    };
    struct Step { int key, first, distance; };
    std::map<int, Point> world_spawns;
    // Loading a field or changing a story flag can invalidate the world search
    // before the new room is ready. Keep the displayed passage with the goal.
    struct Passage { int landing = -1, exit = -1; bool explore = false; };
    Passage approach;
    int via_exit = -1;
    bool explore_floor = false;
    double exit_cost = std::numeric_limits<double>::infinity();
    std::vector<Place> places;
    int target = 0, entry = -1, floor_key = -1, next_door = -1;
    bool picker = false;
    std::array<std::uint8_t, 512> flags{};
    std::vector<std::pair<unsigned, int>> live_exits;
    std::deque<Step> queue;
    std::set<int> seen;
    TownWalk town;
    WalkNetwork lanes;
    WorldSearch road;
    CoastalSearch coast;
    struct ReturnVoyage {
        Point fixed, end;
        std::uint32_t generation = 0;
        CoastalSearch course;
    } voyage;
    const PuzzlePassage* searching_passage = nullptr;
    // Seal replaces its world foot masks with local floor heights on entry.
    std::vector<std::uint8_t> world_masks;
    std::uint32_t generation = 0;
    std::string town_name, target_name;

    const Place* place(int action) const {
        for (const auto& p : places) if (p.action == action) return &p;
        return nullptr;
    }
    bool service() const { return target >= MapGuide::Sanctum && target <= MapGuide::TownGate; }
    std::string label(int action) const {
        if (action >= MapGuide::Sanctum && action <= MapGuide::TownGate)
            return town_name + " · " + gbarecomp::ui_text(MapGuide::services[action - MapGuide::Sanctum]);
        const auto* p = place(action);
        if (p) return p->name;
        if (action == target && !target_name.empty()) return target_name;
        return gbarecomp::ui_text("Map unavailable");
    }
    void select(int action) {
        target_name = action ? label(action) : "";
        target = action;
        approach = {};
        searching_passage = nullptr;
        picker = false;
        floor_key = via_exit = -1;
        explore_floor = false;
        town = {};
        lanes = {};
        road = {};
        coast = {};
        voyage = {};
        queue.clear();
        seen.clear();
    }
    bool choose(int action) {
        if (action == MapGuide::Services) picker = true;
        else if (picker && action == MapGuide::Close) picker = false;
        else if (target && action == MapGuide::Stop) select(0);
        else if ((action >= MapGuide::Sanctum && action <= MapGuide::TownGate) || place(action)) select(action);
        else return false;
        return true;
    }
    void refresh(const gba::GbaBus& bus, const Game& game, unsigned door, bool world) {
        const auto* bank = bus.ewram_ptr() + kFlagBank;
        const int lookup = world ? int(door) : (entry < 0 ? 1 : entry);
        if (entry == lookup && std::equal(flags.begin(), flags.end(), bank)) return;
        entry = lookup;
        std::copy_n(bank, flags.size(), flags.begin());
        const auto& data = *treasure_tracker::game;
        ChamberReader reader(bus, game.file_table, data.room_records, data.current_room, game.door_grid);
        const int inn = game.town.services[MapGuide::Inn - MapGuide::Sanctum].interior;
        town_name = area_name(bus, inn >> 16, inn & 65535, game.area_text);
        places.clear();
        const auto connections = reader.world_connections(game.world_icons, lookup, world_spawns);
        for (auto c : connections) {
            const unsigned room = unsigned(c.landing) >> 16, door = c.landing & 65535;
            auto name = area_name(bus, room, door, game.area_text);
            if (name.empty()) name = gbarecomp::ui_text("Unexplored");
            Place p{first_place + c.event, c.landing, name, c.trigger, c.spawn, c.trigger};
            if (c.sprite >= 0 && game.icon_radius) p.contact_radius = game.icon_radius(bus, c.sprite);
            for (const auto& e : game.entrances) {
                if (e.room != room || e.door != door) continue;
                p.surveyed = e.approach;
                p.trigger = e.approach.back();
                if (!read_flag(bus.ewram_ptr(), 0x180 + e.visit_id)) p.name = gbarecomp::ui_text("Unexplored");
            }
            places.push_back(std::move(p));
        }
        std::stable_sort(places.begin(), places.end(), [](auto& a, auto& b) {
            return std::tie(a.name, a.spawn.y, a.spawn.x, a.action) < std::tie(b.name, b.spawn.y, b.spawn.x, b.action);
        });
        for (std::size_t i = 0; i < places.size(); ++i) {
            auto& p = places[i];
            p.named_area = p.name != gbarecomp::ui_text("Unexplored") &&
                (!i || places[i - 1].name != p.name) && (i + 1 == places.size() || places[i + 1].name != p.name);
        }
        floor_key = -1;
        voyage = {};
        if (world || searching_passage) {
            if (searching_passage) via_exit = -1;
            road = {};
            coast = {};
            searching_passage = nullptr;
        }
        lanes = {};
    }

    void button(MapPins& pins) const {
        pins.menu.add(MapGuide::Services, gbarecomp::ui_text(target ? "Change destination" : "Destinations"));
    }
    void choices(MapPins& pins, bool in_town) const {
        auto& menu = pins.menu;
        menu.caption = gbarecomp::ui_text("Destinations");
        menu.add(MapGuide::Close, gbarecomp::ui_text("Back"));
        auto row = [&](int action, std::string name) {
            if (action == target) name.insert(0, "✓ ");
            menu.add(action, std::move(name));
        };
        for (int action = MapGuide::Sanctum; action <= MapGuide::TownGate; ++action)
            row(action, in_town ? gbarecomp::ui_text(MapGuide::services[action - MapGuide::Sanctum]) : label(action));
        for (std::size_t i = 0; i < places.size();) {
            std::size_t end = i + 1;
            while (end < places.size() && places[end].name == places[i].name) ++end;
            for (std::size_t j = i; j < end; ++j) {
                auto name = places[j].name;
                if (end - i > 1) name += " · " + std::to_string(j - i + 1) + "/" + std::to_string(end - i);
                row(places[j].action, std::move(name));
            }
            i = end;
        }
    }

    static unsigned puzzle_exit(const Game& game, unsigned room, int exit = -1) {
        for (const auto& c : game.puzzles)
            if (c.room == room && (!c.passage || c.passage->onward == exit)) return c.route;
        return 0;
    }
    static ChamberReader chambers(const gba::GbaBus& bus, const Game& game) {
        const auto& data = *treasure_tracker::game;
        return {bus, game.file_table, data.room_records, data.current_room, game.door_grid};
    }
    template<class Visit>
    static void connections(ChamberReader& reader, int key, const std::vector<Doorway>& doors, Visit visit) {
        for (const auto& d : doors) {
            const auto [door, ambiguous] = return_door(doors, d.route);
            if (&d != door || ambiguous) continue;
            const int to = reader.destination(key >> 16, key & 65535, d.route, false);
            if (to >= 0) visit(d, to);
        }
    }
    void expand(ChamberReader& reader, Step from, const std::vector<Doorway>& doors,
                int landing, Point end, const TownMap& town_map) {
        connections(reader, from.key, doors, [&](const Doorway& door, int to) {
            if (!seen.insert(to).second || exit_cost < 0) return;
            const int first = from.first < 0 ? door.first_cell : from.first;
            if (to == landing || (service() && town_map.contains(to))) {
                next_door = first;
                exit_cost = -1;
                queue.clear();
            } else if ((to >> 16) == 2) {
                if (via_exit >= 0) return;
                const auto at = world_spawns.find(to & 65535);
                const double distance = at != world_spawns.end() && end.x >= 0
                    ? std::hypot(end.x - at->second.x, end.y - at->second.y) : 0.;
                const double cost = distance + 48 * from.distance;
                if (cost < exit_cost) {
                    next_door = first;
                    exit_cost = cost;
                }
            } else queue.push_back({to, first, from.distance + 1});
        });
    }
    static Point world_trigger(const Place& p, const gbarecomp::WorldMapSource& map) {
        if (p.trigger.x >= 0 || p.spawn.x < 0) return p.trigger;
        int best = 128 * 128;
        Point trigger;
        const int side = map.side_tiles() / 2;
        for (int z = std::max(0, p.spawn.y / 32 - 4); z <= std::min(side - 1, p.spawn.y / 32 + 4); ++z)
            for (int x = std::max(0, p.spawn.x / 32 - 4); x <= std::min(side - 1, p.spawn.x / 32 + 4); ++x) {
                if (map.cell_events()[z * side + x] != p.action - first_place) continue;
                const Point at{x * 32 + 16, z * 32 + 16};
                const int dx = at.x - p.spawn.x, dz = at.y - p.spawn.y;
                if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; trigger = at; }
            }
        return trigger;
    }
    void road_entrances(const Game& game) {
        road.entrance(game.town_trigger, -1);
        for (const auto& p : places) {
            if (p.actor.x >= 0) {
                // Keep one half-step clear of other walk-ons when skirting
                // them. At the selected entrance the search aims for contact.
                const int radius = game.icon_radius && p.action != target ? p.contact_radius + 4 : 12;
                road.entrance(p.actor, p.landing, radius);
            } else if (unsigned(p.action - first_place) < road.terrain_exits.size())
                road.terrain_exits[p.action - first_place] = p.landing;
        }
    }
    void advance_road(gba::GbaBus& bus, const Game& game, const gbarecomp::WorldMapSource& map) {
        const auto* masks = game.foot_masks ? game.foot_masks(bus) :
            searching_passage ? world_masks.data() : bus.ewram_ptr() + 0x2c000;
        if (!masks) return;
        const WorldFootpath ground{map, masks, game.door_grid == DoorGrid::SeparateHeight, game.mask_set};
        if (game.mooring && (road.path.empty() || road.board)) {
            return_voyage(bus, game, ground, road.end);
            const Point hull = voyage.course.path.empty() ? Point{} : voyage.course.origin;
            if (road.ship.x != hull.x || road.ship.y != hull.y) {
                road.start(map.side_tiles(), road.origin, road.end, road.alternate, hull, voyage.course.distance);
                road_entrances(game);
            }
        }
        if (road.finished) return;
        road.advance(ground,
            [&](int key, auto visit) {
                if (searching_passage && std::any_of(game.puzzles.begin(), game.puzzles.end(), [&](const auto& c) {
                    return c.room == unsigned(key >> 16) && c.passage == searching_passage;
                })) return;
                auto reader = chambers(bus, game);
                ChamberPreview floor;
                if (!reader.draw(key >> 16, key & 65535, floor, !road.explore,
                                 puzzle_exit(game, key >> 16), door_history.walked_from(key))) return;
                connections(reader, key, floor.doors, [&](const Doorway&, int to) {
                    const auto spawn = world_spawns.find(to & 65535);
                    visit(to, spawn == world_spawns.end() ? Point{} : spawn->second);
                });
            }, [&](Point p) {
                return game.can_board(bus, voyage.fixed, ShipCourse::fixed(p), facing_ship(p));
            });
        if (!road.path.empty() && !road.board) voyage = {};
    }
    // Indoors the world ring has been reused for field objects. Recreate the
    // world loader's piece indices so a selection after loading a dungeon
    // save has the same collision and walk-on events as a roadside choice.
    bool load_road_atlas(const gba::GbaBus& bus, const Game& game) {
        auto& map = game.world_source();
        const auto* rom = bus.rom_ptr();
        const auto size = bus.rom_size();
        auto file = [&](unsigned id) -> unsigned {
            const std::size_t row = game.file_table - 0x08000000u + 4ull * id;
            return row + 4 <= size ? Chamber::word(rom + row) - 0x08000000u : ~0u;
        };
        const unsigned files = game.roads.directory_file;
        const unsigned directory = file(files), tiles = file(files + 1);
        std::vector<std::uint8_t> entries;
        if (directory >= size || tiles >= size ||
            !rom_unpack(rom + tiles, size - tiles, &entries, 0x10000)) return false;
        if (!game.foot_masks) {
            const unsigned masks = file(files + 3);
            if (masks >= size || !rom_unpack(rom + masks, size - masks, &world_masks, 4096) ||
                world_masks.size() != 4096) return false;
        }
        const int side = map.side_tiles() / 32;
        std::vector<std::uint8_t> grid(side * side * 2);
        auto set_piece = [&](unsigned cell, unsigned piece) {
            grid[cell * 2] = std::uint8_t(piece);
            grid[cell * 2 + 1] = std::uint8_t(piece >> 8);
        };
        for (int i = 0; i < side * side; ++i) set_piece(i, i);
        for (auto c : game.roads.changes)
            if (c.cell < grid.size() / 2 && read_flag(bus.ewram_ptr(), c.gate) == bool(c.gate & 0x1000))
                set_piece(c.cell, c.piece);
        return map.unpack_grid(0x08000000u + directory, grid, entries, rom, size);
    }
    // With a new selection inside a pass, search the road from both mouths.
    // The winning predecessor chain establishes which side serves the goal,
    // including destinations reached through another pass.
    void passage_direction(gba::GbaBus& bus, const Game& game, const PuzzlePassage& passage, const Place* goal) {
        const auto& map = game.world_source();
        const auto back = world_spawns.find(passage.back & 65535);
        const auto onward = world_spawns.find(passage.onward & 65535);
        if (back == world_spawns.end() || onward == world_spawns.end()) return;
        if (searching_passage != &passage) {
            searching_passage = &passage;
            if (!load_road_atlas(bus, game)) return;
            const Point end = goal ? world_trigger(*goal, map) : game.town_trigger;
            if (end.x < 0) return;
            road.start(map.side_tiles(), back->second, end, onward->second);
            road_entrances(game);
        }
        if (road.side && via_exit < 0) advance_road(bus, game, map);
        if (road.start_cell >= 0) {
            via_exit = road.start_cell == road.cell_at(onward->second) ? passage.onward : passage.back;
            floor_key = -1;
        }
    }

    void field(gba::GbaBus& bus, const Game& game, int key, unsigned field, unsigned slot, unsigned actor,
               const Chamber& chamber, const MapImage& image, const std::vector<Doorway>& doors,
               const std::string& area, MapPins& pins) {
        const auto* p = place(target);
        if (approach.landing == key) {
            via_exit = approach.exit;
            explore_floor = approach.explore;
        }
        approach = {};
        if (!searching_passage && road.side) road = {};
        if (coast.side) coast = {};
        if (p && (p->landing == key || (p->named_area && p->name == area))) {
            pins.menu.caption = "✓ " + area;
            pins.menu.add(MapGuide::Stop, gbarecomp::ui_text("End route"));
        } else if ((service() || p) && game.town.contains(key)) {
            MapGuide::town_route(town, service() ? target : int(MapGuide::TownGate), game, key, field, slot,
                                 actor_position(bus, actor, true), chamber, image, doors, pins);
            if (!service()) pins.menu.caption = "→ " + p->name + " · " + gbarecomp::ui_text("Town gate");
        } else {
            const unsigned room = unsigned(key) >> 16;
            const auto crossing = std::find_if(game.puzzles.begin(), game.puzzles.end(),
                [&](const auto& c) { return c.room == room && c.hint; });
            const bool hints = (service() || p) && gbarecomp::game_option_get(gbarecomp::kOptionFieldPuzzleHints, 0);
            if (hints && crossing != game.puzzles.end() && ram_record(actor, 0x14)) {
                const auto& passage = *crossing->passage;
                const bool local_goal = p && std::any_of(game.puzzles.begin(), game.puzzles.end(),
                    [&](const auto& c) { return c.room == unsigned(p->landing >> 16) && c.passage == &passage; });
                if (!local_goal && via_exit < 0)
                    passage_direction(bus, game, passage, p);
                if (!local_goal && via_exit == passage.onward) {
                    const FieldPuzzle state{bus, field, key & 65535, actor_position(bus, actor, false),
                        std::int16_t(bus.read16(actor + 14)), game.door_grid, doors, chamber};
                    const auto hint = crossing->hint(state);
                    if (hint.action) {
                        pins.menu.caption = label(target) + " · " + gbarecomp::ui_text(hint.action);
                        for (auto pt : hint.walk) append_walk_point(pins.menu.walk, chamber.chart_point(pt, image));
                        append_walk_point(pins.menu.walk, chamber.chart_point(hint.landmark, image));
                        pins.menu.add(MapGuide::Stop, gbarecomp::ui_text("End route"));
                        button(pins);
                        return;
                    }
                }
            }
            auto reachable = doors;
            const auto* layer = chamber.record(chamber.profile.layer_record_addr);
            const bool separate = game.door_grid == DoorGrid::SeparateHeight;
            const unsigned grid = Chamber::word(layer + (separate ? 0x30 : 0x2c));
            const unsigned heights = separate ? Chamber::word(layer + 0x34) : 0;
            if (ram_record(grid, 128 * 128 * 4) && (!separate || ram_record(heights, 128 * 128)))
                retain_walkable(reachable, chamber.record(grid), separate ? chamber.record(heights) : nullptr,
                                chamber.record(0x0202c000), game.door_grid, actor_position(bus, actor, false),
                                chamber.rect, puzzle_exit(game, room, hints ? via_exit : -1));
            else reachable.clear();
            std::vector<std::pair<unsigned, int>> exits;
            for (const auto& door : reachable) exits.emplace_back(door.route, door.first_cell);
            const bool restart = floor_key != key || exits != live_exits;
            if ((service() || p) && (restart || !queue.empty())) {
                auto reader = chambers(bus, game);
                const int goal = via_exit >= 0 ? via_exit : p ? p->landing : -1;
                const Point end = p ? (p->trigger.x >= 0 ? p->trigger : p->spawn) : game.town_trigger;
                if (restart) {
                    floor_key = key;
                    live_exits = std::move(exits);
                    queue.clear();
                    seen = {key};
                    next_door = -1;
                    exit_cost = std::numeric_limits<double>::infinity();
                    expand(reader, {key, -1, 0}, reachable, goal, end, game.town);
                } else {
                    const auto step = queue.front();
                    queue.pop_front();
                    ChamberPreview remote;
                    if (reader.draw(step.key >> 16, step.key & 65535, remote, !explore_floor,
                                    puzzle_exit(game, step.key >> 16, hints ? via_exit : -1), door_history.walked_from(step.key)))
                        expand(reader, step, remote.doors, goal, end, game.town);
                }
            }
            const bool puzzle = std::any_of(reachable.begin(), reachable.end(), [&](const auto& d) {
                return d.first_cell == next_door && d.puzzle;
            });
            MapGuide::doorway_step(service() || p ? next_door : -1, doors, label(target), pins, puzzle);
            if (next_door < 0 && (service() || p)) {
                if (!queue.empty()) pins.menu.caption = label(target) + " · " + gbarecomp::ui_text("Finding doorways…");
                else if (explore_floor || reachable.size() < doors.size())
                    pins.menu.caption = label(target) + " · " + gbarecomp::ui_text("Explore this floor");
            }
        }
        button(pins);
    }

    static int octant(Point from, Point to) {
        const double angle = std::atan2(to.y - from.y, to.x - from.x);
        return (int(std::lround(angle / (std::numbers::pi / 4))) + 8) % 8;
    }
    int facing_ship(Point from) const { return octant(from, road.ship) * 0x2000; }
    static void bearing(Point party, Point toward, MapPins& pins) {
        static constexpr const char* bearings[] = {"→ ", "↘ ", "↓ ", "↙ ", "← ", "↖ ", "↑ ", "↗ "};
        pins.menu.caption.insert(0, bearings[octant(party, toward)]);
    }

    // Price the sea leg from the saved hull before offering it as a road
    // connection. A destination with no accessible landing stays a foot trip.
    void return_voyage(gba::GbaBus& bus, const Game& game, const WorldFootpath& ground, Point end) {
        const Point fixed = game.mooring(bus);
        const auto& map = ground.map;
        const int extent = map.side_tiles() * 16;
        const Point hull{fixed.x >> 16, fixed.y >> 16};
        if (hull.x < 0 || hull.y < 0 || hull.x >= extent || hull.y >= extent ||
            game.sailing_sine + 2048u > bus.rom_size()) {
            voyage = {};
            return;
        }
        const ShipCourse ship{ground, bus.rom_ptr() + game.sailing_sine};
        if (fixed.x != voyage.fixed.x || fixed.y != voyage.fixed.y || map.generation() != voyage.generation ||
            end.x != voyage.end.x || end.y != voyage.end.y) {
            voyage = {fixed, end, map.generation(), {}};
            if (ship.water(hull)) voyage.course.start(ground, hull, end);
        }
        if (voyage.course.side && !voyage.course.finished) voyage.course.advance(ship, road, end);
    }

    void sail(const gba::GbaBus& bus, const Game& game, Point fixed, int heading, Point end, MapPins& pins) {
        auto& map = game.world_source();
        const auto* masks = game.foot_masks(bus);
        if (!masks || game.sailing_sine + 2048u > bus.rom_size()) {
            pins.menu.caption += " · " + std::string(gbarecomp::ui_text("Map unavailable"));
            return;
        }
        const WorldFootpath ground{map, masks, true, game.mask_set};
        const ShipCourse ship{ground, bus.rom_ptr() + game.sailing_sine};
        const Point party{fixed.x >> 16, fixed.y >> 16};
        auto dist = [&](Point p) { return std::hypot(party.x - p.x, party.y - p.y); };
        auto nearest = [&] {
            return std::min_element(coast.path.begin(), coast.path.end(), [&](Point a, Point b) { return dist(a) < dist(b); });
        };
        auto next = nearest();
        if (!coast.side || generation != map.generation() ||
            (next != coast.path.end() ? dist(*next) > 20 : coast.finished && dist(coast.origin) > 24)) {
            generation = map.generation();
            coast.start(ground, party, end);
            road.start(map.side_tiles(), party, end);
            road_entrances(game);
        }
        if (!coast.finished) coast.advance(ship, road, end);
        if (coast.path.empty()) {
            pins.menu.caption += " · " + std::string(gbarecomp::ui_text(coast.finished ? "No reachable landing" : "Finding route…"));
            return;
        }
        next = nearest();
        auto add = [&](Point p) { append_walk_point(pins.menu.walk, game.project(p.x, p.y)); };
        add(party);
        Point toward;
        const Point actual = ship.landing(fixed, heading);
        const bool ready = coast.joins_walk(ground, actual);
        const bool turn = !ready && coast.joins_walk(ground, ship.landing(fixed, coast.heading));
        if (ready || turn) {
            toward = ready ? actual : ship.ahead(fixed, coast.heading, 24);
            add(toward);
        } else {
            for (auto it = next; it != coast.path.end(); ++it) {
                if (toward.x < 0 && dist(*it) > 6) toward = *it;
                add(*it);
            }
            add(coast.shore);
            if (toward.x < 0) toward = coast.shore;
        }
        pins.menu.caption += " · " + std::string(gbarecomp::ui_text(ready ? "Press A to land" :
            turn ? "Face the marked shore" : "Sail to the marked shore"));
        bearing(party, toward, pins);
    }

    void world(gba::GbaBus& bus, const Game& game, Point fixed, int heading, MapPins& pins) {
        const Point party{fixed.x >> 16, fixed.y >> 16};
        const bool sailing = heading >= 0;
        auto& map = game.world_source();
        const int extent = map.side_tiles() * 16;
        if (party.x < 0 || party.y < 0 || party.x >= extent || party.y >= extent) return;
        if (floor_key >= 0 || via_exit >= 0 || searching_passage) {
            road = {};
            coast = {};
        }
        searching_passage = nullptr;
        floor_key = via_exit = -1;
        explore_floor = false;
        const auto* selected = place(target);
        auto pin = [&](Point at, int action) {
            const Point pos = game.project(at.x, at.y);
            if (pos.x < 0 || pos.x >= game.width || pos.y < 0 || pos.y >= game.height) return;
            const bool guided = action == target && !sailing;
            const int kind = MapPins::WorldEntrancePin | (guided ? MapPins::Guide | MapPins::GuidedExit : 0);
            pins.markers.insert(pins.markers.end(), {pos.x, pos.y, kind, action});
            pins.labels.push_back(label(action));
        };
        // Keep the two surveyed approaches in their familiar letter order.
        // Elsewhere the chart shows nearby entrances and the selected place.
        auto nearby = [&](Point at) {
            return std::abs(at.x - party.x) <= 320 && std::abs(at.y - party.y) <= 320;
        };
        for (const auto& e : game.entrances) for (const auto& p : places) {
            if (p.landing == int(e.room << 16 | e.door) && (nearby(game.town_trigger) || nearby(p.trigger) || p.action == target))
                pin(p.trigger, p.action);
        }
        const bool need_ground = target || std::any_of(places.begin(), places.end(), [&](const auto& p) {
            return p.trigger.x < 0 && nearby(p.spawn);
        });
        const bool terrain = need_ground && map.update(bus.ewram_ptr(), 0x40000, bus.iwram_ptr(), 0x8000, bus.rom_ptr(), bus.rom_size());
        if (terrain)
            for (auto& p : places) if (p.trigger.x < 0) p.trigger = world_trigger(p, map);
        // A named town with a scripted approach may lack a walk-on cell.
        // Its existing town gate serves both the place and its services.
        const bool town_goal = service() || (selected && selected->trigger.x < 0 &&
            selected->named_area && selected->name == town_name);
        if (nearby(game.town_trigger) || town_goal) pin(game.town_trigger, town_goal ? target : int(MapGuide::Inn));
        for (const auto& p : places) {
            if (p.surveyed.empty() && p.trigger.x >= 0 && (nearby(p.trigger) || target == p.action))
                pin(p.trigger, p.action);
        }
        if (!target) { button(pins); return; }
        const Point end = town_goal ? game.town_trigger : selected ? selected->trigger : Point{};
        Point toward;
        pins.menu.add(MapGuide::Stop, gbarecomp::ui_text("End route"));
        button(pins);
        pins.menu.caption = label(target);
        if (sailing) {
            if (voyage.fixed.x >= 0) voyage = {};
            approach = {};
            if (bus.read8(game.travel_mode) != 7)
                pins.menu.caption += " · " + std::string(gbarecomp::ui_text("Resume sailing"));
            else if (terrain && end.x >= 0) sail(bus, game, fixed, heading, end, pins);
            else pins.menu.caption += " · " + std::string(gbarecomp::ui_text("Map unavailable"));
            return;
        }
        if (coast.side) {
            if (terrain && generation == map.generation() && !coast.inland.empty()) {
                road.origin = party;
                road.path = std::move(coast.inland);
                road.path.push_back(end);
                road.finished = true;
            } else road = {};
            coast = {};
        }
        auto add = [&](Point at) {
            if (toward.x < 0 && std::max(std::abs(at.x - party.x), std::abs(at.y - party.y)) > 5) toward = at;
            append_walk_point(pins.menu.walk, game.project(at.x, at.y));
        };
        if (end.x >= 0 && (town_goal || (selected && !selected->surveyed.empty()))) {
            if (lanes.lanes.empty()) {
                for (const auto& e : game.entrances) lanes.add(e.approach);
                lanes.add(std::array{game.entrances.front().approach.front(), game.town_trigger});
                lanes.lead_to(end);
            }
            bool on_lane = false, first = true;
            lanes.trace(party, [&](Point at) {
                if (first) {
                    on_lane = std::hypot(party.x - at.x, party.y - at.y) <= 12;
                    first = false;
                    if (on_lane) {
                        approach = {};
                        add(party);
                    }
                }
                if (on_lane) add(at);
            });
        }
        if (pins.menu.walk.empty() && terrain && end.x >= 0) {
            auto dist = [&](Point at) { return std::hypot(at.x - party.x, at.y - party.y); };
            auto nearest = std::min_element(road.path.begin(), road.path.end(), [&](Point a, Point b) { return dist(a) < dist(b); });
            if (!road.side || generation != map.generation() ||
                (nearest != road.path.end() ? dist(*nearest) > 12 : road.finished && dist(road.origin) > 24)) {
                generation = map.generation();
                road.start(map.side_tiles(), party, end);
                road_entrances(game);
            }
            advance_road(bus, game, map);
            if (!road.path.empty()) {
                approach = {road.through, road.leave_at, road.explore};
                nearest = std::min_element(road.path.begin(), road.path.end(), [&](Point a, Point b) { return dist(a) < dist(b); });
                add(party);
                for (auto it = nearest; it != road.path.end(); ++it) add(*it);
                if (road.board && road.through < 0) {
                    // While walking, the ring belongs to the mooring; the
                    // destination stays selected for the sea and inland legs.
                    for (std::size_t i = 2; i < pins.markers.size(); i += 4)
                        pins.markers[i] &= ~(MapPins::Guide | MapPins::GuidedExit);
                    const unsigned actor = party_actor(bus, game, bus.read32(game.field_slot));
                    const bool ready = ram_record(actor, 0x14) &&
                        game.can_board(bus, voyage.fixed, fixed, bus.read16(actor + 6));
                    const bool turn = !ready && game.can_board(bus, voyage.fixed, fixed, facing_ship(party));
                    add(road.ship);
                    if (ready || turn || toward.x < 0) toward = road.ship;
                    pins.menu.caption += " · " + std::string(gbarecomp::ui_text(ready ? "Press A to board" :
                        turn ? "Face the ship" : "Walk to the ship"));
                }
                if (road.through >= 0) {
                    const auto via = std::find_if(places.begin(), places.end(), [&](const auto& p) {
                        return p.landing == road.through;
                    });
                    if (via != places.end()) {
                        if (!pins.has_action(via->action)) pin(via->trigger, via->action);
                        std::string entrance = via->name;
                        for (std::size_t i = 0; i < pins.labels.size(); ++i) {
                            auto& kind = pins.markers[4 * i + 2];
                            kind &= ~(MapPins::Guide | MapPins::GuidedExit);
                            if (pins.markers[4 * i + 3] != via->action) continue;
                            kind |= MapPins::Guide | MapPins::GuidedExit;
                            if (entrance == gbarecomp::ui_text("Unexplored"))
                                entrance = i < 26 ? std::string(1, char('A' + i)) : std::to_string(i + 1);
                        }
                        pins.menu.caption += " · " + std::string(gbarecomp::ui_text(road.explore ? "Explore" : "Via")) + " " + entrance;
                        add(via->trigger);
                        if (toward.x < 0) toward = via->trigger;
                    }
                }
            }
        }
        if (pins.menu.walk.empty()) {
            pins.menu.caption += " · ";
            const bool searching = (road.side && !road.finished) || (voyage.course.side && !voyage.course.finished);
            pins.menu.caption += gbarecomp::ui_text(terrain && searching ? "Finding route…" : "Map unavailable");
            return;
        }
        if (toward.x < 0) toward = end;
        bearing(party, toward, pins);
    }
};
} // namespace gsr::companion_map
