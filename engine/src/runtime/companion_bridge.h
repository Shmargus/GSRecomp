// The companion screen: what a second display shows beside the game (the AYN
// Thor's bottom screen, GameActivity.java's CompanionPresentation).
//
// Three parties:
//   - The game (emulation thread) publishes its part as a JSON object: the
//     party, Djinn, items, field Psynergy (shared_game/companion_screen.h).
//   - The host window (pump, each frame) tells it the engine's state (fast
//     forward, menu) and carries out the engine's actions: save or load a
//     state, fast forward, open the menu.
//   - The Java side polls a snapshot ~10 times a second and sends taps back
//     as actions. Game actions (cast a Psynergy) wait for the game to take
//     them at a safe point; engine actions are taken by the pump.
//
// Everything is guarded here, so any thread may call any function.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gbarecomp::companion {

// --- the game's part (emulation thread) ------------------------------------
void publish_game(std::string json_object);

// Pictures the screen asks for by name ("hero:3"): ARGB, row-major. Kept
// until replaced, so the game publishes each once.
void publish_picture(const std::string& key, int width, int height,
                     std::vector<std::uint32_t> argb);
bool has_picture(const std::string& key);
// "GSRP", u16 width, u16 height (little-endian), then width*height ARGB words
// (little-endian); empty when there is no such picture.
std::vector<std::uint8_t> picture_bytes(const std::string& key);

struct GameAction {
    int kind = 0;
    int arg = 0;
    std::int64_t at_ms = 0;  // steady clock, for dropping stale taps
};
// kCast: field Psynergy id. kHeal: ability | target << 16 (target 9 = the
// whole party). kUseItem: slot | user << 4 | target << 8 | item << 12.
enum GameActionKind : int { kCast = 1, kHeal = 2, kUseItem = 3 };
std::vector<GameAction> take_game_actions();
std::int64_t now_ms();

// --- the engine's part (host window pump) ----------------------------------
enum EngineAction : unsigned {
    kToggleFastForward = 1u << 0,
    kOpenMenu = 1u << 1,
    kOpenSaveStates = 1u << 2,
};
unsigned take_engine_actions();
void set_engine_state(bool fast_forward, bool menu_open);

// --- whether it is shown ----------------------------------------------------
// F1 > Video > Screen > "Second screen" (the game's game_options.ini, so each
// game keeps its own): on unless the player turns it off. The Java side asks
// a few times a second, so the screen comes and goes as the box is ticked.
inline constexpr const char* kOptionScreen = "SecondScreen";
bool screen_enabled();
// The Java side has a second display to show it on (the menu offers the
// setting only then).
bool display_present();

// --- the screen's side ------------------------------------------------------
// The whole snapshot the screen draws, as UTF-8 JSON.
std::string snapshot_json();
// A tap: "cast" id, "heal" and "use" (GameAction's packing), "save" slot,
// "load" slot, "slot" n, "ff", "menu", "states".
void action(const std::string& kind, int arg);

// Android: register GameActivity's companion natives and tell it the game is
// up. Call once, on the game thread, after SDL has its activity.
void android_register();

}  // namespace gbarecomp::companion
