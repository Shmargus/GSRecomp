// Treasure Tracker, both games: every treasure the field gives from an
// object, listed per location, each marked once the save has taken it. The
// location the party is in opens by itself; the others fold. Options in the
// window: chests only, and showing what each holds. F1 > Game switch, off by
// default; a tracker_window.h window like the Djinn Tracker (a phone: the
// menu's Trackers page, trackers.h). One copy; each
// runner installs its game's table through trackers.h (trackers_tbs.h, The
// Lost Age's src/tla_trackers.cpp) and samples once per frame.
//
// Measured, both ROMs verified; the tables come from The Broken Seal/tools/build_treasure_tracker.py:
//   Taken: the treasure's own flag (flag_bank.h).
//   Chest or not: the sub-type whose "checked the chest..." message the game
//   shows (kChest).
//   Location: the game's own lookup (room, entrance) -> name offset over its
//   eight-byte location records, with the room's key at room table + room *
//   8 + 2; fed the current room/entrance.
#pragma once
#include "flag_bank.h"
#include "game_options.h"
#include "host_config_ui.h"
#include "tracker_window.h"
#include "treasure_tracker_types.h"
#include "tracker_text.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::treasure_tracker {

constexpr const char* kOptionKey = "TreasureTracker";
constexpr const char* kSwitchLabel = "Treasure Tracker";
constexpr const char* kSwitchCaption =
    "A window listing every treasure per location, ticked once taken; the "
    "place you are in opens by itself. In the window: chests only, and "
    "what each one holds.";
constexpr const char* kChestsOnlyKey = "TreasureTrackerChestsOnly";
constexpr const char* kContentsKey = "TreasureTrackerContents";

struct Game {
    std::span<const char* const> places;
    std::span<const PlaceName> place_names;
    std::span<const Container> containers;
    std::span<const Treasure> treasures;  // grouped by place, in place order
    std::uint32_t room_records;           // ROM offsets (address - 0x08000000)
    std::uint32_t location_records;
    std::uint32_t current_room;           // EWRAM offset: room, then entrance (u16)
    std::uint32_t reward_table = 0;       // ROM offset of The Lost Age's treasure table
    std::span<const EntranceName> entrance_names{};
    std::span<const Gift> gifts{};
};

constexpr std::size_t kMaxTreasures = 512;
inline const Game* game = nullptr;
// The game's treasures, then its gifts, grouped by place (install()).
inline std::vector<Treasure> all;
// Bit i of taken[i / 32] = treasures[i] taken in the loaded save.
inline std::array<std::atomic<std::uint32_t>, kMaxTreasures / 32> taken{};
inline std::array<std::atomic<unsigned>, kMaxTreasures> rewards{};
inline std::atomic<int> current_place{-1};

// The game's location lookup: the name offset for (room, entrance), 0 if none.
inline std::uint32_t location(const Game& g, const std::uint8_t* rom, std::size_t size, unsigned room,
                              unsigned entrance, bool* found = nullptr) {
    if (found) *found = false;
    const auto u16 = [&](std::uint32_t at) -> unsigned { return at + 1 < size ? rom[at] | (rom[at + 1] << 8) : 0xFFFFu; };
    if (g.room_records + room * 8 + 2 >= size) return 0;
    const int room_key = std::int8_t(rom[g.room_records + room * 8 + 2]);
    const int door = int(std::int16_t(entrance));
    for (std::uint32_t at = g.location_records; at + 8 <= size; at += 8) {
        const int key = std::int16_t(u16(at));
        if (key == -1) return 0;
        const unsigned door_bits = u16(at + 2);
        if (key != ((door_bits & 0x8000u) ? int(room) : room_key)) continue;
        const unsigned low = door_bits & 0x7FFFu;
        if (low == 0x7FFFu || int((low ^ 0x4000u)) - 0x4000 == door) {
            if (found) *found = true;
            return u16(at + 4) | (std::uint32_t(u16(at + 6)) << 16);
        }
    }
    return 0;
}

// Some entrances have a more specific place name than the room record.
inline std::uint32_t entrance_location(const Game& g, const std::uint8_t* rom, std::size_t size,
                                       unsigned room, unsigned entrance, bool* found = nullptr) {
    for (const auto& e : g.entrance_names) {
        if (room == e.room && entrance == e.entrance) {
            if (found) *found = true;
            return e.offset;
        }
    }
    return location(g, rom, size, room, entrance, found);
}

