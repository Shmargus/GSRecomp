#pragma once
// Android only (android_companion.cpp, built into gbarecomp_imgui on phones): the companion screen's contract
// between the running title and Java (CompanionActivity, CompanionGame and its views).
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

// The companion view on screen: zero without one, and a new number for each
// attachment. A publisher that has not served this number sends a full snapshot.
unsigned android_companion_view();
extern "C" unsigned long long g_runtime_state_epoch; // runtime_arm.h: one more after each state load

// The attachment and loaded state something was read or sent in.
struct CompanionStamp {
    unsigned view = 0;
    unsigned long long epoch = 0;
    static CompanionStamp now(unsigned view = android_companion_view()) { return {view, g_runtime_state_epoch}; }
    bool current() const { return *this == now(); }
    bool operator==(const CompanionStamp&) const = default;
};

// A publisher's last snapshot and the stamp it was sent under. A new view is sent everything again. Pass
// the view the sample read: one attached during the send is then served again.
template <class T = std::monostate>
struct CompanionSent {
    T last{};
    CompanionStamp at;
    bool served(unsigned view = android_companion_view()) const { return at.view == view; }
    bool due(const T& next, unsigned view = android_companion_view()) const { return !served(view) || !(next == last); }
    void sent(T next, unsigned view = android_companion_view()) {
        last = std::move(next);
        at = CompanionStamp::now(view);
    }
    void forget() { at.view = 0; } // sent again to this view
};

// Requests name the snapshot they were made on. The one wrap rule: ids run 1..0x7fffffff, never 0.
inline int companion_next_id(int id) { return id % 0x7fffffff + 1; }
// A new id for each new key, loaded state or view.
template <class Key>
struct CompanionSnapshotId {
    int id = 0;
    Key key{};
    CompanionStamp at;
    int of(Key next, unsigned view) {
        if (const auto now = CompanionStamp::now(view); !id || !(next == key) || at != now) {
            key = std::move(next);
            at = now;
            id = companion_next_id(id);
        }
        return id;
    }
};
// What the companion shows (CompanionView.Selection.showing): its tab from 1 in the low byte, on Journal its page
// from 1 above it; 0 once it detaches.
enum CompanionShowing { kCompanionShowsTown = 5, kCompanionShowsTreasure = 3 | 2 << 8 };
int android_companion_showing();
union SDL_Event;
bool android_read_view_event(const SDL_Event& event);

// The companion screen chooser's rows as CompanionActivity (Screens) last published them. Pulled from Java when
// its generation event arrives (android_read_screens_event, from android_menu::handle_event) and when the menu
// showing them has not drawn them for a moment (it has just opened). Empty and not offered until Java publishes.
struct CompanionScreens {
    enum Kind { Automatic, Single, Other, External };
    struct Row { int kind = Automatic, number = 0; bool away = false; };
    int generation = 0, checked = -1;
    bool offered = false; // the Companion screen control shows only then
    std::vector<Row> rows;
    // A row's label, its words passed through `text` (the menu's translation, or as given): the kind's name,
    // numbered when two screens share a role, with "(not available)" while away. Every place that draws the rows
    // asks it: the stock menu and the collection (android_menu::screen_choice), the Settings panel (JNI).
    static std::string compose(int kind, int number, bool away, const char* (*text)(const char*));
};
const CompanionScreens& android_companion_screens();
bool android_read_screens_event(const SDL_Event& event);
// Sends a row back to Java, which applies it only to the rows it last published.
void android_choose_companion_screen(int row);
// SDL messages to Java (SDLActivity.COMMAND_USER on): a chooser row (CompanionActivity), the stock menu's
// state (android_menu.cpp to CompanionActivity) and the collection's companion request (LauncherActivity).
enum CompanionMessage { kChooseCompanionScreen = 0x8000, kCompanionMenuShowing, kRequestCompanion };
// Java keeps its own copies of the values these declarations name (surfaces, actions, settings, strides, flags,
// targets, state positions, messages) and compares them at attach with the list android_companion.cpp returns
// (CompanionContract.java), refusing the companion on a difference.

