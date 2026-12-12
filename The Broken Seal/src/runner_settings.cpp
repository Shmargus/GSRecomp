// Game options and the Psynergy speed-up.
// Split out of runner_main.cpp. Names shared with the other runner_*.cpp files
// are declared in runner_shared.h.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "cheat_menu.h"
#include "hard_mode.h"
#include "host_config_ui.h"
#include "view_config.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "settings_page.h"
#include "battle_speed.h"
#include "../../shared_game/battle_retarget.h"
#include "../../shared_game/battle_speed_level.h"
#include "runtime.h"
#include "runtime_bus_bridge.h"
#include "runtime_arm.h"
#include "rom_version.h"
#include "runner_shared.h"
#include "../../shared_game/quality_of_life.h"

namespace {
using namespace gsr_runner;

}  // namespace
namespace gsr_runner {
SettingsPageFont g_settings_font;
std::atomic<bool> g_settings_font_loaded{false};
// True from the settings screen's setup to its closing: Hard Mode's label
// and help text are replaced only then, never in dialogue.
bool g_settings_screen_text = false;

}  // namespace gsr_runner
namespace gsr_runner {
// Encounters: Normal / Half / Off, loaded from kOptionsFile at startup and
// saved there on each change.
std::atomic<int> g_encounter_rate{0};
bool g_encounter_skip_next = false;
}  // namespace gsr_runner
namespace {
std::string g_options_path = gsr::settings_page::kOptionsFile;

}  // namespace
namespace gsr_runner {
void load_game_options(const char* argv0) {
    using namespace gsr::settings_page;
    if (argv0 && *argv0) {
        const std::filesystem::path exe(argv0);
        if (exe.has_parent_path())
            g_options_path = (exe.parent_path() / kOptionsFile).string();
    }
    gbarecomp::game_options_load(g_options_path);
    const int encounters = gbarecomp::game_option_get(kEncounterKey, kEncounterNormal);
    if (encounters >= kEncounterNormal && encounters < kEncounterRateCount)
        g_encounter_rate.store(encounters);
    gsr::battle_speed_level::load();
    gsr::field_psy::load();
}
}  // namespace gsr_runner
namespace {

void save_game_options() {
    gbarecomp::game_option_set(gsr::settings_page::kEncounterKey,
                               g_encounter_rate.load());
}

}  // namespace
namespace gsr_runner {
// Emulation thread only: copies the menu font out of the ROM once.
void load_menu_font() {
    using namespace gsr::settings_page;
    if (g_settings_font_loaded.load(std::memory_order_acquire)) return;
    const std::uint32_t font = bus_read_u32(kAssetTable + kFontAsset * 4u);
    for (std::uint32_t i = 0; i < sizeof g_settings_font.tiles; ++i)
        g_settings_font.tiles[i] = bus_read_u8(font + i);
    for (std::uint32_t i = 0; i < sizeof g_settings_font.widths; ++i)
        g_settings_font.widths[i] = bus_read_u8(kGlyphWidthTable + i);
    gbarecomp::config_ui_set_menu_art(g_settings_font.tiles, g_settings_font.widths,
        gsr::cheat_menu::kDefaultWindowPalette);
    g_settings_font_loaded.store(true, std::memory_order_release);
}

void note_settings_loop_frame() {
    load_menu_font();
}

// Sound effects that our menus play with the game's own call (settings_page.h
// kSoundPc). A sound is queued where the menu acts, and played at the next
// entry to the frame routine, where a guest call is safe. Emulation thread.
std::vector<std::uint32_t> g_menu_sounds;

void play_menu_sounds() {
    for (const std::uint32_t sound : g_menu_sounds) {
        std::uint32_t ignored = 0;
        gbarecomp::guest_call(gsr::settings_page::kSoundPc | 1u, sound, 0, 0, 0, &ignored);
    }
    g_menu_sounds.clear();
}

// The repeat-keys load: Left/Right on the Difficulty row.
int settings_page_repeat_keys(std::uint32_t*) {
    // The game's own five rows, Difficulty last (hard_mode.h). The extra
    // options live in the Quality of Life menu, so the loop moves as usual.
    // Up and Down are tested first and end the frame's input.
    using namespace gsr::settings_page;
    const std::uint32_t keys = bus_read_u32(kRepeatKeys);
    if (g_cpu.R[9] == kAutoSleepRow && !(keys & (kKeyUp | kKeyDown)))
        gsr::difficulty_row::keys((keys & kKeyLeft) != 0, (keys & kKeyRight) != 0);
    return 0;
}

// A word in the player's language (gbarecomp::ui_text), in the font's codes.
// The text table is UTF-8, while the in-game font is Latin-1 (e.g. á = 0xE1).
std::string settings_text(const char* english) {
    // Text injected into the game's own screens (the new-game settings rows)
    // is drawn by the game's 8x8 tile font, one byte per tile; the Chinese
    // patch's story text uses a different two-byte code table, so UTF-8 or
    // glyph pairs here just show ASCII tiles. Keep these screens readable in
    // English; the F1 menu itself is drawn by us and stays translated.
    if (gs::chinese()) return english;
    return gsr::menu_text(english);
}

// The same label for the port's own menus (runner_shared.h's painter draws
// UTF-8 Chinese with the shared 12x12 glyph table), so the Chinese patch
// gets translated menu text.
std::string settings_text_ui(const char* english) {
    return gsr::menu_text(english);
}
}  // namespace gsr_runner
namespace {

// ---- Battle speed-up (src/battle_speed.h) ------------------------------
bool g_battle_toggle_held = false;
bool g_battle_skip_this_frame = false;
// Passes in a row whose wait was dropped (src/battle_speed.h).
int g_battle_skipped_run = 0;
bool g_battle_halt_drop_armed = false;
gsr::battle_speed_level::IndexGuard<std::uint8_t> g_battle_bg_guard;
gsr::battle_speed_level::IndexGuard<std::uint32_t> g_battle_arena_guard;

// ---- Field Psynergy speed-up (src/battle_speed.h) ----------------------
// Tracks a field Psynergy cast. It is read at the frame wait, and a cast is in
// progress while both of these hold:
//   - the cast object is set, and
//   - a field Psynergy dispatcher's return sits in a live stack frame.
// Emulation thread only.
bool g_field_psy_running = false;  // the field path is holding 2x (for the log)

bool field_psynergy_casting() {
    using namespace gsr::battle_speed;
    if (bus_read_u32(kFieldCastSlot) == 0u) return false;
    const std::uint32_t sp = g_cpu.R[13] & ~3u;
    if (sp < kStackBottom || sp >= kStackTop) return false;
    for (std::uint32_t a = sp; a < kStackTop; a += 4u)
        for (const std::uint32_t r : kFieldDispatcherReturns)
            if (bus_read_u32(a) == r) return true;
    return false;
}

std::uint32_t battle_bg_index_address() {
    using namespace gsr::battle_speed;
    const std::uint32_t block = bus_read_u32(kBattleBgTablesSlot);
    const std::uint32_t region = block >> 24;
    if (region != 0x02u && region != 0x03u) return 0u;
    return block + kBattleBgIndexOffset;
}
std::uint32_t battle_arena_index_address() {
    using namespace gsr::battle_speed;
    const std::uint32_t block = bus_read_u32(kBattleArenaTablesSlot);
    const std::uint32_t region = block >> 24;
    if (region != 0x02u && region != 0x03u) return 0u;
    return block + kBattleArenaIndexOffset;
}
// Last frame the speed-up ran in battle; the ">>" shows while it is recent.
std::atomic<unsigned long long> g_battle_speed_seen_frame{0};
gsr::battle_speed_level::OverclockGuard g_battle_speed_overclock;

void battle_speed_hold_overclock(bool hold) {
    g_battle_speed_overclock.hold(hold, gsr::battle_speed::kMinOverclock);
}

// True while battle work paced by the display is running (the entry). 2x
// then runs one pass per VBlank (src/battle_speed.h). Hit fades run at 2x,
// as in The Lost Age.
bool battle_speed_display_paced() {
    using namespace gsr::battle_speed;
    return bus_read_u32(kVCountHandlerSlot) == kEntryVCountHandler;
}

// True while the game's VBlank register queue holds a DISPCNT write; the
// pass's wait then stays, so the layer switch lands before the game's next
// step (src/battle_speed.h).
bool battle_speed_layer_switch_queued() {
    using namespace gsr::battle_speed;
    gba::GbaBus* bus = gbarecomp::active_bus();
    if (!bus) return false;
    return gsr::battle_speed_level::vblank_queue_has_dispcnt(
        *bus, kVBlankQueueCount, kVBlankQueueEntries, kVBlankQueueMax,
        kVBlankQueueEntrySize, kDispcnt);
}

}  // namespace
namespace gsr_runner {
// The wait's mask load, once per frame routine pass: reads Select, and on
// battle frames it keeps the VBlank flag and arms the Halt drop: every other
// one at 2x, three of every four at 4x (shared_game/battle_speed_level.h).
int battle_speed_wait_mask(std::uint32_t* out_value) {
    using namespace gsr::battle_speed;
    const bool in_battle = bus_read_u32(kBattleHeapSlot) != 0u;
    const bool toggle = (~bus_read_u16(kKeyInput) & kKeySelect) != 0u;
    if (in_battle && toggle && !g_battle_toggle_held)
        gsr::battle_speed_level::step(1);
    g_battle_toggle_held = toggle;
    const bool battle_2x = in_battle && gsr::battle_speed_level::on();
    // A field Psynergy cast at Fast: the same 2x, outside battle only.
    const bool field_2x = !in_battle && gsr::field_psy::on(gsr::field_psy::kFaster) &&
                          field_psynergy_casting();
    if (field_2x != g_field_psy_running) {
        g_field_psy_running = field_2x;
        std::fprintf(stderr, field_2x ? "[field-psy-fast] on frame=%llu\n"
                                      : "[field-psy-fast] off frame=%llu\n",
                     static_cast<unsigned long long>(runtime_current_frame()));
    }
    if (!battle_2x) {
        // Battle-only state: the per-line table restores and the HBlank DMA
        // latch belong to the battle's own drawing, never the field's.
        g_battle_bg_guard.reset();
        g_battle_arena_guard.reset();
        gba::g_hblank_dma_latch.store(false, std::memory_order_relaxed);
        gba::g_hblank_dma_cpu_write_wins.store(false, std::memory_order_relaxed);
    }
    if (!battle_2x && !field_2x) {
        g_battle_skip_this_frame = false;
        g_battle_skipped_run = 0;
        battle_speed_hold_overclock(false);
        return 0;
    }
    battle_speed_hold_overclock(true);
    bool display_paced = false;
    if (battle_2x) {
        // Per-line tables are read as they stood at the start of each frame.
        gba::g_hblank_dma_latch.store(true, std::memory_order_relaxed);
        // A spell that sets its own layer register while the arena's line
        // table still runs keeps that value once the table stops. At 2x, the
        // frame wait between the two can be the dropped one, and Mist, Aqua
        // Sock and Heat Flash were left showing the table's last value.
        gba::g_hblank_dma_cpu_write_wins.store(true, std::memory_order_relaxed);
        load_menu_font();
        g_battle_speed_seen_frame.store(runtime_current_frame());
        display_paced = battle_speed_display_paced();
    }
    if (battle_speed_layer_switch_queued()) display_paced = true;
    const int max_skips = battle_2x ? gsr::battle_speed_level::skips() : 1;
    g_battle_skip_this_frame = !display_paced && g_battle_skipped_run < max_skips;
    g_battle_skipped_run = g_battle_skip_this_frame ? g_battle_skipped_run + 1 : 0;
    // Both index tables are battle blocks; 0 leaves them alone in the field.
    const std::uint32_t bg_index = battle_2x ? battle_bg_index_address() : 0u;
    const std::uint32_t arena_index =
        battle_2x ? battle_arena_index_address() : 0u;
    g_battle_bg_guard.on_wait(g_battle_skip_this_frame, bg_index, bus_read_u8, bus_write_u8);
    g_battle_arena_guard.on_wait(g_battle_skip_this_frame, arena_index, bus_read_u32, bus_write_u32);
    if (!g_battle_skip_this_frame) return 0;
    g_battle_halt_drop_armed = true;
    *out_value = kKeepFlagMask;
    return 1;
}

int golden_sun_swi_override(std::uint32_t return_pc, std::uint32_t swi_num) {
    using namespace gsr::battle_speed;
    if (return_pc != kWaitHaltReturnPc || swi_num != kSwiHalt) return 0;
    // One drop per armed pass: if the flag was clear after all, the wait's
    // loop comes back here and halts normally.
    const bool drop = g_battle_halt_drop_armed;
    g_battle_halt_drop_armed = false;
    return drop ? 1 : 0;
}

bool battle_speed_indicator_visible() {
    if (!g_settings_font_loaded.load(std::memory_order_acquire)) return false;
    return gsr::battle_speed_level::on() &&
           runtime_current_frame() <= g_battle_speed_seen_frame.load() + 1u;
}

// ">>" in the menu font, white with a dark shadow, at the native top left.
void paint_battle_speed_indicator(std::uint8_t* rgb, std::uint32_t width,
                                  std::uint32_t height) {
    using namespace gsr::battle_speed;
    const char* const text = gsr::battle_speed_level::indicator();
    constexpr std::uint8_t kLetter[3] = {0xF8, 0xF8, 0xF8};
    constexpr std::uint8_t kShadow[3] = {0x28, 0x28, 0x28};
    int x = kIndicatorX + static_cast<int>(g_golden_sun_wide_extra_left);
    const int y = kIndicatorY + static_cast<int>(g_golden_sun_wide_extra_top);
    for (const char* c = text; *c; ++c) {
        const auto code = static_cast<unsigned char>(*c);
        for (int gy = 0; gy < 8; ++gy) {
            for (int gx = 0; gx < 8; ++gx) {
                const std::uint8_t b =
                    g_settings_font.tiles[code * 32u + gy * 4 + gx / 2];
                const std::uint8_t v = (b >> (4 * (gx & 1))) & 0xFu;
                const std::uint8_t* colour =
                    v == gsr::settings_page::kGlyphLetter ? kLetter
                    : v == gsr::settings_page::kGlyphShadow ? kShadow
                                                            : nullptr;
                const int px = x + gx, py = y + gy;
                if (!colour || px < 0 || py < 0 ||
                    px >= static_cast<int>(width) ||
                    py >= static_cast<int>(height)) continue;
                std::copy(colour, colour + 3,
                          rgb + (static_cast<std::size_t>(py) * width + px) *
                                    3u);
            }
        }
        x += g_settings_font.widths[code - 0x20u];
    }
}
}  // namespace gsr_runner
namespace {

}  // namespace

namespace gsr_runner {
std::vector<gsr::qol_menu::Row> quality_of_life_rows() {
    return gsr::qol::build_standard_rows(
        [] { return g_encounter_rate.load(); },
        [](int v) { g_encounter_rate.store(v); save_game_options(); });
}
void install_quality_of_life() {
    static const gsr::qol::Game profile = {
        GS_ROM(0x0801776Cu), GS_ROM(0x08029531u), GS_ROM(0x08029506u),
        GS_ROM(0x080030F8u), GS_ROM(0x080F9010u),
        gs::text(0xC24u), gs::text(0xC28u), GS_ROM(0x080216E8u),
        42u, 23u, load_menu_font, quality_of_life_rows}; // Sleep 42 (pause icon table); 23 from the icon sheet
    gsr::qol::install(profile);
}
} // namespace gsr_runner
