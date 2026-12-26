// The second screen of a dual-screen Android handheld: what it shows beside
// the game, and the taps it sends back.
//
//   - The game (emulation thread) publishes the party, Djinn, items and
//     Psynergy as a JSON object (shared_game/companion_screen.h).
//   - The host window (pump, each frame) publishes the savestate slots and
//     the engine's state, and carries out the engine's requests at the same
//     frame boundary as the F-keys.
//   - The Java side (GameActivity, CompanionView) polls a snapshot ten times
//     a second and sends taps as actions. A game action waits here until the
//     game takes it at a safe point.
//
// Everything is guarded, so any thread may call any function. Without a
// second display (every computer, most phones) showing() is false and nobody
// publishes anything.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "host_config_ui.h"

namespace gbarecomp::companion {

// --- whether it is shown ----------------------------------------------------
// F1 > Video > Screen > "Second screen", in the game's game_options.ini.
inline constexpr const char* kOptionScreen = "SecondScreen";
// A second display is connected: the menu offers the setting.
bool display_present();
// The player's choice. Until they choose: on when that display is a touch
// screen, off when it is not (a TV that shows a copy of the phone).
bool screen_enabled();
void set_screen_enabled(bool on);
inline bool showing() { return display_present() && screen_enabled(); }

// --- the game's part (emulation thread) ------------------------------------
void publish_game(std::string json_object);
// Text as a JSON string, for publish_game's object.
void append_string(std::string& json, const std::string& text);
// A picture the screen asks for by name ("hero:3"): 0xAARRGGBB, row-major.
// Kept, so each is published once.
void publish_picture(const std::string& key, int width, int height,
                     const std::vector<std::uint32_t>& argb);
bool has_picture(const std::string& key);
// How a tap went, shown on the second screen for a moment.
void report(bool ok, std::string text);

// kCast: field Psynergy id. kHeal: ability | target << 16 (target 9 = the
// whole party). kUseItem: slot | user << 4 | target << 8 | item << 12.
enum GameActionKind : int { kCast = 1, kHeal = 2, kUseItem = 3 };
struct GameAction {
    int kind = 0;
    int arg = 0;
    std::int64_t at_ms = 0;  // now_ms() of the tap, for dropping a stale one
};
std::vector<GameAction> take_game_actions();
std::int64_t now_ms();

// --- the engine's part (host window) ----------------------------------------
struct Requests {
    bool fast_forward = false;  // toggle
    bool menu = false;          // toggle
    int save_slot = 0, load_slot = 0;
};
Requests take_requests();
void set_engine_state(bool fast_forward, bool menu_open);
void set_savestate_times(const SavestateTimes& times);

// --- the screen's side (Java) -----------------------------------------------
// All it draws, as UTF-8 JSON.
std::string snapshot_json();
// A picture as "GSRP", u16 width, u16 height, then 0xAARRGGBB words (all
// little-endian); empty when there is none. "letter:<code>" is a letter the
// ROM draws itself (config_ui_set_private_letters).
std::vector<std::uint8_t> picture_bytes(const std::string& key);
// A tap: "cast" id, "heal" and "use" (GameAction's packing), "save", "load"
// and "slot" with a slot, "ff", "menu".
void action(const std::string& kind, int arg);

// Android, on the game thread once the window is open: gives GameActivity
// its native methods. Elsewhere nothing.
void android_register();

}  // namespace gbarecomp::companion
