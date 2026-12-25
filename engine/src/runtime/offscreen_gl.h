// An OpenGL 4.1 core context of its own, for macOS only.
//
// Elsewhere the card's renderer attaches to the context SDL's "opengl"
// renderer runs in. On macOS that context is OpenGL 2.1, which cannot run the
// shaders, so the window uses Metal; the newer OpenGL is only offered as a
// core profile. This makes one on a window that is never shown. Nothing else
// in the program uses OpenGL there, so the context stays current on the
// drawing thread and its pictures reach the Metal window by readback.
#pragma once

#if defined(__APPLE__)

#include <SDL.h>

#include <cstdio>

namespace gbarecomp {

class OffscreenGl {
public:
    // Makes the context on first use, and current on this thread. False when
    // this Mac cannot give one (the reason is printed once).
    bool acquire() {
        if (context_)
            return SDL_GL_GetCurrentContext() == context_ ||
                   SDL_GL_MakeCurrent(window_, context_) == 0;
        if (attempted_) return false;
        attempted_ = true;
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return fail();
        video_ = true;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        window_ = SDL_CreateWindow("", 0, 0, 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (window_) context_ = SDL_GL_CreateContext(window_);
        SDL_GL_ResetAttributes();  // they apply to every later window
        if (!context_) return fail();
        std::fprintf(stderr, "[gpu-field] offscreen OpenGL %s on %s\n",
                     text(0x1F02), text(0x1F01));  // GL_VERSION, GL_RENDERER
        return true;
    }

    // After everything made in the context is gone. A later acquire() starts over.
    void release() {
        if (context_) SDL_GL_DeleteContext(context_);
        if (window_) SDL_DestroyWindow(window_);
        if (video_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        context_ = nullptr;
        window_ = nullptr;
        video_ = attempted_ = false;
    }

private:
    bool fail() {
        std::fprintf(stderr, "[gpu-field] no offscreen OpenGL: %s\n", SDL_GetError());
        release();
        attempted_ = true;
        return false;
    }
    static const char* text(unsigned name) {
        using GetString = const unsigned char* (*)(unsigned);
        const auto get = reinterpret_cast<GetString>(SDL_GL_GetProcAddress("glGetString"));
        const auto* s = get ? reinterpret_cast<const char*>(get(name)) : nullptr;
        return s ? s : "unknown";
    }

    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    bool video_ = false;
    bool attempted_ = false;
};

}  // namespace gbarecomp

#endif
