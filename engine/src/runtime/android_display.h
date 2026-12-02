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
// Rows in formation order. A nonzero target is the unit ID of a row that can be chosen in the open pick.
// For a ranged move, bit i of affected_rows marks row i. HP is empty when hidden.
// Ally targets and the group heal are masks by character ID.
// During Revive and Cure Poison, only fighters who can benefit are targets.
bool android_set_battle(bool active, int opening, int selected, int affected_rows, const std::vector<std::string>& names,
                        const std::vector<int>& targets, const std::vector<int>& hp,
                        int ally_cursor, int ally_targets, int heal_targets, int recovery);

// A tap names the list by its opening, with the row index as its value.
// Status and Switch identify roster rows by member ID. For Switch, actor is the outgoing member.
bool android_set_battle_list(int kind, int actor, int cursor, int opening, const std::vector<std::string>& names,
                             const std::vector<int>& list_members);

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
void android_set_djinn_preview(int field, int ticket, const std::vector<std::string>& changes);
// The Map header offers destination pickers or ends guidance. A picker sends Back followed by its rows.
struct CompanionMapMenu {
    std::string caption;
    std::vector<int> actions;
    std::vector<std::string> labels;
    // Each chest or exit action after Back carries its chamber picture index,
    // x and y on the 128 × 96 tile, ordinal, and these display flags.
    enum { Current = 1, Chest = 2 };
    std::vector<std::string> chambers;
    std::vector<int> chamber_pins;
    std::vector<int> walk; // remaining street or aisle, in pairs of chart coordinates
    bool operator==(const CompanionMapMenu&) const = default;
    void add(int id, std::string label) {
        actions.push_back(id);
        labels.push_back(std::move(label));
    }
};
bool android_set_map(const char* area, int location, int x, int y, int facing, int width, int height,
                     const std::uint16_t* pixels, const std::vector<int>& markers,
                     const std::vector<std::string>& marker_labels, const CompanionMapMenu& menu,
                     const std::vector<std::uint16_t>* junction_pictures);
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
    int offered = -1, returned = -1, ticket = 0;
    bool confirm = false;
};
// A touch on a battle opening (companion_battle_opening.h).
struct CompanionBattleRequest {
    enum {
        Aim = 1,  // move the cursor to value, a row or a unit ID
        Accept,   // move the cursor to the row and press A
        Tap,      // aim the target, or press A if it is aimed already
        Back,     // press B
        Continue, // press A in a message
    };
    int opening = 0, action = 0, value = 0;
};
struct CompanionMapRequest { int location = 0, route = -1; }; // route zero returns to the party
bool android_read_djinn_event(const SDL_Event& event);
int android_take_djinn_show_all();
bool android_read_map_event(const SDL_Event& event);
CompanionMapRequest android_take_map_request();
bool android_read_party_event(const SDL_Event& event);
CompanionPartyRequest android_take_party_request();
bool android_read_battle_event(const SDL_Event& event);
CompanionBattleRequest android_peek_battle_request();
CompanionBattleRequest android_take_battle_request();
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
void android_drop_battle_input();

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
