// Golden Sun: The Lost Age -- the runner's features, one declaration each.
// Every src/tla_*.cpp includes this, so a definition that drifts from its
// declaration fails to compile.
#pragma once

#include "tla_rom_version.h"
#include "frame_history.h"
#include <cstdint>
#include <functional>
#include <string>

#include "game_options.h"
#include "../../shared_game/instant_text.h"
#include "../../shared_game/save_files.h"

namespace gbarecomp { struct RunOptions; struct HistoryFrame; }

void tla_install_gs_save_import(gbarecomp::RunOptions& options, bool headless);
bool tla_gs_save_import_text(std::uint32_t text_id, std::string& out);
bool tla_gs_save_import_visible();
bool tla_gs_save_import_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);

// src/tla_custom_battle.cpp: Battle Mode's chosen opponents (The Broken
// Seal's Custom Battle rules, this game's addresses). Install sets the ROM
// patch that prepares complete monster artwork.
void tla_install_custom_battle();
void tla_custom_battle_on_entry(std::uint32_t pc);
bool tla_custom_battle_text(std::uint32_t text_id, std::string& out);
bool tla_custom_battle_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);
void tla_custom_battle_reset();

// src/tla_save_files.cpp: nine save files on the game's own file screens
// (one copy with The Broken Seal, shared_game/save_files_picker.h).
void tla_install_save_files(gbarecomp::RunOptions& options);
void tla_save_files_on_entry(std::uint32_t pc);
// The scrollbar goes on `layer`; red Challenge files recolour `picture`,
// null when the field renderer already did (tla_save_files_red_rows).
bool tla_save_files_paint(std::uint8_t* layer, std::uint8_t* picture,
                          std::uint32_t width, std::uint32_t height);
gsr::save_files::RedRows tla_save_files_red_rows();
// "No autosaved data" on an empty Autosave row (save_files_picker.h).
bool tla_save_files_text(std::uint32_t text_id, std::string& out);

// Overworld Retreat's visited-town picker, under Better Field Psy.
void tla_install_retreat_travel(gbarecomp::RunOptions& options);
bool tla_retreat_travel_on_entry(std::uint32_t pc);
void tla_retreat_travel_reset();
// The destination list goes on `layer`. `keep` is the shown picture, kept
// and shown again over the native map's own frames; null when the card draws
// those frames again from the last capture (tla_retreat_hold_frame).
bool tla_retreat_travel_paint(std::uint8_t* layer, std::uint8_t* keep,
                              std::uint32_t width, std::uint32_t height);
// The native map runs unseen: show the last world view again.
bool tla_retreat_hold_frame();

// Radial Psynergy menu and the L2/R2 field shortcuts (hotkeys; one copy with
// The Broken Seal, shared_game/radial_psynergy.h).
void tla_install_radial_psynergy(gbarecomp::RunOptions& options);
bool tla_radial_psynergy_on_entry(std::uint32_t pc);
void tla_radial_psynergy_reset();
bool tla_radial_psynergy_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);

// src/tla_enemy_hp_bar.cpp: the enemy's HP over its name while choosing a
// target (F1 switch; one copy with The Broken Seal, enemy_hp_bar.h).
void tla_install_enemy_hp_bar();
void tla_enemy_hp_bar_on_entry(std::uint32_t pc);

// src/tla_trackers.cpp: the Djinn Tracker and Treasure Tracker windows (F1
// switches; one copy with The Broken Seal, trackers.h). Sample once per frame.
void tla_install_trackers();
void tla_trackers_sample();
bool tla_enemy_hp_bar_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);
void tla_gs_save_import_on_entry(std::uint32_t pc);

// game_options.ini, the runner's own options: engine game_options.h.

// src/tla_ram_images.cpp: routines the game copies into RAM buffers.
void tla_install_ram_images();

// src/tla_text_speed.cpp: Instant text, a fourth Message-speed choice.
void tla_install_text_speed(gbarecomp::RunOptions& options);
bool tla_text_speed_text(std::uint32_t text_id, std::string& out);

// src/tla_walk_speed.cpp: Walk Speed (the engine's walking-speed setting).
void tla_install_walk_speed(gbarecomp::RunOptions& options);
// Walk through walls (F1 > Cheats) and the F1 Game page switches. Chains in front of the branch
// hook, so it is installed after the hooks that do not chain.
void tla_install_walk_through_walls(gbarecomp::RunOptions& options);

// Allocation slot table 0x03000000 + id (allocator 0x08014CC0): slot 0x24
// is non-zero exactly during battles, entry fade included (measured over a
// replay, frames 2542-3295 of 3424 with title, menus, field and cutscenes,
// and the save-state battle bench, frames 10021-11771).
constexpr std::uint32_t kTlaBattleSlot = 0x03000024u;

// The window system's block, [slot 0x3C]: + 8 is its 32x32 map of BG0,
// written during the frame and flushed to BG0 at VBlank (settings page,
// src/tla_gpu_field.cpp's room copy).
constexpr std::uint32_t kTlaWindowBlockSlot = 0x0300003Cu;
constexpr std::uint32_t kTlaWindowMapOffset = 0x8u;

