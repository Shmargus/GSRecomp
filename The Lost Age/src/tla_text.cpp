// Golden Sun: The Lost Age -- text the runner draws in place of the game's
// own lines.
//
// English takes each decoded character at 0x0803B13C (`adds r7,r0,#0`).
// Spain uses the matching ALU hook; Italy, France and Germany use the
// measured R4/R8 range-check hook below. The ID is captured in R1 at the
// line-start routine, without assuming a revision's stack layout.
// When a feature has a replacement for that ID, every character
// comes from the replacement instead, then the 0 that ends the line.
// Features answer through tla_*_text (src/tla.h), asked in order on the first
// character of each line.

#include "tla_rom_version.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "gba_bus.h"
#include "gba_ppu.h"
#include "runtime.h"
#include "host_config_ui.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "tla.h"
#include "../../shared_game/tla_cn_menu_glyphs.h"
#include "../../shared_game/quality_of_life.h"
#include "../../shared_game/menu_text.h"

namespace {

// 12x12 1bpp glyph for a Unicode code point from the port's menu translations.
const unsigned char* menu_cjk_glyph(int code) {
    int lo = 0, hi = tla_cn_menu::kCount - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (tla_cn_menu::kGlyphs[mid].code == code) return tla_cn_menu::kGlyphs[mid].bits;
        if (tla_cn_menu::kGlyphs[mid].code < code) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}

// Next UTF-8 code point; index advances past it.
int utf8_next(const std::string& s, std::size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    int extra = 0, cp = 0;
    if ((c >> 5) == 0x6) { extra = 1; cp = c & 0x1F; }
    else if ((c >> 4) == 0xE) { extra = 2; cp = c & 0x0F; }
    else if ((c >> 3) == 0x1E) { extra = 3; cp = c & 0x07; }
    else return 0xFFFD;
    for (int k = 0; k < extra && i < s.size(); ++k)
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    return cp;
}


const uint32_t kDecodedCharPc = TLA_ROM(0x0803B13Cu);
// Every pass starts the line with 0x0803D178(state, text ID) (bl at
// 0x0803B12A; The Broken Seal's 0x08019BAC). A pass can stop before the
// line's end -- dialogue measures up to a {1E} prompt and stops there --
// so a replacement restarts at its first character on each start, or the
// printing pass would carry on past the end and show nothing (as with Custom
// Battle's questions).
const uint32_t kLineStartPc = TLA_ROM(0x0803D178u);
uint32_t g_line_id = 0;

bool replacement(uint32_t text_id, std::string& out) {
    return gsr::qol::text(text_id, out) ||
           tla_save_files_text(text_id, out) ||
           tla_text_speed_text(text_id, out) ||
           tla_hard_mode_text(text_id, out) ||
           tla_gs_save_import_text(text_id, out) ||
           tla_custom_battle_text(text_id, out) ||
           tla_random_weapons_text(text_id, out);
}

bool g_active = false;
uint32_t g_id = 0;
std::string g_text;
size_t g_pos = 0;

int (*g_next_alu_immediate)(uint32_t, uint32_t, uint32_t*) = nullptr;
int (*g_next_conditional_branch)(uint32_t, uint32_t, uint32_t*) = nullptr;

// The window, in the game's own pieces: menu font tiles 16..23 are its
// corners and edges and 32 its inside, drawn with background palette bank
// 15 (the battle's party window, BG0 map 0x06002000).
constexpr unsigned char kTopLeft = 16, kTop = 17, kTopRight = 18;
constexpr unsigned char kBottomLeft = 19, kBottom = 20, kBottomRight = 21;
constexpr unsigned char kLeft = 22, kRight = 23, kFill = 32;
constexpr uint32_t kWindowBank = 0x05000000u + 15u * 32u;
// Bank 15 as the battle's party window held it; used until the live bank is seen holding the
// window palette (letter 0x7FFF at index 1 and shadow 0 at index 3).
constexpr uint16_t kDefaultWindowPalette[16] = {
    0x44E0, 0x7FFF, 0x318C, 0x0000, 0x45A0, 0x3980, 0x3160, 0x2940,
    0x4DC1, 0x55E1, 0x5E21, 0x294A, 0x5294, 0x001F, 0x03FF, 0x7C00};
uint16_t g_palette[16] = {};
bool g_palette_known = false;
std::array<uint8_t, 256 * 32> g_menu_tiles{};
std::array<uint8_t, 256 - 0x20> g_menu_widths{};
bool g_menu_art_loaded = false;

// The live window palette when bank 15 holds it, else the last one seen,
// else the battle window's.
const uint16_t* window_palette() {
    if (gba::GbaBus* b = gbarecomp::active_bus()) {
        uint16_t bank[16];
        for (uint32_t i = 0; i < 16u; ++i) bank[i] = b->read16(kWindowBank + i * 2u);
        if (bank[1] == 0x7FFFu && bank[3] == 0u) {
            std::copy(bank, bank + 16, g_palette);
            g_palette_known = true;
        }
    }
    return g_palette_known ? g_palette : kDefaultWindowPalette;
}

std::function<void(int, int, uint8_t)> menu_pixel_writer(
    uint8_t* rgb, uint32_t width, uint32_t height) {
    const uint16_t* palette = window_palette();
    // In the expanded view the console's picture sits inside the margins.
    int ox = 0, oy = 0;
    if (const gba::GbaPpu* ppu = gbarecomp::active_ppu()) {
        ox = static_cast<int>(ppu->view_extra_left());
        oy = static_cast<int>(ppu->view_extra_top());
    }
    return [=](int x, int y, uint8_t index) {
        x += ox;
        y += oy;
        if (index == 0 || x < 0 || y < 0 || x >= static_cast<int>(width) ||
            y >= static_cast<int>(height))
            return;
        const uint16_t c = palette[index & 0xFu];
        uint8_t* p = rgb + (static_cast<size_t>(y) * width + x) * 3u;
        const unsigned r = c & 31u, g = (c >> 5) & 31u, bl = (c >> 10) & 31u;
        p[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
        p[1] = static_cast<uint8_t>((g << 3) | (g >> 2));
        p[2] = static_cast<uint8_t>((bl << 3) | (bl >> 2));
    };
}

bool replacement_character(uint32_t& wanted) {
    gba::GbaBus* b = gbarecomp::active_bus();
    if (!b) return false;
    const uint32_t id = g_line_id;
    if (!g_active || id != g_id) {
        g_id = id;
        g_pos = 0;
        g_text.clear();
        g_active = replacement(id, g_text);
        if (!g_active) return false;
        g_text = tla_menu_label(g_text.c_str());
    }
    wanted = 0u;
    if (g_pos < g_text.size())
        wanted = static_cast<unsigned char>(g_text[g_pos++]);
    else
        g_active = false;
    return true;
}

int text_alu_immediate(uint32_t pc, uint32_t original, uint32_t* out_value) {
    if (pc != kDecodedCharPc)
        return g_next_alu_immediate ? g_next_alu_immediate(pc, original, out_value) : 0;
    uint32_t wanted;
    if (!replacement_character(wanted)) return 0;
    // English/Spanish: r7 = r0 + imm.
    *out_value = original + (wanted - g_cpu.R[0]);
    return 1;
}

bool uses_glyph_range_hook() {
    switch (tla_rom::version()) {
    case tla_rom::Version::Italian:
    case tla_rom::Version::French:
    case tla_rom::Version::German: return true;
    default: return false;
    }
}

int text_conditional_branch(uint32_t pc, uint32_t original, uint32_t* out_value) {
    if (!uses_glyph_range_hook() || pc != kDecodedCharPc)
        return g_next_conditional_branch ? g_next_conditional_branch(pc, original, out_value) : 0;
    uint32_t wanted;
    if (!replacement_character(wanted)) return 0;
    // Italy/France/Germany: MOV R4,R8; CMP R4,#255; BLS. Both the
    // decoded character and its range check must see our Latin-1 glyph.
    g_cpu.R[4] = g_cpu.R[8] = wanted;
    *out_value = 1u;
    return 1;
}

}  // namespace

// The menu font: asset 0x13 of the table 0x08680000 (0x08013300), 8x8 4bpp,
// tile = character code; advance per character 0x0805F484, indexed by code -
// 0x20 (read by the glyph routine 0x080416CC). Copied out of the ROM on first
// use.
void tla_publish_menu_art() {
    if (g_menu_art_loaded) return;
    gba::GbaBus* b = gbarecomp::active_bus();
    if (!b) return;
    // The Chinese patch repoints asset 0x13 of that table (0x0868004C) at its
    // own font (0x08075980), so the port's English menu labels would draw
    // unrelated glyphs. Its original font data is untouched at the
    // USA/Europe pointer; use that for the port's own menus so they read the
    // same as in English (the width table 0x0805F484 is unchanged too).
    constexpr uint32_t kUsaMenuFont = 0x08682010u;
    const uint32_t font = tla_rom::chinese()
        ? kUsaMenuFont
        : b->read32(TLA_ROM(0x08680000u) + 0x13u * 4u);
    for (uint32_t i = 0; i < g_menu_tiles.size(); ++i) g_menu_tiles[i] = b->read8(font + i);
    // The Chinese patch's address table also moves this width table
    // (0x0805F484 -> 0x0805F734), and the moved copy's advances belong to the
    // patch's own font. The port draws with the original font, so it needs the
    // original advances at the un-moved address (still intact).
    const uint32_t widths = tla_rom::chinese() ? 0x0805F484u : TLA_ROM(0x0805F484u);
    for (uint32_t i = 0; i < g_menu_widths.size(); ++i) g_menu_widths[i] = b->read8(widths + i);
    gbarecomp::config_ui_set_menu_art(g_menu_tiles.data(), g_menu_widths.data(), kDefaultWindowPalette);
    g_menu_art_loaded = true;
}

uint8_t tla_menu_glyph(unsigned char code, int gx, int gy) {
    tla_publish_menu_art();
    if (!g_menu_art_loaded) return 0u;
    const uint8_t byte = g_menu_tiles[code * 32u + gy * 4 + gx / 2];
    return static_cast<uint8_t>((byte >> (4 * (gx & 1))) & 0xFu);
}

uint32_t tla_menu_text_width(const std::string& text) {
    tla_publish_menu_art();
    uint32_t width = 0;
    const std::string label = tla_menu_label(text.c_str());
    std::size_t i = 0;
    while (i < label.size()) {
        const int cp = utf8_next(label, i);
        if (cp < 0x80) {
            if (g_menu_art_loaded && cp >= 0x20) width += g_menu_widths[cp - 0x20];
        } else {
            width += 12;  // the CJK table's advance
        }
    }
    return width;
}

// Letter and shadow pixels only; whatever is behind shows around them, as it
// does behind the game's own text.
void tla_menu_draw_text(const std::string& text, int x, int y,
                        const std::function<void(int, int, uint8_t)>& put) {
    tla_publish_menu_art();
    if (!g_menu_art_loaded) return;
    const std::string label = tla_menu_label(text.c_str());
    std::size_t i = 0;
    while (i < label.size()) {
        const int cp = utf8_next(label, i);
        if (cp < 0x80) {
            const auto code = static_cast<unsigned char>(cp);
            if (code < 0x20u) continue;
            for (int gy = 0; gy < 8; ++gy) {
                for (int gx = 0; gx < 8; ++gx) {
                    const uint8_t v = tla_menu_glyph(code, gx, gy);
                    if (v == kTlaGlyphLetter || v == kTlaGlyphShadow) put(x + gx, y + gy, v);
                }
            }
            x += g_menu_widths[code - 0x20u];
        } else {
            const unsigned char* g = menu_cjk_glyph(cp);
            if (!g) { x += 12; continue; }
            for (int gy = 0; gy < 12; ++gy) {
                const int b0 = g[gy * 2], b1 = g[gy * 2 + 1];
                for (int gx = 0; gx < 12; ++gx) {
                    const bool ink = (gx < 8 ? (b0 >> (7 - gx)) : (b1 >> (15 - gx))) & 1;
                    if (!ink) continue;
                    put(x + gx + 1, y - 2 + gy + 1, kTlaGlyphShadow);
                    put(x + gx, y - 2 + gy, kTlaGlyphLetter);
                }
            }
            x += 12;
        }
    }
}

void tla_menu_paint_window(uint8_t* rgb, uint32_t width, uint32_t height,
                           int tile_x, int tile_y, int tiles_w, int tiles_h) {
    const auto put = menu_pixel_writer(rgb, width, height);
    for (int ty = 0; ty < tiles_h; ++ty) {
        for (int tx = 0; tx < tiles_w; ++tx) {
            const bool top = ty == 0, bottom = ty == tiles_h - 1;
            const bool left = tx == 0, right = tx == tiles_w - 1;
            const unsigned char code =
                top ? (left ? kTopLeft : right ? kTopRight : kTop)
                : bottom ? (left ? kBottomLeft : right ? kBottomRight : kBottom)
                : left ? kLeft : right ? kRight : kFill;
            for (int gy = 0; gy < 8; ++gy)
                for (int gx = 0; gx < 8; ++gx)
                    put((tile_x + tx) * 8 + gx, (tile_y + ty) * 8 + gy,
                        tla_menu_glyph(code, gx, gy));
        }
    }
}

const uint16_t* tla_menu_window_palette() { return window_palette(); }

std::function<void(int, int, uint8_t)> tla_menu_pixel_writer(
    uint8_t* rgb, uint32_t width, uint32_t height) {
    return menu_pixel_writer(rgb, width, height);
}

void tla_menu_paint_text(uint8_t* rgb, uint32_t width, uint32_t height,
                         const std::string& text, int x, int y) {
    tla_menu_draw_text(text, x, y, menu_pixel_writer(rgb, width, height));
}

void TlaValueCaption::arm(uint32_t text_id, const char* word, bool selected) {
    const std::string label = tla_menu_label(word);
    text = selected ? gsr::instant_text::kArrowLeft + label + gsr::instant_text::kArrowRight
                    : label;
    id = text_id;
    armed = true;
}

bool TlaValueCaption::take(uint32_t text_id, std::string& out) {
    if (!armed || text_id != id) return false;
    armed = false;
    out = text;
    return true;
}

uint32_t TlaValueCaption::draw_x() const {
    return kTlaValueCentreX - tla_menu_text_width(text) / 2u;
}

void tla_text_on_entry(uint32_t pc) {
    if (pc == kLineStartPc) {
        g_active = false;
        g_line_id = g_cpu.R[1];
    }
}

std::string tla_menu_label(const char* english) {
    // The port's own in-frame menus (New Game checklist, settings rows) draw
    // with the USA/Europe 8x8 tile font even on the Chinese patch: its tile
    // font is not the same 8x8 Latin atlas, so a UTF-8 Chinese label would be
    // drawn one byte per tile and read as accented Latin noise. Keep these
    // port labels in English, as the English release shows them; the F1 menu
    // (Dear ImGui) still uses the Chinese translation table.
    if (tla_rom::chinese()) return english;
    return gsr::menu_text(english);
}

// Translated label for the port's own frame menus (the flow): the Chinese
// patch reads them in Chinese, drawn from the menu glyph table.
std::string tla_menu_label_zh(const char* english) {
    if (tla_rom::chinese()) return gsr::menu_text(english);
    return tla_menu_label(english);
}

// Chain in front of the relevant value hook already in RunOptions.
void tla_install_text(gbarecomp::RunOptions& options) {
    g_next_alu_immediate = options.thumb_alu_immediate_override;
    options.thumb_alu_immediate_override = text_alu_immediate;
    if (uses_glyph_range_hook()) {
        g_next_conditional_branch = options.conditional_branch_override;
        options.conditional_branch_override = text_conditional_branch;
    }
}
