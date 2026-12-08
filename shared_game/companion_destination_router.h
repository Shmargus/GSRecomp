// Destination lifetime belongs to the play session. Field, road and counter
// views project the same choice and discard only their directions on a crossing.
// The one destination planner: it owns the player's goal of every kind (a junction, chest or unexplored
// doorway from a dungeon picker or the Journal; a place, service, the gate or the gate town from
// Destinations), the open picker, the search toward the goal, its progress and the replan.
#pragma once
#include "game_options.h"
#include <deque>
#include <set>

namespace gsr::companion_map {
struct DestinationRouter {
    // Picker and route actions: a Java contract (CompanionMapPanel). Sanctum..Shop follow `Service`; Shop
    // is a keeper selling several kinds. GateTown is the town behind the scripted world gate as a whole
    // (`Game::town_landing`).
    enum { Open = -2, Close = -3, Stop = -4, Chests = -5, Unexplored = -6, Services = 3 << 16, Sanctum, Inn, Weapons, Armor, Items, Shop, TownGate, GateTown };
    static constexpr const char* services[] = {"Sanctum", "Inn", "Weapons", "Armor", "Items", "Shop", "Town gate"};
    // The dungeon pickers. An open picker publishes Back followed by destination rows; all actions use
    // the chart-keyed doorway request queue.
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
    static constexpr int first_place = 4 << 16;
    // The player's one goal: a junction, chest or unexplored doorway (`dest`), or a Destinations row
    // (`target`, kind `Destination`: a place, service, the gate or the gate town).
    struct Goal {
        RouteKind kind = RouteKind::Junction;
        RouteDestination dest{};
        int target = 0;
        explicit operator bool() const { return target || dest.number; }
    };
    Goal goal;
    // The open picker, by the action that opens it (`Open`, `Chests`, `Unexplored`, `Services`); 0 when none.
    int picker = 0;
    DungeonSearch search; // the dungeon picker's search, toward a dungeon goal too
    int reached = 0;      // the junction a junction goal reached, while the party stands there
    bool recheck = false; // a goal kept across a load, until the search from the loaded room finds it
    struct Place {
        int action, landing;
        std::string name;
        Point trigger, spawn, actor;
        std::span<const Point> surveyed{}; // its authored approach (`WorldEntrance`), if any
        unsigned town = ~0u; // the town byte of the landing room
        // The cartridge names its landing area (`area_name`); a place it gives no name is listed as "Unexplored".
        bool named = true;
        bool named_area = false;
        int contact_radius = 12, terrain_alias = -1;
        // A scripted icon (F10): its landing by its other route, and the world spawn on each landing's
        // side of the icon (`landing_side`); the party lands by the side it steps on from.
        int other = -1;
        Point side, other_side;
        bool by_z = false; // the cartridge's side compare is known (`WorldConnection::by_z`)
    };
    std::map<int, Point> world_spawns;
    // Loading a field or changing a story flag can invalidate the world search
    // before the new room is ready. Keep the displayed passage with the goal.
    struct Passage { int landing = -1, exit = -1; bool explore = false; };
    Passage approach;
    int via_exit = -1;
    bool explore_floor = false;
    bool direct_door = false;
    // The party reached the goal's landing: no guidance back to it until the party is on the world again.
    bool arrived = false;
    int here = -1; // the last field room `locate` saw: a load back into it keeps `arrived`
    // A town reached by a scripted world gate (Seal's Vault) has no place of its own: its row
    // (`GateTown`) means the whole town, settled on entry. Inside a town the gate row
    // (`TownGate`) is that town's way out, settled by crossing from it to the world.
    bool in_town = false, gate_crossed = false;
    TownServices town;            // the party's town and its keepers
    unsigned goal_town = ~0u;     // the town of a service or whole-town goal
    // The world place a service goal's town is entered by: a load under other story flags can land
    // that place in another room and town byte (Age Kibombo, event 119: 30, or 31 with 0x8ff clear).
    int goal_event = 0;
    unsigned trigger_town = ~0u;  // the town `game.town_landing` lies in
    std::string trigger_name;
    std::vector<Place> places;
    std::map<int, Point> landing_sides; // by landing key (`landing_side`)
    int entry = -1, entrance = -1, floor_key = -1, next_door = -1;
    unsigned long long flags = 0; // the flag bank revision `places` was read under
    std::vector<std::pair<unsigned, int>> live_exits;
    Point gate_tile; // the party's tile when the home-town gate's exits were last ranked by walk
    ChamberGraph floors; // the floors toward a destination, by any walked door
    WalkNetwork lanes;
    WorldSearch road;
    bool road_busy = false; // the last sample advanced a world search that has not finished (R263)
    unsigned long long road_flags = 0; // the flag bank revision the road started under
    // The last drawn world line, its goal and where the party stood: a re-search shows it until it ends.
    std::vector<int> last_walk;
    int last_walk_target = 0;
    Point last_walk_party{-1, -1};
    int last_bearing = -1;
    int last_walk_range = 0; bool last_walk_flies = false; // its route's flight and the PP range then
    int last_walk_stop = -1; // its current leg's end point
    std::vector<WorldSearch::Start> field_starts;
    const PuzzlePassage* searching_passage = nullptr;
    // Seal replaces its world foot masks with local floor heights on entry.
    std::vector<std::uint8_t> world_masks;
    std::string town_name, target_name;

    struct ChannelRoom { SeaFloor floor; std::vector<SeaExit> exits; };
    std::map<int, ChannelRoom> channels;


    // Each outlet carries the first steering instruction from this room.
    // The world planner compares them using the actual world spawn.
    struct Outlet { int key, cost; const SeaExit* first; };
    std::vector<Outlet> outlets(int key, const std::vector<SeaExit>& first) const {
        std::deque<Outlet> pending;
        std::map<int, Outlet> best;
        auto add = [&](const SeaExit& e, int cost, const SeaExit* step) {
            auto it = best.find(e.to);
            if (e.to == key || (it != best.end() && it->second.cost <= cost + e.cost)) return;
            best[e.to] = {e.to, cost + e.cost, step};
            pending.push_back({e.to, cost + e.cost, step});
        };
        for (const auto& e : first) add(e, 0, &e);
        while (!pending.empty()) {
            const auto cur = pending.front();
            pending.pop_front();
            if (best.at(cur.key).cost != cur.cost) continue;
            const auto room = channels.find(cur.key);
            if (room != channels.end()) for (const auto& e : room->second.exits) add(e, cur.cost, cur.first);
        }
        std::vector<Outlet> result;
        const auto* aim = place(goal.target);
        for (const auto& [to, outlet] : best)
            if ((to >> 16) == 2 || (aim && aim->landing == to)) result.push_back(outlet);
        return result;
    }
    void chart_channels(gba::GbaBus& bus, const Game& game, int current = -1) {
        if (!game.sea_passage || !goal.target) return;
        std::vector<int> pending;
        auto add = [&](int key) {
            if (key >= 0 && game.sea_passage->contains(unsigned(key) >> 16) && !channels.contains(key))
                pending.push_back(key);
        };
        add(current);
        for (const auto& p : places) add(p.landing);
        if (pending.empty()) return;
        auto reader = chambers(bus, game);
        while (!pending.empty()) {
            const int key = pending.back();
            pending.pop_back();
            auto [it, fresh] = channels.try_emplace(key);
            if (!fresh) continue;
            auto& room = it->second;
            if (!game.sea_passage->load(bus, reader, key, room.floor)) continue;
            room.exits = game.sea_passage->routes(bus, room.floor, room.floor.spawn, false);
            for (const auto& e : room.exits) add(e.to);
        }
    }

