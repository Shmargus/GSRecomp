#include "android_menu.h"
#include "android_companion.h"
#include <SDL_system.h>
#include <EGL/egl.h>
#include <android/native_window_jni.h>
#include <android/input.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdlrenderer2.h"
#include "touch_ui.h"

namespace android_menu {
namespace {
ANativeWindow* window;
int generation, width, height;
float dpi, font;
bool changed = true;
int showing; // Java's CompanionMenu.showMenu: 0 closed, -1 open with no frame below yet.
Uint64 asked; // When begin was first requested, while it is.
bool placement_requested; // Last request_placement sent to the activity.
bool refused; // Java attached no pane for this request.
EGLDisplay display = EGL_NO_DISPLAY;
EGLSurface surface = EGL_NO_SURFACE;
EGLSurface host_draw, host_read;
EGLContext context;
SDL_Renderer* renderer;
SDL_Texture* texture;
SDL_Texture* previous_target;

void leave_screen();

void show(int id) {
    if (showing == id) return;
    if (id <= 0 && showing > 0) leave_screen(); // A finger on the pane cannot lift from the host menu.
    SDL_AndroidSendMessage(kCompanionMenuShowing, id);
    showing = id;
}

// SDL believes its own surface is current throughout, so nothing else puts it
// back. A pane released before that keeps its surface until the host has its own.
bool restore_host() {
    if (surface == EGL_NO_SURFACE) return true;
    if (eglGetCurrentSurface(EGL_DRAW) == surface &&
        !eglMakeCurrent(display, host_draw, host_read, context)) return false;
    if (!window) {
        eglDestroySurface(display, surface);
        surface = EGL_NO_SURFACE;
    }
    return true;
}

void release() {
    if (texture) SDL_DestroyTexture(texture);
    if (window) ANativeWindow_release(window);
    texture = nullptr;
    window = nullptr;
    generation = 0;
    restore_host();
}

// Java owns attachments. Look one up only after a placement change or when
// opening the menu. Keep a native reference through the render and swap.
void acquire() {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env || env->PushLocalFrame(8) != JNI_OK) return;
    auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
    auto type = activity ? env->GetObjectClass(activity) : nullptr;
    auto get = type ? env->GetMethodID(type, "getCompanionMenuTarget",
        "()Lio/github/shmargus/gsrecomp/CompanionMenu$Target;") : nullptr;
    auto target = get ? env->CallObjectMethod(activity, get) : nullptr;
    if (target && !env->ExceptionCheck()) {
        auto fields = env->GetObjectClass(target);
        auto integer = [&](const char* name) {
            return env->GetIntField(target, env->GetFieldID(fields, name, "I"));
        };
        auto number = [&](const char* name) {
            return env->GetFloatField(target, env->GetFieldID(fields, name, "F"));
        };
        auto output = env->GetObjectField(target, env->GetFieldID(fields, "surface", "Landroid/view/Surface;"));
        width = integer("width");
        height = integer("height");
        dpi = number("density");
        font = number("fontScale");
        if (output && width > 0 && height > 0 && dpi > 0 && font > 0) {
            window = ANativeWindow_fromSurface(env, output);
            generation = integer("generation");
        }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
}

bool bind_gl() {
    display = eglGetCurrentDisplay();
    context = eglGetCurrentContext();
    if (display == EGL_NO_DISPLAY || context == EGL_NO_CONTEXT) return false;
    if (surface == EGL_NO_SURFACE) {
        EGLint id, count;
        if (!eglQueryContext(display, context, EGL_CONFIG_ID, &id)) return false;
        EGLConfig config;
        const EGLint attrs[] = {EGL_CONFIG_ID, id, EGL_NONE};
        if (!eglChooseConfig(display, attrs, &config, 1, &count) || count != 1) return false;
        surface = eglCreateWindowSurface(display, config, window, nullptr);
        if (surface == EGL_NO_SURFACE) return false;
    }
    if (eglGetCurrentSurface(EGL_DRAW) == surface) return true; // Keep the host's own.
    host_draw = eglGetCurrentSurface(EGL_DRAW);
    host_read = eglGetCurrentSurface(EGL_READ);
    return eglMakeCurrent(display, surface, surface, context);
}

bool bind_software() {
    if (!texture) {
        if (ANativeWindow_setBuffersGeometry(window, width, height, WINDOW_FORMAT_RGBA_8888) != 0) return false;
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height);
    }
    previous_target = SDL_GetRenderTarget(renderer);
    return texture && SDL_SetRenderTarget(renderer, texture) == 0;
}

void cancel_pointer() {
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    if (ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Mouse)
        ImGui::ClearActiveID();
}

// A quick tap can still be queued for the screen the menu is leaving.
void leave_screen() {
    auto& queue = ImGui::GetCurrentContext()->InputEventsQueue;
    for (int i = queue.Size; i-- > 0;)
        if (queue[i].Source == ImGuiInputSource_Mouse) queue.erase(queue.Data + i);
    cancel_pointer();
}

// The arrows the last frame drew here: a touch that starts on one scrolls its list a row (the next row's hit box
// reaches into the band, so a tap there would choose a row the list does not show) and stays off the rows.
struct ListArrow {
    ImGuiID list;
    ImRect band;
    float row; // signed: up scrolls back
};
std::vector<ListArrow> arrows;
bool arrow_held;

bool scroll_list(float x, float y) {
    for (const ListArrow& arrow : arrows) {
        ImGuiWindow* list = ImGui::FindWindowByID(arrow.list);
        if (!list || !list->Active || !arrow.band.Contains(ImVec2(x, y))) continue;
        // A tap still queued for ImGui (it trickles one button change a frame) would land after the scroll, on
        // the next row: that press only stops at the arrow.
        for (const ImGuiInputEvent& queued : ImGui::GetCurrentContext()->InputEventsQueue)
            if (queued.Type == ImGuiInputEventType_MousePos || queued.Type == ImGuiInputEventType_MouseButton)
                return true;
        const float pitch = std::fabs(arrow.row), rows = list->Scroll.y / pitch; // whole rows from any drag offset
        ImGui::SetScrollY(list, (arrow.row > 0 ? std::floor(rows) : std::ceil(rows)) * pitch + arrow.row);
        return true;
    }
    return false;
}

// A list drawn here with rows past an edge marks it as the DS does, a small arrow in the band between its whole
// rows (touch_ui::size_list) and that edge. Before Render, so over the rows a scroll brings into the band.
void list_arrows(ImGuiContext* ui, ImGuiContextHook*) {
    arrows.clear();
    if (gbarecomp::touch_ui::destination_density <= 0) return;
    const float row = gbarecomp::touch_ui::companion_target() + ui->Style.ItemSpacing.y;
    const ImU32 ink = ImGui::ColorConvertFloat4ToU32(ui->Style.Colors[ImGuiCol_Text]);
    for (ImGuiWindow* list : ui->Windows) {
        if (!(list->Flags & ImGuiWindowFlags_Popup) || !list->Active || list->Hidden ||
            std::strncmp(list->Name, "##Combo_", 8) != 0)
            continue;
        // Half the band tall, twice as wide, its middle on the band's; only while a row reaches past the window's
        // edge (pad input scrolls the last row to that edge, into the band, and nothing is left beyond it).
        const float band = list->WindowPadding.y, tall = std::floor(band * 0.5f);
        const float inset = std::floor((band - tall) * 0.5f), x = std::floor(list->InnerRect.GetCenter().x);
        const ImVec2 lo = list->Pos, hi(lo.x + list->Size.x, lo.y + list->Size.y), size(tall, tall);
        const float edge = list->InnerRect.Max.x; // the scroll bar beside the band keeps its drag
        ImDrawList* draw = list->DrawList;
        draw->PushClipRect(lo, hi);
        if (list->Scroll.y > band + 0.5f) {
            ImGui::RenderArrowPointingAt(draw, ImVec2(x, lo.y + inset), size, ImGuiDir_Up, ink);
            arrows.push_back({list->ID, ImRect(lo.x, lo.y, edge, lo.y + band), -row});
        }
        if (list->Scroll.y < list->ScrollMax.y - band - 0.5f) {
            ImGui::RenderArrowPointingAt(draw, ImVec2(x, hi.y - inset), size, ImGuiDir_Down, ink);
            arrows.push_back({list->ID, ImRect(lo.x, hi.y - band, edge, hi.y), row});
        }
        draw->PopClipRect();
    }
}
} // namespace

