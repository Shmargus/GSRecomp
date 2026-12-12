// A short message over the game ("State saved: slot 1"), shown for a moment
// and faded out. Any thread may set it; the config UI's ImGui pass draws it
// (host_config_ui.cpp), so it shows on phones and computers alike.
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

namespace gbarecomp::toast {

struct State {
    std::mutex lock;
    std::string text;
    std::int64_t shown_at_ms = 0;
};
inline State& state() { static State s; return s; }

inline std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline constexpr std::int64_t kShowMs = 1600, kFadeMs = 400;

inline void show(std::string text) {
    State& s = state();
    std::lock_guard<std::mutex> hold(s.lock);
    s.text = std::move(text);
    s.shown_at_ms = now_ms();
}

// The text and its opacity (0..1) now; empty when nothing shows.
inline std::string current(float* alpha) {
    State& s = state();
    std::lock_guard<std::mutex> hold(s.lock);
    const std::int64_t age = now_ms() - s.shown_at_ms;
    if (s.text.empty() || age > kShowMs + kFadeMs) {
        *alpha = 0.0f;
        return {};
    }
    *alpha = age <= kShowMs ? 1.0f : 1.0f - float(age - kShowMs) / float(kFadeMs);
    return s.text;
}

}  // namespace gbarecomp::toast
