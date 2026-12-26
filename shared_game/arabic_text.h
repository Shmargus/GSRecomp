#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include "host_overlay.h"

// The text of the Arabic patches (both games; patches of the Japanese ROMs).
//
// A line is one byte a letter, already joined up and stored as it is drawn,
// from left to right: its last byte is its first letter. The letters sit in
// the menu font at 0x80 and up, and a few more where a, b, c.. were. The
// patches also dropped some capitals and signs from that font.
//
// Our own menus are in English, so a line leaves the text decoder with those
// few letters and the patch's narrow space moved to codes neither patch uses
// (measured over every line of both), and complete_tiles() draws
// the missing ASCII into our copy of the font. to_game() moves them back for
// a line handed to the game's own text routine, whose font has capitals only
// (native_line).
namespace gsr::arabic_text {

struct Layout {
    // Arabic letters from 0x61 on; then "..." and five spaces of different
    // widths, of which names and descriptions use only the third.
    unsigned low_letters;
    const char* missing;   // capitals and signs the game's font lacks
    const char* instead;   // what stands in for each in the game's own screens
};
inline constexpr Layout kBrokenSeal{3u, "@X[\\]^{|}~", "**(/)-(!)-"};
inline constexpr Layout kLostAge{4u, "#&=@QVZ[\\]^{|}~", "*+-*OU2(/)-(!)-"};
inline const Layout* layout = nullptr;  // set once by the game at start

inline constexpr unsigned kMovedCount = 5u;
inline constexpr unsigned char kMoved[kMovedCount] = {0x83u, 0x7Fu, 0xDEu, 0xDFu, 0x60u};
inline constexpr unsigned char kFirstLow = 0x61u;
// The game's code for kMoved[i]: the narrow space, then the letters.
inline unsigned moved_from(unsigned i) { return i ? kFirstLow + i - 1u : kFirstLow + layout->low_letters + 3u; }

// One of the game's codes (0x20 and up) or a control code, as our text.
inline void append(std::string& out, unsigned char code) {
    const unsigned at = code - unsigned{kFirstLow};
    if (!layout || code < kFirstLow || at > layout->low_letters + 5u) out += static_cast<char>(code);
    else if (at < layout->low_letters) out += static_cast<char>(kMoved[at + 1u]);
    else if (at == layout->low_letters) out += "...";
    else if (code == moved_from(0u)) out += static_cast<char>(kMoved[0]);
    else out += ' ';
}
inline std::string from_game(const std::string& codes) {
    if (!layout) return codes;
    std::string out;
    char before = 0;
    for (const char c : codes) {
        // The byte after 0x19 or 0x1D (an icon) is a number, not a letter.
        if (before == 0x19 || before == 0x1D) { out += c; before = 0; continue; }
        append(out, static_cast<unsigned char>(c));
        before = c;
    }
    return out;
}
// Our text as the game's codes. Only for a line on its way into the game.
inline std::string to_game(std::string text) {
    if (!layout) return text;
    for (char& c : text)
        for (unsigned i = 0; i <= layout->low_letters; ++i)
            if (static_cast<unsigned char>(c) == kMoved[i]) { c = static_cast<char>(moved_from(i)); break; }
    return text;
}

// An English line in the letters the game's own font still has. (An Arabic
// name inside it has none of these.)
inline std::string native_line(std::string text) {
    if (!layout) return text;
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        for (const char* m = layout->missing; *m; ++m)
            if (c == *m) { c = layout->instead[m - layout->missing]; break; }
    }
    return text;
}

// A line in reading order (first letter first) and back, for code that looks
// at how a line begins.
inline std::string reading_order(std::string text) {
    if (layout) std::reverse(text.begin(), text.end());
    return text;
}

