// The party's reference to its door trail (companion_door_trail.h), kept in save
// padding, and the New Game hook that clears it. Both games include only this.
#pragma once
#include "gba_bus.h"
#include <algorithm>
#include <array>

namespace gsr::companion_map::door_reference {
// Padding after all eight hero records (Seal 0x500, Age 0x520, stride
// 0x14c), inside the checksummed first payload in both games.
inline constexpr unsigned offset = 0xf80;
inline constexpr std::array<std::uint8_t, 4> tag{'D', 'T', 'R', '1'};
// The tag and two trail digests.
inline constexpr unsigned reference_bytes = tag.size() + 2 * sizeof(gba::SaveTrail::Id);

inline bool tagged(gba::GbaBus& bus) {
    return std::equal(tag.begin(), tag.end(), bus.ewram_ptr() + offset);
}

// A new game clears the party but not this padding.
inline void forget(gba::GbaBus& bus) {
    if (tagged(bus)) std::fill_n(bus.ewram_ptr() + offset, reference_bytes, std::uint8_t(0));
}
} // namespace gsr::companion_map::door_reference
