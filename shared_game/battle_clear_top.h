// Android: while the player chooses in battle with the companion on screen, the
// top screen shows only the arena and the fighters. The party's HP and PP strip
// stays off for the whole battle, as the companion shows the heroes. While the
// Town tab shows a shop's, inn's or Sanctum's choice, the top screen keeps the
// room and the keeper's portrait and message. Both games.
#pragma once

#include <atomic>
#include <optional>

namespace gsr::battle_clear_top {

// What stays of the menus in one captured frame.
struct Cut {
    unsigned gem = ~0u;   // the target cursors' tile
    bool refusal = false; // the "No effect" box
    bool strip = false;   // only the party's HP and PP strip leaves; the menus stay
    int keep = 0;         // a shop's: the rows kept at the top; its windows below them leave
    // A shop's windows that open below tile row 0 but reach into the kept rows (the quantity bar beside the
    // portrait): their parts within them, in pixels, masked from BG0. -1: none can be masked, keep_all instead.
    struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    Box masks[4]{};
    int mask_count = 0;
    int keep_all = 0;     // the kept rows with those windows whole: the fallback
};

// The last captured frame leaves its menus off the top; host overlays over them stay off too.
inline std::atomic<bool> menus_cut{false};

} // namespace gsr::battle_clear_top
