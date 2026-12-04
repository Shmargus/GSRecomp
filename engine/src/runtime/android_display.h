#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
// Android only (android_display.cpp, built into gbarecomp_imgui on phones).

// Tells Android how many pictures a second this window shows (GsrActivity
// setFrameRate, Android 11+), so a 120 Hz screen can drop to that rate
// instead of refreshing at 120. Used by the game (host_window.cpp) and the
// collection launcher (collection_main.cpp).
void android_set_frame_rate(double hz);

// The companion view on screen: zero without one, and a new number for each
// attachment. A publisher that has not served this number sends a full snapshot.
unsigned android_companion_view();
union SDL_Event;
bool android_read_view_event(const SDL_Event& event);

// Copies one tracker update to the game activity. False if it could not be delivered.
bool android_set_djinn_tracker(const std::string& title, const std::vector<std::string>& elements,
                              const std::vector<std::string>& choices, const std::vector<std::string>& details,
                              const std::vector<std::string>& locations, bool show_all);
// Positive keys start chest routes. Passive rows keep the negated key, and chamber headings use zero.
bool android_set_treasure(int location, const std::string& area, const std::string& progress,
                          const std::vector<std::string>& rows, const std::vector<int>& keys, int selected, bool open_map);
bool android_browsing_treasure();
// The battle panel (companion_battle_panel.h has the meaning of each value).
struct CompanionBattleRows {
    std::vector<std::string> names;
    std::vector<int> values;
};
// `rows` are the open list's, with `texts` their descriptions; `detail` is per layout.
bool android_set_battle_panel(const std::vector<int>& state, const std::string& action, const CompanionBattleRows& commands,
                              const CompanionBattleRows& enemies, const CompanionBattleRows& heroes,
                              const CompanionBattleRows& rows, const std::vector<std::string>& texts,
                              const CompanionBattleRows& detail);
// Pictures in row order, BGR555 with bit 15 set where they are opaque. An ID for each:
// 32 x 32 portraits by character, 24 x 24 icons by command, and 16 x 16 icons
// by item icon, Psynergy icon and condition icon. `orb_colours`: the 16 OBJ colours the
// font's element orbs (tiles 1-4) are drawn in, empty when unknown.
struct CompanionBattleArt {
    std::vector<int> ids;
    std::vector<std::uint16_t> pixels;
};
bool android_set_battle_art(const CompanionBattleArt& portraits, const CompanionBattleArt& icons,
                            const CompanionBattleArt& items, const CompanionBattleArt& psynergy,
                            const CompanionBattleArt& conditions, const std::vector<std::uint16_t>& orb_colours);

// Sell and Repair share the owner picker (-1) and open bag. Sell also
// publishes the highlighted hero and exact copy, including a pending bag selection.
struct CompanionShopInventory {
    int session = 0, owner = -1, sale_hero = -1, slot = -1;
    bool operator==(const CompanionShopInventory&) const = default;
};

// The Artifacts shelf sends its heading followed by a priced row per artifact ID.
// At the buyer picker the heading names the item and each row describes a hero.
struct CompanionShopOffer {
    int session = 0, recipient = -1, artifact = 0;
    std::vector<std::string> rows;
    std::vector<int> artifact_ids;
    std::vector<int> town_choices; // one per row after the heading, -1 for information
};

// Records contain hero ID, current/max HP, current/max PP, field recovery target flags,
// 15 bag slots (use target mode << 16 | word), 32 field spell words (recovery target mode << 16 | ID),
// Give choices for each slot and recipient (quantity | equip << 5 | exchange mask << 6 | (worn slot + 1) << 21),
// then 15 own-bag GearChoice values (action | (replacement + 1) << 4 | locks_on_equip << 8).
// Then 15 equipment ratings (signed Attack in low 16 bits, Defense in next 8, wearable, curse and recent pickup in bits 24-26, worn breakable in bit 27).
// Then 15 unit sale prices (zero for a refused sale) or repair costs (-1 when unavailable).
// Each record ends with the owned Djinn count and that many (element * 20 + index) << 2 | state
// entries. States are standby (0), set (1), recovering (2). djinn_names follows the same order.
// recovery_text includes gear and remedy descriptions in bag-slot then spell-slot order.
// A negative spell word means the member lacks PP, zero means no field shortcut.
// shortcut_words and shortcut_names start with the saved L and R assignments, followed
// by eligible caster/spell pairs in party order. A shortcut word is spell | caster << 10.
// field is the current field-control session, or zero while Party is inspection-only.
bool android_set_party(int field, const CompanionShopInventory& inventory, const std::vector<std::string>& names, const std::vector<int>& records,
                       const std::vector<std::string>& bags, const std::vector<std::string>& psynergy,
                       const std::vector<std::string>& status, const std::vector<std::string>& djinn_names,
                       const std::vector<int>& shortcut_words, const std::vector<std::string>& shortcut_names,
                       const std::vector<std::string>& recovery_text, const CompanionShopOffer& offer);
