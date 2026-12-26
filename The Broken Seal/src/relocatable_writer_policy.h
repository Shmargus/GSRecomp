// The measured Func_1dc8 object-writer entries.
#pragma once

#include <cstdint>

namespace gsr {

enum class Func1dc8WriterRoute : std::uint8_t {
    D4 = 0,
    EC,
    F0,
};

// These offsets are derived from the generated Func_1dc8 dispatch table at
// origin 0x03002400: D4=+0x58, EC=+0x70, F0=+0x74.
inline constexpr std::uint32_t kFunc1dc8KnownFixedBase = 0x0300387Cu;
inline constexpr std::uint32_t kFunc1dc8D4Offset = 0x58u;
inline constexpr std::uint32_t kFunc1dc8EcOffset = 0x70u;
inline constexpr std::uint32_t kFunc1dc8F0Offset = 0x74u;

inline constexpr std::uint32_t writer_offset(Func1dc8WriterRoute route) {
    switch (route) {
        case Func1dc8WriterRoute::D4: return kFunc1dc8D4Offset;
        case Func1dc8WriterRoute::EC: return kFunc1dc8EcOffset;
        case Func1dc8WriterRoute::F0: return kFunc1dc8F0Offset;
    }
    return 0;
}

}  // namespace gsr