// The current map number: 0 between rooms, 1 on the title screen, else the
// room (44 in Madra).
constexpr std::uint32_t kTlaMapIdAddr = 0x02000428u;

// src/tla_battle_speed.cpp: battle speed Off/2x/4x (Select steps it); field Psynergy casts
// at 2x (Better Field Psy).
void tla_install_battle_speed(gbarecomp::RunOptions& options);
bool tla_battle_speed_active();
bool tla_battle_spell_setup_frame();
// Faster Psynergy's parts (shared_game/field_psynergy_options.h).
bool tla_field_psy_reveal();
bool tla_field_psy_retreat();

// src/tla_encounters.cpp: Encounters (settings page two).
void tla_install_encounters(gbarecomp::RunOptions& options);
int tla_encounter_rate();
void tla_set_encounter_rate(int rate);

// src/tla_settings_page.cpp: the Pause menu's Quality of Life menu.
void tla_install_settings_page(gbarecomp::RunOptions& options);
bool tla_settings_page_overlay_visible();
bool tla_settings_page_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);

// src/tla_new_game.cpp: the New Game checklist (Hard Mode, Challenge Mode,
// Random Psynergy) and the two modes' hooks (one copy of their rules with
// The Broken Seal, shared_game/challenge_mode.h and random_psynergy.h).
void tla_install_new_game(gbarecomp::RunOptions& options);
// True when the routine was answered (the caller stops there).
bool tla_new_game_on_entry(std::uint32_t pc);
bool tla_new_game_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);
void tla_new_game_reset();
// The import took a Broken Seal file; `bytes` = its payload +0x30..+0x3F (the
// run's blocks). A randomized run then goes on in this game.
void tla_new_game_imported_run(const std::uint8_t* bytes);
void tla_new_game_draw_page();
// Scaled difficulty is on for the loaded file (tla_new_game.cpp).
bool tla_scaled_difficulty();
// The Treasure Tracker's planned reward for a field treasure flag (Random
// Treasure): item ID or coins, 0 when none (shared_game/treasure_randomizer.h).
unsigned tla_tracker_reward(unsigned flag);
unsigned tla_tracker_gift(unsigned pack, unsigned item);
// Sets it (the settings screen's Difficulty row, tla_hard_mode.cpp).
void tla_set_scaled_difficulty(bool on);
// Left/Right on the settings screen's Difficulty row (tla_hard_mode.cpp).
void tla_difficulty_row_keys(std::uint32_t row, std::uint32_t repeat);
// Show the checklist before the transfer question; fresh-only modes take
// the game's No path. True when this entry was answered by the hook.
bool tla_new_game_import_question(std::uint32_t pc);
// Random Weapons: a weapon's description, naming its new unleash.
bool tla_random_weapons_text(std::uint32_t text_id, std::string& out);
// A file's four Challenge Mode bytes (payload +0x28): a Challenge file.
bool tla_challenge_bytes(const std::uint8_t* bytes);

// src/tla_hard_mode.cpp: Hard Mode (tougher enemies), chosen on the New Game
// checklist and in place of Auto-Sleep.
void tla_install_hard_mode(gbarecomp::RunOptions& options);
void tla_hard_mode_on_entry(std::uint32_t pc);
bool tla_hard_mode_text(std::uint32_t text_id, std::string& out);

// src/tla_local_music.cpp: Local music (album recordings in place of songs).
void tla_install_local_music(gbarecomp::RunOptions& options);
void tla_local_music_on_entry(std::uint32_t pc);
void tla_local_music_on_savestate_load();

// src/tla_cheat_menu.cpp: the cheat menu (F11): Infinite HP/PP and the
// Experience, Coins and Drop Chance multipliers.
void tla_install_cheat_menu(gbarecomp::RunOptions& options);

// src/tla_spell_sparks.cpp: spell sparks the game skips past its canvas,
// handed to the spell-effect capture for the margins.
void tla_install_spell_sparks(gbarecomp::RunOptions& options);

// src/tla_spell_mesh.cpp: spell triangles past the canvas, at the
// rasterizer's entry (called from tla_gpu_field_on_entry).
void tla_spell_mesh_on_entry(std::uint32_t pc);

// src/tla_text.cpp: text drawn in place of the game's own lines, from the
// tla_*_text answers; the menu font for the runner's own windows (pixel 1
// letter, 3 shadow, 4 background).
void tla_install_text(gbarecomp::RunOptions& options);
// Function entries: a replacement restarts with each pass over its line.
void tla_text_on_entry(std::uint32_t pc);
constexpr std::uint8_t kTlaGlyphLetter = 1u, kTlaGlyphShadow = 3u,
                       kTlaGlyphBackground = 4u;
void tla_publish_menu_art();
std::uint8_t tla_menu_glyph(unsigned char code, int gx, int gy);
std::uint32_t tla_menu_text_width(const std::string& text);
void tla_menu_draw_text(const std::string& text, int x, int y,
                        const std::function<void(int, int, std::uint8_t)>& put);
void tla_menu_paint_window(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height,
                           int tile_x, int tile_y, int tiles_w, int tiles_h);