    // The world spawn a landing's nearest walked door back onto the world leads to: the side of a
    // scripted icon the party enters it from (Age 0200B654 compares z; Yallam's route ids pair crosswise).
    Point landing_side(ChamberReader& reader, int landing) {
        auto [it, fresh] = landing_sides.try_emplace(landing);
        if (!fresh) return it->second;
        ChamberReader::FloorWalks walks;
        const unsigned room = unsigned(landing) >> 16, entry = landing & 65535;
        int best = -1;
        if (reader.floor(room, entry, walks))
            for (std::size_t i = 0; i < walks.doors.size() && i < walks.steps.size(); ++i) {
                const int to = reader.destination(room, entry, walks.doors[i].route, false);
                const auto at = world_spawns.find(to & 65535);
                if ((to >> 16) == 2 && at != world_spawns.end() && walks.steps[i] >= 0 && (best < 0 || walks.steps[i] < best))
                    best = walks.steps[i], it->second = at->second;
            }
        return it->second;
    }
    const Place* place(int action) const {
        for (const auto& p : places) if (p.action == action) return &p;
        return nullptr;
    }
    // A goal inside a town: a service, the gate or the whole gate town.
    bool service() const { return goal.target >= Sanctum && goal.target <= GateTown; }
    bool whole_town() const { return goal.target == GateTown; }
    // The party's room is in a surveyed town. Membership does not wait for a keeper (Kolima before its
    // villagers recover still has its gate): keepers only filter the service rows (`choices`).
    // With no town surveyed (a revision without the service module: localized Seal), the configured gate
    // town is still the party's by its room's own town (`room_town`): the picker, selection and the way
    // out work from it; no keeper rows (`offers`).
    bool town_here(int key) const {
        return town.contains(key) || (town.town() == ~0u && trigger_town != ~0u && town.room_town() == trigger_town);
    }
    // The party's town while `in_town`: the surveyed town, else the gate town by its room (`town_here`).
    unsigned party_town() const { return town.town() != ~0u ? town.town() : town.room_town(); }
    std::string label(int action) const {
        if (action >= Sanctum && action <= TownGate) {
            // A chosen service keeps its town's name wherever the party goes.
            if (action == goal.target && !target_name.empty()) return target_name;
            // An unsurveyed gate town is named by its gate (`town_here`).
            return (town_name.empty() && in_town ? trigger_name : town_name) + " " +
                   gbarecomp::ui_text(services[action - Sanctum]);
        }
        if (action == GateTown) return trigger_name;
        const auto* p = place(action);
        if (p) return p->name;
        if (action == goal.target && !target_name.empty()) return target_name;
        return gbarecomp::ui_text("Unknown area");
    }
    // Sets or ends (0) a Destinations goal; one replaces any dungeon goal or picker.
    void select(int action) {
        if (action) reset_dungeon();
        goal.target = action;
        if (action) goal.kind = RouteKind::Destination;
        target_name.clear();
        target_name = action ? label(action) : ""; // the chosen row in this town, not the last goal's name
        arrived = gate_crossed = false;
        goal_town = whole_town() ? trigger_town : service() && in_town ? party_town() : ~0u;
        goal_event = 0;
        if (const auto* p = goal_place(); p && service()) goal_event = p->action;
        approach = {};
        searching_passage = nullptr;
        picker = 0;
        floor_key = via_exit = -1;
        explore_floor = false;
        lanes = {};
        road = {};
        field_starts.clear();
        floors.clear();
        // A kept line belongs to the route that drew it: only replanning that route shows it again.
        last_walk.clear();
        last_walk_target = 0;
    }
    // A Destinations action; false for any other.
    bool choose(int action) {
        if (action == Services) picker = Services;
        else if (picker == Services && action == Close) picker = 0;
        else if (goal.target && action == Stop) select(0);
        // A service or gate row exists only inside a town; the scripted gate town's row outside it.
        else if ((in_town && action >= Sanctum && action <= TownGate) ||
                 (action == GateTown && !trigger_name.empty()) || place(action)) select(action);
        else return false;
        return true;
    }
    bool choosing() const { return picker && picker != Services; } // a dungeon picker is open

    // Ends any dungeon goal, picker or search. What came back empty here stays: its own inputs decide
    // when to offer it again.
    void reset_dungeon() {
        search = {};
        goal.dest = {};
        reached = 0;
        recheck = false;
        if (picker != Services) picker = 0;
    }
    // Ends them and forgets what came back empty.
    void clear_dungeon() {
        reset_dungeon();
        empty = 0;
        empty_key = -1;
        empty_inputs = {};
    }

    void follow(const RouteDestination& dest) {
        goal = {search.kind, dest};
        picker = 0;
        reached = 0;
    }

