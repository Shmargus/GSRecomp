// Encoder for Golden Sun's Huffman-coded text, and the block rebuild that
// swaps edited lines into an extension of the in-memory ROM. C++ port of the
// reference The Broken Seal/tools/gs_text_encode.py (format: see its
// docstring). Pure functions over a ROM byte vector: no
// game state, no I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace gsr::mods {

constexpr std::uint32_t kRomBase = 0x08000000u;
constexpr std::size_t kTextTable = 0x736B8;  // per 256-line block: data, lengths
constexpr std::size_t kTreeTable = 0x3842C;
constexpr std::uint32_t kLastTextLine = 0x29E1;  // real text ends here
constexpr std::size_t kMaxRomBytes = 16u * 1024u * 1024u;

// Plain text, as Kyle the Runner's Portuguese patches of both games store it
// (their rewritten text routines):
// line N starts at base + the 32-bit offset at offsets + 4*N, one byte per
// character, ending in 0; same line numbers as USA/Europe. ROM offsets.
struct PlainText {
    std::size_t offsets = 0;
    std::size_t base = 0;
};
// Set once at start by a game whose ROM stores plain text; every TextEncoder
// made afterwards reads that table instead of the Huffman tables it is given.
void set_plain_text(PlainText table);

class TextEncoder {
public:
    // The ROM must outlive the encoder and must not change while it is used
    // (the tree codes are cached). The tables default to The Broken Seal's;
    // The Lost Age passes its own (same format, other addresses).
    explicit TextEncoder(std::span<const std::uint8_t> rom,
                         std::size_t text_table = kTextTable,
                         std::size_t tree_table = kTreeTable);

    // Encodes ASCII text (each char is its own 12-bit code) followed by the
    // terminating 0, LSB first. False when a needed (previous, next)
    // character pair has no code in the game's trees; *why says which.
    bool encode(const std::string& text, std::vector<std::uint8_t>* out,
                std::string* why);

    // Stored start (ROM offset) and byte size of one line, as the game's
    // length table gives them. False if the table runs off the ROM.
    bool line_bytes(std::uint32_t number, std::size_t* start,
                    std::size_t* size) const;

    // The reverse of encode: line `number`'s codes up to the terminating 0,
    // each as one char (control codes keep their value; a code above 0xFF,
    // which plain text never uses, becomes '?'). False if the bits match no
    // code or run past max_chars. A Chinese ROM's line is read from its own
    // table instead, as UTF-8 (chinese_text.h).
    bool decode(std::uint32_t number, std::string* out,
                std::size_t max_chars = 400);

private:
    using Path = std::vector<std::uint8_t>;
    bool codes_for(std::uint32_t prev, const std::map<std::uint32_t, Path>** out);

    std::span<const std::uint8_t> rom_;
    std::size_t text_table_, tree_table_;
    PlainText plain_;  // offsets == 0: Huffman
    std::map<std::uint32_t, std::map<std::uint32_t, Path>> cache_;
    std::map<std::uint32_t, std::map<Path, std::uint32_t>> reverse_;
};

// Rebuilds the 256-line (or shorter, for the last) block `block`: every
// line's bytes concatenated, unchanged lines copied byte-exact, lines in
// `edited` replaced by the given already-encoded bytes. The new data and new
// length table are appended (4-byte aligned) to `*rom` and the block's entry
// in the text table is pointed at them. False (ROM untouched) on failure.
bool rebuild_text_block(std::vector<std::uint8_t>* rom, std::uint32_t block,
                        const std::map<std::uint32_t,
                                       std::vector<std::uint8_t>>& edited,
                        std::string* why);

}  // namespace gsr::mods