// The battle panel (companion_battle_panel.h has the meaning of each value). `state` holds the words below
// in this order; enemies, heroes and rows hold their words per entry.
struct CompanionBattleState {
    enum { Layout, Opening, Message, Back, Actor, Cursor, Aimed, ListKind, Words };
    enum { EnemyWords = 12, HeroWords = 15, RowWords = 9 };
};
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

// The Town panel: one snapshot per stock shop, inn or Sanctum wait during a visit (companion_town_panel.h).
// The merchant, innkeeper and priest perform every sale, repair, rest, treatment and payment; requests only
// move the stock cursor or quantity and press A or B. A new snapshot id comes with a new visit, page, row, card or header word
// (other than Quantity's count and total), loaded state or companion view, never with a cursor move.
// snapshot: zero when no visit is open (every other field is then empty). title: the shop's kind as
// Map names it ("Items", "Weapons", "Armor", "Shop"), or "Inn" or "Sanctum" for the whole visit.
// page: 0 None (a wait the panel does not answer), 1 Services (Buy, Sell, Artifacts, Repair icons),
// 2 Shelf (Buy or Artifacts stock), 3 Recipient ("Which one of you gets this?", and the free Game Ticket a
// purchase earns, "So who gets this?": no price, B declines it), 4 Quantity (the
// spinner), 5 Heroes (Sell or Repair: whose bag), 6 Bag (the open bag), 7 Confirm (Yes/No), 8 Message
// (the merchant's text, waiting for A), 9 Patients (the Sanctum's "Who shall I revive?" and the like).
// The Sanctum's Services are its four service icons; the inn's offer and the Sanctum's donation are Confirm.
// cursor: the game's cursor. Services: icon index; Shelf, Recipient, Patients: row index; Quantity: the count;
// Heroes: the card index of the highlighted hero; Bag: the bag slot; Confirm: 0 Yes, 1 No; else -1.
// header, kTownHeader words: coins; service (-1 none yet, 0 Buy, 1 Sell, 2 Artifacts, 3 Repair; inn and
// Sanctum: the Sanctum's aid on Patients and the donation's Confirm, 0 revive, 1 cure poison, 2 drive out
// evil spirits, 3 remove curse, else -1); kind (0 items, 1 weapons, 2 armour, 3 mixed, 4 Age artifacts,
// 5 inn, 6 Sanctum, for the whole visit); item word (Recipient, Quantity and
// Confirm: the item bought, sold or repaired, ID | 0x400 broken | count - 1 << 11; a sale quote names the
// bag word it quotes, which after "Equip it now?" is the piece taken off; 0 unknown); hero ID it concerns
// (Bag: the bag's; Quantity, Confirm: the buyer, seller or repairer, the donation's patient; else -1); count
// (Quantity, Confirm); largest count (Quantity); unit price (Recipient, Quantity, Confirm); total price
// (Quantity: count x unit; Confirm: the quote, or the price asked, the inn's price or the donation's fee;
// -1 unknown); question (Confirm: 0 other, 1 "Still want it?" after "can't equip", 2 "Equip it now?", 3 sale
// quote, 4 repair quote, 5 the inn's "Would you like to stay?", 6 the Sanctum's donation "OK?"); item icon
// (the item word's icon key, -1 none); aimed (Recipient, Patients: the hero row a first Tap aimed when it is
// usable and on the stock cursor, so a second Tap on it presses; it goes when the stock cursor leaves that
// hero or with a new snapshot; else -1; never part of the snapshot id); item flags (the item word's, as
// Party's: CompanionPartyPanel ItemWorn, ItemBroken). A shop Message after a choice (a Recipient, Quantity or Bag pick or a
// sale quote, until the next Services, Shelf or Heroes page) carries that choice's item, hero, count, unit
// and total.
// rows, kTownRow words each, labels one each: key (Services, Confirm: icon index; Shelf: stock slot;
// Recipient, Heroes, Bag, Patients, Quantity: hero ID), item word (Shelf: item ID; Recipient: the offered item
// ID, its bag rows and Heroes, Bag, Quantity: the bag word, 0x200 worn, 0x400 broken), bag slot (bag rows;
// else -1), icon key (the item record's icon; Services, Confirm: the picker's icon, an index of the
// cartridge's command-icon container; -1 none), price (Shelf, Recipient: unit price; Sell: unit sale price;
// Repair: repair cost; -1 when the merchant names none; Patients: the service's fee, -1 not needed; else -1), item count (Heroes, Bag,
// Quantity; else 0), reason, item flags (bag rows: the bag word's, as Party's row flags; else 0). Labels:
// the cartridge's caption, item or hero name; Confirm "Yes", "No". Heroes lists every bag item of each
// listed hero (Repair's only the pieces with a repair or a refusal worth reading: no reason 4 or 5); Bag only the open bag's items; Quantity the buyer's or seller's
// bag (shown, never taken); a consumable's Recipient, after its recipient rows, every listed hero's bag
// (bag slot >= 0; shown, never taken). A hero with an empty bag has no row (stock buzzes). Patients: one
// row per roster hero. Fees and eligibility come from the Sanctum's own routines.
// reason (Accept and a pressing Tap only aim at an unusable row): 0 usable, 1 "Bag full", 2 not enough
// coins, 3 "we don't buy those" (no sale price), 4 not damaged (nothing to repair), 5 not repairable
// (wrong kind), 6 "Locked" (worn and cursed: it won't come off), 7 "Can't carry more" (Recipient: the hero's
// stack of it is full; a free slot would not help), 8 "Needs no healing" (Patients: the Sanctum's
// eligibility says no; Services: no listed hero needs it). The inn's and the donation's Yes is 2 when the
// price is above the coins (stock refuses after Yes).
// cards, kTownCard words each, one per listed hero in the shop's roster order, names two each (the
// hero's name, then the worn piece's name or ""): hero ID; equip (-1 no verdict: category 0 or not
// Recipient; 0 "Cannot equip", which stock still sells after "Still want it?"; 1 can equip; 2 can equip,
// but the worn piece of its type is cursed, so stock skips "Equip it now?"; plus 4 when 1 or 2 and the
// offer itself is cursed: it locks when equipped); held (category
// 0 on Recipient: copies already carried; else -1); worn word (Recipient, category 1 or 2, can equip and
// the piece it replaces is not cursed: that piece, 0 none; else -1); then ATK, DEF and AGL, each before and
// after equipping the offer (stock's whole-hero totals; -1 without a comparison, as for "Cannot equip" or a
// cursed piece worn). Recipient's cards follow its rows. Quantity, a shop's Confirm for "Still want it?" and
// "Equip it now?", and a shop Message after a choice list only the chosen hero's card, as it was when chosen
// on Recipient (else bare: hero ID, then -1s; a Message's held count is the bag's now). After the cards'
// names, one more: the cartridge's "You have" caption that stock shows before a count ("" unknown or at an
// inn or Sanctum). On the inn's and Sanctum's Services, Patients, Confirm and Message
// pages instead (names: the hero's name, then ""): hero ID; HP; max HP; PP; max PP (the
// record's, live); the fee of each of the four services (-1 not needed); -1. The donation lists only its
// patient. Other shop pages list every roster hero's bare card.
// item: the header item word's name from the cartridge, "" for none; Patients and the donation: the
// service's caption from the Sanctum's icons (read from the cartridge, "" when not found). descriptions, one per row: the
// row item's description line from the cartridge, "" for none (Services, Confirm).
// Requests: CompanionRequest Surface Town, opening = snapshot. Aim value = row index (Quantity: the
// count) moves the stock cursor; Accept = Aim then A; Tap = Aim, or A when that row is aimed already
// (Heroes: aims the hero and, on A, opens the bag at that item and presses A there too; Patients: hero
// cards, a first Tap aims and a second presses A); Back = B on
// every page but Message and None; Continue = A on Message (none on the repair's busy
// Message, asked 4: the hammer runs on its own). Requests on another snapshot are dropped.
enum { kTownHeader = 13, kTownRow = 8, kTownCard = 10 };
struct CompanionTownPanel {
    int snapshot = 0, page = 0, cursor = -1;
    std::string title, item;
    std::vector<int> header, rows, cards;
    std::vector<std::string> labels, names, descriptions;
    bool operator==(const CompanionTownPanel&) const = default;
};
// open_town: the visit's first snapshot, turning the companion (and android_companion_showing) to Town.
bool android_set_town_panel(const CompanionTownPanel& panel, bool open_town);
// The Journal panel: the Djinn page and the Treasure page in one snapshot (companion_journal.h), from the
// stock trackers and their settings. A new snapshot id comes with a new companion view or a changed flag,
// never with a row or a found Djinni; anything else that differs is sent again under the same id.
// flags: kCompanionJournalShowAll (the stock tracker's Show all) | kCompanionJournalChestsOnly (its Chests only).
// Djinn: per_element Djinn per element; djinn, one word per slot, element-major: the element 0-3 whose
// picture stock draws there (the reward's: in a Random Djinn run a spot can give another element's Djinni)
// | 4 found | 8 named (found, or Show all). elements: the four element names. names, per slot: the name line
// ("✓ " before a found one, "Unfound Djinni" when not named, ", <Element>" after a shuffled reward's name),
// labels, per slot: the bare name the cell shows under its picture when named (sent either way, so the
// cells keep one width through Show all),
// locations: where the slot's Djinni is found.
// Treasure: location, the Map's published location; area, the place's name ("No tracked treasure here"
// outside one); progress ("Chests  2/5", "" outside a place); rows, labels one each, and keys: > 0 a chest
// that starts a Map route (CompanionRequest Map, value location, action the key), < 0 a passive entry
// (its negated key), 0 a room heading; selected, the chosen chest's key (0 none).
// chests_only: the "Chests only" label. open_map: a Journal chest route just started; Java turns to Map.
// Requests: CompanionRequest Surface Journal, opening = snapshot, action Tap, value kCompanionJournalShowAll
// or kCompanionJournalChestsOnly, plus kCompanionJournalWanted to turn it on. Other snapshots are dropped.
enum { kCompanionJournalShowAll = 1, kCompanionJournalChestsOnly = 2, kCompanionJournalWanted = 0x100 };
struct CompanionJournal {
    int snapshot = 0, flags = 0, per_element = 0;
    std::vector<int> djinn;
    std::vector<std::string> elements, names, labels, locations;
    int location = 0, selected = 0;
    std::string area, progress, chests_only;
    std::vector<std::string> rows;
    std::vector<int> keys;
    bool operator==(const CompanionJournal&) const = default;
};
bool android_set_journal(const CompanionJournal& journal, bool open_map);
// The Djinn pictures stock draws, one 32 x 32 per element (id 0-3), as android_set_battle_art's.
bool android_set_journal_art(const CompanionBattleArt& djinn);
// The Party panel: one hero block per joined member and one row per learned Psynergy, bag item,
// item action and Djinni, an order row per hero and a shortcut row per assignable spell, front then
// reserve. Requests name `snapshot`; `field` is zero while the field is closed.
// heroes, 15 words each: id, reserve, level, HP, max HP, PP, max PP, 8 condition icons (-1 after).
// rows, 21 words each: hero index into names, kind (1 Psynergy, 2 Item, 3 Give, 4 Equip, 5 Remove,
// 6 Djinni Set or Standby, 7 Djinni Give or Trade, 8 Djinni, 9 Order, 10 Shortcut), icon key (-1 none;
// a Djinni's element), PP cost (-1 none), item count, flags (1 equipped, 2 broken, 4 newly found, 8
// Djinni set, 16 Djinni recovering, 32 the L shortcut, 64 the R shortcut), target (0 display-only, 1 one hero, 2 whole party, 3 field), group
// (0 none, 1 Revive, 2 Cure poison, 3 HP one ally, 4 HP party, 5 PP, 6 other ally), state (0
// usable, 1 too little PP, 2 nobody it can take, 3 field closed), the bitmask of hero IDs it can
// take now (whole party: those it affects), a second mask of hero IDs (Give: those the game
// refuses with its reason; Djinni Give or Trade: those that take it without a trade), the first
// of its notes (-1 none; one per hero in `names` order), its bag slot or Djinni ID (a display or
// spell slot for Psynergy and Shortcut, the order slot for Order), then one word per hero in `names` order (Give: the largest quantity |
// the recipient's exchangeable bag slots << 5). A bag item's or Djinni's actions are the rows of
// the same hero and slot. labels and descriptions hold each row's name and the game's line ("" when none).
// Order: its mask holds every other joined hero, the heroes it can exchange places with. Shortcut: the
// spell its hero can be given on L or R (stock's list); shortcuts holds the current L and R ("" none).
// status, per hero in `names` order: its Status page word count, its name count, then the words
// (companion_party::status_page); status_names holds each hero's names (status_names) in turn.
struct CompanionPartyPanel {
    enum { HeroWords = 15, RowWords = 21 };
    // Request targets beside hero IDs (CompanionRequest).
    enum { WholeParty = 8, Field = 9, ShortcutL = 11, ShortcutR = 12 };
    // A Tap value's flag that only aims a hero to open its choices, and its aim token's place (1 to Tokens).
    enum { ChoiceAim = 1 << 27, TokenShift = 28, Tokens = 7 };
    // A bag piece's item flags (companion_party::item_flags): rows, Status page items and Town's bag rows.
    enum { ItemWorn = 1, ItemBroken = 2, ItemNew = 4 };
    int snapshot = 0, field = 0;
    std::vector<std::string> names, labels, descriptions, notes, status_names, shortcuts;
    std::vector<int> heroes, rows, status;
};
bool android_set_party_panel(const CompanionPartyPanel& panel);
// The Party aim a Tap made, for the snapshot and request value it answers with its token << TokenShift:
// the game's refusal (refused, one line) or one card per hero the action changes (its name, then the
// changes); none for a Use or a hero's choices. Value -1 ends the aim after a confirming Tap.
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
    // Each pin's tag on the chart and legend: 0 none, a number, or LetterTag + i for the letter 'A' + i.
    enum { LetterTag = 1 << 16 };
    std::vector<int> tags;
    std::string caption; // the hint beside the chart: a picker's title, progress or the next action
    std::string step;    // the route's destination or current step, on the caption line
    // Toward the next step in eighths of a turn clockwise from east, Arrived, or -1 for none.
    enum { Arrived = 8 };
    int bearing = -1;
    std::vector<int> actions;
    std::vector<std::string> action_labels;
    // Each chest or exit action after Back carries its chamber picture index,
    // x and y on the 128 × 96 tile, tag (as `tags`), and these display flags.
    enum { Current = 1, Chest = 2 };
    std::vector<std::string> chambers;
    std::vector<int> chamber_pins;
    std::vector<int> walk; // remaining street or aisle, in pairs of chart coordinates
    int stop = -1;         // the walk point (pair index) where the current leg ends; -1: the last point
    bool operator==(const CompanionMapSnapshot&) const = default;
    void add(int id, std::string label) {
        actions.push_back(id);
        action_labels.push_back(std::move(label));
    }
};
// `pixels` (width × height) is sent when the art is new; `pictures` when a picker's chambers change.
bool android_set_map_panel(const CompanionMapSnapshot& map, const std::uint16_t* pixels,
                           const std::vector<std::uint16_t>* pictures);
