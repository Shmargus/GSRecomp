// runtime.h: glue that game binaries link against.
//
// Owns lifecycle: ROM load + hash verify, BIOS load, CPU + bus + PPU
// init, scheduler start, debug server start, main loop. The generated
// C from gba_recompile expects this header to provide the dispatch
// entry points and host-platform helpers it calls into.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gbarecomp {

// Per-game built-in defaults baked into a game runner at compile time.
// Lets a standalone release .exe ship
// without a sibling game.toml: the runtime falls back to these
// values when no TOML is found and no CLI override is supplied.
//
// All fields are optional. A null pointer / 0 means "no built-in" and
// the runtime keeps whatever it would have used otherwise (BIOS
// constants from GbaBios, empty ROM hash that forces the user to
// provide --config or --rom-sha1).
struct RunOptions {
    const char*   builtin_game_name = nullptr;
    const char*   builtin_rom_sha1  = nullptr;
    std::uint32_t builtin_rom_crc32 = 0;

    // True: run in no-BIOS mode unless `--bios <path>` is given on the
    // command line (GBARECOMP_NO_BIOS still overrides either way). False
    // keeps the BIOS-backed default. A build without the recompiled BIOS
    // (GBARECOMP_LINK_BIOS off) always runs without one.
    bool no_bios_by_default = false;

    // Game-owned host-only save storage kept beside the cartridge chip, in
    // bytes (Golden Sun files 4-9). 0 = none. Persisted next to the .sav and
    // carried in save states; see gba/save_extension.h.
    std::size_t save_extension_bytes = 0;

    // Optional read-only game observer for exact, hash-gated function-entry
    // research. Installed only when the loaded ROM SHA-1 equals
    // builtin_rom_sha1, and chained with the runtime's existing debug hook.
    // It must never alter guest state; nullptr keeps the normal fast path.
    void (*function_entry_observer)(std::uint32_t entry_pc) = nullptr;

    // Optional game-owned value overrides for the exact THUMB ALU-immediate
    // and literal-load sites the game's recompiler config opts in. Installed
    // at startup under the same ROM-identity gate as function_entry_observer;
    // nullptr leaves every generated site with its original value.
    int (*thumb_alu_immediate_override)(std::uint32_t instruction_pc,
                                        std::uint32_t original_value,
                                        std::uint32_t* out_value) = nullptr;
    int (*thumb_literal_override)(std::uint32_t instruction_pc,
                                  std::uint32_t original_value,
                                  std::uint32_t* out_value) = nullptr;
    int (*conditional_branch_override)(std::uint32_t instruction_pc,
                                       std::uint32_t original_decision,
                                       std::uint32_t* out_decision) = nullptr;
    // Optional game-owned SWI skip (runtime_arm.h RuntimeSwiOverride),
    // installed under the same ROM-identity gate.
    int (*swi_override)(std::uint32_t return_pc,
                        std::uint32_t swi_num) = nullptr;

    // Cart entry the boot HLE hands off to instead of 0x08000000. 0 keeps the
    // cartridge's own reset vector. A game whose vector runs a loader before
    // the actual code can set the address the loader would eventually reach.
    std::uint32_t cart_entry = 0;

    // Optional game-owned pause request, polled once per host input pump
    // (same cadence as the Pause hotkey). Lets game-owned tooling (e.g. a
    // function-call tracer) drive the SAME host_paused gate the hotkey
    // uses, instead of adding a second, competing pause path. Return true
    // and write the desired paused state to *out_paused to request a
    // change; return false to make no request this pump. nullptr keeps the
    // normal fast path (one null-pointer check).
    bool (*pause_request_poll)(bool* out_paused) = nullptr;

