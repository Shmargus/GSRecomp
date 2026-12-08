// Android companion output for an existing ImGui menu. Call begin after
// the SDL backend's NewFrame and finish after submitting the draw data.
#pragma once
#include <SDL.h>
#include <functional>

struct ImGuiStyle;
struct ImDrawList;
struct ImVec2;

namespace android_menu {
inline constexpr int kSurfaceEvent = 0x47534d00;
// Consumes the companion's events, and host mouse events while the menu shows there (host coordinates
// cannot activate controls on the other panel).
bool handle_event(const SDL_Event& event);
// begin publishes the companion's density (touch_ui::destination_density) for the frame it draws there and
// finish clears it; outside that frame it is 0. `request_placement`: on each change of `requested`, also ask
// the activity to place a pane (kRequestCompanion; only an activity that handles it passes true).
bool begin(bool requested, SDL_Renderer* software_renderer, bool request_placement = false);
void finish();
// For a menu drawn with SDL_Renderer: submits the frame's draw lists to the companion, all but `host`, then
// finishes it, and `host` (a host_size draw list) to the host; each target first cleared to `clear`.
void render_split(SDL_Renderer* renderer, ImDrawList* host, const ImVec2& host_size, SDL_Color clear);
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