// The Party panel: one hero block per joined member and one row per learned Psynergy, bag item,
// item action and Djinni, front then reserve. Requests name `snapshot`; `field` is zero while the
// field is closed.
// heroes, 15 words each: id, reserve, level, HP, max HP, PP, max PP, 8 condition icons (-1 after).
// rows, 21 words each: hero index into names, kind (1 Psynergy, 2 Item, 3 Give, 4 Equip, 5 Remove,
// 6 Djinni Set or Standby, 7 Djinni Give or Trade, 8 Djinni), icon key (-1 none; a Djinni's
// element), PP cost (-1 none), item count, flags (1 equipped, 2 broken, 4 newly found, 8 Djinni
// set, 16 Djinni recovering), target (0 display-only, 1 one hero, 2 whole party, 3 field), group
// (0 none, 1 Revive, 2 Cure poison, 3 HP one ally, 4 HP party, 5 PP, 6 other ally), state (0
// usable, 1 too little PP, 2 nobody it can take, 3 field closed), the bitmask of hero IDs it can
// take now (whole party: those it affects), a second mask of hero IDs (Give: those the game
// refuses with its reason; Djinni Give or Trade: those that take it without a trade), the first
// of its notes (-1 none; one per hero in `names` order), its bag slot or Djinni ID (a display or
// spell slot for Psynergy), then one word per hero in `names` order (Give: the largest quantity |
// the recipient's exchangeable bag slots << 5). A bag item's or Djinni's actions are the rows of
// the same hero and slot. labels and descriptions hold each row's name and the game's line ("" when none).
struct CompanionPartyPanel {
    int snapshot = 0, field = 0;
    std::vector<std::string> names, labels, descriptions, notes;
    std::vector<int> heroes, rows;
};
bool android_set_party_panel(const CompanionPartyPanel& panel);
// The outcome of a Party Aim, for the snapshot and request value it answers: the game's refusal
// (refused, one line) or one card per hero the action changes (its name, then the changes).
void android_set_party_preview(int snapshot, int value, bool refused, const std::vector<std::string>& lines);
// One Map snapshot: the area and its chart, the party marker, the pins and the header.
// The header offers destination pickers or ends guidance. A picker sends Back followed by its rows.
struct CompanionMapSnapshot {
    std::string area;
    int location = 0;
    int snapshot = 0; // names this Map for the requests made on it
    int x = -1, y = -1, facing = -1;
    int width = 0, height = 0; // the chart art
    // x, y, kind and action for each pin, and its label.
    std::vector<int> markers;
    std::vector<std::string> labels;
    std::string caption; // the hint beside the chart: a picker's title, progress or the next action
    std::string step;    // the route's destination or current step, on the caption line
    // Toward the next step in eighths of a turn clockwise from east, Arrived, or -1 for none.
    enum { Arrived = 8 };
    int bearing = -1;
    std::vector<int> actions;
    std::vector<std::string> action_labels;
    // Each chest or exit action after Back carries its chamber picture index,
    // x and y on the 128 × 96 tile, ordinal, and these display flags.
    enum { Current = 1, Chest = 2 };
    std::vector<std::string> chambers;
    std::vector<int> chamber_pins;
    std::vector<int> walk; // remaining street or aisle, in pairs of chart coordinates
    bool operator==(const CompanionMapSnapshot&) const = default;
    void add(int id, std::string label) {
        actions.push_back(id);
        action_labels.push_back(std::move(label));
    }
};
// `pixels` (width × height) is sent when the art is new; `pictures` when a picker's chambers change.
bool android_set_map_panel(const CompanionMapSnapshot& map, const std::uint16_t* pixels,
                           const std::vector<std::uint16_t>* pictures);