// Our own small letters and brackets, 8 rows, bit 7 leftmost. The missing
// capitals and signs come from the notices' font (host_overlay.h).
inline const std::uint8_t* picture(unsigned char code) {
    static constexpr std::uint8_t kSmall[][8] = {
        {0x00, 0x00, 0x70, 0x08, 0x78, 0x88, 0x78, 0x00},  // a
        {0x80, 0x80, 0xF0, 0x88, 0x88, 0x88, 0xF0, 0x00},  // b
        {0x00, 0x00, 0x70, 0x88, 0x80, 0x88, 0x70, 0x00},  // c
        {0x08, 0x08, 0x78, 0x88, 0x88, 0x88, 0x78, 0x00},  // d
        {0x00, 0x00, 0x70, 0x88, 0xF8, 0x80, 0x70, 0x00},  // e
        {0x30, 0x40, 0xE0, 0x40, 0x40, 0x40, 0x40, 0x00},  // f
        {0x00, 0x00, 0x78, 0x88, 0x88, 0x78, 0x08, 0x70},  // g
        {0x80, 0x80, 0xF0, 0x88, 0x88, 0x88, 0x88, 0x00},  // h
        {0x40, 0x00, 0xC0, 0x40, 0x40, 0x40, 0xE0, 0x00},  // i
        {0x10, 0x00, 0x30, 0x10, 0x10, 0x10, 0x90, 0x60},  // j
        {0x80, 0x80, 0x90, 0xA0, 0xC0, 0xA0, 0x90, 0x00},  // k
        {0xC0, 0x40, 0x40, 0x40, 0x40, 0x40, 0xE0, 0x00},  // l
        {0x00, 0x00, 0xD0, 0xA8, 0xA8, 0xA8, 0xA8, 0x00},  // m
        {0x00, 0x00, 0xF0, 0x88, 0x88, 0x88, 0x88, 0x00},  // n
        {0x00, 0x00, 0x70, 0x88, 0x88, 0x88, 0x70, 0x00},  // o
        {0x00, 0x00, 0xF0, 0x88, 0x88, 0xF0, 0x80, 0x80},  // p
        {0x00, 0x00, 0x78, 0x88, 0x88, 0x78, 0x08, 0x08},  // q
        {0x00, 0x00, 0xB0, 0xC8, 0x80, 0x80, 0x80, 0x00},  // r
        {0x00, 0x00, 0x78, 0x80, 0x70, 0x08, 0xF0, 0x00},  // s
        {0x40, 0x40, 0xE0, 0x40, 0x40, 0x40, 0x30, 0x00},  // t
        {0x00, 0x00, 0x88, 0x88, 0x88, 0x88, 0x78, 0x00},  // u
        {0x00, 0x00, 0x88, 0x88, 0x88, 0x50, 0x20, 0x00},  // v
        {0x00, 0x00, 0x88, 0x88, 0xA8, 0xA8, 0x50, 0x00},  // w
        {0x00, 0x00, 0x88, 0x50, 0x20, 0x50, 0x88, 0x00},  // x
        {0x00, 0x00, 0x88, 0x88, 0x88, 0x78, 0x08, 0x70},  // y
        {0x00, 0x00, 0xF8, 0x10, 0x20, 0x40, 0xF8, 0x00},  // z
        {0x30, 0x40, 0x40, 0x80, 0x40, 0x40, 0x30, 0x00},  // {
        {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00},  // |
        {0xC0, 0x20, 0x20, 0x10, 0x20, 0x20, 0xC0, 0x00},  // }
        {0x00, 0x00, 0x00, 0x68, 0xB0, 0x00, 0x00, 0x00},  // ~
    };
    if (code >= 'a' && code <= '~') return kSmall[code - 'a'];
    for (const char* m = layout->missing; *m; ++m)
        if (code == static_cast<unsigned char>(*m))
            return gbarecomp::overlay_glyph(static_cast<char>(code));
    return nullptr;
}

// Our copy of the menu font's advances (by code - 0x20): the moved letters
// keep theirs, a drawn letter is as wide as its ink and shadow.
inline void complete_advances(std::uint8_t* advances) {
    if (!layout) return;
    for (unsigned i = 0; i <= layout->low_letters; ++i)
        advances[kMoved[i] - 0x20u] = advances[moved_from(i) - 0x20u];
    for (unsigned code = 0x21u; code < 0x7Fu; ++code) {
        const std::uint8_t* rows = picture(static_cast<unsigned char>(code));
        if (!rows) continue;
        std::uint8_t ink = 0;
        for (int y = 0; y < 8; ++y) ink |= rows[y];
        std::uint8_t width = 0;
        for (int x = 0; x < 8; ++x) if (ink >> (7 - x) & 1) width = static_cast<std::uint8_t>(x + 1);
        advances[code - 0x20u] = static_cast<std::uint8_t>(width + 1u);
    }
}
// Our copy of the menu font's tiles (8x8, 4 bits a pixel, by code), in the
// game's own colour indices.
inline void complete_tiles(std::uint8_t* tiles, std::uint8_t letter, std::uint8_t shadow) {
    if (!layout) return;
    for (unsigned i = 0; i <= layout->low_letters; ++i)
        std::copy_n(tiles + moved_from(i) * 32u, 32u, tiles + kMoved[i] * 32u);
    for (unsigned code = 0x21u; code < 0x7Fu; ++code) {
        const std::uint8_t* rows = picture(static_cast<unsigned char>(code));
        if (!rows) continue;
        const auto ink = [&](int x, int y) { return x >= 0 && y >= 0 && (rows[y] >> (7 - x) & 1) != 0; };
        std::uint8_t* tile = tiles + code * 32u;
        std::copy_n(tiles + 0x20u * 32u, 32u, tile);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const std::uint8_t v = ink(x, y) ? letter : ink(x - 1, y - 1) ? shadow : 0u;
                if (!v) continue;
                std::uint8_t& pair = tile[y * 4 + x / 2];
                pair = static_cast<std::uint8_t>(x & 1 ? (pair & 0x0Fu) | (v << 4) : (pair & 0xF0u) | v);
            }
    }
}

// A name in The Broken Seal patch's codes, in The Lost Age patch's: that font
// has one more letter at 0x61, and the ones after it moved along (measured by
// comparing the two fonts' pictures). A name with none of its letters is from
// another ROM and only gets capitals.
inline unsigned char lost_age_code(unsigned char c) {
    if ((c >= 0x61u && c <= 0x69u) || (c >= 0xA5u && c <= 0xDCu) || (c >= 0xE0u && c <= 0xFEu))
        return static_cast<unsigned char>(c + 1u);
    return c == 0xDDu ? 0xE0u : c == 0xFFu ? 0x61u : c;
}
inline std::string lost_age_name(std::string name) {
    if (std::none_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80u; }))
        return native_line(std::move(name));
    for (char& c : name) c = static_cast<char>(lost_age_code(static_cast<unsigned char>(c)));
    return name;
}

}  // namespace gsr::arabic_text
