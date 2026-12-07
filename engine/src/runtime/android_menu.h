// Android companion output for an existing ImGui menu. Call begin after
// the SDL backend's NewFrame and finish after submitting the draw data.
#pragma once
#include <SDL.h>
#include <functional>

struct ImGuiStyle;

namespace android_menu {
inline constexpr int kSurfaceEvent = 0x47534d00;
bool handle_event(const SDL_Event& event);
// begin publishes the companion's density (touch_ui::destination_density) for the frame it draws there and
// finish clears it; outside that frame it is 0.
bool begin(bool requested, SDL_Renderer* software_renderer);
void finish();
void close();
// The companion's, while begin's frame is drawn there; else 0 and 1.
float density();
float font_scale();
// The companion's while drawn there; else `window`'s display's, its DPI (a JNI call) read again only after
// a companion frame or on another display.
float density(SDL_Window* window);
// Once per frame after begin, for either screen: sizes `base` by `sizes` with 48 dp rows and scales the font of
// `font_px` to `text_px` (each host keeps its own text-size rule). Colours stay as they are. Only on a change.
void restyle(SDL_Window* window, const ImGuiStyle& base, float sizes, float font_px, float text_px);
bool active();
// While a companion asked for by begin may still arrive (briefly; Java answers at once when none will).
bool placing();
// The Companion screen control and its rows (android_companion_screens) in an ImGui menu, shown only while
// Java offers it, drawn with the menu's own translation and widgets: `open` begins the rows (a combo) with the
// current row's label and is ended by the call; `row` draws one row and returns its press.
void screen_choice(const char* label, const char* (*text)(const char*),
                   const std::function<bool(const char* label, const char* value)>& open,
                   const std::function<bool(const char* label, bool chosen)>& row);
} // namespace android_menu
