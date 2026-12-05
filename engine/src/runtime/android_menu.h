// Android companion output for an existing ImGui menu. Call begin after
// the SDL backend's NewFrame and finish after submitting the draw data.
#pragma once
#include <SDL.h>

namespace android_menu {
inline constexpr int kSurfaceEvent = 0x47534d00;
inline constexpr int kOpenSettingsEvent = kSurfaceEvent - 1;
bool handle_event(const SDL_Event& event);
bool begin(bool requested, SDL_Renderer* software_renderer);
void finish();
void close();
float density();
float font_scale();
bool active();
// While a companion asked for by begin may still arrive (briefly; Java answers at once when none will).
bool placing();
} // namespace android_menu
