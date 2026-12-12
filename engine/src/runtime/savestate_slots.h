// Save-state slots, shared by every way of saving or loading one: the
// F2..F10 keys, the Save State / Load State hotkeys (L2/R2 on a controller),
// the menu's Save States page and the Thor's bottom screen.
//
// The runtime names the files (set_base, from GBARECOMP_STATE_BASE or the
// game's user directory): <base>.state1 .. <base>.state9, each with a small
// picture of the screen beside it, <base>.stateN.thumb.
//
// Requests come from other threads (the menu, the bottom screen's Java
// thread) and are carried out by the host window's pump at the next frame
// boundary, exactly as the F-keys are.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "game_options.h"

namespace gbarecomp::savestates {

inline constexpr int kSlots = 9;
// game_options.ini key: the slot the hotkeys and the quick buttons use.
inline constexpr const char* kOptionHotkeySlot = "SaveStateHotkeySlot";

inline std::mutex& base_lock() { static std::mutex m; return m; }
inline std::string& base_path() { static std::string s; return s; }

inline void set_base(const std::string& base) {
    std::lock_guard<std::mutex> hold(base_lock());
    base_path() = base;
}

inline std::string slot_path(int slot) {
    if (slot < 1 || slot > kSlots) return {};
    std::lock_guard<std::mutex> hold(base_lock());
    if (base_path().empty()) return {};
    std::filesystem::path p(base_path());
    p.replace_extension(".state" + std::to_string(slot));
    return p.string();
}

inline std::string thumb_path(int slot) {
    const std::string p = slot_path(slot);
    return p.empty() ? p : p + ".thumb";
}

// Seconds since the epoch of the slot's last save; 0 = empty.
inline std::int64_t slot_time(int slot) {
    const std::string p = slot_path(slot);
    if (p.empty()) return 0;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(p, ec);
    if (ec) return 0;
    // file_clock -> system_clock without C++20 clock_cast (not in every NDK).
    const auto sys = std::chrono::time_point_cast<std::chrono::seconds>(
        t - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    return sys.time_since_epoch().count();
}

inline int hotkey_slot() {
    const int s = game_option_get(kOptionHotkeySlot, 1);
    return s >= 1 && s <= kSlots ? s : 1;
}
inline void set_hotkey_slot(int slot) {
    if (slot >= 1 && slot <= kSlots && slot != hotkey_slot())
        game_option_set(kOptionHotkeySlot, slot);
}

// --- requests (any thread) -> the host window's pump ---------------------
inline std::atomic<int>& save_request() { static std::atomic<int> v{0}; return v; }
inline std::atomic<int>& load_request() { static std::atomic<int> v{0}; return v; }
inline void request_save(int slot) { if (slot >= 1 && slot <= kSlots) save_request().store(slot); }
inline void request_load(int slot) { if (slot >= 1 && slot <= kSlots) load_request().store(slot); }
inline int take_save_request() { return save_request().exchange(0); }
inline int take_load_request() { return load_request().exchange(0); }

// Bumped after every save or load, so a screen showing the slots knows to
// look again.
inline std::atomic<unsigned>& generation() { static std::atomic<unsigned> v{0}; return v; }

// --- thumbnails ------------------------------------------------------------
// "GSRT", u16 width, u16 height (little-endian), then width*height RGB888,
// halved in each direction (the picture is only a reminder).
inline bool write_thumb(int slot, const std::uint8_t* rgb, int width, int height) {
    const std::string path = thumb_path(slot);
    if (path.empty() || !rgb || width < 2 || height < 2) return false;
    const int w = width / 2, h = height / 2;
    std::vector<std::uint8_t> out;
    out.reserve(8u + static_cast<std::size_t>(w) * h * 3u);
    out.insert(out.end(), {'G', 'S', 'R', 'T',
                           static_cast<std::uint8_t>(w & 0xFF), static_cast<std::uint8_t>(w >> 8),
                           static_cast<std::uint8_t>(h & 0xFF), static_cast<std::uint8_t>(h >> 8)});
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint8_t* p = rgb + (static_cast<std::size_t>(y * 2) * width + x * 2) * 3u;
            out.push_back(p[0]);
            out.push_back(p[1]);
            out.push_back(p[2]);
        }
    const std::string temp = path + ".tmp";
    std::FILE* f = std::fopen(temp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    std::error_code ec;
    if (ok) std::filesystem::rename(temp, path, ec);
    return ok && !ec;
}

}  // namespace gbarecomp::savestates
