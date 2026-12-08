// Touch sizing and scrolling for the Android launcher, session screen
// and in-game menu.
//
// On Android, from the platform's own design guidelines:
//   * Body text is 16 dp (Material Design body text; 1 dp = dpi / 160 px).
//   * Every tappable row is at least 48 dp tall (Android's minimum touch
//     target).
//   * A finger drag scrolls the window under it once it moves past 8 dp
//     (Android's touch slop, ViewConfiguration). The drag also cancels the tap
//     it started, as phone lists do.
#pragma once

#include <SDL.h>

#include <algorithm>
#include <cmath>

#include "imgui.h"
#include "imgui_internal.h"

namespace gbarecomp::touch_ui {

#if defined(__ANDROID__)
inline constexpr bool kEnabled = true;
#else
inline constexpr bool kEnabled = false;
#endif

inline constexpr float kTextDp = 16.0f;
inline constexpr float kTouchTargetDp = 48.0f;
inline constexpr float kTouchSlopDp = 8.0f;

// Nonzero while laying out the native menu on an Android companion.
inline float destination_density = 0.0f;

inline float companion_target() { return std::ceil(kTouchTargetDp * destination_density); }

// A list as tall as its rows up to the screen's height (on the companion, the whole rows a popup has inside the
// screen's safe-area padding), no narrower than min_width (capped at the width a popup has inside that padding).
inline void size_list(float min_width = 0) {
    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize, safe = GImGui->Style.DisplaySafeAreaPadding;
    const float gap = GImGui->Style.ItemSpacing.y, tall = screen.y - 2 * safe.y, rim = 2 * GImGui->Style.WindowPadding.y;
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(min_width, screen.x - 2 * safe.x), 0), ImVec2(FLT_MAX,
        destination_density > 0 ? tall - std::fmod(tall - rim + gap, companion_target() + gap) : screen.y));
}

// Before a BeginCombo. ImGui caps a combo's list at 8 font-height rows, which on the companion's finger-tall rows
// cuts a row and scrolls with the pane to spare; there the list grows instead. A caller's own constraint stands.
inline void fit_list() {
    if (destination_density > 0 && !(GImGui->NextWindowData.HasFlags & ImGuiNextWindowDataFlags_HasSizeConstraint))
        size_list();
}

// Stock compact widgets used by game-owned menu pages.
inline bool selectable(const char* label, bool selected = false) {
    return ImGui::Selectable(label, selected, 0, ImVec2(0, companion_target()));
}

inline bool small_button(const char* label) {
    return destination_density ? ImGui::Button(label) : ImGui::SmallButton(label);
}

inline void same_line_if_fits(float width) {
    if (!destination_density || ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
            ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x)
        ImGui::SameLine();
}

// Pixels per dp on the window's display (1 where the display reports none).
inline float density(SDL_Window* window) {
    if (destination_density > 0) return destination_density;
    float dpi = 0.0f;
    const int display = window ? SDL_GetWindowDisplayIndex(window) : 0;
    if (display >= 0 && SDL_GetDisplayDPI(display, &dpi, nullptr, nullptr) == 0 &&
        dpi > 0.0f)
        return dpi / 160.0f;
    return 1.0f;
}

// How much to enlarge a UI whose body font is `font_px` tall so its text is
// 16 dp. `whole`: a pixel-art font, scaled by a whole number to stay sharp.
// 1 on desktop.
inline float scale(SDL_Window* window, float font_px, bool whole = false) {
    if (!kEnabled || font_px <= 0.0f) return 1.0f;
    const float s = kTextDp * density(window) / font_px;
    return whole ? std::max(1.0f, std::round(s)) : std::max(1.0f, s);
}

// The smallest tappable size in pixels (0 on desktop: no minimum).
inline float min_target(SDL_Window* window) {
    return kEnabled ? (destination_density > 0 ? companion_target() : kTouchTargetDp * density(window)) : 0.0f;
}

// Scale spacing by `s` and pad rows to 48 dp. `font_px` is the scaled
// font height.
inline void apply_style(SDL_Window* window, float s, float font_px) {
    if (!kEnabled) return;
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(s);
    style.FramePadding.y =
        std::max(style.FramePadding.y, (min_target(window) - font_px) * 0.5f);
    style.GrabMinSize = std::max(style.GrabMinSize, min_target(window) * 0.5f);
    style.ScrollbarSize = std::max(style.ScrollbarSize, min_target(window) * 0.25f);
}

// Once per frame, right after ImGui::NewFrame(): finger-drag scrolling.
inline void drag_scroll(SDL_Window* window) {
    if (!kEnabled) return;
    ImGuiContext& g = *GImGui;
    static ImGuiWindow* target = nullptr;
    static int axis = -1;  // -1 undecided, 0 x, 1 y
    if (!g.IO.MouseDown[ImGuiMouseButton_Left]) {
        target = nullptr;
        axis = -1;
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        target = g.HoveredWindow;
        axis = -1;
    }
    if (!target) return;
    if (axis < 0) {
        const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
        const float slop = kTouchSlopDp * density(window);
        if (std::fabs(drag.x) < slop && std::fabs(drag.y) < slop) return;
        const int wanted = std::fabs(drag.y) >= std::fabs(drag.x) ? 1 : 0;
        // Use the nearest window that can scroll in this direction. Otherwise
        // leave the drag to the widget, such as a slider.
        ImGuiWindow* w = target;
        while (w && (wanted ? w->ScrollMax.y : w->ScrollMax.x) <= 0.0f)
            w = w->ParentWindow;
        if (!w) {
            target = nullptr;
            return;
        }
        target = w;
        axis = wanted;
    }
    const ImVec2 delta = g.IO.MouseDelta;
    if (axis == 1) ImGui::SetScrollY(target, target->Scroll.y - delta.y);
    else ImGui::SetScrollX(target, target->Scroll.x - delta.x);
    // A scroll is not a tap on whatever the finger started on.
    if (g.ActiveId) ImGui::ClearActiveID();
}

// Android Back and TV remote center/OK (KEYCODE_DPAD_CENTER -> SDLK_SELECT)
// become Escape and Enter so ImGui and launcher/menu code handle them alike.
inline void normalize_android_nav_key(SDL_Event& event) {
#if defined(__ANDROID__)
    if (event.type != SDL_KEYDOWN && event.type != SDL_KEYUP) return;
    if (event.key.keysym.sym == SDLK_AC_BACK) {
        event.key.keysym.sym = SDLK_ESCAPE;
        event.key.keysym.scancode = SDL_SCANCODE_ESCAPE;
    } else if (event.key.keysym.sym == SDLK_SELECT) {
        event.key.keysym.sym = SDLK_RETURN;
        event.key.keysym.scancode = SDL_SCANCODE_RETURN;
    }
#else
    (void)event;
#endif
}

}  // namespace gbarecomp::touch_ui
