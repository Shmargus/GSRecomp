#pragma once

#include "../../engine/src/gba/sha1.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace tla_green_cape {

inline constexpr char kOption[] = "GreenCapeFelix";
// The vanilla IPS linked by 0rangaStang in the original Reddit post.
inline constexpr char kPatchHost[] = "drive.usercontent.google.com";
inline constexpr char kPatchPath[] =
    "/download?id=1xl3hkABvLh0HqHh-wbaOeGocrFK6lwKb&export=download&confirm=t";
inline constexpr std::size_t kPatchSize = 104648;
inline constexpr std::size_t kRomSize = 16u * 1024u * 1024u;
inline constexpr std::size_t kPackSize = 91017;
using Bytes = std::vector<std::uint8_t>;

// Both records, frame table locations and palettes were compared across
// every supported revision. All frames are codec 0 (zero-terminated).
struct Sprite {
    std::size_t record;
    std::size_t table;
    unsigned frames;
    unsigned pixels;
    std::uint32_t last_frame_bank;
};
inline constexpr Sprite kSprites[] = {
    {0x300000 + 4 * 20,   0x307BBC, 204, 32 * 32, 0x08340000}, // field and world map
    {0x300000 + 508 * 20, 0x310E24, 20,  64 * 64, 0x085A0000}, // player in battle
};
inline constexpr std::uint32_t kRomBase = 0x08000000;

inline std::filesystem::path cache_path(const std::filesystem::path& options_file) {
    return options_file.parent_path() / "local" / "green-cape-felix.bin";
}

inline Bytes read_exact(const std::filesystem::path& path, std::size_t size) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) != size || ec) return {};
    std::ifstream in(path, std::ios::binary);
    Bytes bytes(size);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
    return bytes;
}

inline bool matches(const Bytes& data, const char* sha1) {
    return !data.empty() && gba::sha1(data.data(), data.size()).hex() == sha1;
}

inline bool valid_pack(const Bytes& data) {
    return data.size() == kPackSize && matches(data, "1f4ec2bb87abf0fce39bef801f3f82555584710d");
}

inline std::uint32_t word(const Bytes& data, std::size_t at) {
    return std::uint32_t(data[at]) | (std::uint32_t(data[at + 1]) << 8) |
           (std::uint32_t(data[at + 2]) << 16) | (std::uint32_t(data[at + 3]) << 24);
}

// Recover the sprite sets from the verified IPS alone. It leaves out some
// full-length transparent runs, two end markers, two pointer banks, and a
// strip of field frame 126 that also occurs verbatim in frame 56.
inline Bytes extract_frames(const Bytes& ips) {
    if (ips.size() != kPatchSize || !matches(ips, "92af71bcb864b21b0eb0b1a945e209d229b08725"))
        return {};
    constexpr std::uint8_t last_colour = 0xDF;
    Bytes image(kRomSize, 0xFF); // codec 0's longest transparent run
    const auto big16 = [&](std::size_t at) { return unsigned(ips[at]) * 256u + ips[at + 1]; };
    // The IPS layout was validated against the digest above.
    for (std::size_t pos = 5; !(ips[pos] == 'E' && ips[pos + 1] == 'O' && ips[pos + 2] == 'F');) {
        const auto address = std::size_t(ips[pos]) * 65536u + big16(pos + 1);
        const unsigned length = big16(pos + 3);
        pos += 5;
        if (length) {
            std::copy_n(ips.data() + pos, length, image.data() + address);
            pos += length;
        } else {
            std::fill_n(image.data() + address, big16(pos), ips[pos + 2]);
            pos += 3;
        }
    }

    const auto field_frame = [&](unsigned frame) {
        return word(image, kSprites[0].table + frame * 4u) - kRomBase;
    };
    std::copy_n(image.data() + field_frame(56) + 40, 6, image.data() + field_frame(126) + 40);

    Bytes pack;
    pack.reserve(kPackSize);
    for (const auto& sprite : kSprites) {
        for (unsigned frame = 0; frame < sprite.frames; ++frame) {
            auto address = word(image, sprite.table + frame * 4u);
            if (frame + 1 == sprite.frames) address = sprite.last_frame_bank | (address & 0xFFFFu);
            auto offset = address - kRomBase;
            unsigned pixels = 0;
            while (pixels < sprite.pixels) {
                if (offset >= image.size() || image[offset] == 0) return {};
                const auto code = image[offset++];
                pixels += code > last_colour ? code - last_colour : 1u;
                pack.push_back(code);
            }
            if (pixels != sprite.pixels) return {};
            pack.push_back(0);
        }
    }
    if (!valid_pack(pack)) return {};
    return pack;
}

inline bool apply_frames(Bytes& rom, const Bytes& pack, bool enabled) {
    if (!valid_pack(pack) || rom.size() < kRomSize || rom.size() > 2 * kRomSize - kPackSize)
        return false;
    for (const auto& sprite : kSprites) {
        if (rom[sprite.record + 10] != 0 ||
            word(rom, sprite.record + 12) != kRomBase + sprite.table)
            return false;
    }

    const auto offset = rom.size();
    const auto base = kRomBase + static_cast<std::uint32_t>(offset);
    // Keep saved pointers valid after turning the option off. The tables stay
    // at their native addresses and only select the replacement while on.
    rom.resize(offset + kPackSize);
    std::copy_n(pack.data(), kPackSize, rom.data() + offset);
    if (!enabled) return true;
    auto begin = pack.begin();
    for (const auto& sprite : kSprites) {
        rom[sprite.record + 11] = static_cast<std::uint8_t>(sprite.frames);
        for (unsigned frame = 0; frame < sprite.frames; ++frame) {
            const auto address = base + static_cast<std::uint32_t>(begin - pack.begin());
            const auto entry = sprite.table + frame * 4u;
            for (unsigned byte = 0; byte < 4; ++byte)
                rom[entry + byte] = static_cast<std::uint8_t>(address >> (8u * byte));
            begin = std::find(begin, pack.end(), 0) + 1;
        }
    }
    return true;
}

}  // namespace tla_green_cape
