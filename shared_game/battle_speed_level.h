#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "gba_bus.h"
#include "quality_of_life_menu.h"
#include "game_options.h"
#include "runtime.h"
#include "runtime_arm.h"

// Battle speed-up level, both games: Off, 2x or 4x. Set in Pause > Quality of
// Life > Battle speed, and Select in battle steps through the same three.
// Saved as BattleSpeed (0, 1, 2); 1 was the old On, so old files keep 2x.
//
// Each game's frame wait lets `skips()` passes in a row fall through without
// waiting for VBlank, then waits once: 1 skip runs two battle frames per
// VBlank, 3 skips run four. Field Psynergy's fast cast stays at 1 skip.
namespace gsr::battle_speed_level {

enum Level { kOff = 0, k2x = 1, k4x = 2, kCount = 3 };
constexpr const char* kWords[kCount] = {"Off", "2x", "4x"};
constexpr const char* kIndicators[kCount] = {"", ">>", ">>>"};
constexpr int kSkips[kCount] = {0, 1, 3};

inline std::atomic<int> level{kOff};

inline int clamp(int v) { return v >= 0 && v < kCount ? v : kOff; }
inline void load() {
    level.store(clamp(gbarecomp::game_option_get(gbarecomp::kOptionBattleSpeed, kOff)));
}
inline void set(int v) {
    level.store(clamp(v));
    gbarecomp::game_option_set(gbarecomp::kOptionBattleSpeed, level.load());
}
inline void step(int direction) { set((level.load() + kCount + direction) % kCount); }
inline bool on() { return level.load() != kOff; }
inline int skips() { return kSkips[clamp(level.load())]; }
inline const char* indicator() { return kIndicators[clamp(level.load())]; }

inline qol_menu::Row qol_row() {
    return {"Battle speed", "Run battles faster. Select in battle also changes it.",
        [] { return std::string(kWords[clamp(level.load())]); },
        [](int direction) { step(direction); }};
}

// Temporarily raises the guest CPU overclock floor while battle speed-up runs,
// restoring the player's setting afterwards unless they changed it meanwhile.
struct OverclockGuard {
    unsigned saved_q8 = 0;
    void hold(bool active, unsigned min_overclock) {
        constexpr unsigned kQ8 = 256u;
        const unsigned minimum = min_overclock * kQ8;
        const unsigned current = runtime_get_overclock_factor_q8();
        if (active) {
            if (saved_q8 == 0u && current < minimum) {
                saved_q8 = current;
                runtime_set_overclock_factor_q8(minimum);
            }
        } else if (saved_q8 != 0u) {
            if (current == minimum) runtime_set_overclock_factor_q8(saved_q8);
            saved_q8 = 0u;
        }
    }
    void reset() { saved_q8 = 0; }
};

// Keeps DMA's double-buffered line-table index across skipped VBlank waits,
// restoring the game's pending choice before the next real halt if untouched.
template <typename T>
struct IndexGuard {
    std::int64_t front = -1;
    std::int64_t pending = -1;
    std::int64_t restored = -1;

    void reset() { front = pending = restored = -1; }

    template <typename ReadFn, typename WriteFn>
    void on_wait(bool skip_pass, std::uint32_t addr, ReadFn&& read, WriteFn&& write) {
        if (!addr) {
            front = pending = -1;
            return;
        }
        if (!skip_pass) {
            if (pending >= 0 && read(addr) == static_cast<T>(restored))
                write(addr, static_cast<T>(pending));
            pending = -1;
            front = static_cast<std::int64_t>(read(addr));
            return;
        }
        if (front >= 0 && read(addr) != static_cast<T>(front)) {
            pending = static_cast<std::int64_t>(read(addr));
            restored = front;
            write(addr, static_cast<T>(front));
        }
    }
};

// True while the game's VBlank register queue holds a write to `dispcnt_addr`.
inline bool vblank_queue_has_dispcnt(gba::GbaBus& bus,
                                     std::uint32_t count_addr,
                                     std::uint32_t entries_addr,
                                     std::uint32_t max_entries,
                                     std::uint32_t entry_size = 12u,
                                     std::uint32_t dispcnt_addr = 0x04000000u) {
    std::uint32_t count = bus.read16(count_addr);
    if (count > max_entries) count = max_entries;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (bus.read32(entries_addr + i * entry_size + 4u) == dispcnt_addr)
            return true;
    }
    return false;
}

}  // namespace gsr::battle_speed_level
