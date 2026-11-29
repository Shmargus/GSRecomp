#include "android_menu.h"
#include <SDL_system.h>
#include <EGL/egl.h>
#include <android/native_window_jni.h>
#include <android/input.h>
#include "imgui.h"
#include "imgui_internal.h"

namespace android_menu {
namespace {
ANativeWindow* window;
int generation, width, height;
float dpi, font;
bool changed = true;
int showing;
EGLDisplay display = EGL_NO_DISPLAY;
EGLSurface surface = EGL_NO_SURFACE;
EGLSurface host_draw, host_read;
EGLContext context;
SDL_Renderer* renderer;
SDL_Texture* texture;
SDL_Texture* previous_target;

void show(int id) {
    if (showing == id) return;
    SDL_AndroidSendMessage(0x8001, id); // GameActivity.COMMAND_USER + 1
    showing = id;
}

void release() {
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    if (texture) SDL_DestroyTexture(texture);
    if (window) ANativeWindow_release(window);
    surface = EGL_NO_SURFACE;
    texture = nullptr;
    window = nullptr;
    generation = 0;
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
} // namespace

bool handle_event(const SDL_Event& e) {
    if (e.type != SDL_USEREVENT || e.user.code < kSurfaceEvent ||
        e.user.code > kSurfaceEvent + 1 + AMOTION_EVENT_ACTION_CANCEL) return false;
    const int action = e.user.code - kSurfaceEvent - 1;
    if (action < 0) {
        if (showing) cancel_pointer();
        changed = true;
    } else if (showing && !changed && e.user.windowID == static_cast<Uint32>(showing)) {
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

bool begin(bool requested, SDL_Renderer* software_renderer) {
    if (!requested) {
        close();
        return false;
    }
    if (changed) {
        release();
        acquire();
        changed = false;
    }
    if (!window) {
        show(0);
        return false;
    }
    renderer = software_renderer;
    if (!(renderer ? bind_software() : bind_gl())) {
        SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Companion menu surface unavailable");
        release();
        show(0);
        return false;
    }
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DisplayFramebufferScale = ImVec2(1, 1);
    if (showing != generation) cancel_pointer();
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
        eglMakeCurrent(display, host_draw, host_read, context);
    }
    if (!posted) release();
    show(posted ? generation : 0);
}

void close() {
    if (showing) cancel_pointer();
    show(0);
    if (window || surface != EGL_NO_SURFACE) release();
    changed = true;
}

float density() { return window ? dpi : 0; }
float font_scale() { return window ? font : 1; }
bool active() { return showing != 0; }
} // namespace android_menu
