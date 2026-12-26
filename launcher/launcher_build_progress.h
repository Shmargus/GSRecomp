#pragma once
#include <algorithm>

namespace gsr_launcher {
inline float progress_fraction(int done, int total) {
    return total > 0 ? std::clamp(static_cast<float>(done) / total, 0.0f, 1.0f) : 0.0f;
}
} // namespace gsr_launcher