bool handle_event(const SDL_Event& e) {
    if (android_read_screens_event(e)) return true;
    if (active() && (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL ||
        e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP)) return true;
    if (e.type != SDL_USEREVENT || e.user.code < kSurfaceEvent ||
        e.user.code > kSurfaceEvent + 1 + AMOTION_EVENT_ACTION_CANCEL) return false;
    const int action = e.user.code - kSurfaceEvent - 1;
    if (action < 0 && e.user.windowID == UINT32_MAX) {
        refused = true; // CompanionMenu.refuse
    } else if (action < 0) {
        if (showing > 0) leave_screen();
        changed = true;
    } else if (showing > 0 && !changed && e.user.windowID == static_cast<Uint32>(showing)) {
        if (action == AMOTION_EVENT_ACTION_DOWN)
            arrow_held = scroll_list(static_cast<float>(reinterpret_cast<intptr_t>(e.user.data1)),
                                     static_cast<float>(reinterpret_cast<intptr_t>(e.user.data2)));
        if (arrow_held) {
            arrow_held = action != AMOTION_EVENT_ACTION_UP && action != AMOTION_EVENT_ACTION_CANCEL;
            return true;
        }
        auto& io = ImGui::GetIO();
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        if (action == AMOTION_EVENT_ACTION_CANCEL) cancel_pointer();
        else {
            io.AddMousePosEvent(static_cast<float>(reinterpret_cast<intptr_t>(e.user.data1)),
                                static_cast<float>(reinterpret_cast<intptr_t>(e.user.data2)));
            if (action != AMOTION_EVENT_ACTION_MOVE)
                io.AddMouseButtonEvent(ImGuiMouseButton_Left, action == AMOTION_EVENT_ACTION_DOWN);
            // Deliver the release at the button, then clear hover. The next
            // page can put a different control under the lifted finger.
            if (action == AMOTION_EVENT_ACTION_UP)
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
    }
    return true;
}

bool begin(bool requested, SDL_Renderer* software_renderer, bool request_placement) {
    if (request_placement && placement_requested != requested) {
        placement_requested = requested;
        SDL_AndroidSendMessage(kRequestCompanion, requested);
    }
    gbarecomp::touch_ui::destination_density = 0;
    if (!requested) {
        close();
        asked = 0;
        return false;
    }
    if (!asked) {
        asked = SDL_GetTicks64();
        refused = false;
    }
    // The pane can go on showing the menu while the host is refused.
    if (!restore_host() && (changed || !window)) {
        show(0);
        return false;
    }
    if (changed) {
        release();
        acquire();
        changed = false;
    }
    if (!window) {
        show(-1); // The pane keeps its content hidden until the menu's frame arrives.
        return false;
    }
    renderer = software_renderer;
    if (!(renderer ? bind_software() : bind_gl())) {
        std::fprintf(stderr, "[companion-menu] surface unavailable\n");
        release();
        show(0);
        return false;
    }
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DisplayFramebufferScale = ImVec2(1, 1);
    if (showing != generation) leave_screen();
    ImGuiContext& ui = *ImGui::GetCurrentContext();
    const auto arrows = [](const ImGuiContextHook& hook) { return hook.Callback == list_arrows; };
    if (std::none_of(ui.Hooks.begin(), ui.Hooks.end(), arrows)) { // once per context
        ImGuiContextHook hook;
        hook.Type = ImGuiContextHookType_RenderPre;
        hook.Callback = list_arrows;
        ImGui::AddContextHook(&ui, &hook);
    }
    gbarecomp::touch_ui::destination_density = dpi;
    return true;
}

void finish() {
    // A repeating direction can otherwise move ImGui focus between a finger
    // going down on a button and coming up on it, cancelling the click.
    ImGuiContext& ui = *ImGui::GetCurrentContext();
    if (ui.IO.MouseDown[0] && ui.ActiveId && ui.ActiveIdSource == ImGuiInputSource_Mouse) {
        ui.ActiveIdUsingNavDirMask = (1 << ImGuiDir_COUNT) - 1;
        ImGui::NavMoveRequestCancel();
    }
    bool posted = false;
    if (renderer) {
        ANativeWindow_Buffer buffer;
        if (ANativeWindow_lock(window, &buffer, nullptr) == 0) {
            if (buffer.width == width && buffer.height == height)
                posted = SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_RGBA32,
                                                buffer.bits, buffer.stride * 4) == 0;
            posted = ANativeWindow_unlockAndPost(window) == 0 && posted;
        }
        SDL_SetRenderTarget(renderer, previous_target);
    } else {
        posted = eglSwapBuffers(display, surface);
        if (!restore_host())
            std::fprintf(stderr, "[companion-menu] cannot restore the host surface\n");
    }
    if (!posted) {
        std::fprintf(stderr, "[companion-menu] post failed\n");
        release();
    }
    show(posted ? generation : 0);
    gbarecomp::touch_ui::destination_density = 0;
}