    // A game-owned menu drawn by the game over the paused picture (Golden
    // Sun's cheat menu). The three hooks are:
    //   - game_menu_toggle runs when the Cheat Menu hotkey is pressed. The
    //     game then asks for the pause itself through pause_request_poll.
    //   - keyinput_filter sees each pump's keys before the guest and returns
    //     what the guest gets, so a menu can take the keys and keep them from
    //     the game.
    //   - paused_overlay paints over a copy of the frozen frame on every pump
    //     while the host is paused.
    // All are nullptr by default, which leaves the run loop exactly as it was.
    void (*game_menu_toggle)() = nullptr;
    std::uint16_t (*keyinput_filter)(std::uint16_t keyinput) = nullptr;
    void (*paused_overlay)(std::uint8_t* rgb, std::uint32_t width,
                           std::uint32_t height) = nullptr;

    // Extended view is a game-owned enhancement capability, not a generic
    // emulator toggle. Values above the native 240x160 are the opt-in; the
    // default therefore makes stale config/environment settings inert.
    std::uint16_t max_view_width = 240;
    std::uint16_t max_view_height = 160;

    // The selected view bounds an aspect-aware logical viewport. Opt-in keeps
    // legacy fixed and --resize-view policies unchanged for other games.
    bool aspect_view = false;

    // A separate extended-view policy for games whose logical width follows
    // the live host-window aspect ratio. This ceiling is deliberately not
    // max_view_width: opting into resize-driven view does not also authorize
    // fixed --view-width modes.
    // The launcher/CLI must explicitly opt in with --resize-view. An
    // accompanying --view-width may seed the initial windowed aspect, while
    // adaptive fullscreen follows the host display.
    std::uint16_t max_resize_view_width = 240;
    std::uint16_t max_resize_view_height = 160;
    bool resize_driven_view = false;

    // Optional game-owned view callback. Called after startup and every fixed
    // or adaptive geometry transition with all four margins; native mode
    // passes zero margins so a game can disable its expanded content path.
    void (*extended_view_init)(std::uint32_t extra_left,
                               std::uint32_t extra_right,
                               std::uint32_t extra_top,
                               std::uint32_t extra_bottom) = nullptr;

    // Optional game-owned ROM patch. Called once after the ROM is loaded and
    // its SHA-1 verified, before the bus sees it. It may change bytes and may
    // GROW the vector: data appended past the original end is served at
    // 0x08000000 + offset, and the total must stay within 16 MB.
    // Patch only data the game reads at run time (tables, text). Never patch
    // code or literal pools, because the translated code has those built in.
    void (*rom_patch)(std::vector<std::uint8_t>* rom) = nullptr;

    // ---- launcher-facing options, all optional ----
    // Games set these for the launcher. The engine itself reads only the
    // launcher_aspect_* vocabulary below; the launcher consumes the rest.
    const char* launcher_region = nullptr;      // display region, e.g. "USA"
    // The game's default game.toml path.
    const char* launcher_game_config = nullptr;
    const char* launcher_save_path = nullptr;   // explicit save file (game.toml
                                                // [save].path); null => <rom>.sav
                                                // derived from the seeded ROM
    // Keep an implemented extended-view mode out of the public launcher while
    // it is still being profiled. Explicit CLI/TOML opt-ins remain available.
    // Defaults true so existing games keep showing it.
    bool launcher_expose_widescreen = true;
    // Show recomp-ui's Adaptive view toggle for this game. Runtime support
    // (resize_driven_view + max_resize_view_width) is necessary but not
    // sufficient: every title must explicitly opt into the launcher surface
    // after its live-resize presentation has been validated.
    bool launcher_expose_adaptive_view = false;
    // Allow the in-game F1 menu to expose verified 2x scene interpolation.
    // Default false keeps unsupported games and acceptance builds faithful.
    bool frame_interpolation_available = false;
    // Allow the in-game menu to select exact 60/120 Hz host pacing. This is
    // presentation-only, default-off, and forcibly unavailable in strict runs.
    bool enhanced_timing_available = false;
    // >240/160 offers the launcher's fixed expanded-view toggle, mapped to
    // --view-width/--view-height when enabled. 0/240/160 = no expanded
    // surface shown. Games with MULTIPLE extended widths/heights use the
    // aspect vocabulary below instead (takes precedence when set).
    std::uint16_t widescreen_view_width = 0;
    std::uint16_t widescreen_view_height = 0;
    // Game-supplied aspect vocabulary for the launcher's aspect cycle
    // (EXPERIMENTAL-tagged). labels/view_widths/view_heights are parallel
    // arrays of num_aspects entries; index 0 must be the native 240x160 view.
    // The committed index maps to --view-width/--view-height at that index.
    // e.g. {"3:2 (Native)","9:5 (288 px)","12:5 (384 px)","6:2 (480 px)"}
    // with widths {240, 288, 384, 480}.
    const char* const*   launcher_aspect_labels = nullptr;
    const std::uint16_t* launcher_aspect_view_widths = nullptr;
    const std::uint16_t* launcher_aspect_view_heights = nullptr;
    int                  launcher_num_aspects = 0;
    // Box-art image path relative to the assets dir staged next to the exe;
    // null => the launcher's default "assets/img/boxart.tga". Multi-variant
    // repos stage one file per variant (e.g. "assets/img/boxart_firered.tga").
    const char* launcher_boxart = nullptr;
};

