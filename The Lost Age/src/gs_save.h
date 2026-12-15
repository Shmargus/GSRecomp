// Broken Seal battery-save parsing. No cartridge data is embedded here.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gs_save {
constexpr std::size_t kFileBytes = 0x10000;
constexpr std::size_t kTransferBytes = 0xF80;
struct ClearSlot {
    unsigned slot;  // 1..9, independent of physical flash sector
    unsigned level;
    std::string name;            // in the save's own codes
    bool two_byte_name = false;  // the Chinese patch's
    std::array<std::uint8_t, kTransferBytes> transfer{};
};
// `bytes`: the .sav (files 1..3). `more`: its .sav4-9 companion (files 4..9,
// The Broken Seal's save_files_tbs.h), empty when there is none.
std::vector<ClearSlot> cleared_slots(const std::vector<std::uint8_t>& bytes,
                                     const std::vector<std::uint8_t>& more = {});
}  // namespace gs_save
