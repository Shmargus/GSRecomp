// Golden Sun: The Lost Age -- reward cheats, controlled by F1 > Cheats.

#include "tla_rom_version.h"
#include <algorithm>
#include <cstdint>
#include <string>

#include "gba_bus.h"
#include "runtime.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "tla.h"
#include "../../shared_game/reward_cheats.h"

namespace {

constexpr uint32_t kPartyHpBase = 0x02000554u;  // record 0 + 0x34
constexpr uint32_t kPartyStride = 0x14Cu;
constexpr unsigned kPartySlots = 8u;

// The tally's accumulating stores in 0x0812824C (32-bit `str`): coins on
// the bonus path and the plain path, EXP on both.
const uint32_t kCoinBonusStorePc = TLA_ROM(0x0812839Eu);
const uint32_t kCoinStorePc = TLA_ROM(0x081283F8u);
const uint32_t kExpStorePc = TLA_ROM(0x08128404u);
const uint32_t kDropBranchPc = TLA_ROM(0x0812846Eu);

int (*g_next_branch)(uint32_t, uint32_t, uint32_t*) = nullptr;
RuntimeMemWriteOverrideHook g_next_write_override = nullptr;

// What one tally store adds, times the step's multiplier.
int reward_store(uint32_t pc, uint32_t addr, uint32_t requested, uint32_t width,
                 uint32_t* out_value) {
    if (pc != kCoinBonusStorePc && pc != kCoinStorePc && pc != kExpStorePc)
        return g_next_write_override
                   ? g_next_write_override(pc, addr, requested, width, out_value)
                   : 0;
    gba::GbaBus* b = gbarecomp::active_bus();
    if (!b) return 0;
    const char* key = pc == kExpStorePc ? gbarecomp::kOptionExpMultiplier
                                        : gbarecomp::kOptionCoinMultiplier;
    return gsr::reward_cheats::scale_reward_store(key, b->read32(addr), requested, width, out_value);
}

// The drop roll's BLE (taken = no drop), decided on the scaled threshold.
int drop_branch(uint32_t pc, uint32_t original, uint32_t* out_decision) {
    if (pc != kDropBranchPc)
        return g_next_branch ? g_next_branch(pc, original, out_decision) : 0;
    return gsr::reward_cheats::scale_drop_branch(g_cpu.R[5], g_cpu.R[0], original, out_decision);
}

}  // namespace

// After tla_options_load. Chains in front of the branch and write hooks already
// installed.
void tla_install_cheat_menu(gbarecomp::RunOptions& options) {
    runtime_set_party_layout(kPartyHpBase, kPartyStride, kPartySlots);
    g_next_branch = options.conditional_branch_override;
    options.conditional_branch_override = drop_branch;
    g_next_write_override = g_runtime_mem_write_override;
    g_runtime_mem_write_override = reward_store;
}