// The host's art is one host-sized draw list. The same live menu and its
// child/choice windows render into the companion's SDL render target.
void render_split(SDL_Renderer* renderer, ImDrawList* host_list, const ImVec2& host_size, SDL_Color clear) {
    ImDrawData menu, host;
    menu.DisplaySize = ImGui::GetDrawData()->DisplaySize;
    host.DisplaySize = host_size;
    menu.FramebufferScale = host.FramebufferScale = {1, 1};
    for (auto* list : ImGui::GetDrawData()->CmdLists)
        (list == host_list ? host : menu).AddDrawList(list);
    SDL_SetRenderDrawColor(renderer, clear.r, clear.g, clear.b, clear.a);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer2_RenderDrawData(&menu, renderer);
    finish();
    SDL_SetRenderDrawColor(renderer, clear.r, clear.g, clear.b, clear.a);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer2_RenderDrawData(&host, renderer);
}

void close() {
    show(0);
    if (window || surface != EGL_NO_SURFACE) release();
    changed = true;
}

float density() { return gbarecomp::touch_ui::destination_density; }
float font_scale() { return gbarecomp::touch_ui::destination_density > 0 ? font : 1; }
float density(SDL_Window* window) {
    static float host = 0;
    static int display = -1;
    if (gbarecomp::touch_ui::destination_density > 0) {
        host = 0;
        return gbarecomp::touch_ui::destination_density;
    }
    const int now = window ? SDL_GetWindowDisplayIndex(window) : 0;
    if (!host || now != display) {
        display = now;
        host = gbarecomp::touch_ui::density(window);
    }
    return host;
}
void restyle(SDL_Window* window, const ImGuiStyle& base, float sizes, float font_px, float text_px) {
    static float fitted[4];
    const float now[4] = {gbarecomp::touch_ui::destination_density, sizes, font_px, text_px};
    if (font_px <= 0 || std::equal(std::begin(now), std::end(now), std::begin(fitted))) return;
    std::copy(std::begin(now), std::end(now), std::begin(fitted));
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiStyle sized = base;
    std::copy(std::begin(style.Colors), std::end(style.Colors), std::begin(sized.Colors));
    style = sized;
    ImGui::GetIO().FontGlobalScale = text_px / font_px;
    gbarecomp::touch_ui::apply_style(window, sizes, text_px);
}
bool active() { return showing > 0; }
bool placing() { return asked && !window && !refused && SDL_GetTicks64() - asked < 300; }
void screen_choice(const char* label, const char* (*text)(const char*),
                   const std::function<bool(const char*, const char*)>& open,
                   const std::function<bool(const char*, bool)>& row) {
    const CompanionScreens& screens = android_companion_screens();
    if (!screens.offered) return;
    const auto name = [&](int i) {
        if (i < 0 || i >= static_cast<int>(screens.rows.size())) return std::string();
        const CompanionScreens::Row& r = screens.rows[static_cast<std::size_t>(i)];
        return CompanionScreens::compose(r.kind, r.number, r.away, text);
    };
    // On either screen, every row whole and, as a row's text is drawn rather than measured, its widest label
    // ("Other screen (not available)") whole beside a native row's "> " mark.
    const ImGuiStyle& style = ImGui::GetStyle();
    float widest = 0;
    for (int i = 0; i < static_cast<int>(screens.rows.size()); ++i)
        widest = std::max(widest, ImGui::CalcTextSize(name(i).c_str()).x);
    gbarecomp::touch_ui::size_list(
        widest + ImGui::CalcTextSize("> ").x + 2 * (style.FramePadding.x + style.WindowPadding.x));
    if (!open(label, name(screens.checked).c_str())) return;
    for (int i = 0; i < static_cast<int>(screens.rows.size()); ++i) {
        if (row(name(i).c_str(), i == screens.checked)) android_choose_companion_screen(i);
        if (i == screens.checked) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
}
} // namespace android_menu
