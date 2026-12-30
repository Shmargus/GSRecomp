#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <vector>
#include "arabic_text.h"

// The text of the Chinese patches (both games), read from the player's ROM.
// Each keeps its lines in a table of its own, beside the original game's
// Huffman text, and its letters as 12x12 one-bit pictures.
//
// A line leaves the decoder as UTF-8 where the patch's letter `code` is the
// private-use point kLetters + code, so names can be joined, cut and drawn
// with our own menu texts. The painters take those letters from `letters`;
// native_codes() gives the game its own codes back.
namespace gsr::chinese_text {

struct Layout {
    std::size_t lines;        // ROM offset of the line table, 4 bytes a line
    std::size_t text;         // The Lost Age: ROM offset of the halfwords
    std::size_t pictures;     // ROM offset of letter 0x100's rows
    std::size_t picture_size; // bytes from one letter to the next
    unsigned last;            // the last letter any line uses
    bool pairs;               // The Broken Seal: bytes, a letter is two
};

// The Broken Seal. Line table: literal 0x080155CC (absolute addresses).
// Letters: literal 0x080157E4, 24 bytes each (0x0801574C).
inline constexpr Layout kBrokenSeal{0x800000u, 0u, 0x8716C0u, 24u, 0xC40u, true};
// The Lost Age v1.0. Line table and text: literals 0x08038470 and 0x08038474
// (the table counts halfwords). Letters: 32 bytes each from code 0x20 at
// 0x08060000, rows from +6 (0x08038764).
inline constexpr Layout kLostAge{0xF7A000u, 0xF86800u, 0x60000u + 0xE0u * 32u + 6u, 32u, 0xA96u, false};
// Its Perfect Edition: the same, with letters drawn one row higher (2381 of
// 2455 have ink in the row at +4, none in v1.0).
inline constexpr Layout kPerfectEdition{0xF7A000u, 0xF86800u, 0x60000u + 0xE0u * 32u + 4u, 32u, 0xA96u, false};
// Its small-font Perfect Edition keeps v1.0's letter pictures (the rows at
// +6) and its own text; it uses kLostAge.

constexpr unsigned kLetters = 0xE000u;   // the private-use point of code 0
constexpr unsigned kFirst = 0x100u;
using Picture = std::array<std::uint8_t, 24>;  // 12 rows, 2 bytes each, left bit first

inline const Layout* layout = nullptr;   // set once at start; null: not Chinese
inline std::vector<Picture> letters;     // from code kFirst

inline std::uint32_t half(std::span<const std::uint8_t> rom, std::size_t at) {
    return at + 2 <= rom.size() ? rom[at] | (std::uint32_t(rom[at + 1]) << 8) : 0u;
}

// Once, when the ROM is loaded.
inline void load(std::span<const std::uint8_t> rom, const Layout& of) {
    layout = &of;
    letters.assign(of.last - kFirst + 1u, Picture{});
    for (std::size_t i = 0; i < letters.size(); ++i)
        for (std::size_t row = 0; row < 12u; ++row) {
            const std::uint32_t bits = half(rom, of.pictures + i * of.picture_size + row * 2u);
            letters[i][row * 2u] = static_cast<std::uint8_t>(bits >> 8);
            letters[i][row * 2u + 1u] = static_cast<std::uint8_t>(bits);
        }
}

// The picture of a private-use point, or null.
inline const std::uint8_t* picture(unsigned point) {
    if (point < kLetters + kFirst || point - kLetters - kFirst >= letters.size()) return nullptr;
    return letters[point - kLetters - kFirst].data();
}

// The Broken Seal's second byte names one of 22 pages of 220 letters
// (0x08318000). A byte that does, or one of five more, is never a first byte.
inline constexpr std::uint8_t kPages[] = {
    0x23, 0x24, 0x3C, 0x3D, 0x3E, 0x40, 0x5B, 0x5C, 0x5D, 0x5E, 0x7B,
    0x7C, 0x7D, 0x7F, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0xA0, 0xFE};
constexpr unsigned kPageLetters = 0xDCu, kFirstByte = 0x22u;
inline unsigned page_of(unsigned byte) {  // 1.., or 0
    for (unsigned i = 0; i < std::size(kPages); ++i)
        if (kPages[i] == byte) return i + 1u;
    return 0u;
}
inline bool first_byte(unsigned c) {
    return c >= kFirstByte && c <= 0xFDu && !page_of(c) && c != 0xA1u && c != 0xA4u &&
           c != 0xA5u && c != 0xDEu && c != 0xDFu;
}

// The code at `at`, which moves past it; 0 ends the line.
template <class Byte>
unsigned next_code(Byte byte, std::size_t& at) {
    const unsigned a = byte(at), b = a || !layout->pairs ? byte(at + 1u) : 0u;
    if (!layout->pairs) { at += 2u; return a | (b << 8); }
    const unsigned page = first_byte(a) ? page_of(b) : 0u;
    at += page ? 2u : 1u;
    return page ? page * kPageLetters + a + 2u : a;
}

inline void append(std::string& out, unsigned code) {
    if (code < 0x80u) { out += static_cast<char>(code); return; }
    const unsigned point = kLetters + code;
    out += static_cast<char>(0xE0u | (point >> 12));
    out += static_cast<char>(0x80u | ((point >> 6) & 0x3Fu));
    out += static_cast<char>(0x80u | (point & 0x3Fu));
}

// Codes up to the 0, as UTF-8. False past `max_codes`.
template <class Byte>
bool read(Byte byte, std::size_t max_codes, std::string* out) {
    out->clear();
    for (std::size_t at = 0, n = 0; n <= max_codes; ++n) {
        const unsigned code = next_code(byte, at);
        if (code == 0) return true;
        append(*out, code);
    }
    return false;
}

// Line `number` of the ROM.
inline bool line(std::span<const std::uint8_t> rom, std::uint32_t number, std::size_t max_codes,
                 std::string* out) {
    const std::size_t entry = layout->lines + std::size_t(number) * 4u;
    if (entry + 4u > rom.size()) return false;
    const std::size_t value = half(rom, entry) | (std::size_t(half(rom, entry + 2u)) << 16);
    const std::size_t start = layout->pairs ? value - 0x08000000u : layout->text + value * 2u;
    if (start >= rom.size()) return false;
    // The patch stores lines one after another; a line ends at its own 0
    // or, where the patch uses another control code instead, at the start
    // of the next table entry. The Broken Seal line table's absolute
    // addresses, and The Lost Age's halfword offsets, are in line order.
    std::size_t end = rom.size();
    if (entry + 8u <= rom.size()) {
        const std::size_t next_value =
            half(rom, entry + 4u) | (std::size_t(half(rom, entry + 6u)) << 16);
        const std::size_t next_start =
            layout->pairs ? next_value - 0x08000000u : layout->text + next_value * 2u;
        if (next_start > start && next_start <= rom.size()) end = next_start;
    }
    return read([&](std::size_t at) { return start + at < end ? unsigned(rom[start + at]) : 0u; },
                max_codes, out);
}

// What the game's own text routine is given for `text`, one value a call:
// bytes in The Broken Seal, whole codes in The Lost Age.
inline std::vector<std::uint16_t> native_codes(const std::string& text) {
    std::vector<std::uint16_t> out;
    for (std::size_t at = 0; at < text.size();) {
        const unsigned c = static_cast<unsigned char>(text[at++]);
        if (c < 0x80u) { out.push_back(static_cast<std::uint16_t>(c)); continue; }
        // A letter cut off by a scrolled name is left out.
        if ((c >> 4) != 0xEu || at + 2u > text.size()) continue;
        const unsigned point = ((c & 0xFu) << 12) | ((static_cast<unsigned char>(text[at]) & 0x3Fu) << 6) |
                               (static_cast<unsigned char>(text[at + 1u]) & 0x3Fu);
        at += 2u;
        if (point < kLetters) continue;
        const unsigned code = point - kLetters;
        if (layout->pairs && code >= kFirst) {
            const unsigned low = code - 2u - kFirstByte;
            out.push_back(static_cast<std::uint16_t>(low % kPageLetters + kFirstByte));
            out.push_back(kPages[low / kPageLetters - 1u]);
        } else out.push_back(static_cast<std::uint16_t>(code));
    }
    return out;
}

// A line handed to the game a byte at a time (The Broken Seal's text hook),
// in an Arabic ROM too (arabic_text.h).
// Unchanged elsewhere: The Lost Age's hook takes native_codes() itself.
inline std::string hook_line(const std::string& text) {
    if (!layout || !layout->pairs) return arabic_text::to_game(text);
    const auto codes = native_codes(text);
    return {codes.begin(), codes.end()};
}

}  // namespace gsr::chinese_text