// The menu font for the companion's text. Java asks `translate` for each label's text by its English key
// (CompanionGame.translate) while it builds the skin.
bool android_set_companion_skin(const std::uint8_t* tiles, const std::uint8_t* widths,
                                const std::uint16_t* palette, const char* (*translate)(const char*));

// Companion gestures travel on SDL's event queue to the owning game pump.
// A touch on a companion surface, made on the snapshot `opening` names (zero is none).
// Battle: a battle opening (companion_battle_opening.h), an action below and its value.
// Map: the Map snapshot sent with android_set_map, the route as action (zero returns
// to the party) and the published location as value.
// Party: the Party panel snapshot, Accept, and row | target << 12 | extra << 16 as value (target
// is a hero ID, 8 for the whole party, 9 for the field, 11 or 12 for a Shortcut row's L or R; an
// Order row's target is the hero it exchanges places with). A row on one hero (Use, Give, Equip,
// Remove, Djinn) takes Tap, which carries the token of the aim drawn when the press began
// (CompanionPartyPanel TokenShift, 0 none): native aims (Give, Equip, Remove and Djinn preview), or
// confirms the aim that token and value name. ChoiceAim only aims the hero. extra: Give quantity |
// (bag slot + 1) << 5 for an exchange; a Djinni trade's returned Djinni ID + 1.
// Town: the shop's Town panel snapshot (CompanionTownPanel), an action below and its value.
// Journal: the Journal snapshot (CompanionJournal), Tap and a toggle.
// Settings: opening 1 (the host's settings have no snapshot), a CompanionSetting and the wanted value.
struct CompanionRequest {
    enum Surface { Battle, Map, Party, Town, Journal, Settings, Surfaces };
    enum {
        Aim = 1,  // move the cursor to value, a row or a unit ID
        Accept,   // move the cursor to the row and press A
        Tap,      // aim the target, or press A if it is aimed already
        Back,     // press B
        Continue, // press A in a message
    };
    int opening = 0, action = 0, value = 0;
};
bool android_read_map_event(const SDL_Event& event);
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