bool android_set_companion_skin(const std::uint8_t* tiles, const std::uint8_t* widths,
                                const std::uint16_t* palette, const std::vector<std::string>& labels);

// Companion gestures travel on SDL's event queue to the owning game pump.
struct CompanionPartyRequest {
    enum { WholeParty = 8, Field = 9, OwnGear = 10, ShortcutL = 11, ShortcutR = 12, ShopItem = 13, BuyItem = 14, Town = 15 };
    static bool shortcut_target(int target) { return target == ShortcutL || target == ShortcutR; }
    int field = 0, member = -1, target = -1;
    int order_slot = -1, target_order_slot = -1;
    int item_slot = -1, item_word = 0;
    int spell = 0;
    int quantity = 0, swap_slot = -1, swap_word = 0; // positive quantity requests Give
    bool equip = false;
    int worn_item = 0; // expected displaced item ID and broken bit for Give + Equip
    int djinni = -1;
    bool set_djinni = false;
    // Transfers carry each selected (id << 2 | state) word. -1 means a one-way gift.
    int offered = -1, returned = -1;
};
// A touch on a companion surface, made on the snapshot `opening` names (zero is none).
// Battle: a battle opening (companion_battle_opening.h), an action below and its value.
// Map: the Map snapshot sent with android_set_map, the route as action (zero returns
// to the party) and the published location as value.
// Party: the Party panel snapshot, Accept, and row | target << 12 | extra << 16 as value (target
// is a hero ID, 8 for the whole party or 9 for the field). Give, Equip, Remove and Djinn rows take
// Aim first, which previews; Accept then confirms the same value. extra: Give quantity | (bag slot
// + 1) << 5 for an exchange; a Djinni trade's returned Djinni ID + 1.
struct CompanionRequest {
    enum Surface { Battle, Map, Party, Surfaces };
    enum {
        Aim = 1,  // move the cursor to value, a row or a unit ID
        Accept,   // move the cursor to the row and press A
        Tap,      // aim the target, or press A if it is aimed already
        Back,     // press B
        Continue, // press A in a message
    };
    int opening = 0, action = 0, value = 0;
};
bool android_read_djinn_event(const SDL_Event& event);
int android_take_djinn_show_all();
bool android_read_map_event(const SDL_Event& event);
bool android_read_party_event(const SDL_Event& event);
CompanionPartyRequest android_take_party_request();
bool android_read_request_event(const SDL_Event& event);
// The surface's request, or none once it is 250 ms old.
CompanionRequest android_peek_request(CompanionRequest::Surface surface);
CompanionRequest android_take_request(CompanionRequest::Surface surface);
// The quit prompt or the Settings menu owns input. Java hears each change.
void android_set_host_input(bool owned);
// The opening that Android Back steps out of, or zero.
void android_set_battle_back(int opening);
// The key pressed for a touch. Hold 0 to let it up. Returns the key held before.
std::uint16_t android_hold_battle_key(std::uint16_t key);
// The key held now, or zero.
std::uint16_t android_held_battle_key();
// The held key has outlived its press and is let go at the next chance.
bool android_battle_key_expired();
// Adds the held key to the player's keys (KEYINPUT bits, zero is pressed).
std::uint16_t android_battle_keys(std::uint16_t keys);
std::uint16_t android_player_keys();
// Drops every surface's request and the held key.
void android_drop_companion_input();

bool android_take_audio_event(const SDL_Event& event, int& volume, bool& mute);
bool android_set_companion_audio(int volume, bool mute, int max_volume);

namespace gbarecomp { struct ConfigUiState; }
bool android_take_display_event(const SDL_Event& event, gbarecomp::ConfigUiState& settings);
// `timestamp` is the Back keydown's SDL time, from which a Back request expires.
bool android_companion_back(std::uint32_t timestamp);

struct CompanionDisplayState {
    bool show_fps, sharp_pixels, sharp_locked, vsync;
    int mode, mode_count, aspect, aspect_count;
    bool aspect_enabled, puzzle_hints;
    bool operator==(const CompanionDisplayState&) const = default;
};
bool android_set_companion_display(const CompanionDisplayState& state,
                                   const std::vector<std::string>& modes,
                                   const std::vector<std::string>& aspects);