    // A dungeon picker's action.
    void choose_dungeon(int action) {
        for (const auto& menu : pickers) {
            if (action != menu.action) continue;
            if (search.kind != menu.kind) search.live_key = -1;
            search.kind = menu.kind;
            picker = action;
            return;
        }
        if (action == Close && goal.dest.number) {
            picker = 0;
        } else if (action == Close || action == Stop) {
            reset_dungeon();
        } else if (action < Unexplored && choosing()) {
            for (const auto& dest : search.routes.choices) {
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
                            DungeonSearch* journal) {
        const int number = companion_treasure::number(chest_key);
        if (!number) return ChestSource::None;
        auto choice = [&](const DungeonSearch& from) -> std::optional<RouteDestination> {
            for (const auto& dest : from.routes.choices)
                if (dest.number == number) return dest;
            return std::nullopt;
        };
        // A Journal row names a chest in the party's place; a Map row or pin may lie beyond a doorway.
        const int place = treasure_tracker::current_place.load(std::memory_order_relaxed);
        if (journal && treasure_tracker::all[number - 1].place == unsigned(place)) {
            if (const auto dest = choice(*journal)) {
                select(0);
                search = std::move(*journal);
                recheck = false;
                follow(*dest);
                return ChestSource::Journal;
            }
        }
        if (!on_map) return ChestSource::None;
        auto dest = search.kind == RouteKind::Chest ? choice(search) : std::nullopt;
        for (const auto& chest : chests)
            if (!dest && chest.number == number) dest = RouteDestination{number, key, 0, {}};
        if (!dest) return ChestSource::None;
        select(0);
        choose_dungeon(Chests);
        follow(*dest);
        return ChestSource::Map;
    }

    // The planner a load rebuilds (`cleared`: on the title). The goal stays while it still resolves: a
    // place or service by `gone`/`settled`, a chest or doorway (`recheck`) while the search from the
    // loaded room finds it (`settle` drops a taken chest or a crossed doorway); the world chart has none.
    DestinationRouter kept(bool cleared, bool world, int key) {
        DestinationRouter next;
        if (cleared) return next;
        if (goal.target) {
            next.goal = goal;
        } else if (!world && goal.dest.number && goal.kind != RouteKind::Junction) {
            next.goal = goal;
            next.search.kind = search.kind;
            next.search.door_numbers = std::move(search.door_numbers);
            next.recheck = true;
        }
        next.target_name = std::move(target_name);
        // A load back into the room the party had reached keeps the arrival.
        next.arrived = arrived && here == key;
        next.here = here;
        next.goal_town = goal_town;
        next.goal_event = goal_event;
        return next;
    }

    static std::string junction(int number) {
        return std::string(gbarecomp::ui_text("Junction")) + " " + std::to_string(number);
    }

    std::string destination_name(int number, int ordinal = 0) const {
        if (search.kind == RouteKind::Junction) return junction(number);
        if (search.kind == RouteKind::Doorway) {
            std::string name = gbarecomp::ui_text("Doorway");
            if (ordinal) name += " " + MapPins::tag_text(MapPins::letter(ordinal - 1));
            return name;
        }
        auto label = companion_treasure::label(number, search.show_contents);
        return ordinal ? std::to_string(ordinal) + ". " + label : label;
    }

    // A doorway goal ends on its crossing: its name, for the crossed caption.
    std::string finish_exit(const Threshold& departure) {
        if (goal.kind != RouteKind::Doorway || !goal.dest.number || goal.dest.target_door != departure) return {};
        auto name = destination_name(goal.dest.number, goal.dest.ordinal);
        clear_dungeon();
        return name;
    }

    // What a search that came back empty ran on: the room's doorways, the trail, its chests, the flags
    // and the Journal's chests-only option.
    // Until one changes, its picker stays an empty line; another picker's search leaves it alone.
    struct SearchInputs {
        std::vector<Threshold> doors;
        int next = 0;
        std::vector<int> chests;
        unsigned long long flags = 0; // flag bank revision
        bool chests_only = false;
        bool operator==(const SearchInputs&) const = default;
    };
    // Pickers whose finished search found nothing from `empty_key`, by index in `pickers`.
    int empty_key = -1;
    unsigned empty = 0;
    SearchInputs empty_inputs;

    static SearchInputs inputs_of(int key, const std::vector<Doorway>& doors, const DoorTrail& trail,
                                  const std::vector<ChartChest>& chests, const ChestCatalog& catalog) {
        SearchInputs now;
        for (const auto& d : doors)
            if (!d.unreached) now.doors.push_back({unsigned(key) >> 16, d.route, d.first_cell});
        now.next = trail.next_number();
        for (const auto& chest : chests) now.chests.push_back(chest.number);
        now.flags = door_history.flag_revision;
        now.chests_only = catalog.chests_only;
        return now;
    }

    // Finishes a dungeon goal the party has reached. Returns the junction it stands at.
    int settle(unsigned room, const std::vector<Doorway>& doors, const DoorTrail& trail, bool chests_only) {
        const int here = junction_number(room, doors, trail);
        const auto kind = goal.kind;
        if (goal.dest.number) {
            const auto& selected = goal.dest;
            namespace tt = treasure_tracker;
            // A chest goal also ends when the Journal's "chests only" no longer lists it (a jar, say).
            if ((kind == RouteKind::Chest && (tt::is_taken(selected.number - 1) ||
                    !tt::listed(tt::all[selected.number - 1], chests_only))) ||
                (kind == RouteKind::Doorway && (trail.contains(selected.target_door) ||
                    // A load can put the party at the chosen doorway's own entrance: it is explored.
                    std::any_of(doors.begin(), doors.end(), [&](const Doorway& d) {
                        return d.entrance && selected.target_door == Threshold{room, d.route, d.first_cell}; }))))
                clear_dungeon();
            else if (kind == RouteKind::Junction && selected.number == here) {
                reached = here;
                goal.dest = {};
            }
        }
        return here;
    }

    // What a route path found this sample. `present` makes it the step, the caption's standard line, the
    // bearing and the action bar; a path writes only its own cue lines (a slope, the helm, a hint, Via)
    // and draws its walk and pins.
    struct Progress {
        enum State {
            Idle,           // no route: the pickers `offered` (by index in `pickers`) and Destinations
            Reached,        // the junction goal reached, no goal left
            Walk,           // walking, or toward a goal off the party's floor
            Stuck,          // on the goal's floor and no walk reaches it
            FindingFloors,  // the chamber search runs
            FindingRoad,    // the world search runs
            Explore,        // no known way on from this floor
            Arrived,
            NoCrossedRoute, // a dungeon goal the finished search does not reach
            NoLanding,      // sailing, no landing reaches the goal
            NoChart,        // the world chart did not decode
            NoRoute,        // on foot, the finished world search reaches no goal
        } state = Idle;
        std::string step;
        unsigned offered = 0;
    };
    // The step line and the arrival check a progress shows (also under an open picker).
    static void mark(const Progress& progress, MapPins& pins) {
        pins.step = progress.step;
        if (progress.state == Progress::Arrived || progress.state == Progress::Reached)
            pins.bearing = CompanionMapSnapshot::Arrived;
    }
    void present(const Progress& progress, MapPins& pins) const {
        using P = Progress;
        const auto state = progress.state;
        auto& caption = pins.caption;
        // Stuck: the goal is on the party's floor and no walk on it reaches it.
        const char* line = state == P::Stuck ? "No path from here reaches it" : state == P::FindingRoad ? "Finding route..." :
            state == P::FindingFloors ? (goal.dest.number ? pickers[int(goal.kind)].finding : "Finding doorways...") :
            state == P::Explore ? "Explore this floor" : state == P::NoCrossedRoute ? "No crossed route" :
            state == P::NoLanding ? "No reachable landing" : state == P::NoChart ? "Map unavailable" :
            state == P::NoRoute ? "No route yet" : nullptr;
        if (line) caption = gbarecomp::ui_text(line);
        if (state == P::Stuck) caption += "\n" + std::string(gbarecomp::ui_text("Look for another way in"));
        mark(progress, pins);
        if (state > P::Reached) {
            pins.add(Stop, gbarecomp::ui_text("End route"));
            if (goal.dest.number && goal.kind == RouteKind::Chest) pins.add(Chests, gbarecomp::ui_text("Change chest"));
            if (goal.dest.number && goal.kind == RouteKind::Doorway) pins.add(Unexplored, gbarecomp::ui_text("Change exit"));
        }
        // A picker whose search came back empty here shows that line in its place.
        for (std::size_t i = 0; i < std::size(pickers); ++i) {
            if (!(progress.offered & (1u << i))) continue;
            if (!(empty & (1u << i))) pins.add(pickers[i].action, gbarecomp::ui_text(pickers[i].title));
            else caption += (caption.empty() ? "" : "\n") + std::string(gbarecomp::ui_text(pickers[i].empty));
        }
        pins.add(Services, gbarecomp::ui_text(goal.target ? "Change destination" : "Destinations"));
    }

    // Guidance keeps its place across a crossing whether or not a view shows it.
    void locate(const Game& game, int key, bool world, const std::string& area = {}) {
        // The gate goal is met by walking out of its town onto the world, never by a load (the
        // router a load rebuilds starts outside any town).
        gate_crossed = world && goal.target == TownGate && (gate_crossed || (in_town && goal_town == party_town()));
        in_town = !world && town_here(key);
        if (world) {
            arrived = false;
            field_starts.clear();
            searching_passage = nullptr;
            floor_key = via_exit = -1;
            explore_floor = false;
            return;
        }
        here = key;
        // A town, chosen as a place or as a whole, is reached in any of its rooms; the gate town by the
        // room's own town (`room_town`), since a revision without the service module surveys no town.
        if (const auto* p = place(goal.target); (p && (p->landing == key || p->other == key || (p->named_area && p->name == area) ||
                                                 (in_town && p->town == town.town()))) ||
                                           (whole_town() && (key == game.town_landing ||
                                                             (goal_town != ~0u && goal_town == town.room_town()))))
            arrived = true;
        if (approach.landing == key) {
            via_exit = approach.exit;
            explore_floor = approach.explore;
        }
        approach = {};
    }
    void refresh(const gba::GbaBus& bus, const Game& game, unsigned door, bool world) {
        if (world) entrance = int(door);
        const int lookup = entrance < 0 ? 1 : entrance;
        if (entry == lookup && flags == door_history.flag_revision) return;
        channels.clear();
        entry = lookup;
        flags = door_history.flag_revision;
        auto reader = chambers(bus, game);
        const auto previous = std::move(places);
        places.clear();
        const auto connections = reader.world_connections(game.world_icons, lookup, world_spawns);
        for (auto c : connections) {
            const unsigned room = unsigned(c.landing) >> 16, door = c.landing & 65535;
            auto name = area_name(bus, room, door, game.area_text);
            Place p{first_place + c.event, c.landing, name, c.trigger, c.spawn, c.trigger};
            if (c.scripted) {
                // Its town: the one its landing puts the party in (`TownServices::town_of`), else by its other
                // landing when the first names the world's byte (Seal Lalivero).
                p.town = town.town_of(reader, c.landing);
                if (c.other >= 0) {
                    p.other = c.other;
                    p.by_z = c.by_z;
                    p.side = landing_side(reader, c.landing);
                    p.other_side = landing_side(reader, c.other);
                    // A landing with no walked door back takes the side its partner leaves.
                    auto opposite = [&](Point s) { return s.x == c.spawn.x && s.y == c.spawn.y ? c.other_spawn : c.spawn; };
                    if (p.side.x < 0 && p.other_side.x >= 0) p.side = opposite(p.other_side);
                    if (p.other_side.x < 0 && p.side.x >= 0) p.other_side = opposite(p.side);
                }
            } else p.town = reader.town(room);
            if (c.sprite >= 0 && game.icon_radius) p.contact_radius = game.icon_radius(bus, c.sprite);
            for (const auto& e : game.entrances) {
                if (e.room != room || e.door != door) continue;
                p.surveyed = e.approach;
                p.trigger = e.approach.back();
            }
            p.named = !p.name.empty();
            if (!p.named) p.name = gbarecomp::ui_text("Unexplored");
            places.push_back(std::move(p));
        }
        // A scripted icon whose landing, or other landing, a terrain event also gives (`world_connections`,
        // Seal Bilibin; Age Daila's beach, 13/9): one place; the terrain event's cells stay in the road
        // search as its alias.
        std::set<int> folded;
        for (auto& icon : places) {
            if (icon.other < 0 || icon.actor.x < 0) continue;
            for (const auto& t : places)
                if (t.actor.x < 0 && (t.landing == icon.landing || t.landing == icon.other)) { icon.terrain_alias = t.action - first_place; folded.insert(t.action); break; }
        }
        std::erase_if(places, [&](const auto& p) { return folded.contains(p.action); });
        if (game.sea_passage) {
            // The two World Map events for a sea gate can share its exit:
            // one is a decorative icon, the other the navigable terrain.
            // Keep the sea gate at its charted water entrance.
            std::set<int> gates;
            for (const auto& p : places)
                if (p.actor.x < 0 && game.sea_passage->contains(p.landing >> 16)) gates.insert(p.landing);
            std::erase_if(places, [&](const auto& p) { return p.actor.x >= 0 && gates.contains(p.landing); });
            // A coastal town can also register the same arrival at a nearby
            // walking icon and on the water. Show one choice and keep both
            // native ways to enter it in the search.
            std::set<int> aliases;
            for (auto& icon : places) {
                if (icon.actor.x < 0 || icon.spawn.x < 0 ||
                    std::hypot(icon.actor.x - icon.spawn.x, icon.actor.y - icon.spawn.y) > 64) continue;
                for (const auto& gate : places) {
                    if (gate.actor.x >= 0 || gate.landing != icon.landing ||
                        gate.spawn.x != icon.spawn.x || gate.spawn.y != icon.spawn.y) continue;
                    icon.terrain_alias = gate.action - first_place;
                    aliases.insert(gate.action);
                    break;
                }
            }
            std::erase_if(places, [&](const auto& p) { return aliases.contains(p.action); });
        }
        std::stable_sort(places.begin(), places.end(), [](auto& a, auto& b) {
            return std::tie(a.name, a.spawn.y, a.spawn.x, a.action) < std::tie(b.name, b.spawn.y, b.spawn.x, b.action);
        });
        for (std::size_t i = 0; i < places.size(); ++i) {
            auto& p = places[i];
            p.named_area = p.named &&
                (!i || places[i - 1].name != p.name) && (i + 1 == places.size() || places[i + 1].name != p.name);
        }
        // The town behind the scripted world gate, as the profile pairs them.
        trigger_town = game.town_landing < 0 ? ~0u : reader.town(unsigned(game.town_landing) >> 16);
        trigger_name = game.town_landing < 0 ? "" :
            area_name(bus, unsigned(game.town_landing) >> 16, game.town_landing & 65535, game.area_text);
        // A kept service goal follows its place's town under the loaded flags (`goal_event`).
        if (const auto* p = place(goal_event); p && service() && p->town != ~0u) goal_town = p->town;
        floor_key = -1;
        // Boarding and using the wings also change story flags. Invalidate
        // the route only if the world connections themselves have changed.
        const bool changed = previous.size() != places.size() || std::any_of(previous.begin(), previous.end(), [&](const Place& old) {
            const auto* p = place(old.action);
            return !p || p->landing != old.landing || p->spawn.x != old.spawn.x || p->spawn.y != old.spawn.y ||
                p->actor.x != old.actor.x || p->actor.y != old.actor.y || p->contact_radius != old.contact_radius ||
                p->terrain_alias != old.terrain_alias;
        });
        if (changed && (world || searching_passage)) {
            if (searching_passage) via_exit = -1;
            road = {};
            searching_passage = nullptr;
        }
    }

    void choices(MapPins& pins, bool in_town) const {
        auto& menu = pins;
        menu.caption = gbarecomp::ui_text("Destinations");
        if (goal.target) menu.step = label(goal.target);
        menu.add(Close, gbarecomp::ui_text("Back"));
        auto row = [&](int action, std::string name) {
            // A service or gate is checked only in its own town.
            const bool town_row = action >= Sanctum && action <= TownGate;
            if (action == goal.target && (!town_row || goal_town == party_town()))
                name.insert(0, "✓ ");
            menu.add(action, std::move(name));
        };
        // Service rows only inside the surveyed town, for the kinds its keepers serve, so none routes
        // to another town.
        for (int action = Sanctum; in_town && action <= TownGate; ++action)
            if (action == TownGate || town.offers(Service(action - Sanctum)))
                row(action, gbarecomp::ui_text(services[action - Sanctum]));
        // Outside it the scripted gate's town is one place among the rest, by name, unless a world
        // place already names it.
        bool town_row = !trigger_name.empty() && !(in_town && party_town() == trigger_town) &&
            std::none_of(places.begin(), places.end(), [&](const auto& p) { return p.name == trigger_name; });
        for (std::size_t i = 0; i < places.size();) {
            if (town_row && trigger_name < places[i].name) {
                row(GateTown, trigger_name);
                town_row = false;
            }
            std::size_t end = i + 1;
            while (end < places.size() && places[end].name == places[i].name) ++end;
            for (std::size_t j = i; j < end; ++j) {
                auto name = places[j].name;
                if (end - i > 1) name += " " + std::to_string(j - i + 1) + "/" + std::to_string(end - i);
                row(places[j].action, std::move(name));
            }
            i = end;
        }
        if (town_row) row(GateTown, trigger_name);
    }

    static unsigned puzzle_exit(const Game& game, unsigned room, int exit = -1) {
        for (const auto& c : game.puzzles)
            if (c.room == room && (!c.passage || c.passage->onward == exit)) return c.route;
        return 0;
    }
    // The puzzle exit the live room's floor counts as reached: with hints on a route, the one its passage aims for.
    unsigned live_puzzle_exit(const Game& game, unsigned room) const {
        const bool hints = (service() || place(goal.target)) && gbarecomp::game_option_get(gbarecomp::kOptionFieldPuzzleHints, 0);
        return puzzle_exit(game, room, hints ? via_exit : -1);
    }
    // The party's town, read before its goal is placed against it (`locate`, `choices`).
    void survey(const gba::GbaBus& bus, const Game& game, int key) {
        const unsigned before = town.town();
        town.survey(key, door_history.flag_revision, [&] { return chambers(bus, game); });
        if (town.town() == before && !town_name.empty()) return;
        const int street = town.named();
        town_name = street < 0 ? "" : area_name(bus, unsigned(street) >> 16, street & 65535, game.area_text);
    }
    const ScriptedDoors& scripted_doors(const gba::GbaBus& bus, const Game& game, int key) {
        return town.scripted(key, door_history.flag_revision, [&] { return chambers(bus, game); });
    }
    // A kept service goal is judged only once its own town has been surveyed under the loaded flags.
    bool settled(bool surveyed) const {
        return !(goal.target >= Sanctum && goal.target < TownGate && goal_town != ~0u) ||
               (surveyed && town.town() == goal_town);
    }
    // A kept goal the loaded state no longer offers: a place the world does not list, or a service
    // its own town, surveyed under these flags (`surveyed`: in a field this sample), no longer serves.
    bool gone(bool surveyed) const {
        if (goal.target >= first_place) return !place(goal.target);
        return surveyed && goal.target >= Sanctum && goal.target < TownGate && goal_town != ~0u &&
               town.town() == goal_town && !town.offers(Service(goal.target - Sanctum));
    }
    // A town goal's place on the world; none for the town behind the scripted gate (`town_trigger`).
    const Place* goal_place() const {
        if (const auto* p = place(goal.target)) return p;
        if (!service() || goal_town == ~0u || goal_town == trigger_town) return nullptr;
        if (const auto* p = place(goal_event)) return p;
        for (const auto& p : places) if (p.town == goal_town) return &p;
        return nullptr;
    }
    // One chamber of the floor search (`floors`, through any walked door; a chamber is seen on discovery).
    // `walked`: in the party's room, the walking steps to each door's walk-on, by its first cell.
    void expand(ChamberReader& reader, const ChamberGraph::Step& from, const std::vector<Doorway>& doors, int landing,
                const std::map<int, int>& walked = {}) {
        // In its own town a service is searched among the town's rooms: the gate ends on the world,
        // another service in its keeper's room. From elsewhere the goal town's first room ends it.
        const bool home = service() && in_town && goal_town == party_town();
        const bool keeper = home && goal.target < TownGate;
        const auto kind = Service(goal.target - Sanctum);
        // Of this room's doors into the keeper's room, the one arriving nearest the keeper whose floor
        // walks to it (`TownServices::keeper`); of the party's own doors out, the nearest walk.
        double nearest = std::numeric_limits<double>::infinity();
        int reached_by = -1;
        ChamberGraph::edges(reader, from.key, doors, nullptr, [&](const Doorway& door, int to) {
            if (!floors.seen.insert(to).second || direct_door) return;
            const int first = from.through(unsigned(from.key) >> 16, door).first_cell;
            bool reached = to == landing;
            // From elsewhere, the town the doorway's entrance puts the party in (`TownServices::town_of`),
            // not its room's byte: one room can hold several towns' buildings.
            if (service() && !reached)
                reached = !home ? goal_town != ~0u && (to >> 16) != 2 && town.town_of(reader, to) == goal_town :
                          !keeper ? (to >> 16) == 2 : town.keeper(to, kind) != nullptr;
            if (reached) {
                // A door the walk does not reach (or did not chart) ranks last.
                const auto walk = walked.find(door.first_cell);
                const double away = keeper && to != landing ? town.distance(to, kind) : walked.empty() ? 0 :
                                    walk != walked.end() && walk->second >= 0 ? walk->second : 1e9;
                if (reached_by < 0 || away < nearest) nearest = away, reached_by = first;
            } else if (home && (town.town() != ~0u ? !town.contains(to) : town.town_of(reader, to) != goal_town)) {
                // An unsurveyed town (no service module) holds the rooms whose entrance puts the party in it.
                return;
            } else if ((to >> 16) == 2) {
                if (via_exit >= 0) return;
                const auto at = world_spawns.find(to & 65535);
                if (at != world_spawns.end()) {
                    field_starts.push_back({at->second, 60 * from.distance, first});
                    next_door = field_starts.size() == 1 ? first : -1;
                }
            } else floors.push(from, door, to);
        });
        if (reached_by >= 0) {
            next_door = reached_by;
            direct_door = true;
            field_starts.clear();
            floors.frontier.clear();
        }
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
        const auto* aim = goal_place();
        for (const auto& p : places) {
            if (unsigned(p.terrain_alias) < road.terrain_exits.size()) road.terrain_exits[p.terrain_alias] = p.landing;
            if (p.actor.x >= 0) {
                // Keep one half-step clear of other walk-ons when skirting
                // them. At the goal's entrance (a service's town place too) the search aims for contact.
                const int radius = game.icon_radius && &p != aim ? p.contact_radius + 4 : 12;
                // A scripted icon lands the party by the side it steps on from.
                road.entrance(p.actor, p.landing, radius, p.side, p.other_side, p.by_z);
                if (p.other >= 0 && p.other_side.x >= 0) road.entrance(p.actor, p.other, radius, p.other_side, p.side, p.by_z);
            } else if (unsigned(p.action - first_place) < road.terrain_exits.size())
                road.terrain_exits[p.action - first_place] = p.landing;
        }
    }
    void advance_road(gba::GbaBus& bus, const Game& game, const gbarecomp::WorldMapSource& map) {
        const auto* masks = game.foot_masks ? game.foot_masks(bus) :
            (searching_passage || !field_starts.empty()) ? world_masks.data() : bus.ewram_ptr() + 0x2c000;
        if (!masks) return;
        const WorldFootpath ground{map, masks, game.door_grid == DoorGrid::SeparateHeight, game.mask_set};
        if (road.finished) return;
        const WorldMovement movement{ground, game.sailing_sine && game.sailing_sine + 2048u <= bus.rom_size()
            ? bus.rom_ptr() + game.sailing_sine : nullptr};
        std::optional<ChamberReader> reader;
        road.advance(movement, lanes,
            [&](int key, auto visit) {
                if (const auto channel = channels.find(key); channel != channels.end()) {
                    for (const auto& o : outlets(key, channel->second.exits)) {
                        const auto at = world_spawns.find(o.key & 65535);
                        if ((o.key >> 16) == 2 && at != world_spawns.end())
                            visit(o.key, at->second, Travel::Sail, o.cost);
                    }
                    return false;
                }
                if (searching_passage && std::any_of(game.puzzles.begin(), game.puzzles.end(), [&](const auto& c) {
                    return c.room == unsigned(key >> 16) && c.passage == searching_passage;
                })) return false;
                if (!reader) reader.emplace(chambers(bus, game));
                bool drew = false;
                const auto* floor = chamber_cache.draw(*reader, drew, key >> 16, key & 65535, !road.explore,
                                                       puzzle_exit(game, key >> 16), door_history.walked_from(key));
                if (floor) ChamberGraph::edges(*reader, key, floor->doors, nullptr, [&](const Doorway&, int to) {
                    const auto spawn = world_spawns.find(to & 65535);
                    visit(to, spawn == world_spawns.end() ? Point{} : spawn->second);
                });
                return drew;
            }, [&](Point p, Point hull) {
                return game.can_board(bus, road.travel.mooring, WorldMovement::fixed(p), WorldMovement::octant(p, hull) * 0x2000);
            });
        road_busy = !road.finished;
    }
    // The goal's world trigger (a service's town place), or the scripted gate for its town or a town lacking one.
    Point road_end(const Game& game) const {
        const auto* p = goal_place();
        if (!p && service() && goal_town != trigger_town) return {};
        Point end = p ? world_trigger(*p, game.world_source()) : game.town_trigger;
        if (end.x < 0 && p && p->named_area && p->name == trigger_name) end = game.town_trigger;
        return end;
    }
    // The one start and advance of the world search: on the world, through a pass, from a
    // channel and from a floor's exits. Each caller says when its search is stale. Outdoors
    // the caller knows the end; indoors the road atlas is recreated first and the search
    // aims at the goal. Returns whether a search runs (or has finished) this sample.
    bool ensure_road(gba::GbaBus& bus, const Game& game, bool restart, std::vector<WorldSearch::Start> starts,
                     WorldTravel state, std::optional<Point> end = std::nullopt) {
        if (restart) {
            if (!end && !load_road_atlas(bus, game)) return false;
            const Point to = end ? *end : road_end(game);
            if (to.x < 0) return false;
            start_road(game, std::move(starts), to, state);
            road_flags = door_history.flag_revision;
        }
        if (road.side) advance_road(bus, game, game.world_source());
        return road.side;
    }
    void start_road(const Game& game, std::vector<WorldSearch::Start> starts, Point end, WorldTravel state) {
        lanes = {};
        // An authored approach (`WorldEntrance`, where the ground masks break the walk) that ends at the
        // goal or starts beside it, both ways: the goal's own (it ends at its trigger), or one from the goal's
        // town (Age's temple road leaves from beside the Daila icon). A short link joins its tip to the goal.
        for (const auto& e : game.entrances) {
            if (e.approach.empty()) continue;
            for (const Point tip : {e.approach.back(), e.approach.front()}) {
                if (std::abs(tip.x - end.x) + std::abs(tip.y - end.y) > 64) continue;
                lanes.add(e.approach);
                lanes.add(std::array{tip, end});
                break;
            }
        }
        if (!lanes.lanes.empty()) lanes.lead_to(end);
        std::vector<WorldSearch::Channel> shortcuts;
        for (const auto& p : places) {
            const auto room = channels.find(p.landing);
            if (room == channels.end()) continue;
            const Point entrance = world_trigger(p, game.world_source());
            if (entrance.x < 0) continue;
            for (const auto& o : outlets(p.landing, room->second.exits)) {
                const auto at = world_spawns.find(o.key & 65535);
                if ((o.key >> 16) == 2 && at != world_spawns.end() &&
                    WorldSearch::distance_to(entrance, at->second) > 120)
                    shortcuts.push_back({entrance, at->second, o.cost});
            }
        }
        road.start(game.world_source(), std::move(starts), end, state, std::move(shortcuts));
        if (const auto* aim = goal_place()) road.goal_landing = aim->landing;
        for (const auto& [key, room] : channels) road.ship_passages.insert(key);
        road_entrances(game);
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
    void passage_direction(gba::GbaBus& bus, const Game& game, const PuzzlePassage& passage, const TravelState& travel) {
        const auto back = world_spawns.find(passage.back & 65535);
        const auto onward = world_spawns.find(passage.onward & 65535);
        if (back == world_spawns.end() || onward == world_spawns.end()) return;
        const auto state = travel.as(Travel::Walk);
        const bool restart = searching_passage != &passage || !road.side || !road.same_equipment(state);
        if (restart) {
            via_exit = -1;
            searching_passage = &passage; // the search skips this passage's own rooms
        }
        // Claim the passage only once its road starts, so a failed load retries next time.
        if ((restart || via_exit < 0) &&
            !ensure_road(bus, game, restart, {{back->second, 0, passage.back}, {onward->second, 0, passage.onward}}, state) &&
            restart) {
            searching_passage = nullptr;
            return;
        }
        if (road.start_door >= 0 && road.start_door != via_exit) {
            via_exit = road.start_door;
            floor_key = -1;
        }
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
    // The walk on this floor drawn: Stuck when the party is on the goal's floor and no walk reaches it.
    static Progress::State walk_state(const FloorWalk& walk) {
        return walk.walk.empty() && !walk.off_floor ? Progress::Stuck : Progress::Walk;
    }

    static Progress doorway_step(int first_cell, const std::vector<Doorway>& doors, const std::string& name, MapPins& pins,
                                 const Chamber& chamber, const MapImage& image, DoorGrid layout, Point party, int height,
                                 bool puzzle = false) {
        pins.caption.clear();
        const auto door = std::find_if(doors.begin(), doors.end(), [=](auto& d) { return d.first_cell == first_cell; });
        if (door == doors.end()) return {Progress::Explore, name};
        const auto index = door - doors.begin();
        pins.markers[4 * index + 2] |= MapPins::Guide | MapPins::GuidedExit;
        pins.labels[index] = gbarecomp::ui_text(puzzle ? "Puzzle doorway" : "Next doorway");
        return {walk_state(draw_walk(chamber, image, layout, party, height, {.door_cell = first_cell}, doors, door->pin, pins)), name};
    }

    // The last walk of a town service, in the keeper's room: to the keeper's stop. `party`: raw x/z on
    // live `height`. Stuck when the party is on the sampled floor and no walk reaches the stop.
    static Progress service_walk(int service, const Keeper& keeper, DoorGrid layout, Point party, int height,
                                 const Chamber& chamber, const MapImage& floor, const std::vector<Doorway>& doors,
                                 MapPins& pins) {
        const bool sideways = keeper.facing % 2 == 0; // the keeper faces east or west
        const bool arrived = Arrival::at_service({party.x, party.y - height}, keeper.stop, sideways);
        pins.caption.clear();
        if (arrived) {
            // The party talks facing the keeper: against the keeper's own facing.
            constexpr const char* face[] = {"Face left", "Face up", "Face right", "Face down"};
            pins.caption = gbarecomp::ui_text(face[keeper.facing]);
            pins.caption += " (A)";
        }
        const auto walk = draw_walk(chamber, floor, layout, party, height, {.at = keeper.stop, .projected = true},
                                    doors, chamber.chart_point(keeper.stop, floor), pins);
        return {arrived ? Progress::Arrived : walk_state(walk), gbarecomp::ui_text(services[service - Sanctum])};
    }

    // The party's floor in a dungeon with no Destinations goal: a dungeon goal, its picker, or the pickers.
    // `party`: raw x/z on live `height`.
    void dungeon(gba::GbaBus& bus, const Game& game, int key, const std::vector<Doorway>& doors,
                 const DoorTrail& trail, MapPins& pins, const std::vector<ChartChest>& chests,
                 const MapImage& image, const ChestCatalog& catalog, const std::string& current_area,
                 const Chamber& chamber, Point party, int height) {
        const unsigned room = unsigned(key) >> 16;
        const auto kind = search.kind;
        const int here = settle(room, doors, trail, catalog.chests_only);
        // While comparing destinations, keep searching beyond the active goal.
        const bool picking = choosing();
        const int number = picking ? 0 : goal.dest.number;
        const auto& selected = goal.dest;
        if (reached != here) reached = 0;
        Progress progress;
        auto& caption = pins.caption;
        caption.clear();
        if (here && reached) progress = {Progress::Reached, junction(here)};
        else if (here) caption = junction(here);
        if (empty_key != key) empty = 0;
        else if (empty && inputs_of(key, doors, trail, chests, catalog) != empty_inputs) empty = 0;
        if (!picking && !number) {
            for (std::size_t i = 0; i < std::size(pickers); ++i)
                if (!doors.empty() || (pickers[i].kind == RouteKind::Chest && !chests.empty())) progress.offered |= 1u << i;
            present(progress, pins);
            return;
        }

        const bool contents = kind == RouteKind::Chest && gbarecomp::game_option_get(treasure_tracker::kContentsKey, 0) != 0;
        if (kind == RouteKind::Chest && number) {
            for (std::size_t i = 0; i < chests.size(); ++i) {
                if (chests[i].number != number) continue;
                if (search.show_contents != contents) search.live_key = -1;
                search.show_contents = contents;
                recheck = false;
                // A walk on the party's floor replaces the straight bearing; a chest the party is off the floor of keeps it.
                const auto walk = draw_walk(chamber, image, game.door_grid, party, height,
                                            {.at = chests[i].at, .height = chests[i].height}, doors, chests[i].pin, pins);
                pins.markers[4 * (doors.size() + i) + 2] |= MapPins::Guide | (walk.off_floor ? MapPins::ChestBearing : 0);
                present({walk_state(walk), destination_name(number, pin_ordinal(i, chests.size()))}, pins);
                return;
            }
        }
        search.find(bus, game, key, doors, trail, chests, image, catalog, here, contents, number, picking);
        auto& routes = search.routes;
        auto& names = search.names;
        auto& chambers = search.chambers;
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
        if (picking) {
            const auto* menu = &pickers[int(kind)];
            // A reached junction stays named and checked while a picker is open.
            if (progress.state == Progress::Reached) mark(progress, pins);
            if (selected.number) pins.step = destination_name(selected.number, selected.ordinal);
            pins.add(Close, gbarecomp::ui_text("Back"));
            caption = gbarecomp::ui_text(!selected.number ? menu->title :
                                         kind == RouteKind::Chest ? "Change chest" : "Change exit");
            pins.chambers = chambers;
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto& dest = routes.choices[i];
                const int action = kind == RouteKind::Chest ? companion_treasure::key(dest.number) : Unexplored - dest.number;
                if (dest.picture >= 0) {
                    pins.add(action, names[i]);
                    int flags = dest.number == selected.number ? CompanionMapSnapshot::Current : 0;
                    if (kind == RouteKind::Chest) flags |= CompanionMapSnapshot::Chest;
                    // Rewards by number; exits by letter, a lone one as the first.
                    const int tag = kind == RouteKind::Chest ? std::max(1, dest.ordinal) :
                                    dest.ordinal ? MapPins::letter(dest.ordinal - 1) : 1;
                    pins.chamber_pins.insert(pins.chamber_pins.end(),
                        {dest.picture, dest.picture_pin.x, dest.picture_pin.y, tag, flags});
                } else {
                    pins.add(action, names[i] + "\n" +
                                  gbarecomp::ui_text("Doorways left") + " " + std::to_string(dest.distance));
                }
            }
            if (names.empty()) caption = gbarecomp::ui_text(routes.searching() ? menu->finding : menu->empty);
            if (names.empty() && !routes.searching() && !selected.number) {
                // Nothing to choose: leave the page and offer the empty line instead of the button.
                empty |= 1u << (menu - pickers);
                empty_key = key;
                empty_inputs = inputs_of(key, doors, trail, chests, catalog);
                picker = 0;
                // The ordinary actions in this same sample, not the picker's Back.
                pins.actions.clear();
                pins.action_labels.clear();
                dungeon(bus, game, key, doors, trail, pins, chests, image, catalog, current_area, chamber, party, height);
            }
            return;
        }
        for (const auto& dest : routes.choices) {
            if (dest.number != number) continue;
            progress = {Progress::Walk, destination_name(number, dest.ordinal)};
            caption = gbarecomp::ui_text("Doorways left") + std::string(" ") + std::to_string(dest.distance);
            recheck = false;
            for (std::size_t i = 0; i < doors.size(); ++i) {
                if (dest.first_door != Threshold{room, doors[i].route, doors[i].first_cell}) continue;
                pins.markers[4 * i + 2] |= MapPins::Guide;
                if (kind != RouteKind::Junction) pins.markers[4 * i + 2] |= MapPins::GuidedExit;
                pins.labels[i] = gbarecomp::ui_text(kind == RouteKind::Doorway && dest.distance == 1 ? "Cross doorway" : "Next doorway");
                progress.state = walk_state(draw_walk(chamber, image, game.door_grid, party, height,
                                                  {.door_cell = doors[i].first_cell}, doors, doors[i].pin, pins));
                break;
            }
            present(progress, pins);
            return;
        }
        // A goal kept across a load that the finished search from the loaded room does not find ends.
        if (recheck && !routes.searching()) {
            reset_dungeon();
            dungeon(bus, game, key, doors, trail, pins, chests, image, catalog, current_area, chamber, party, height);
            return;
        }
        present({routes.searching() ? Progress::FindingFloors : Progress::NoCrossedRoute,
                 destination_name(number, selected.ordinal)}, pins);
    }

    Progress guide_channel(gba::GbaBus& bus, const Game& game, int key, Point party, const TravelState& travel,
                           const Chamber& chamber, const MapImage& image, MapPins& pins) {
        const auto& room = channels.at(key);
        const auto local = room.floor.cells.empty() ? std::vector<SeaExit>{} :
            game.sea_passage->routes(bus, room.floor, party, true);
        const auto choices = outlets(key, local);
        const auto* aim = place(goal.target);
        if (aim && std::any_of(choices.begin(), choices.end(), [&](auto o) { return o.key == aim->landing; }))
            via_exit = aim->landing;
        auto onward = [&] {
            return std::find_if(choices.begin(), choices.end(), [&](auto o) { return o.key == via_exit; });
        };
        if (choices.size() == 1) via_exit = choices.front().key;
        if (onward() == choices.end() && !choices.empty()) {
            const bool same_outlets = road.starts.size() == choices.size() &&
                std::equal(choices.begin(), choices.end(), road.starts.begin(), [](const auto& o, const auto& start) {
                    return o.key == start.door;
                });
            const bool restart = floor_key != key || !same_outlets || !road.side;
            if (restart) floor_key = key;
            std::vector<WorldSearch::Start> starts;
            for (auto o : choices) {
                const auto at = world_spawns.find(o.key & 65535);
                if ((o.key >> 16) == 2 && at != world_spawns.end())
                    starts.push_back({at->second, o.cost, o.key});
            }
            if (ensure_road(bus, game, restart, std::move(starts), travel.as(Travel::Sail))) via_exit = road.start_door;
        }
        const auto it = onward();
        if (it != choices.end()) {
            const auto& step = *it->first;
            pins.caption = tracker_text::route(step.cue);
            append_walk_point(pins.walk, chamber.chart_point(party, image));
            for (auto pt : step.path) append_walk_point(pins.walk, chamber.chart_point(pt, image));
            auto aim = std::find_if(step.path.begin(), step.path.end(), [&](Point at) {
                return std::hypot(party.x - at.x, party.y - at.y) > 14;
            });
            if (step.helm.x >= 0) bearing(party, step.helm, pins);
            else if (aim != step.path.end()) bearing(party, *aim, pins);
            return {Progress::Walk, label(goal.target)};
        }
        return {road.side && !road.finished ? Progress::FindingRoad : Progress::Explore, label(goal.target)};
    }

    void field(gba::GbaBus& bus, const Game& game, int key, unsigned field, unsigned slot, unsigned actor,
               const Chamber& chamber, const MapImage& image, const std::vector<Doorway>& doors,
               const std::string& area, const TravelState& travel, MapPins& pins) {
        chart_channels(bus, game, key);
        const auto* p = place(goal.target);
        locate(game, key, false, area);
        Progress progress;

        if ((p || whole_town()) && arrived) {
            progress = {Progress::Arrived, p && (p->landing == key || p->name == area) ? area : label(goal.target)};
        } else if ((p || service()) && channels.contains(key) && travel.aboard) {
            progress = guide_channel(bus, game, key, actor_position(bus, actor, false), travel, chamber, image, pins);
        } else if (const Keeper* keeper = service() && goal.target < TownGate && in_town &&
                       goal_town == town.town() ? town.keeper(key, Service(goal.target - Sanctum)) : nullptr;
                   keeper && [&] {
                       // In the keeper's room the walk ends at the keeper, unless no walk reaches it
                       // (another building of a shared room): then the doors lead there.
                       MapPins walk = pins;
                       const Point at = actor_position(bus, actor, false);
                       auto shown = service_walk(goal.target, *keeper, game.door_grid, at,
                                                 at.y - actor_position(bus, actor, true).y, chamber, image, doors, walk);
                       if (shown.state == Progress::Stuck) return false;
                       pins = std::move(walk);
                       progress = std::move(shown);
                       return true;
                   }()) {
            // The walk to the keeper is drawn.
        } else {
            const unsigned room = unsigned(key) >> 16;
            const auto crossing = std::find_if(game.puzzles.begin(), game.puzzles.end(),
                [&](const auto& c) { return c.room == room && c.hint; });
            const bool hints = (service() || p) && gbarecomp::game_option_get(gbarecomp::kOptionFieldPuzzleHints, 0);
            if ((service() || p) && crossing != game.puzzles.end() && ram_block(actor, 0x14, 4)) {
                const auto& passage = *crossing->passage;
                const bool local_goal = p && std::any_of(game.puzzles.begin(), game.puzzles.end(),
                    [&](const auto& c) { return c.room == unsigned(p->landing >> 16) && c.passage == &passage; });
                if (!local_goal && (via_exit < 0 || searching_passage == &passage))
                    passage_direction(bus, game, passage, travel);
                if (hints && !local_goal && via_exit == passage.onward) {
                    const FieldPuzzle state{bus, field, key & 65535, actor_position(bus, actor, false),
                        std::int16_t(bus.read16(actor + 14)), game.door_grid, doors, chamber};
                    const auto hint = crossing->hint(state);
                    if (hint.action) {
                        pins.caption = gbarecomp::ui_text(hint.action);
                        for (auto pt : hint.walk) append_walk_point(pins.walk, chamber.chart_point(pt, image));
                        append_walk_point(pins.walk, chamber.chart_point(hint.landmark, image));
                        present({Progress::Walk, label(goal.target)}, pins);
                        return;
                    }
                }
            }
            // The doorways the party's floor reaches and this route's puzzle exit (the sample's flags);
            // walked exits the floor misses are not counted, nor any doorway without a floor grid.
            std::vector<Doorway> reachable;
            if (floor_planes(chamber, game.door_grid).grid)
                for (const auto& d : doors)
                    if (d.puzzle || (!d.unreached && !d.walked)) reachable.push_back(d);
            const Point at = actor_position(bus, actor, false);
            std::vector<std::pair<unsigned, int>> exits;
            for (const auto& door : reachable) exits.emplace_back(door.route, door.first_cell);
            // The gate's nearest exit changes as the party walks (Daila): rank again on each new tile.
            const bool gate = goal.target == TownGate && in_town && goal_town == party_town();
            const Point tile{at.x / 16, at.y / 16};
            const bool restart = floor_key != key || exits != live_exits ||
                                 (gate && (tile.x != gate_tile.x || tile.y != gate_tile.y));
            if ((service() || p) && (restart || floors.searching())) {
                auto reader = chambers(bus, game);
                const int landing = via_exit >= 0 ? via_exit : p ? p->landing : -1;
                if (restart) {
                    if (!searching_passage) road = {};
                    field_starts.clear();
                    floor_key = key;
                    live_exits = std::move(exits);
                    gate_tile = tile;
                    floors.clear();
                    floors.seen = {key};
                    next_door = -1;
                    direct_door = false;
                    // The gate: of the party's ways onto the world, the shortest walk from it.
                    std::map<int, int> walked;
                    ChamberReader::FloorWalks walks{at};
                    if (gate && reader.floor(room, key & 65535, walks))
                        for (std::size_t i = 0; i < walks.doors.size(); ++i)
                            walked[walks.doors[i].first_cell] = walks.steps[i];
                    expand(reader, {key, 0, {}, {}}, reachable, landing, walked);
                } else {
                    // Cached chambers cost no draw; stop after the first one drawn.
                    floors.advance([&](const ChamberGraph::Step& step, bool& drew) {
                        return chamber_cache.draw(reader, drew, step.key >> 16, step.key & 65535, !explore_floor,
                            puzzle_exit(game, step.key >> 16, hints ? via_exit : -1), door_history.walked_from(step.key));
                    }, [&](const ChamberGraph::Step& step, const ChamberPreview& remote) {
                        expand(reader, step, remote.doors, landing);
                    });
                }
            }
            // Once the floor search has found its exits, compare their
            // onward journeys on the same frontier as an outdoor selection.
            // A sole exit already determines the next doorway.
            if (!searching_passage && !floors.searching() && field_starts.size() > 1 && !direct_door) {
                const auto state = travel.as(Travel::Walk);
                if (ensure_road(bus, game, !road.side || !road.same_equipment(state), field_starts, state))
                    next_door = road.start_door;
            }
            const bool puzzle = std::any_of(reachable.begin(), reachable.end(), [&](const auto& d) {
                return d.first_cell == next_door && d.puzzle;
            });
            progress = doorway_step(service() || p ? next_door : -1, doors, label(goal.target), pins, chamber, image,
                                    game.door_grid, at, at.y - actor_position(bus, actor, true).y, puzzle);
            // No next door yet: the floor or world search still runs, else this floor is to explore.
            if (next_door < 0 && (service() || p) && (floors.searching() || (road.side && !road.finished)))
                progress.state = Progress::FindingFloors;
        }
        present(progress, pins);
    }

    // The caption line draws the bearing as a mark: eighths of a turn clockwise from east.
    static void bearing(Point party, Point toward, MapPins& pins) {
        pins.bearing = WorldMovement::octant(party, toward);
    }

    void world(gba::GbaBus& bus, const Game& game, Point fixed, int heading, const TravelState& travel, MapPins& pins) {
        chart_channels(bus, game);
        const Point party{fixed.x >> 16, fixed.y >> 16};
        const bool sailing = heading >= 0;
        auto& map = game.world_source();
        const int extent = map.side_tiles() * 16;
        if (party.x < 0 || party.y < 0 || party.x >= extent || party.y >= extent) return;
        locate(game, -1, true);
        const auto* selected = goal_place();
        // The gate service ends where the world begins, on the crossing from its town.
        const bool gate_reached = goal.target == TownGate && gate_crossed;
        // A pin always carries its place's own action (a tap there chooses the place); the goal's pin is
        // highlighted and named for the goal (`goal_pin`: a service or the gate town pinned at its place).
        auto pin = [&](Point at, int action, bool goal_pin = false) {
            const Point pos = game.project(at.x, at.y);
            if (pos.x < 0 || pos.x >= game.width || pos.y < 0 || pos.y >= game.height) return;
            const bool guided = (goal_pin || action == goal.target) && !sailing;
            const int kind = MapPins::WorldEntrancePin | (guided ? MapPins::Guide | MapPins::GuidedExit : 0);
            pins.markers.insert(pins.markers.end(), {pos.x, pos.y, kind, action});
            pins.labels.push_back(label(goal_pin ? goal.target : action));
        };
        // The chart shows nearby entrances and the selected place.
        auto nearby = [&](Point at) {
            return std::abs(at.x - party.x) <= 320 && std::abs(at.y - party.y) <= 320;
        };
        const bool need_ground = goal.target || std::any_of(places.begin(), places.end(), [&](const auto& p) {
            return p.trigger.x < 0 && nearby(p.spawn);
        });
        const bool terrain = need_ground && map.update(bus.ewram_ptr(), 0x40000, bus.iwram_ptr(), 0x8000, bus.rom_ptr(), bus.rom_size());
        if (terrain)
            for (auto& p : places) if (p.trigger.x < 0) p.trigger = world_trigger(p, map);
        // A named town with a scripted approach may lack a walk-on cell.
        // Its existing town gate serves both the place and its services.
        const bool town_goal = (!selected && service() && !gate_reached && goal_town == trigger_town) ||
            (selected && selected->trigger.x < 0 && selected->named_area && selected->name == trigger_name);
        // The gate pin stands for the town's own place when it has one (as the picker does), else for TownGate;
        // a town place with a walk-on cell is pinned there below.
        const auto town_place = std::find_if(places.begin(), places.end(), [&](const auto& p) { return p.name == trigger_name; });
        const bool own_pin = town_place != places.end() && town_place->trigger.x >= 0;
        if (town_goal || (nearby(game.town_trigger) && !own_pin))
            pin(game.town_trigger, town_place != places.end() ? town_place->action : int(GateTown), town_goal);
        // A service in a town with a place of its own is pinned there.
        for (const auto& p : places) {
            if (p.trigger.x >= 0 && (nearby(p.trigger) || goal.target == p.action || &p == selected))
                pin(p.trigger, p.action, &p == selected);
        }
        // Letter the entrances in place order, which stays put as pins come and go.
        auto rank = [&](int action) {
            const bool town = action >= Sanctum && action <= GateTown;
            for (std::size_t i = 0; i < places.size(); ++i)
                // The gate pin keeps its town place's rank; the chosen place only when it is that town's.
                if (town ? (selected && selected->name == trigger_name ? &places[i] == selected : places[i].name == trigger_name) :
                           places[i].action == action) return int(i);
            return int(places.size());
        };
        std::vector<std::size_t> order(pins.labels.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return rank(pins.markers[4 * a + 3]) < rank(pins.markers[4 * b + 3]);
        });
        MapPins sorted;
        for (auto i : order) {
            sorted.markers.insert(sorted.markers.end(), pins.markers.begin() + 4 * i, pins.markers.begin() + 4 * i + 4);
            sorted.labels.push_back(std::move(pins.labels[i]));
        }
        pins.markers = std::move(sorted.markers);
        pins.labels = std::move(sorted.labels);
        if (!goal.target) { present({}, pins); return; }
        if (gate_reached) {
            present({Progress::Arrived, label(goal.target)}, pins);
            return;
        }
        const Point end = town_goal ? game.town_trigger : selected ? selected->trigger : Point{};
        Point toward;
        // A route bearing follows the leg segment the party is on (`path_origin` to `along`), so drift off
        // the line does not turn it; a single place (hull, shore, gate, end) is aimed at from the party.
        Point path_origin = party, along{-1, -1};
        // The hint beside the chart: one line for each cue.
        auto cue_line = [&](const char* line) {
            if (!pins.caption.empty()) pins.caption += "\n";
            pins.caption += gbarecomp::ui_text(line);
        };
        auto add = [&](Point at) {
            if (toward.x < 0 && std::max(std::abs(at.x - party.x), std::abs(at.y - party.y)) > 5) toward = at;
            append_walk_point(pins.walk, game.project(at.x, at.y));
        };
        const int helm_mode = travel.helm;
        if (terrain && end.x >= 0 && (!sailing || ((helm_mode == 7 || helm_mode == 8) &&
            game.sailing_sine && game.sailing_sine + 2048u <= bus.rom_size()))) {
            const Travel mode = !sailing ? Travel::Walk : helm_mode == 8 ? Travel::Fly : Travel::Sail;
            const auto state = travel.as(mode);
            // A search that found nothing stands while nothing it depended on changes.
            const bool failed = road.finished && road.legs.empty();
            const bool kept = road.follow(map, state, party, end) &&
                (!failed || road_flags == door_history.flag_revision);
            const bool searching_before = road.side && !road.finished;
            ensure_road(bus, game, !kept, {{party}}, state, end);
            // A search spanning samples finished against the PP it started with: check it now.
            if (state.wings && searching_before && road.finished && !road.legs.empty() && !road.follow(map, state, party, end))
                ensure_road(bus, game, true, {{party}}, state, end);
            if (!road.legs.empty()) {
                const auto& leg = road.legs.front();
                const auto* next = road.legs.size() > 1 ? &road.legs[1] : nullptr;
                const bool board = mode == Travel::Walk && next;
                approach = !next ? Passage{road.through, road.leave_at, road.explore} : Passage{};
                add(party);
                // The leg keeps the point nearest the party, which may lie just behind it;
                // draw and aim from the first point the party has not yet passed.
                const auto& path = leg.path;
                std::size_t ahead = 0;
                for (std::size_t i = 1; i < path.size(); ++i)
                    if (std::hypot(party.x - path[i].x, party.y - path[i].y) <
                        std::hypot(party.x - path[ahead].x, party.y - path[ahead].y)) ahead = i;
                // Past it when beyond it along the segment out of it or the one into it.
                auto beyond = [&](std::size_t a, std::size_t b) {
                    return (party.x - path[ahead].x) * (path[b].x - path[a].x) + (party.y - path[ahead].y) * (path[b].y - path[a].y) > 0;
                };
                const bool passed = !path.empty() && ((ahead + 1 < path.size() && beyond(ahead, ahead + 1)) ||
                    (ahead > 0 && beyond(ahead - 1, ahead)));
                if (passed && ahead + 1 < path.size()) ++ahead;
                // Bear along the segment the party is on (from the party at the leg's start). A step
                // within half a route cell (the party to its cell centre, a repeated point) gives way to
                // the next. The leg's last point, once ahead, is aimed at from the party.
                if (ahead < path.size()) {
                    auto half_cell = [](Point a, Point b) { return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)) <= 4; };
                    std::size_t to = ahead;
                    Point from = to ? path[to - 1] : party;
                    if (half_cell(from, path[to]) && to + 1 < path.size()) from = path[to++];
                    if (to + 1 == path.size()) from = party;
                    if (!half_cell(from, path[to])) path_origin = from, toward = along = path[to];
                }
                for (std::size_t i = ahead; i < path.size(); ++i) add(path[i]);
                if (board) {
                    // While walking, the ring belongs to the mooring; the
                    // destination stays selected for the sea and inland legs.
                    for (std::size_t i = 2; i < pins.markers.size(); i += 4)
                        pins.markers[i] &= ~(MapPins::Guide | MapPins::GuidedExit);
                    const Point saved = state.mooring;
                    const unsigned actor = party_actor(bus, game, bus.read32(game.field_slot), travel.aboard);
                    const bool ready = ram_block(actor, 0x14, 4) &&
                        game.can_board(bus, saved, fixed, bus.read16(actor + 6));
                    const Point hull{saved.x >> 16, saved.y >> 16};
                    const bool turn = !ready && game.can_board(bus, saved, fixed, WorldMovement::octant(party, hull) * 0x2000);
                    add(hull);
                    if (ready || turn || toward.x < 0) toward = hull;
                    cue_line(ready ? "Press A to board" : turn ? "Face the ship" : "Walk to the ship");
                }
                std::size_t join = 0; // the next leg's point the landing walks to
                if (sailing && next) {
                    const Point stop = leg.path.back();
                    const bool at_stop = Arrival::reached(mode, party, stop);
                    const char* cue;
                    if (mode == Travel::Fly) {
                        cue = at_stop ? "Release B to touch down" : "Hold B and follow the flight path";
                    } else if (next->mode == Travel::Fly) {
                        cue = at_stop ? "Hold B to take off" : "Sail to the takeoff point";
                    } else {
                        const WorldFootpath ground{map, game.foot_masks(bus), true, game.mask_set};
                        const WorldMovement ship{ground, bus.rom_ptr() + game.sailing_sine};
                        const Point actual = ship.landing(fixed, heading);
                        const bool ready = next->can_join_on_foot(ship, actual, &join);
                        const bool turn = !ready && next->can_join_on_foot(ship, ship.landing(fixed, leg.landing_angle), &join);
                        if (ready || turn) {
                            toward = ready ? actual : ship.ahead(fixed, leg.landing_angle, 24);
                            pins.walk.clear();
                            add(party);
                            add(toward);
                        } else add(next->path.front());
                        cue = ready ? "Press A to land" : turn ? "Face the marked shore" : "Sail to the marked shore";
                    }
                    if (toward.x < 0) toward = stop;
                    cue_line(cue);
                }
                // The line runs on through the later legs to the goal; the cues, bearing and end dot stay with this leg.
                if (next && !pins.walk.empty()) pins.stop = int(pins.walk.size() / 2) - 1;
                for (std::size_t l = 1; l < road.legs.size(); ++l)
                    for (std::size_t i = l == 1 ? join : 0; i < road.legs[l].path.size(); ++i)
                        append_walk_point(pins.walk, game.project(road.legs[l].path[i].x, road.legs[l].path[i].y));
                if (sailing && !next && road.through < 0)
                    cue_line("Sail into the marked entrance");
                if (!next && road.through >= 0) {
                    const auto via = std::find_if(places.begin(), places.end(), [&](const auto& p) {
                        return p.landing == road.through || (p.other >= 0 && p.other == road.through);
                    });
                    if (via != places.end()) {
                        if (!pins.has_action(via->action)) pin(via->trigger, via->action);
                        std::string entrance = via->name;
                        for (std::size_t i = 0; i < pins.labels.size(); ++i) {
                            auto& kind = pins.markers[4 * i + 2];
                            kind &= ~(MapPins::Guide | MapPins::GuidedExit);
                            if (pins.markers[4 * i + 3] != via->action) continue;
                            kind |= MapPins::Guide | MapPins::GuidedExit;
                            if (!via->named)
                                entrance = MapPins::tag_text(MapPins::letter(i));
                        }
                        cue_line(road.explore ? "Explore" : "Via");
                        pins.caption += " " + entrance;
                        const Point gate = sailing ? leg.path.back() : via->trigger;
                        add(gate);
                        if (toward.x < 0) toward = gate;
                    }
                }
            }
        }
        // A re-search (the party left the line or landed) keeps the last line and bearing for this
        // goal while the party stays near where they were drawn, instead of blanking the chart.
        const bool searching = road.side && !road.finished;
        bool held = false;
        if (!pins.walk.empty()) {
            last_walk = pins.walk;
            last_walk_target = goal.target;
            last_walk_party = party;
            last_walk_range = travel.range;
            last_walk_flies = std::any_of(road.legs.begin(), road.legs.end(), [](const auto& l) { return l.mode == Travel::Fly; });
            last_walk_stop = pins.stop;
        } else if (searching && last_walk_target == goal.target && !last_walk.empty() &&
                   std::max(std::abs(party.x - last_walk_party.x), std::abs(party.y - last_walk_party.y)) <= 48 &&
                   // Airborne, or with PP spent since, the PP left may no longer carry its flight.
                   !(travel.aboard && travel.helm == 8) && !(last_walk_flies && travel.range < last_walk_range)) {
            pins.walk = last_walk;
            pins.stop = last_walk_stop;
            pins.bearing = last_bearing;
            held = true;
            // A held walk to the ship keeps its stop dot: the ring belongs to the mooring, as when drawn.
            if (!sailing && pins.stop >= 0)
                for (std::size_t i = 2; i < pins.markers.size(); i += 4)
                    pins.markers[i] &= ~(MapPins::Guide | MapPins::GuidedExit);
        }
        if (pins.walk.empty() && !held) {
            using P = Progress;
            present({!terrain ? P::NoChart : searching ? P::FindingRoad : sailing ? P::NoLanding : P::NoRoute,
                     label(goal.target)}, pins);
            return;
        }
        if (!held) {
            if (toward.x < 0) toward = end;
            bearing(toward.x == along.x && toward.y == along.y ? path_origin : party, toward, pins);
            last_bearing = pins.bearing;
        }
        present({Progress::Walk, label(goal.target)}, pins);
    }
};
} // namespace gsr::companion_map
