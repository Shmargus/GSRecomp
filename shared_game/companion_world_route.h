// One frontier and predecessor chain from either the walking party or the
// live helm. A change of movement mode is an edge in the same journey.
#pragma once
#include "companion_world_sailing.h"
#include "companion_town_map.h"
#include <chrono>
#include <deque>
#include <queue>
#include <unordered_map>

namespace gsr::companion_map {
struct WorldTravel {
    Travel mode = Travel::Walk;
    Point mooring; // saved 16.16 position while ashore
    bool wings = false;
    int range = 0; // world units of flight the party's PP lasts (`TravelState::range`)
};

// The one arrival rule for each way of travel, in world units. A walk ends within
// a route cell and a half of its walk-on cell; the ship or the wings stop at a
// takeoff or touchdown point within a hull's turn. A guided party keeps its
// route while it stays this near the line. A town keeper's stop is two tiles in
// front of it; the party stands within a few pixels of it along the keeper's facing.
struct Arrival {
    static bool reached(Travel mode, Point party, Point at) {
        return mode == Travel::Walk ? std::abs(party.x - at.x) + std::abs(party.y - at.y) <= 12 :
            std::hypot(party.x - at.x, party.y - at.y) <= 7;
    }
    static int on_route(Travel mode) { return mode == Travel::Walk ? 12 : 20; }
    // `sideways`: the keeper faces east or west. Read stops lie within 6 px of the authored ones
    // along the facing and 2 across (T7).
    static bool at_service(Point party, Point at, bool sideways) {
        return std::abs(party.x - at.x) <= (sideways ? 6 : 7) && std::abs(party.y - at.y) <= (sideways ? 7 : 6);
    }
};

struct WorldSearch {
    struct Node { int cell, distance, estimate; };
    struct Nearer {
        bool operator()(Node a, Node b) const {
            return a.estimate == b.estimate ? a.distance < b.distance : a.estimate > b.estimate;
        }
    };
    // Negative nodes are complements of indoor room/door keys. In the
    // world, each movement mode occupies its own plane of grid cells.
    // `range`: flight left on that chain. One PP budget for the whole route: a landing does not
    // restore it (a later take-off has at least that much). Pruned by distance only.
    struct Back { int cell, distance, transition, range; };
    struct Leg {
        Travel mode;
        std::vector<Point> path;
        int landing_angle = -1;

        // Turning moves the bow. Accept a jump along the same bank when
        // Felix can walk from the actual landing to this leg; `joined`, if given, gets the point he walks to.
        bool can_join_on_foot(const WorldMovement& movement, Point land, std::size_t* joined = nullptr) const {
            if (land.x < 0 || std::hypot(land.x - path.front().x, land.y - path.front().y) > 48) return false;
            const auto at = std::find_if(path.begin(), path.end(), [&](Point p) {
                return std::max(std::abs(p.x - land.x), std::abs(p.y - land.y)) <= 32 && movement.walk_line(land, p);
            });
            if (at == path.end()) return false;
            if (joined) *joined = std::size_t(at - path.begin());
            return true;
        }
    };
    std::priority_queue<Node, std::vector<Node>, Nearer> frontier;
    std::unordered_map<int, Back> visited;
    std::unordered_multimap<int, int> entrances;
    std::array<int, 256> terrain_exits{};
    std::set<int> ship_passages;
    std::deque<Leg> legs;
    int through = -1, leave_at = -1, start_door = -1;
    struct Start { Point at; int cost = 0, door = -1; };
    std::vector<Start> starts;
    Point end;
    struct Channel { Point entrance, outlet; int cost; };
    std::vector<Channel> channels;
    int goal_landing = -1;
    WorldTravel travel;
    WorldMovement::OpenSea sea;
    bool finished = false, explore = false;
    int side = 0;
    // A route cell in hand for `follow`; a touch-down sinks 48 frames before the hull can sail on.
    static constexpr int kept_slack = 8, descent = 96;
    std::uint32_t generation = 0;
    // Nodes an exhausted search visited: its failure holds while the party stays on them.
    std::vector<bool> reached;

