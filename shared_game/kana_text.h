#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "arabic_text.h"
#include "chinese_text.h"

// The original Japanese ROMs' one-byte text codes (both games).
//   0x20..0x7F  ASCII
//   0xA1..0xDF  katakana, in JIS X 0201 order
//   0x86..0x8F, 0x91..0x9F, 0xE0..0xFD  hiragana
//   0xDE, 0xDF  the voicing marks, drawn over the letter before them
// Codes above 0xFF are kanji; names of people, items, Psynergy, Djinn and
// enemies use none.
namespace gsr {
inline bool japanese_rom = false;  // set once by the game at start

// `codes` as UTF-8, control codes (and all after a 0) left out.
inline std::string kana_utf8(std::string_view codes) {
    static constexpr const char16_t kKatakana[] =
        u"。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン゛゜";
    static constexpr const char16_t kSmall[] = u"をぁぃぅぇぉゃゅょっ";
    static constexpr const char16_t kFirst[] = u"あいうえおかきくけこさしすせそ";
    static constexpr const char16_t kSecond[] = u"たちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわん";
    std::u16string letters;
    for (const char raw : codes) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == 0) break;
        if (c < 0x20u) continue;
        char16_t letter = u'?';
        if (c < 0x80u) letter = c;
        else if (c >= 0xA1u && c <= 0xDFu) letter = kKatakana[c - 0xA1u];
        else if (c >= 0x86u && c <= 0x8Fu) letter = kSmall[c - 0x86u];
        else if (c >= 0x91u && c <= 0x9Fu) letter = kFirst[c - 0x91u];
        else if (c >= 0xE0u && c <= 0xFDu) letter = kSecond[c - 0xE0u];
        if ((c == 0xDEu || c == 0xDFu) && !letters.empty()) {
            // Unicode puts each voiced letter right after its plain one, and
            // the half-voiced ハ row after that.
            char16_t& last = letters.back();
            const char16_t row = last >= u'ァ' ? static_cast<char16_t>(last - 0x60) : last;
            const bool ha = row == u'は' || row == u'ひ' || row == u'ふ' || row == u'へ' || row == u'ほ';
            if (c == 0xDEu && (ha || (row >= u'か' && row <= u'と'))) { ++last; continue; }
            if (c == 0xDEu && last == u'ウ') { last = u'ヴ'; continue; }
            if (c == 0xDFu && ha) { last = static_cast<char16_t>(last + 2); continue; }
        }
        letters += letter;
    }
    std::string out;
    for (const char16_t c : letters) {
        if (c < 0x80) { out += static_cast<char>(c); continue; }
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}
// A name read from the running game, for our own menus' painter. (A Chinese
// one already is UTF-8, chinese_text.h; an Arabic one is ready to draw,
// arabic_text.h.)
inline std::string rom_name(const std::string& name) {
    return japanese_rom ? kana_utf8(name) : name;
}

// The same as UTF-8 on every ROM, for the F1 window: the icon code (0x1D and
// its argument) and other control codes dropped, Latin-1 letters converted.
inline std::string rom_utf8(const std::string& name) {
    if (japanese_rom) return kana_utf8(name);
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c == 0x1Du) { ++i; continue; }
        if (c < 0x20u) continue;
        if (c < 0x80u || chinese_text::layout) { out += static_cast<char>(c); continue; }
        out += static_cast<char>(0xC0u | (c >> 6));
        out += static_cast<char>(0x80u | (c & 0x3Fu));
    }
    return out;
}

// A hero's name as the running game keeps it: 14 bytes of the ROM's own
// codes, ended by 0. Empty when the record holds no name yet.
template <class Byte>
std::string record_name(Byte byte) {
    const auto in_name = [&](std::size_t at) { return at < 14u ? unsigned(byte(at)) : 0u; };
    std::string name;
    if (chinese_text::layout) {
        for (std::size_t at = 0;;) {
            const unsigned code = chinese_text::next_code(in_name, at);
            if (code == 0u) return name;
            if (code < 0x20u || (code >= 0x80u && !chinese_text::picture(chinese_text::kLetters + code))) return {};
            chinese_text::append(name, code);
        }
    }
    for (std::size_t at = 0; const unsigned c = in_name(at); ++at) {
        if (c < 0x20u) return {};
        arabic_text::append(name, static_cast<unsigned char>(c));
    }
    return name;
}

// The menu font's advances, by code - 0x20 (224). The Japanese table ends at
// code 0x7F: the glyph routine (The Broken Seal USA 0x0801DE5C, Japan
// 0x0801E00A; The Lost Age Japan 0x080419DE) advances a kana by 8, and a
// voicing mark steps back 3 and forward 3. A Chinese letter is 12 wide, all
// of it on the first of its three UTF-8 bytes.
inline void complete_advances(std::uint8_t* advances) {
    arabic_text::complete_advances(advances);
    if (chinese_text::layout)
        for (unsigned code = 0x80u; code < 0x100u; ++code) advances[code - 0x20u] = code >= 0xE0u ? 12u : 0u;
    if (!japanese_rom) return;
    for (unsigned code = 0x80u; code < 0x100u; ++code)
        advances[code - 0x20u] = code == 0xDEu || code == 0xDFu ? 0u : code >= 0xFEu ? 3u : 8u;
}
}  // namespace gsr
