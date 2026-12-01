#pragma once

#include <algorithm>
#include <cstdint>

#include "game_options.h"
#include "host_config_ui.h"

// Shared battle reward multiplier scaling (Experience, Coins, Drop Chance).
// Both games pass their own store/branch PCs and bus read; the multiplier
// steps and signed-safe 0x7FFFFFFF cap live here once.
namespace gsr::reward_cheats {

// Multiplier steps in halves so 0.5x stays exact. 25x..100x apply to
// Experience and Coins only; Drop Chance stops at 10x.
constexpr int kStepCount = 9;
constexpr int kDropStepCount = 6;
constexpr int kStepHalves[kStepCount] = {0, 1, 2, 4, 10, 20, 50, 100, 200};
constexpr int kNormalStep = 2;

// Scale what one battle reward tally store adds. Clamps to INT32_MAX so
// payout routines that use signed compares never wrap negative.
// Returns 1 if `*out_value` differs from `requested`, else 0.
inline int scale_reward_store(const char* option_key, std::uint32_t before,
                              std::uint32_t requested, std::uint32_t width,
                              std::uint32_t* out_value) {
    int step = gbarecomp::cheat_option_get(option_key, kNormalStep);
    if (step < 0 || step >= kStepCount) step = kNormalStep;
    if (!out_value || width != 4u || step == kNormalStep) return 0;
    const std::uint64_t added = static_cast<std::uint32_t>(requested - before);
    const std::uint64_t total =
        before + added * static_cast<std::uint64_t>(kStepHalves[step]) / 2u;
    *out_value = static_cast<std::uint32_t>(std::min<std::uint64_t>(total, 0x7FFFFFFFu));
    return *out_value != requested ? 1 : 0;
}

// Decide the drop roll's BLE (taken = no drop) using the scaled threshold.
// Returns 1 if `*out_decision` differs from `original`, else 0.
inline int scale_drop_branch(std::uint32_t raw_threshold, std::uint32_t raw_roll,
                             std::uint32_t original, std::uint32_t* out_decision) {
    int step = gbarecomp::cheat_option_get(gbarecomp::kOptionDropMultiplier, kNormalStep);
    if (step < 0 || step >= kDropStepCount) step = kNormalStep;
    if (step == kNormalStep) return 0;
    const std::int64_t threshold =
        static_cast<std::int64_t>(static_cast<std::int32_t>(raw_threshold)) *
        kStepHalves[step] / 2;
    const std::int64_t roll = static_cast<std::int32_t>(raw_roll);
    *out_decision = threshold <= roll ? 1u : 0u;
    return *out_decision != original ? 1 : 0;
}

}  // namespace gsr::reward_cheats
