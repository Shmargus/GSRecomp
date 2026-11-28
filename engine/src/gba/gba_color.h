#pragma once
#include <algorithm>
#include <cstdint>

namespace gba {
inline uint16_t blend_alpha_gba555(uint16_t top,
                                   uint16_t bottom,
                                   uint32_t eva,
                                   uint32_t evb) {
    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    const uint32_t tr = top & 31u;
    const uint32_t tg = ((top >> 4) & 62u) | (top >> 15);
    const uint32_t tb = (top >> 10) & 31u;
    const uint32_t br = bottom & 31u;
    const uint32_t bg = ((bottom >> 4) & 62u) | (bottom >> 15);
    const uint32_t bb = (bottom >> 10) & 31u;

    // The GBA blends in its native color domain, rounds to nearest (+8 before
    // the 4-bit division), and carries a sixth green precision bit in palette
    // bit 15. Only after blending is green reduced to the displayed 5 bits.
    // Doing this on already-expanded RGB888 values produces subtly wrong colors.
    const uint32_t r = std::min(31u, (tr * eva + br * evb + 8u) >> 4);
    const uint32_t g6 = std::min(63u, (tg * eva + bg * evb + 8u) >> 4);
    const uint32_t b = std::min(31u, (tb * eva + bb * evb + 8u) >> 4);
    return static_cast<uint16_t>((b << 10) | ((g6 >> 1) << 5) | r);
}

inline uint16_t brighten_gba555(uint16_t color, uint32_t evy) {
    if (evy > 16) evy = 16;
    uint32_t r = color & 31u;
    uint32_t g6 = ((color >> 4) & 62u) | (color >> 15);
    uint32_t b = (color >> 10) & 31u;
    r += ((31u - r) * evy + 8u) >> 4;
    g6 += ((63u - g6) * evy + 8u) >> 4;
    b += ((31u - b) * evy + 8u) >> 4;
    return static_cast<uint16_t>((b << 10) | ((g6 >> 1) << 5) | r);
}

inline uint16_t darken_gba555(uint16_t color, uint32_t evy) {
    if (evy > 16) evy = 16;
    uint32_t r = color & 31u;
    uint32_t g6 = ((color >> 4) & 62u) | (color >> 15);
    uint32_t b = (color >> 10) & 31u;
    // Hardware rounds the subtractive term with +7 rather than +8.
    r -= (r * evy + 7u) >> 4;
    g6 -= (g6 * evy + 7u) >> 4;
    b -= (b * evy + 7u) >> 4;
    return static_cast<uint16_t>((b << 10) | ((g6 >> 1) << 5) | r);
}
} // namespace gba