// A Settings request's action (CompanionSettingsPanel). The value: Volume's level, 1 to turn a switch on and 0
// off, Mode's or Aspect's index; Menu opens the stock Settings menu.
enum class CompanionSetting { None, Volume, Mute, Fps, Sharp, Vsync, Mode, Aspect, PuzzleHints, Menu, Dropped };
namespace gbarecomp { struct ConfigUiState; }
// Sets the value a pending Settings request asks for (never a toggle) and returns its control, None for no
// request. Dropped: a request was dropped unapplied (expired, replaced, or dropped with the companion's input).
// The caller opens the menu for Menu, and sends the companion the true values again after any.
CompanionSetting android_take_settings(gbarecomp::ConfigUiState& settings);
// Takes a pending Settings Menu request, true when there was one to open the menu for.
bool android_take_menu_request();
bool android_set_companion_audio(int volume, bool mute, int max_volume);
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

// The game pump's calls (host_window.cpp). A companion event: 0 not one, else read; kCompanionOpenMenu when
// it carried a Settings Menu request to open the stock menu for (taken only outside the quit prompt).
enum { kCompanionEventRead = 1, kCompanionOpenMenu };
int android_read_companion_event(const SDL_Event& event, bool quit_modal);
// After the stock input mask: drops the companion's input while the host owns it (`owned`, which Java hears)
// and on a state load, takes a Settings request (opening the stock menu for Menu, and sending the companion
// the true values again after any), and returns `keys` with a companion battle key held.
std::uint16_t android_pump_input(std::uint16_t keys, bool owned, bool load_slot, gbarecomp::ConfigUiState& settings);
// Send the companion the host's audio and display settings when they or the view changed; the display labels
// (`mode_labels`, the view aspects) go in the menu's words. Forget: replaced labels are sent again.
void android_publish_companion_audio(int volume, bool mute);
void android_publish_companion_display(const CompanionDisplayState& display, const char* const* mode_labels);
void android_forget_companion_display();
// The title's menu font and the menu's words (config_ui_set_menu_art, any thread): kept here and sent to each
// view by the pump's publish; new art is sent again.
void android_set_companion_skin_art(const std::uint8_t* tiles, const std::uint8_t* widths,
                                    const std::uint16_t* palette, const char* (*translate)(const char*));
void android_publish_companion_skin();
