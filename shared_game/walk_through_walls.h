#pragma once

#include <cstdint>

#include "game_options.h"
#include "runtime_bus_bridge.h"

// Walk through walls (F1 > Cheats), one copy for both games. Each sends the
// player down its own leftover debug path, which skips the field walking
// routine's wall, cliff and people tests. Off is the game's own path.
namespace gsr::walk_through_walls {

// The decision for either `beq` that guards a game's debug path (the debug
// byte's, then the L key's), as a conditional-branch override. While the
// cheat is on, the branch is not taken, so the debug path runs. While it is
// off, the game's own decision stands (its debug byte is clear).
inline int decide_branch(std::uint32_t original, std::uint32_t* out_decision) {
    if (gbarecomp::cheat_option_get(gbarecomp::kOptionWalkThroughWalls, 0) == 0) return 0;
    *out_decision = 0u;
    return original != 0u;
}

}  // namespace gsr::walk_through_walls