    int cell_at(Point p) const { return p.y / 8 * side + p.x / 8; }
    bool contains(Point p) const {
        return p.x >= 0 && p.y >= 0 && p.x < side * 8 && p.y < side * 8;
    }
    int node(Point p, Travel mode) const { return cell_at(p) + int(mode) * side * side; }
    Travel mode_of(int id) const { return Travel(id / (side * side)); }
    Point center(int id) const { return {id % side * 8 + 4, id / side % side * 8 + 4}; }
    static int distance_to(Point p, Point to) {
        const int x = std::abs(p.x - to.x) / 8, z = std::abs(p.y - to.y) / 8;
        return 10 * std::max(x, z) + 4 * std::min(x, z);
    }
    int remaining(Point p) const {
        int best = distance_to(p, end);
        for (const auto& c : channels)
            best = std::min(best, distance_to(p, c.entrance) + c.cost + distance_to(c.outlet, end));
        return best;
    }
    void seed() {
        for (auto start : starts) {
            if (!contains(start.at)) continue;
            const int id = node(start.at, travel.mode);
            // A route cell in hand: `follow` measures the flight left from the party, not the cell.
            const int range = std::max(0, travel.range - kept_slack);
            auto [it, fresh] = visited.try_emplace(id, Back{-1, start.cost, start.door, range});
            if (!fresh && start.cost >= it->second.distance) continue;
            it->second = {-1, start.cost, start.door, range};
            frontier.push({id, start.cost, start.cost + remaining(start.at)});
        }
    }
    void start(const gbarecomp::WorldMapSource& map, std::vector<Start> sources, Point goal, WorldTravel state, std::vector<Channel> shortcuts = {}) {
        *this = {};
        side = map.side_tiles() * 2;
        generation = map.generation();
        starts = std::move(sources);
        end = goal;
        channels = std::move(shortcuts);
        travel = state;
        seed();
    }
    // `toward`/`away`: a scripted icon's two landings take the cells on their own side (nearer `toward`;
    // `by_z`: on `toward`'s side of the icon's z, the cartridge's own compare, Age 0200B654).
    void entrance(Point point, int landing, int radius = 12, Point toward = {}, Point away = {}, bool by_z = false) {
        if (point.x < 0 || point.y < 0) return;
        const int x = point.x / 8, z = point.y / 8;
        const int cells = (radius + 7) / 8;
        for (int row = std::max(0, z - cells); row <= std::min(side - 1, z + cells); ++row)
            for (int col = std::max(0, x - cells); col <= std::min(side - 1, x + cells); ++col) {
                const int cell = row * side + col;
                const auto p = center(cell);
                auto away_from = [&](Point q) { return long(p.x - q.x) * (p.x - q.x) + long(p.y - q.y) * (p.y - q.y); };
                if (std::abs(p.x - point.x) + std::abs(p.y - point.y) <= radius &&
                    (toward.x < 0 || away.x < 0 ||
                     (by_z ? (p.y < point.y) == (toward.y < point.y) : away_from(toward) <= away_from(away))))
                    entrances.emplace(cell, landing);
            }
    }
    static void append(std::vector<Point>& path, Point to) {
        // Open-water blocks and surveyed lanes have longer edges. Keep
        // steering and progress on the same eight-unit spacing throughout.
        if (!path.empty()) {
            const Point from = path.back();
            const int dx = to.x - from.x, dz = to.y - from.y;
            const int steps = (std::max(std::abs(dx), std::abs(dz)) + 7) / 8;
            if (!steps) return;
            for (int j = 1; j < steps; ++j)
                path.push_back({from.x + j * dx / steps, from.y + j * dz / steps});
        }
        path.push_back(to);
    }
    void finish(int id, const WalkNetwork* final_lanes = nullptr, bool at_trigger = false) {
        std::vector<int> chain;
        for (; id != -1; id = visited.at(id).cell) chain.push_back(id);
        std::reverse(chain.begin(), chain.end());
        start_door = visited.at(chain.front()).transition;
        for (std::size_t i = 0; i < chain.size(); ++i) {
            id = chain[i];
            if (id < 0) {
                through = ~id;
                while (i < chain.size() && chain[i] < 0) ++i;
                if (i < chain.size()) leave_at = visited.at(chain[i]).transition;
                break; // The field router owns travel through this passage.
            }
            const Travel mode = mode_of(id);
            if (legs.empty() || legs.back().mode != mode) {
                if (!legs.empty() && mode == Travel::Walk) legs.back().landing_angle = visited.at(id).transition;
                legs.push_back({mode, {}});
            }
            append(legs.back().path, center(id));
        }
        if (through < 0 && !at_trigger) {
            auto& path = legs.back().path;
            if (final_lanes) final_lanes->trace(path.back(), [&](Point at) { append(path, at); });
            append(path, end);
        }
        finished = true;
        frontier = {};
        visited.clear();
    }
    bool same_equipment(WorldTravel live) const {
        return live.wings == travel.wings && (live.mode != Travel::Walk || live.mode != travel.mode ||
            (live.mooring.x == travel.mooring.x && live.mooring.y == travel.mooring.y)) &&
            // PP spent ashore or at the helm (a cast) may strand a flight past a passage.
            (live.mode == Travel::Fly || travel.mode == Travel::Fly || live.range >= travel.range) &&
            // A failed search holds until PP is regained (a drain only narrows what it ruled out).
            (!finished || !legs.empty() || live.range <= travel.range);
    }
    // The range a flight edge leaves (negative: beyond the PP). Landing is always allowed.
    int spend(int from, int to, int range) const {
        if (mode_of(to) == Travel::Fly) {
            const Point a = center(from), b = center(to);
            return range - (mode_of(from) == Travel::Fly ? int(std::ceil(std::hypot(b.x - a.x, b.y - a.y))) : 1);
        }
        return mode_of(from) == Travel::Fly ? std::max(0, range - descent) : range;
    }
    // Recount the chain from its seed: a node a cheaper approach replaced after it was
    // expanded can leave descendants whose `range` came from the old approach.
    bool affordable(int id) const {
        int range = 0, previous = -1;
        std::vector<int> chain;
        for (; id != -1; id = visited.at(id).cell) chain.push_back(id);
        for (auto it = chain.rbegin(); it != chain.rend(); previous = *it++) {
            if (it == chain.rbegin()) range = visited.at(*it).range;
            else if (previous >= 0 && *it >= 0 && (range = spend(previous, *it, range)) < 0) return false;
        }
        return true;
    }
    // Keep progress across expected mode changes. A player who leaves the
    // line or takes a different transition gets a route from that position.
    bool follow(const gbarecomp::WorldMapSource& map, WorldTravel live, Point party, Point goal) {
        if (!side || generation != map.generation() || goal.x != end.x || goal.y != end.y ||
            !same_equipment(live)) return false;
        if (legs.empty() && finished) {
            if (live.mode != travel.mode || !contains(party)) return false;
            auto covered = [&](Point p) { const auto id = std::size_t(node(p, live.mode)); return id < reached.size() && reached[id]; };
            // Open water is searched one 32-unit block per node (`OpenSea::water_node`).
            const std::size_t block = std::size_t(party.y / 32) * (side / 4) + party.x / 32;
            const bool open = live.mode != Travel::Walk && block < sea.open_blocks.size() && sea.open_blocks[block] == 2;
            return covered(party) || (open && covered({party.x / 32 * 32 + 12, party.y / 32 * 32 + 12}));
        }
        if (legs.empty())
            return live.mode == travel.mode && std::any_of(starts.begin(), starts.end(), [&](const Start& s) {
                return std::hypot(party.x - s.at.x, party.y - s.at.y) <= 24;
            });
        if (live.mode != legs.front().mode) {
            if (legs.size() < 2 || live.mode != legs[1].mode) return false;
            legs.pop_front();
        }
        travel = live;
        auto& path = legs.front().path;
        auto dist = [&](Point at) { return std::hypot(party.x - at.x, party.y - at.y); };
        const auto near = std::min_element(path.begin(), path.end(), [&](Point a, Point b) { return dist(a) < dist(b); });
        if (dist(*near) > Arrival::on_route(live.mode)) return false;
        // The PP left must still carry every flight left on the route (a drain as planned keeps it).
        if (live.wings) {
            double flight = 0;
            bool landed = false;
            for (std::size_t l = 0; l < legs.size(); ++l) {
                if (legs[l].mode != Travel::Fly) continue;
                const auto& p = legs[l].path;
                auto at = l ? p.begin() : near;
                // Count on from the point ahead once the party has passed the nearest one.
                if (!l && at + 1 < p.end() && (party.x - at->x) * (at[1].x - at->x) + (party.y - at->y) * (at[1].y - at->y) > 0) ++at;
                if (!l) flight += dist(*at);
                for (; at + 1 < p.end(); ++at) flight += std::hypot(at[1].x - at->x, at[1].y - at->y);
                if (landed) flight += descent;
                landed = true;
            }
            // A stop within the arrival radius counts as reached (`Arrival::reached`).
            if (flight > live.range + 7) return false;
        }
        // Keep the point before the nearest: the router bears along the segment the party is on.
        path.erase(path.begin(), near == path.begin() ? near : near - 1);
        return true;
    }
    template<class ExpandRoom, class CanBoard>
    void advance(const WorldMovement& movement, const WalkNetwork& lanes, ExpandRoom expand_room, CanBoard can_board) {
        const auto& ground = movement.ground;
        constexpr int surveyed_end = std::numeric_limits<int>::min();
        // One call spends about 4 ms (R263): a chamber draw takes milliseconds, a node about one
        // microsecond, so the clock is read after each draw and every 256 nodes. Where the calls
        // split the search leaves its order unchanged; cached chambers are free.
        using Clock = std::chrono::steady_clock;
        const auto stop = Clock::now() + std::chrono::microseconds(4000);
        auto relax = [&](int from, int cell, int distance, int estimate, int transition = -1, int range = -1) {
            if (range < 0) range = visited.at(from).range;
            auto [it, fresh] = visited.try_emplace(cell, Back{from, distance, transition, range});
            if (!fresh && distance >= it->second.distance) return;
            it->second = {from, distance, transition, range};
            frontier.push({cell, distance, distance + estimate});
        };
        for (int popped = 1; !frontier.empty(); ++popped) {
            if (!(popped & 255) && Clock::now() >= stop) break;
            const auto n = frontier.top();
            frontier.pop();
            const auto seen = visited.find(n.cell);
            if (seen == visited.end() || seen->second.distance != n.distance) continue;
            if (n.cell == surveyed_end) {
                if (!affordable(n.cell)) {
                    visited.erase(seen); // another approach may still reach the lanes
                    continue;
                }
                finish(visited.at(n.cell).cell, &lanes);
                return;
            }
            if (n.cell < 0) {
                const bool drew = expand_room(~n.cell, [&](int key, Point arrival, Travel mode = Travel::Walk, int cost = 40) {
                    if ((key >> 16) == 2) {
                        if (contains(arrival))
                            relax(n.cell, node(arrival, mode), n.distance + cost, remaining(arrival), key);
                    } else relax(n.cell, ~key, n.distance + cost, n.estimate - n.distance);
                });
                if (drew && Clock::now() >= stop) break;
                continue;
            }
            const Point p = center(n.cell);
            const Travel mode = mode_of(n.cell);
            auto move = [&](Point to, Travel next_mode, int cost, int angle = -1) {
                if (!contains(to)) return;
                const int id = node(to, next_mode);
                // Each flight ends where the PP lasts; a take-off needs some left.
                const int range = spend(n.cell, id, visited.at(n.cell).range);
                if (range < 0) return;
                relax(n.cell, id, n.distance + cost, remaining(to), angle, range);
            };
            const int tile = p.y / 32 * (ground.map.side_tiles() / 2) + p.x / 32;
            const int crossing = terrain_exits[ground.map.cell_events()[tile]];
            if (mode != Travel::Walk) {
                if (mode == Travel::Sail && crossing) {
                    if (crossing == goal_landing && affordable(n.cell)) {
                        finish(n.cell, nullptr, true);
                        return;
                    }
                    if (ship_passages.contains(crossing)) {
                        int onward = remaining(p);
                        for (const auto& c : channels)
                            if (distance_to(p, c.entrance) <= 120)
                                onward = std::min(onward, c.cost + distance_to(c.outlet, end));
                        relax(n.cell, ~crossing, n.distance + 40, onward);
                    }
                    // A native spawn can share its return trigger. Let the
                    // arriving hull clear it before enforcing another entry.
                    if (visited.at(n.cell).cell >= 0) continue;
                }
                movement.connections(p, mode, travel.wings, sea, move);
                continue;
            }
            // A surveyed approach is a walking connection to its destination. Charge its entire walk.
            double lane_length = 0;
            Point previous = p;
            const bool on_lane = lanes.trace(p, [&](Point at) {
                lane_length += std::hypot(at.x - previous.x, at.y - previous.y);
                previous = at;
            }, 12);
            if (on_lane) relax(n.cell, surveyed_end, n.distance + int(std::lround(lane_length * 10 / 8)), 0);
            if (Arrival::reached(Travel::Walk, p, end) && affordable(n.cell)) {
                finish(n.cell, on_lane ? &lanes : nullptr);
                return;
            }
            if (crossing && !ship_passages.contains(crossing)) relax(n.cell, ~crossing, n.distance + 40, remaining(p));
            const auto [first, last] = entrances.equal_range(n.cell);
            for (auto it = first; it != last; ++it) {
                if (it->second >= 0) relax(n.cell, ~it->second, n.distance + 40, remaining(p));
            }
            // Stepping onto an active walk-on takes the party off the road.
            // A placement can be right beside its own trigger on departure.
            const auto& back = visited.at(n.cell);
            if ((crossing || first != last) && back.cell >= -1 && std::none_of(starts.begin(), starts.end(), [&](const Start& s) {
                return std::abs(p.x - s.at.x) + std::abs(p.y - s.at.y) <= 12;
            })) continue;
            const Point hull{travel.mooring.x >> 16, travel.mooring.y >> 16};
            if (contains(hull) && std::abs(p.x - hull.x) <= 44 && std::abs(p.y - hull.y) <= 44) {
                Point contact = p;
                if (back.cell == -1) {
                    for (auto s : starts)
                        if (s.door == back.transition && cell_at(s.at) == n.cell) contact = s.at;
                }
                if (ground.passable(contact.x, contact.y) && can_board(contact, hull)) move(hull, Travel::Sail, 40);
            }
            if (on_lane) continue;
            for (int i = 0; i < 8; ++i) {
                const auto d = world_directions[i];
                const Point next{p.x + d.x, p.y + d.y};
                if (movement.walk(p, next, i * 0x2000))
                    move(next, Travel::Walk, i % 2 ? 14 : 10);
            }
        }
        if (!frontier.empty()) return;
        reached.resize(std::size_t(3) * side * side);
        for (const auto& [id, back] : visited)
            if (id >= 0 && std::size_t(id) < reached.size()) reached[id] = true;
        if (!explore && !entrances.empty()) {
            // A place may connect two stretches of road through a puzzle.
            // Offer the walk to that place separately from an established
            // footpath. Its live floor decides when a doorway is reachable.
            explore = true;
            visited.clear();
            seed();
        } else {
            finished = true;
            visited.clear();
        }
    }
};
}