// Emulation thread, once per frame.
// planned_reward(flag): a field treasure's Random Treasure contents;
// planned_gift(pack, item): a gift's; 0 when nothing is planned.
inline void sample(const std::uint8_t* ewram, const std::uint8_t* rom, std::size_t rom_size,
                   unsigned (*planned_reward)(unsigned), unsigned (*planned_gift)(unsigned, unsigned)) {
    if (!game || !ewram) return;
    const Game& g = *game;
    for (std::size_t w = 0; w < taken.size(); ++w) {
        std::uint32_t bits = 0;
        for (std::size_t i = w * 32; i < std::min(all.size(), w * 32 + 32); ++i)
            if (read_flag(ewram, all[i].flag)) bits |= 1u << (i - w * 32);
        taken[w].store(bits, std::memory_order_relaxed);
    }
    if (!rom) return;
    const std::uint8_t* at = ewram + g.current_room;
    const unsigned room = at[0] | (at[1] << 8), entrance = at[2] | (at[3] << 8);
    const auto name = entrance_location(g, rom, rom_size, room, entrance);
    int place = -1;
    for (const auto& p : g.place_names)
        if (p.offset == name) place = int(p.place);
    current_place.store(place, std::memory_order_relaxed);

    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& t = all[i];
        unsigned reward = t.sub == kTablet ? 0
                        : t.sub == kGift  ? (planned_gift ? planned_gift(t.pack, t.reward) : 0)
                                          : planned_reward(t.flag);
        const auto word = std::size_t(g.reward_table) + t.reward_word;
        if (!reward && t.reward_word && word + 1 < rom_size) {
            const unsigned value = rom[word] | (rom[word + 1] << 8);
            reward = (value & 0x8000u) ? kCoins | (value & 0x7FFFu) : value;
        }
        rewards[i].store(reward ? reward : t.reward, std::memory_order_relaxed);
    }
}

inline const char* container(const Game& g, unsigned sub) {
    if (sub == kGift) return gbarecomp::ui_text("Gift");
    for (const auto& c : g.containers)
        if (c.sub == sub) return gbarecomp::ui_text(c.name);
    return gbarecomp::ui_text("Treasure");
}

inline bool is_taken(std::size_t i) {
    return (taken[i / 32].load(std::memory_order_relaxed) >> (i % 32)) & 1u;
}

// The stock list and the Android Journal use the same filtered, sampled rows.
inline bool listed(const Treasure& t, bool chests_only) { return !chests_only || t.sub == kChest; }
struct Entry {
    unsigned sub, reward;
    bool taken;
    bool operator==(const Entry&) const = default;
};
inline Entry entry(std::size_t i, bool contents) {
    const auto& t = all[i];
    unsigned reward = 0;
    if (contents) {
        reward = rewards[i].load(std::memory_order_relaxed);
        if (!reward) reward = t.reward;
    }
    return {t.sub, reward, is_taken(i)};
}
inline std::string entry_description(const Game& g, const Entry& e, bool contents) {
    std::string label = container(g, e.sub);
    if (contents) {
        label += ": ";
        label += (e.reward & kCoins) ? tracker_text::coins(e.reward & ~kCoins)
                                     : tracker_text::reward_name(e.reward, e.sub == kTablet);
    }
    return label;
}
inline std::string entry_label(const Game& g, const Entry& e, bool contents) {
    return (e.taken ? "x " : "- ") + entry_description(g, e, contents);
}

#ifdef GBARECOMP_HAVE_IMGUI
inline tracker_window::Window window{"TreasureTracker", 360.0f};
inline std::vector<bool> open;
inline int shown_place = -2;  // the place `open` last followed

