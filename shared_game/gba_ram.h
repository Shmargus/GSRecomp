// Whether `bytes` from `address` lie in work RAM (EWRAM, or IWRAM where the caller allows it)
// at the caller's alignment. Companion readers test a guest pointer with it before following it.
#pragma once
#include <cstdint>

namespace gsr {
inline bool ram_block(std::uint32_t address, std::uint32_t bytes, std::uint32_t align, bool iwram = false) {
    if (address & (align - 1u)) return false;
    if (address >= 0x02000000u && address <= 0x02040000u - bytes) return true;
    return iwram && address >= 0x03000000u && address <= 0x03008000u - bytes;
}
} // namespace gsr