int run_game(int argc, char** argv, const RunOptions& opts = {});

// Ends the game at the next guest step, the same way as closing the window
// (the save is written), with run_game returning `code` instead of 0. For a
// game that hands over to another program (The Broken Seal's Seamless mode).
void request_exit(int code);

// Save-editor transaction on the host/game thread while paused. Writes the
// current battery file through normal persistence and updates its live flash
// copy together; stale snapshots and unfinished flash commands are refused.
bool update_flash_save(const std::vector<std::uint8_t>& expected,
                       const std::vector<std::uint8_t>& replacement,
                       std::string& error);
// The same for the battery extension (files 4-9), backed up beside its
// companion file.
bool update_extension_save(const std::vector<std::uint8_t>& expected,
                           const std::vector<std::uint8_t>& replacement,
                           std::string& error);

// True while the last attempt to store the battery save on the PC failed
// (full disk, unwritable folder); cleared once a retry stores everything.
bool save_write_failing();

// Covers the game's picture with black, for steps a game takes by itself that
// the player should not watch (Seamless mode). It fades over kVeilFadeMs, or
// changes at once when `immediately`; menus drawn over the picture stay
// visible. screen_veil_covered() is true once the picture is fully black.
inline constexpr int kVeilFadeMs = 300;
void set_screen_veil(bool covered, bool immediately = false);
bool screen_veil_covered();

// Runs the game's own routine at `pc` (bit 0 set = THUMB) from host code, as
// a `bl` with r0..r3 would, until it returns; `result` gets its r0. Every
// register is put back afterwards; what it changed in memory stays. While it
// runs nothing unwinds the guest: a HALT is waited out in place. Call from the
// emulation thread outside an interrupt (a function-entry observer is fine).
// False when the routine did not come back to the call.
bool guest_call(std::uint32_t pc, std::uint32_t r0, std::uint32_t r1,
                std::uint32_t r2, std::uint32_t r3, std::uint32_t* result);

// From a function-entry observer of `entry_pc`: that routine returns to its
// caller at once with r0 = value instead of running, as if the game itself
// had answered. For a question the game asks that we answer for the player.
void guest_return_now(std::uint32_t entry_pc, std::uint32_t value);

// Aspect ratio for game code (the Quality of Life menu). A request is applied
// by the host window on its next pump, the same way as a change in the F1
// menu. view_aspect_choices() is how many ratios can be picked right now: 0
// while the view size is Original (aspect only applies to Wide/Extra Wide).
void request_view_aspect(int aspect);
int  take_view_aspect_request();
void publish_view_aspect(int aspect, int choices);
int  view_aspect();
int  view_aspect_choices();

}  // namespace gbarecomp