// The menu window's 16 colours (live bank 15, else the last seen).
const std::uint16_t* tla_menu_window_palette();
// put(x, y, index): one native pixel in those colours (0 transparent).
std::function<void(int, int, std::uint8_t)> tla_menu_pixel_writer(
    std::uint8_t* rgb, std::uint32_t width, std::uint32_t height);
void tla_menu_paint_text(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height,
                         const std::string& text, int x, int y);

// Settings page one: the cursor row (halfword at screen + 0x574), and the value
// column the word rows use (Message speed, Hard Mode), cleared from x 0x54 and
// centred on 0x7C where the rows' icons were. The Auto-Sleep row's value clear
// `movs r1,#0xa0` is at 0x08040350.
constexpr std::uint32_t kTlaSettingsCursorRowOffset = 0x574u;
constexpr std::uint32_t kTlaValueClearX = gsr::instant_text::kCaptionClearX,
                        kTlaValueCentreX = gsr::instant_text::kCaptionCentreX;
const std::uint32_t kTlaAutoSleepClearXPc = TLA_ROM(0x08040350u);
// The Arabic patch mirrors that screen: labels end at x 0xC8 with the icons to
// their left, so the word column is mirrored within the window too: cleared
// from 0 to 0x74 (0xC8 - 0x54) and centred on 0x4C (0xC8 - 0x7C). The clears'
// ends are `movs r3,#0x28` in both rows (#0xC8 in English), hooked only there.
constexpr std::uint32_t kTlaMirroredClearEnd = 0x74u, kTlaMirroredCentreX = 0x4Cu;
const std::uint32_t kTlaMirroredClearEndPc[2] = {TLA_ROM(0x08040302u), TLA_ROM(0x08040354u)};
inline std::uint32_t tla_value_clear_x() { return tla_rom::arabic() ? 0u : kTlaValueClearX; }
// A word row's value: armed when the game loads the row's value text, then
// drawn once in its place (src/tla_text.cpp).
struct TlaValueCaption {
    std::string text;
    std::uint32_t id = 0;
    unsigned armed = 0;  // decodes still to answer
    // The word, with "< " / " >" while the cursor is on the row.
    void arm(std::uint32_t text_id, const char* word, bool selected);
    // Answers the text decoder for `text_id`, once a decode it was armed for.
    bool take(std::uint32_t text_id, std::string& out);
    // The draw x that centres it on the value column.
    std::uint32_t draw_x() const;
};

// src/tla_widescreen.cpp: the expanded view's camera and characters.
void tla_install_widescreen(gbarecomp::RunOptions& options);
// window_open: a game window (menu) is showing this frame.
void tla_widescreen_frame(bool window_open);
void tla_widescreen_on_savestate_load();
// Function entries the expanded view watches (the camera follow).
void tla_widescreen_on_entry(std::uint32_t pc);
// Rows the expanded view's camera rule holds the camera from where the game
// put it (+ below), 0 when the game's own camera is in effect.
int tla_camera_hold_y();
// Room bounds (pixels; x then y) the camera rule keeps after the game
// narrowed them mid-map; the margins show that wider area too.
bool tla_camera_kept_bounds(bool kept[2], int lo[2], int edge[2]);

// src/tla_sprite_memory.cpp: a second sprite page for field people in the
// expanded view. The branch hook answers -1 for any other pc. The frame hook
// says whether the page is mapped; tile gives a sprite
// record's full tile number, or -1.
int tla_sprite_memory_branch(std::uint32_t pc, std::uint32_t original,
                             std::uint32_t* out_decision);
bool tla_sprite_memory_frame(bool expanded);
int tla_sprite_memory_tile(std::uint32_t record, std::uint16_t attr2);
// Custom Battle's crowded fights: function entries (marks battle fighters on
// the page), a battle sprite's full tile or -1, and a loaded state's page.
void tla_sprite_memory_on_entry(std::uint32_t pc);
int tla_sprite_memory_battle_tile(std::uint16_t attr0, std::uint16_t attr2);
void tla_sprite_memory_restore();

// src/tla_gpu_field.cpp: draw the field with the graphics card.
void tla_install_gpu_field();
void tla_gpu_field_on_entry(std::uint32_t pc);
// Select map: skips the game's unpack of a map row past its table (see
// tla_flat_map::past_table). True when that call was answered.
bool tla_flat_map_on_entry(std::uint32_t pc);
bool tla_gpu_field_present(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height,
                           gbarecomp::HistoryFrame& frame, bool synchronous,
                           bool direct_ok,
                           const gbarecomp::SceneSnapshot* held = nullptr);
void tla_rewind_reset();
// This frame's capture for the F12 history (null: none); its TLAGPUF2
// bytes are made only when a capture is saved.
std::shared_ptr<const gbarecomp::SceneSnapshot> tla_gpu_field_snapshot(
    std::uint32_t width, std::uint32_t height, std::uint64_t* scene_frame = nullptr);

// src/tla_rewind.cpp: F12 saves the last 2 seconds of frames.
void tla_install_rewind();
void tla_paint_text(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height,
                    int x, int y, const char* text, int advance = 6);