// The counts the title and headers show, and whether the party just
// arrived somewhere (that place then opens and the rest fold).
struct Counts {
    bool chests_only = false, contents = false, arrived = false;
    int here = -1, total = 0, total_done = 0;
    std::vector<int> count, done;
};
inline Counts counts_now(const Game& g) {
    Counts c;
    const std::size_t places = g.places.size();
    c.chests_only = gbarecomp::game_option_get(kChestsOnlyKey, 0) != 0;
    c.contents = gbarecomp::game_option_get(kContentsKey, 0) != 0;
    c.count.assign(places, 0);
    c.done.assign(places, 0);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& t = all[i];
        if (!listed(t, c.chests_only)) continue;
        ++c.count[t.place];
        ++c.total;
        if (is_taken(i)) { ++c.done[t.place]; ++c.total_done; }
    }
    open.resize(places, false);
    c.here = current_place.load(std::memory_order_relaxed);
    c.arrived = c.here >= 0 && c.here != shown_place;
    shown_place = c.here;
    if (c.arrived)
        for (std::size_t p = 0; p < places; ++p) open[p] = int(p) == c.here;
    return c;
}

inline std::string title(const Counts& c) {
    return tracker_text::format("%s  %d/%d",
        gbarecomp::ui_text(c.chests_only ? "Chests" : "Treasures"), c.total_done, c.total);
}

// The two switches, then every place in a list scrolled on its own.
inline void draw_contents(const Game& g, const Counts& c) {
    const std::size_t count_all = all.size(), places = g.places.size();
    bool value = c.chests_only;
    if (ImGui::Checkbox(gbarecomp::ui_text("Chests only###ChestsOnly"), &value)) gbarecomp::game_option_set(kChestsOnlyKey, value ? 1 : 0);
    gbarecomp::touch_ui::same_line_if_fits(ImGui::CalcTextSize(gbarecomp::ui_text("Contents###Contents"), nullptr, true).x +
        ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
    value = c.contents;
    if (ImGui::Checkbox(gbarecomp::ui_text("Contents###Contents"), &value)) gbarecomp::game_option_set(kContentsKey, value ? 1 : 0);
    ImGui::BeginChild("##places");
    const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    std::size_t i = 0;
    for (std::size_t p = 0; p < places; ++p) {
        const std::size_t first = i;
        while (i < count_all && all[i].place == p) ++i;
        if (!c.count[p]) continue;
        if (c.arrived && int(p) == c.here) ImGui::SetScrollHereY(0.0f);
        const auto header = tracker_text::format("%s  %d/%d", tracker_text::name(g.places[p]).c_str(), c.done[p], c.count[p]);
        if (tracker_window::fold_header(int(p), open[p], header.c_str())) open[p] = !open[p];
        if (!open[p]) continue;
        ImGui::Indent();
        for (std::size_t k = first; k < i; ++k) {
            const auto& t = all[k];
            if (!listed(t, c.chests_only)) continue;
            const Entry e = entry(k, c.contents);
            ImGui::TextColored(e.taken ? dim : text, "%s", entry_label(g, e, c.contents).c_str());
        }
        ImGui::Unindent();
    }
    ImGui::EndChild();
}

// The computer's window (F1 > Game switch).
inline void draw() {
    if (window.previous) window.previous();
    if (!game || gbarecomp::game_option_get(kOptionKey, 0) == 0) return;
    const Counts c = counts_now(*game);
    if (tracker_window::begin(window, ImVec2(300.0f, 420.0f), title(c).c_str()))
        draw_contents(*game, c);
    tracker_window::end(window);
}

// The phone's Trackers page (trackers.h).
inline void draw_page() {
    if (!game) return;
    const Counts c = counts_now(*game);
    ImGui::TextColored(tracker_window::kGold, "%s", title(c).c_str());
    draw_contents(*game, c);
}
#endif

// Once at startup, after anything else that installs extra ImGui drawing.
inline void install(const Game& g) {
    if (g.treasures.size() + g.gifts.size() > kMaxTreasures) return;
    all.assign(g.treasures.begin(), g.treasures.end());
    for (const Gift& gift : g.gifts) {
        unsigned place = ~0u;
        for (std::size_t p = 0; p < g.places.size(); ++p)
            if (std::string_view(g.places[p]) == gift.place) place = unsigned(p);
        if (place == ~0u) {
            std::fprintf(stderr, "[trackers] gift place not listed: %s\n", gift.place);
            continue;
        }
        all.push_back({place, gift.flag, kGift, gift.item, 0u, gift.pack});
    }
    std::stable_sort(all.begin(), all.end(), [](const Treasure& a, const Treasure& b) { return a.place < b.place; });
    game = &g;  // trackers.h then shows it: a window on a computer, a page on a phone
}

} // namespace gsr::treasure_tracker
