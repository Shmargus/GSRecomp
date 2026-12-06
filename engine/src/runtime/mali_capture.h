#pragma once

#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_SDL2)
#include <string>
struct SDL_Window;

namespace gbarecomp {
// Game GL thread only. Arms readback for the report's presentation.
void mali_request_capture(const std::string& directory, bool manual);
void mali_check_errors(const char* operation);
void mali_capture_field(unsigned texture, int width, int height);
void mali_capture_finished(unsigned texture, int width, int height);
bool mali_window_capture_pending();
void mali_capture_window(SDL_Window* window);
// A zero texture selects the Android window backbuffer.
bool mali_write_pixels(const std::string& path, unsigned texture,
                       int width, int height, bool top_down);
}
#endif
