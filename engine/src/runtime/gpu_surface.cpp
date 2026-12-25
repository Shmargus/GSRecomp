// gpu_surface.cpp -- see gpu_surface.h.
//
// Entry points are loaded through SDL rather than a loader library. Windows'
// opengl32 exports only OpenGL 1.1, so everything newer -- shaders, buffers,
// vertex arrays, framebuffers -- has to be fetched at runtime. Dear ImGui
// ships its own loader for its own use; reaching into that would couple us to
// its internals, and the set we need is small enough to fetch directly.
#include "gpu_surface.h"

#include <SDL.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../armv4t/env_flag.h"
#include "gl_platform.h"
#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_SDL2)
#include "mali_capture.h"
#include "runtime_bus_bridge.h"
#endif

namespace gbarecomp {
namespace {

bool contains_mali_ci(const char* text) {
    if (!text) return false;
    for (const char* p = text; *p; ++p) {
        if ((p[0] == 'm' || p[0] == 'M') &&
            (p[1] == 'a' || p[1] == 'A') &&
            (p[2] == 'l' || p[2] == 'L') &&
            (p[3] == 'i' || p[3] == 'I')) {
            return true;
        }
    }
    return false;
}

// ── constants newer than the 1.1 headers Windows ships ──────────────────────
constexpr GLenum kArrayBuffer          = 0x8892;
constexpr GLenum kStreamDraw           = 0x88E0;
constexpr GLenum kFragmentShader       = 0x8B30;
constexpr GLenum kVertexShader         = 0x8B31;
constexpr GLenum kCompileStatus        = 0x8B81;
constexpr GLenum kLinkStatus           = 0x8B82;
constexpr GLenum kInfoLogLength        = 0x8B84;
constexpr GLenum kFramebuffer          = 0x8D40;
constexpr GLenum kColorAttachment0     = 0x8CE0;
constexpr GLenum kFramebufferComplete  = 0x8CD5;
constexpr GLenum kFramebufferBinding   = 0x8CA6;
constexpr GLenum kTexture0             = 0x84C0;
constexpr GLenum kActiveTextureEnum    = 0x84E0;
constexpr GLenum kArrayBufferBinding   = 0x8894;
constexpr GLenum kVertexArrayBinding   = 0x85B5;
constexpr GLenum kCurrentProgram       = 0x8B8D;
constexpr GLenum kR8UI                 = 0x8232;
constexpr GLenum kR16UI                = 0x8234;
constexpr GLenum kRedInteger           = 0x8D94;
constexpr GLenum kClampToEdge          = 0x812F;
constexpr GLenum kRenderbuffer         = 0x8D41;
constexpr GLenum kDepthAttachment      = 0x8D00;
constexpr GLenum kDepthComponent24     = 0x81A6;
constexpr GLenum kRenderbufferBinding  = 0x8CA7;
// Pixel-transfer state. Each of these silently changes which bytes GL
// reads from -- or writes to -- the pointer a caller hands it.
constexpr GLenum kUnpackRowLength      = 0x0CF2;
constexpr GLenum kUnpackSkipRows       = 0x0CF3;
constexpr GLenum kUnpackSkipPixels     = 0x0CF4;
constexpr GLenum kUnpackImageHeight    = 0x806E;
constexpr GLenum kUnpackSkipImages     = 0x806D;
constexpr GLenum kPackRowLength        = 0x0D02;
constexpr GLenum kPackSkipRows         = 0x0D03;
constexpr GLenum kPackSkipPixels       = 0x0D04;
constexpr GLenum kPixelUnpackBuffer    = 0x88EC;
constexpr GLenum kPixelPackBuffer      = 0x88EB;
constexpr GLenum kPixelUnpackBufferBinding = 0x88EF;
constexpr GLenum kPixelPackBufferBinding   = 0x88ED;
constexpr GLenum kBlendDstRgb          = 0x80C8;
constexpr GLenum kBlendSrcRgb          = 0x80C9;
constexpr GLenum kBlendDstAlpha        = 0x80CA;
constexpr GLenum kBlendSrcAlpha        = 0x80CB;
constexpr GLenum kStreamRead           = 0x88E1;
constexpr GLenum kSyncGpuCommandsComplete = 0x9117;
constexpr GLenum kSyncFlushCommandsBit = 0x00000001;
constexpr GLenum kAlreadySignaled      = 0x911A;
constexpr GLenum kConditionSatisfied   = 0x911C;

// ── the entry points we need ────────────────────────────────────────────────
#define GPU_GL_FUNCTIONS(X)                                                    \
    X(GLuint,  CreateShader,   (GLenum))                                       \
    X(void,    ShaderSource,    (GLuint, GLsizei, const char* const*, const GLint*)) \
    X(void,    CompileShader,   (GLuint))                                      \
    X(void,    GetShaderiv,     (GLuint, GLenum, GLint*))                      \
    X(void,    GetShaderInfoLog,(GLuint, GLsizei, GLsizei*, char*))            \
    X(void,    DeleteShader,    (GLuint))                                      \
    X(GLuint,  CreateProgram,   (void))                                        \
    X(void,    AttachShader,    (GLuint, GLuint))                              \
    X(void,    LinkProgram,     (GLuint))                                      \
    X(void,    GetProgramiv,    (GLuint, GLenum, GLint*))                      \
    X(void,    GetProgramInfoLog,(GLuint, GLsizei, GLsizei*, char*))           \
    X(void,    DeleteProgram,   (GLuint))                                      \
    X(void,    UseProgram,      (GLuint))                                      \
    X(GLint,   GetUniformLocation,(GLuint, const char*))                       \
    X(void,    GetUniformiv,    (GLuint, GLint, GLint*))                       \
    X(void,    GetUniformfv,    (GLuint, GLint, GLfloat*))                     \
    X(void,    Uniform1i,       (GLint, GLint))                                \
    X(void,    Uniform1f,       (GLint, GLfloat))                              \
    X(void,    Uniform2f,       (GLint, GLfloat, GLfloat))                     \
    X(void,    Uniform4f,       (GLint, GLfloat, GLfloat, GLfloat, GLfloat))   \
    X(void,    UniformMatrix4fv,(GLint, GLsizei, GLboolean, const GLfloat*))   \
    X(void,    Uniform4iv,      (GLint, GLsizei, const GLint*))                \
    X(void,    Uniform4fv,      (GLint, GLsizei, const GLfloat*))              \
    X(void,    GenVertexArrays, (GLsizei, GLuint*))                            \
    X(void,    BindVertexArray, (GLuint))                                      \
    X(void,    DeleteVertexArrays,(GLsizei, const GLuint*))                    \
    X(void,    GenBuffers,      (GLsizei, GLuint*))                            \
    X(void,    BindBuffer,      (GLenum, GLuint))                              \
    X(void,    BufferData,      (GLenum, ptrdiff_t, const void*, GLenum))      \
    X(void,    BufferSubData,   (GLenum, ptrdiff_t, ptrdiff_t, const void*))   \
    X(void,    DeleteBuffers,   (GLsizei, const GLuint*))                      \
    X(void,    VertexAttribPointer,(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(void,    EnableVertexAttribArray,(GLuint))                               \
    X(void,    GenFramebuffers, (GLsizei, GLuint*))                            \
    X(void,    BindFramebuffer, (GLenum, GLuint))                              \
    X(void,    FramebufferTexture2D,(GLenum, GLenum, GLenum, GLuint, GLint))   \
    X(GLenum,  CheckFramebufferStatus,(GLenum))                                \
    X(void,    DeleteFramebuffers,(GLsizei, const GLuint*))                    \
    X(void,    ActiveTexture,   (GLenum))                                      \
    X(void,    BindAttribLocation,(GLuint, GLuint, const char*))                \
    X(void,    GenRenderbuffers,(GLsizei, GLuint*))                            \
    X(void,    BindRenderbuffer,(GLenum, GLuint))                              \
    X(void,    RenderbufferStorage,(GLenum, GLenum, GLsizei, GLsizei))         \
    X(void,    FramebufferRenderbuffer,(GLenum, GLenum, GLenum, GLuint))       \
    X(void,    DeleteRenderbuffers,(GLsizei, const GLuint*))                    \
    X(void,    BlendFuncSeparate,(GLenum, GLenum, GLenum, GLenum))

#define GPU_DECLARE(ret, name, args) ret (APIENTRY* gl##name) args = nullptr;
GPU_GL_FUNCTIONS(GPU_DECLARE)
#undef GPU_DECLARE

// Fills every gl* pointer in one GPU_GL_*_FUNCTIONS group. False when any is
// missing.
#define GPU_LOAD(ret, name, args)                                                  gl##name = reinterpret_cast<ret (APIENTRY*) args>(                                 SDL_GL_GetProcAddress("gl" #name));                                        if (!gl##name) ok = false;

bool load_all() {
    bool ok = true;
    GPU_GL_FUNCTIONS(GPU_LOAD)
    return ok;
}

// GLX hands out a pointer for any name, supported or not, so the context's
// version decides whether an optional group is used, not the lookup alone.
// OpenGL ES prefixes its version string with "OpenGL ES ", so scan to the
// first digit before parsing major.minor.
bool gl_version_at_least(int want_major, int want_minor) {
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    if (!version) return false;
    while (*version && (*version < '0' || *version > '9')) ++version;
    int major = 0, minor = 0;
    return std::sscanf(version, "%d.%d", &major, &minor) == 2 &&
           (major > want_major || (major == want_major && minor >= want_minor));
}

// Optional: set a uniform without binding its program (OpenGL 4.1 /
// ARB_separate_shader_objects, or OpenGL ES 3.1+ core). Without them the
// setters fall back to binding the program around the set.
#define GPU_GL_PROGRAM_UNIFORM_FUNCTIONS(X)                                        X(void,    ProgramUniform1i, (GLuint, GLint, GLint))                           X(void,    ProgramUniform1f, (GLuint, GLint, GLfloat))                         X(void,    ProgramUniform2f, (GLuint, GLint, GLfloat, GLfloat))                X(void,    ProgramUniform4f, (GLuint, GLint, GLfloat, GLfloat, GLfloat, GLfloat))     X(void,    ProgramUniformMatrix4fv,(GLuint, GLint, GLsizei, GLboolean, const GLfloat*))     X(void,    ProgramUniform4iv, (GLuint, GLint, GLsizei, const GLint*))          X(void,    ProgramUniform4fv, (GLuint, GLint, GLsizei, const GLfloat*))

// Optional: asynchronous readback (OpenGL 3.2 sync objects). GLsync is an
// opaque pointer; Windows' 1.1 headers do not declare it.
using GpuSync = void*;
#define GPU_GL_READBACK_FUNCTIONS(X)                                               X(GpuSync, FenceSync,       (GLenum, GLbitfield))                              X(GLenum,  ClientWaitSync,  (GpuSync, GLbitfield, std::uint64_t))              X(void,    DeleteSync,      (GpuSync))                                         X(void,    GetBufferSubData,(GLenum, ptrdiff_t, ptrdiff_t, void*))

#define GPU_DECLARE(ret, name, args) ret (APIENTRY* gl##name) args = nullptr;
GPU_GL_PROGRAM_UNIFORM_FUNCTIONS(GPU_DECLARE)
GPU_GL_READBACK_FUNCTIONS(GPU_DECLARE)
#undef GPU_DECLARE

bool g_program_uniforms = false;
bool g_async_readback = false;

bool load_program_uniforms() {
#if defined(GBARECOMP_GLES)
    if (!gl_version_at_least(3, 1)) return false;
#else
    // A core context has no such string and records an error for asking.
    const char* extensions = gl_version_at_least(4, 1) ? nullptr :
        reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!gl_version_at_least(4, 1) &&
        !(extensions && std::strstr(extensions, "GL_ARB_separate_shader_objects")))
        return false;
#endif
    bool ok = true;
    GPU_GL_PROGRAM_UNIFORM_FUNCTIONS(GPU_LOAD)
    return ok;
}

bool load_async_readback() {
#if defined(GBARECOMP_GLES)
    return false;
#else
    if (!gl_version_at_least(3, 2)) return false;
    bool ok = true;
    GPU_GL_READBACK_FUNCTIONS(GPU_LOAD)
    return ok;
#endif
}
#undef GPU_LOAD

// GL's row 0 is the bottom of the image; flip while dropping alpha to give the
// top-down RGB888 layout the host presents.
void rgba_bottom_up_to_rgb(const std::uint8_t* rgba, int width, int height,
                           std::uint8_t* out_rgb) {
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* src =
            rgba + static_cast<std::size_t>(height - 1 - y) * width * 4u;
        std::uint8_t* dst = out_rgb + static_cast<std::size_t>(y) * width * 3u;
        for (int x = 0; x < width; ++x) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }
}

// Pixel-transfer state that changes where a pack lands: a stale pack row
// length or a bound pack buffer would have GL write outside the caller's
// memory. Set to plain defaults (no pack buffer) for one readback and put
// back, with the 2D texture binding, when the guard leaves scope.
struct PackState {
    GLint alignment = 4, row_length = 0, skip_rows = 0, skip_pixels = 0;
    GLint pack_buffer = 0, texture = 0;
    PackState() {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
        glGetIntegerv(kPackRowLength, &row_length);
        glGetIntegerv(kPackSkipRows, &skip_rows);
        glGetIntegerv(kPackSkipPixels, &skip_pixels);
        glGetIntegerv(kPixelPackBufferBinding, &pack_buffer);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(kPackRowLength, 0);
        glPixelStorei(kPackSkipRows, 0);
        glPixelStorei(kPackSkipPixels, 0);
        if (pack_buffer) glBindBuffer(kPixelPackBuffer, 0);
    }
    ~PackState() {
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
        glPixelStorei(kPackRowLength, row_length);
        glPixelStorei(kPackSkipRows, skip_rows);
        glPixelStorei(kPackSkipPixels, skip_pixels);
        glBindBuffer(kPixelPackBuffer, static_cast<GLuint>(pack_buffer));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
    }
    PackState(const PackState&) = delete;
    PackState& operator=(const PackState&) = delete;
};

// Every quad becomes two triangles; each vertex carries position, texture
// coordinate, depth and tint.
constexpr int kFloatsPerVertex = 9;
constexpr int kVerticesPerQuad = 6;

const char* kBlitVertex =
    "#version 130\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "in float a_depth;\n"
    "in vec4 a_tint;\n"
    "uniform mat4 u_transform;\n"
    "out vec2 v_uv;\n"
    "out vec4 v_tint;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  v_tint = a_tint;\n"
    "  gl_Position = u_transform * vec4(a_pos, a_depth, 1.0);\n"
    "}\n";

const char* kBlitFragment =
    "#version 130\n"
    "in vec2 v_uv;\n"
    "in vec4 v_tint;\n"
    "uniform sampler2D u_texture;\n"
    "out vec4 o_colour;\n"
    "void main() {\n"
    "  o_colour = texture(u_texture, v_uv) * v_tint;\n"
    "}\n";

// The bound GL_TEXTURE_2D's level 0 as RGBA8 into `out` (a client pointer,
// or an offset into the bound pixel-pack buffer). Desktop GL reads the
// texture directly; OpenGL ES has no glGetTexImage, so it attaches the
// texture to a scratch read framebuffer and reads that. Both give row 0 as
// the texture's first row.
void get_bound_texture_rgba(GLuint texture, int width, int height, void* out) {
#if defined(GBARECOMP_GLES)
    constexpr GLenum kReadFramebuffer = 0x8CA8;
    constexpr GLenum kReadFramebufferBinding = 0x8CAA;
    GLint previous = 0;
    glGetIntegerv(kReadFramebufferBinding, &previous);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(kReadFramebuffer, fbo);
    glFramebufferTexture2D(kReadFramebuffer, kColorAttachment0, GL_TEXTURE_2D,
                           texture, 0);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, out);
    glBindFramebuffer(kReadFramebuffer, static_cast<GLuint>(previous));
    glDeleteFramebuffers(1, &fbo);
#else
    (void)texture; (void)width; (void)height;
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, out);
#endif
}

// Orthographic projection over a width x height rectangle with y downward,
// column-major, which is what GL expects.
void ortho(float* m, float width, float height) {
    std::memset(m, 0, sizeof(float) * 16);
    m[0]  =  2.0f / width;
    m[5]  = -2.0f / height;
    m[10] = -1.0f;
    m[12] = -1.0f;
    m[13] =  1.0f;
    m[15] =  1.0f;
}

}  // namespace

struct GpuSurface::SavedState {
    GLint framebuffer = 0;
    GLint program = 0;
    GLint array_buffer = 0;
    GLint vertex_array = 0;
    GLint active_texture = 0;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint scissor_box[4] = {0, 0, 0, 0};
    GLboolean blend = GL_FALSE;
    GLboolean depth_test = GL_FALSE;
    GLboolean scissor = GL_FALSE;
    GLboolean depth_mask = GL_TRUE;
    // SDL's renderer remembers the clear colour it last set and skips setting
    // it again, so a colour left behind here becomes its window clear colour
    // (the margins around the picture).
    GLfloat clear_color[4] = {0, 0, 0, 1};
    GLint blend_src_rgb = GL_ONE, blend_dst_rgb = GL_ZERO;
    GLint blend_src_alpha = GL_ONE, blend_dst_alpha = GL_ZERO;
};

struct GpuSurface::UniformSlot {
    GLint location = -1;
    bool known = false;  // `value` holds what the program last received
    float value[4] = {};
};

struct GpuSurface::Targets {
    std::unordered_map<GLuint, GLuint> framebuffer_of;  // by colour texture
    std::unordered_map<GLuint, bool> depth_of;          // whether FBO wants depth_rb_
    std::unordered_map<GLuint, GpuTextureFormat> format_of;  // avoids format query on upload
    GLuint current = 0;      // what begin_frame binds; 0 = the main target's
    GLuint main_carries = 0; // the texture attached to the main framebuffer
    bool main_has_depth = false;
    // Per-frame GL binding cache (reset in begin_frame) to avoid redundant
    // glBindVertexArray / glUseProgram / glBindTexture across consecutive sprites.
    static constexpr std::size_t kTrackedUnits = 16;
    bool vao_bound = false;
    GLuint bound_program = 0;
    GLuint bound_tex[kTrackedUnits] = {};
    bool tex_known[kTrackedUnits] = {};
    std::vector<float> vertices;  // draw_quads' corner data, kept between calls
};

struct GpuSurface::UniformCache {
    // The last slot found for each (program, name pointer). Callers pass the
    // same literals every frame, so most lookups end here with one short
    // string compare instead of hashing the name (measured: uniform_slot
    // took 2.9% of a phone's game thread). The compare
    // keeps a reused name buffer with new text from matching.
    struct Recent {
        GpuProgram program = 0;
        const char* name = nullptr;
        const std::string* key = nullptr;
        UniformSlot* slot = nullptr;
    };
    static constexpr std::size_t kRecent = 256;
    Recent recent[kRecent];
    struct NameHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };
    using Slots = std::unordered_map<std::string, UniformSlot, NameHash,
                                     std::equal_to<>>;
    std::unordered_map<GpuProgram, Slots> programs;
};

struct GpuSurface::Readback {
    struct Slot {
        GLuint buffer = 0;
        std::size_t capacity = 0;
        GpuSync fence = nullptr;
        int width = 0, height = 0;
    };
    Slot slots[2];
    int last = -1;  // slot of the most recent begin, -1 when none is queued
    int next = 0;
    std::vector<std::uint8_t> rgba;
};

GpuSurface::~GpuSurface() { release(); }

bool GpuSurface::init() {
    if (ready_) return true;

    if (!SDL_GL_GetCurrentContext()) {
        failure_ = "no OpenGL context is current on this thread";
        return false;
    }
    if (!load_all()) {
        failure_ = "this OpenGL context is missing shader, buffer or "
                   "framebuffer support";
        return false;
    }
    const GLubyte* version = glGetString(GL_VERSION);
    if (!version) {
        failure_ = "the OpenGL context reported no version";
        return false;
    }

    saved_ = new SavedState();
    uniforms_ = new UniformCache();
    targets_ = new Targets();
    g_program_uniforms = !gpu_mali_safe_gl() && load_program_uniforms();
    g_async_readback = load_async_readback();
    readback_ = new Readback();

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glGenFramebuffers(1, &fbo_);
    if (!vao_ || !vbo_ || !fbo_) {
        failure_ = "could not create the vertex array, buffer or framebuffer";
        release();
        return false;
    }
    // Configure the VAO's attribute layout once for vbo_; glBufferData later
    // updates storage without invalidating these bindings.
    {
        GLint prev_vao = 0, prev_vbo = 0;
        glGetIntegerv(kVertexArrayBinding, &prev_vao);
        glGetIntegerv(kArrayBufferBinding, &prev_vbo);
        glBindVertexArray(vao_);
        glBindBuffer(kArrayBuffer, vbo_);
        const GLsizei stride = kFloatsPerVertex * sizeof(float);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const void*>(2 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const void*>(4 * sizeof(float)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const void*>(5 * sizeof(float)));
        glBindVertexArray(static_cast<GLuint>(prev_vao));
        glBindBuffer(kArrayBuffer, static_cast<GLuint>(prev_vbo));
    }

    char log[1024] = {};
    blit_program_ = create_program(kBlitVertex, kBlitFragment, log, sizeof log);
    if (!blit_program_) {
        std::fprintf(stderr, "gpu_surface: blit shader failed: %s\n", log);
        failure_ = "the built-in shader did not compile on this driver";
        release();
        return false;
    }

    ready_ = true;
    failure_ = nullptr;
    return true;
}

void GpuSurface::release() {
    if (blit_program_) {
        forget_program_uniforms(blit_program_);
        glDeleteProgram(blit_program_);
        blit_program_ = 0;
    }
    if (target_tex_) { glDeleteTextures(1, &target_tex_); target_tex_ = 0; }
    if (depth_rb_) { glDeleteRenderbuffers(1, &depth_rb_); depth_rb_ = 0; }
    if (targets_) {
        for (auto& [texture, framebuffer] : targets_->framebuffer_of)
            glDeleteFramebuffers(1, &framebuffer);
        delete targets_;
        targets_ = nullptr;
    }
    if (fbo_) { glDeleteFramebuffers(1, &fbo_); fbo_ = 0; }
    if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    delete saved_;
    saved_ = nullptr;
    delete uniforms_;
    uniforms_ = nullptr;
    if (readback_) {
        for (auto& slot : readback_->slots) {
            if (slot.fence) glDeleteSync(slot.fence);
            if (slot.buffer) glDeleteBuffers(1, &slot.buffer);
        }
        delete readback_;
        readback_ = nullptr;
    }
    ready_ = false;
}

// ── resources ───────────────────────────────────────────────────────────────

GpuTexture GpuSurface::create_texture(int width, int height,
                                      GpuTextureFormat format, bool filtered) {
    if (width <= 0 || height <= 0) return 0;
    GLint max_size = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    if (max_size <= 0 || width > max_size || height > max_size) return 0;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) return 0;
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, tex);
    const GLint filter = filtered ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kClampToEdge);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    switch (format) {
    case GpuTextureFormat::R8UI:
        glTexImage2D(GL_TEXTURE_2D, 0, kR8UI, width, height, 0, kRedInteger,
                     GL_UNSIGNED_BYTE, nullptr);
        break;
    case GpuTextureFormat::R16UI:
        glTexImage2D(GL_TEXTURE_2D, 0, kR16UI, width, height, 0, kRedInteger,
                     GL_UNSIGNED_SHORT, nullptr);
        break;
    case GpuTextureFormat::RGBA8:
    default:
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        break;
    }
    GLint actual_width = 0, actual_height = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_height);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
    if (actual_width != width || actual_height != height) {
        glDeleteTextures(1, &tex);
        return 0;
    }
    if (targets_) targets_->format_of[tex] = format;
    return tex;
}

void GpuSurface::update_texture(GpuTexture texture, int x, int y,
                                int width, int height, const void* pixels) {
    if (!texture || width <= 0 || height <= 0 || !pixels) return;
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, texture);
    // GL reads this upload through whatever pixel-store state is current.
    // This surface shares its context with SDL's renderer and with ImGui, and
    // both upload textures of their own. They can leave state behind:
    //   - A row length or a skip left behind by either makes the driver read
    //     a larger span than the caller's buffer holds, past the end of it.
    //   - A transfer buffer left bound turns `pixels` into an offset into that
    //     buffer instead.
    // Nothing in an offline harness reproduces this, because nothing else
    // there touches GL. The first case crashed the game inside the driver
    // three seconds into a field screen.
    // So pin every setting this transfer depends on, and put back what we
    // found.
    GLint prev_alignment = 4, prev_row_length = 0, prev_skip_rows = 0;
    GLint prev_skip_pixels = 0, prev_image_height = 0, prev_skip_images = 0;
    GLint prev_unpack_buffer = 0;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_alignment);
    glGetIntegerv(kUnpackRowLength, &prev_row_length);
    glGetIntegerv(kUnpackSkipRows, &prev_skip_rows);
    glGetIntegerv(kUnpackSkipPixels, &prev_skip_pixels);
    glGetIntegerv(kUnpackImageHeight, &prev_image_height);
    glGetIntegerv(kUnpackSkipImages, &prev_skip_images);
    glGetIntegerv(kPixelUnpackBufferBinding, &prev_unpack_buffer);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(kUnpackRowLength, 0);
    glPixelStorei(kUnpackSkipRows, 0);
    glPixelStorei(kUnpackSkipPixels, 0);
    glPixelStorei(kUnpackImageHeight, 0);
    glPixelStorei(kUnpackSkipImages, 0);
    if (prev_unpack_buffer) glBindBuffer(kPixelUnpackBuffer, 0);
    // Use the format recorded at create_texture time rather than querying GL
    // synchronously on every upload.
    GpuTextureFormat fmt = GpuTextureFormat::RGBA8;
    bool known_fmt = false;
    if (targets_) {
        auto it = targets_->format_of.find(texture);
        if (it != targets_->format_of.end()) {
            fmt = it->second;
            known_fmt = true;
        }
    }
    if (!known_fmt) {
        GLint internal = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT,
                                 &internal);
        if (internal == static_cast<GLint>(kR8UI)) fmt = GpuTextureFormat::R8UI;
        else if (internal == static_cast<GLint>(kR16UI)) fmt = GpuTextureFormat::R16UI;
    }
    if (fmt == GpuTextureFormat::R8UI) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, kRedInteger,
                        GL_UNSIGNED_BYTE, pixels);
    } else if (fmt == GpuTextureFormat::R16UI) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, kRedInteger,
                        GL_UNSIGNED_SHORT, pixels);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, GL_RGBA,
                        GL_UNSIGNED_BYTE, pixels);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, prev_alignment);
    glPixelStorei(kUnpackRowLength, prev_row_length);
    glPixelStorei(kUnpackSkipRows, prev_skip_rows);
    glPixelStorei(kUnpackSkipPixels, prev_skip_pixels);
    glPixelStorei(kUnpackImageHeight, prev_image_height);
    glPixelStorei(kUnpackSkipImages, prev_skip_images);
    if (prev_unpack_buffer)
        glBindBuffer(kPixelUnpackBuffer,
                     static_cast<GLuint>(prev_unpack_buffer));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
}

void GpuSurface::destroy_texture(GpuTexture texture) {
    if (!texture) return;
    // Its framebuffer goes with it: the driver may give the next texture the
    // same name.
    if (targets_) {
        targets_->format_of.erase(texture);
        std::memset(targets_->tex_known, 0, sizeof(targets_->tex_known));
        auto it = targets_->framebuffer_of.find(texture);
        if (it != targets_->framebuffer_of.end()) {
            if (targets_->current == it->second) targets_->current = 0;
            targets_->depth_of.erase(it->second);
            glDeleteFramebuffers(1, &it->second);
            targets_->framebuffer_of.erase(it);
        }
    }
    glDeleteTextures(1, &texture);
}

GpuProgram GpuSurface::create_program(const char* vertex_source,
                                      const char* fragment_source,
                                      char* log, std::size_t log_bytes) {
    if (log && log_bytes) log[0] = 0;
    auto compile = [&](GLenum type, const char* source) -> GLuint {
        GLuint shader = glCreateShader(type);
        if (!shader) return 0;
        const std::string text = gl_shader_source(source);
        const char* text_ptr = text.c_str();
        glShaderSource(shader, 1, &text_ptr, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, kCompileStatus, &ok);
        if (!ok) {
            if (log && log_bytes)
                glGetShaderInfoLog(shader, static_cast<GLsizei>(log_bytes),
                                   nullptr, log);
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    };

    GLuint vs = compile(kVertexShader, vertex_source);
    if (!vs) return 0;
    GLuint fs = compile(kFragmentShader, fragment_source);
    if (!fs) { glDeleteShader(vs); return 0; }

    GLuint program = glCreateProgram();
    if (!program) { glDeleteShader(vs); glDeleteShader(fs); return 0; }
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    // Pin the vertex inputs to the slots draw_quads fills. Without this the
    // linker assigns them in whatever order it likes, and a shader that
    // declares its inputs in a different order silently reads the wrong data.
    // A shader that does not use one of these names simply ignores the binding.
    glBindAttribLocation(program, 0, "a_pos");
    glBindAttribLocation(program, 1, "a_uv");
    glBindAttribLocation(program, 2, "a_depth");
    glBindAttribLocation(program, 3, "a_tint");
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, kLinkStatus, &ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!ok) {
        if (log && log_bytes)
            glGetProgramInfoLog(program, static_cast<GLsizei>(log_bytes),
                                nullptr, log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

void GpuSurface::destroy_program(GpuProgram program) {
    forget_program_uniforms(program);
    if (targets_ && targets_->bound_program == program) targets_->bound_program = 0;
    if (program) glDeleteProgram(program);
}

// Uniform setters leave the current program as they found it, so a caller can
// prepare several programs without tracking what is current. With
// glProgramUniform* nothing is bound at all; otherwise the program is bound
// around the set.
#define GPU_WITH_PROGRAM(p, body)                                              \
    do {                                                                       \
        GLint previous = 0;                                                    \
        glGetIntegerv(kCurrentProgram, &previous);                             \
        glUseProgram(p);                                                       \
        body;                                                                  \
        glUseProgram(static_cast<GLuint>(previous));                           \
    } while (false)

GpuSurface::UniformSlot* GpuSurface::uniform_slot(GpuProgram p,
                                                  const char* name) {
    if (!p || !name || !uniforms_) return nullptr;
    const std::size_t at =
        ((reinterpret_cast<std::uintptr_t>(name) >> 3) ^ (p * 0x9E3779B1u)) %
        UniformCache::kRecent;
    UniformCache::Recent& recent = uniforms_->recent[at];
    if (recent.program == p && recent.name == name && *recent.key == name)
        return recent.slot->location >= 0 ? recent.slot : nullptr;
    auto& slots = uniforms_->programs[p];
    auto it = slots.find(std::string_view(name));
    if (it == slots.end()) {
        UniformSlot slot;
        slot.location = glGetUniformLocation(p, name);
        it = slots.emplace(name, slot).first;
    }
    // Map nodes stay where they are until the program is forgotten.
    recent = {p, name, &it->first, &it->second};
    return it->second.location >= 0 ? &it->second : nullptr;
}

void GpuSurface::forget_program_uniforms(GpuProgram p) {
    if (!uniforms_) return;
    for (auto& recent : uniforms_->recent)
        if (recent.program == p) recent = {};
    uniforms_->programs.erase(p);
}

namespace {
// True when the cached values already equal `v`; otherwise stores them.
bool unchanged(float* cached, bool& known, const float* v, int n) {
    if (known && std::memcmp(cached, v, sizeof(float) * n) == 0) return true;
    std::memcpy(cached, v, sizeof(float) * n);
    known = true;
    return false;
}
}  // namespace

void GpuSurface::set_uniform_int(GpuProgram p, const char* name, int v) {
    UniformSlot* s = uniform_slot(p, name);
    if (!s) return;
    float bits;
    std::memcpy(&bits, &v, sizeof bits);
    if (unchanged(s->value, s->known, &bits, 1)) return;
    if (g_program_uniforms) glProgramUniform1i(p, s->location, v);
    else GPU_WITH_PROGRAM(p, glUniform1i(s->location, v));
}
void GpuSurface::set_uniform_float(GpuProgram p, const char* name, float v) {
    UniformSlot* s = uniform_slot(p, name);
    if (!s || unchanged(s->value, s->known, &v, 1)) return;
    if (g_program_uniforms) glProgramUniform1f(p, s->location, v);
    else GPU_WITH_PROGRAM(p, glUniform1f(s->location, v));
}
void GpuSurface::set_uniform_vec2(GpuProgram p, const char* name,
                                  float x, float y) {
    UniformSlot* s = uniform_slot(p, name);
    const float v[2] = {x, y};
    if (!s || unchanged(s->value, s->known, v, 2)) return;
    if (g_program_uniforms) glProgramUniform2f(p, s->location, x, y);
    else GPU_WITH_PROGRAM(p, glUniform2f(s->location, x, y));
}
void GpuSurface::set_uniform_vec4(GpuProgram p, const char* name,
                                  float x, float y, float z, float w) {
    UniformSlot* s = uniform_slot(p, name);
    const float v[4] = {x, y, z, w};
    if (!s || unchanged(s->value, s->known, v, 4)) return;
    if (g_program_uniforms) glProgramUniform4f(p, s->location, x, y, z, w);
    else GPU_WITH_PROGRAM(p, glUniform4f(s->location, x, y, z, w));
}
void GpuSurface::set_uniform_mat4(GpuProgram p, const char* name,
                                  const float* m) {
    UniformSlot* s = uniform_slot(p, name);
    if (!s) return;
    if (g_program_uniforms)
        glProgramUniformMatrix4fv(p, s->location, 1, GL_FALSE, m);
    else GPU_WITH_PROGRAM(p, glUniformMatrix4fv(s->location, 1, GL_FALSE, m));
}
void GpuSurface::set_uniform_ivec4_array(GpuProgram p, const char* name,
                                         const int* values, int count) {
    UniformSlot* s = uniform_slot(p, name);
    if (!s || !values || count <= 0) return;
    if (g_program_uniforms) glProgramUniform4iv(p, s->location, count, values);
    else GPU_WITH_PROGRAM(p, glUniform4iv(s->location, count, values));
}
void GpuSurface::set_uniform_vec4_array(GpuProgram p, const char* name,
                                        const float* values, int count) {
    UniformSlot* s = uniform_slot(p, name);
    if (!s || !values || count <= 0) return;
    if (g_program_uniforms) glProgramUniform4fv(p, s->location, count, values);
    else GPU_WITH_PROGRAM(p, glUniform4fv(s->location, count, values));
}
#undef GPU_WITH_PROGRAM

bool GpuSurface::get_uniform_int(GpuProgram p, const char* name, int* value) {
    if (!ready_ || !p || !value) return false;
    const GLint loc = glGetUniformLocation(p, name);
    if (loc < 0) return false;
    glGetUniformiv(p, loc, value);
    return true;
}

bool GpuSurface::get_uniform_vec2(GpuProgram p, const char* name, float* values) {
    if (!ready_ || !p || !values) return false;
    const GLint loc = glGetUniformLocation(p, name);
    if (loc < 0) return false;
    glGetUniformfv(p, loc, values);
    return true;
}

void GpuSurface::log_texture_r8ui(GpuTexture texture, unsigned unit,
                                 int width, int height,
                                 const std::uint8_t* expected) {
    if (!ready_) return;
    const GLenum prior_error = glGetError();
    while (glGetError() != GL_NO_ERROR) {}
    GLint active = 0, bound = 0, actual_w = 0, actual_h = 0, format = 0;
    GLint min_filter = 0, mag_filter = 0, max_size = 0;
    glGetIntegerv(kActiveTextureEnum, &active);
    glActiveTexture(kTexture0 + unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    glBindTexture(GL_TEXTURE_2D, texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_h);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &min_filter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &mag_filter);

    bool read = false;
    std::size_t nonzero = 0, differing = 0;
#if !defined(GBARECOMP_GLES)
    // OpenGL ES cannot read an R8UI texture back as bytes; this diagnostic
    // reports it unread there.
    if (texture && expected && width > 0 && height > 0 &&
        actual_w == width && actual_h == height && format == GLint(kR8UI)) {
        std::vector<std::uint8_t> pixels(std::size_t(width) * height);
        {
            PackState pack;
            glGetTexImage(GL_TEXTURE_2D, 0, kRedInteger, GL_UNSIGNED_BYTE,
                          pixels.data());
        }
        for (std::size_t i = 0; i < pixels.size(); ++i) {
            nonzero += pixels[i] != 0;
            differing += pixels[i] != expected[i];
        }
        read = true;
    }
#else
    (void)expected;
#endif
    glBindTexture(GL_TEXTURE_2D, GLuint(bound));
    glActiveTexture(GLenum(active));
    const GLenum error = glGetError();
    std::fprintf(stderr,
        "[gpu] texture audit: texture=%u unit=%u bound=%d expected=%dx%d "
        "actual=%dx%d max=%d format=0x%x min/mag=0x%x/0x%x "
        "read=%d nonzero=%zu differing=%zu prior_error=0x%x error=0x%x\n",
        texture, unit, bound, width, height, actual_w, actual_h, max_size,
        format, min_filter, mag_filter, read && error == GL_NO_ERROR,
        nonzero, differing, prior_error, error);
}

// ── drawing ─────────────────────────────────────────────────────────────────

bool GpuSurface::set_target_size(int width, int height) {
    if (!ready_ || width <= 0 || height <= 0) return false;
    if (width == target_w_ && height == target_h_ && target_tex_) return true;

    if (target_tex_) { glDeleteTextures(1, &target_tex_); target_tex_ = 0; }
    target_tex_ = create_texture(width, height, GpuTextureFormat::RGBA8, false);
    if (!target_tex_) return false;

    GLint previous_fbo = 0;
    glGetIntegerv(kFramebufferBinding, &previous_fbo);
    glBindFramebuffer(kFramebuffer, fbo_);
    glFramebufferTexture2D(kFramebuffer, kColorAttachment0, GL_TEXTURE_2D,
                           target_tex_, 0);
    const GLenum status = glCheckFramebufferStatus(kFramebuffer);
    glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
    if (status != kFramebufferComplete) {
        glDeleteTextures(1, &target_tex_);
        target_tex_ = 0;
        return false;
    }
    target_w_ = width;
    target_h_ = height;
    targets_->main_carries = target_tex_;
    return true;
}

void GpuSurface::begin_frame(float r, float g, float b, float a, bool clear) {
    if (!ready_ || !target_tex_ || in_frame_) return;
    // SDL's renderer batches its own drawing and ImGui assumes the state it
    // left behind. Save everything we are about to change.
    glGetIntegerv(kFramebufferBinding, &saved_->framebuffer);
    glGetIntegerv(kCurrentProgram, &saved_->program);
    glGetIntegerv(kArrayBufferBinding, &saved_->array_buffer);
    glGetIntegerv(kVertexArrayBinding, &saved_->vertex_array);
    glGetIntegerv(kActiveTextureEnum, &saved_->active_texture);
    glGetIntegerv(GL_VIEWPORT, saved_->viewport);
    glGetIntegerv(GL_SCISSOR_BOX, saved_->scissor_box);
    saved_->blend = glIsEnabled(GL_BLEND);
    saved_->depth_test = glIsEnabled(GL_DEPTH_TEST);
    saved_->scissor = glIsEnabled(GL_SCISSOR_TEST);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &saved_->depth_mask);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, saved_->clear_color);
    glGetIntegerv(kBlendSrcRgb, &saved_->blend_src_rgb);
    glGetIntegerv(kBlendDstRgb, &saved_->blend_dst_rgb);
    glGetIntegerv(kBlendSrcAlpha, &saved_->blend_src_alpha);
    glGetIntegerv(kBlendDstAlpha, &saved_->blend_dst_alpha);

    glBindFramebuffer(kFramebuffer, targets_->current ? targets_->current : fbo_);
    glViewport(0, 0, target_w_, target_h_);
    glDisable(GL_SCISSOR_TEST);
    // Our passes write packed records (colour bytes, sort keys) that blending
    // would mix with the target. They turn blending on only where they mean it
    // (set_blend_mode). Whatever drew last may have left it on. On phones the
    // menu and on-screen buttons do, and the field came out as a few green and
    // red levels.
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    if (clear) {
        glClearColor(r, g, b, a);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    targets_->vao_bound = false;
    targets_->bound_program = 0;
    std::memset(targets_->tex_known, 0, sizeof(targets_->tex_known));
    in_frame_ = true;
}

void GpuSurface::end_frame() {
    if (!ready_ || !in_frame_) return;
    glBindFramebuffer(kFramebuffer, static_cast<GLuint>(saved_->framebuffer));
    glUseProgram(static_cast<GLuint>(saved_->program));
    glBindBuffer(kArrayBuffer, static_cast<GLuint>(saved_->array_buffer));
    glBindVertexArray(static_cast<GLuint>(saved_->vertex_array));
    glActiveTexture(static_cast<GLenum>(saved_->active_texture));
    glViewport(saved_->viewport[0], saved_->viewport[1],
               saved_->viewport[2], saved_->viewport[3]);
    glScissor(saved_->scissor_box[0], saved_->scissor_box[1],
              saved_->scissor_box[2], saved_->scissor_box[3]);
    if (saved_->blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (saved_->depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (saved_->scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    glDepthMask(saved_->depth_mask);
    glClearColor(saved_->clear_color[0], saved_->clear_color[1],
                 saved_->clear_color[2], saved_->clear_color[3]);
    glBlendFuncSeparate(static_cast<GLenum>(saved_->blend_src_rgb),
                        static_cast<GLenum>(saved_->blend_dst_rgb),
                        static_cast<GLenum>(saved_->blend_src_alpha),
                        static_cast<GLenum>(saved_->blend_dst_alpha));
    in_frame_ = false;
}

void GpuSurface::set_blend_mode(GpuBlendMode mode) {
    if (!ready_ || !in_frame_) return;
    if (mode == GpuBlendMode::Off) {
        glDisable(GL_BLEND);
        return;
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, mode == GpuBlendMode::Additive
                                  ? GL_ONE
                                  : GL_ONE_MINUS_SRC_ALPHA);
}

void GpuSurface::set_blend_alpha(bool enabled) {
    set_blend_mode(enabled ? GpuBlendMode::Alpha : GpuBlendMode::Off);
}

unsigned GpuSurface::framebuffer_for(GpuTexture texture, bool with_depth) {
    if (!texture || texture == target_tex_) {
        if (with_depth && !targets_->main_has_depth) {
            targets_->main_has_depth = true;
            if (depth_rb_) {
                GLint previous_fbo = 0;
                glGetIntegerv(kFramebufferBinding, &previous_fbo);
                glBindFramebuffer(kFramebuffer, fbo_);
                glFramebufferRenderbuffer(kFramebuffer, kDepthAttachment,
                                          kRenderbuffer, depth_rb_);
                glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
            }
        }
        return fbo_;
    }
    auto it = targets_->framebuffer_of.find(texture);
    if (it != targets_->framebuffer_of.end()) {
        if (with_depth && !targets_->depth_of[it->second]) {
            targets_->depth_of[it->second] = true;
            if (depth_rb_) {
                GLint previous_fbo = 0;
                glGetIntegerv(kFramebufferBinding, &previous_fbo);
                glBindFramebuffer(kFramebuffer, it->second);
                glFramebufferRenderbuffer(kFramebuffer, kDepthAttachment,
                                          kRenderbuffer, depth_rb_);
                glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
            }
        }
        return it->second;
    }
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    if (!framebuffer) return fbo_;
    GLint previous_fbo = 0;
    glGetIntegerv(kFramebufferBinding, &previous_fbo);
    glBindFramebuffer(kFramebuffer, framebuffer);
    glFramebufferTexture2D(kFramebuffer, kColorAttachment0, GL_TEXTURE_2D,
                           texture, 0);
    // Attach the shared depth buffer only to targets that actually use depth,
    // so depth-free passes do not load/store a 24-bit depth buffer on mobile
    // tiled GPUs.
    if (with_depth && depth_rb_)
        glFramebufferRenderbuffer(kFramebuffer, kDepthAttachment, kRenderbuffer,
                                  depth_rb_);
    glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
    targets_->framebuffer_of.emplace(texture, framebuffer);
    targets_->depth_of[framebuffer] = with_depth;
    return framebuffer;
}

void GpuSurface::bind_color_target(GpuTexture texture, bool with_depth) {
    if (!ready_) return;
    const GLuint framebuffer = framebuffer_for(texture, with_depth);
    const GLuint tex = texture ? texture : target_tex_;
    if (framebuffer == fbo_ && targets_->main_carries != tex) {
        // A texture that no framebuffer of its own could be made for (or the
        // main target after one): the main framebuffer carries it.
        targets_->main_carries = tex;
        GLint previous_fbo = 0;
        glGetIntegerv(kFramebufferBinding, &previous_fbo);
        glBindFramebuffer(kFramebuffer, fbo_);
        glFramebufferTexture2D(kFramebuffer, kColorAttachment0, GL_TEXTURE_2D,
                               tex, 0);
        glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
    }
    targets_->current = framebuffer == fbo_ ? 0 : framebuffer;
    // Outside a frame the choice waits for begin_frame to bind it.
    if (in_frame_) glBindFramebuffer(kFramebuffer, framebuffer);
}

void GpuSurface::clear_color_target(float r, float g, float b, float a) {
    if (!ready_ || !in_frame_) return;
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
}

// The depth buffer must match the colour attachment's size at ALL times, not
// only while the depth test is on. A driver is free to restrict drawing and
// clearing to the overlap of differently sized attachments WITHOUT reporting
// the framebuffer incomplete, and this one does. A target widened while the
// depth buffer still held the previous width silently lost every pixel past
// the old width, even in passes that had the depth test switched off entirely.
void GpuSurface::resize_depth_to_target() {
    if (!ready_ || !depth_rb_) return;
    if (depth_w_ == target_w_ && depth_h_ == target_h_) return;
    GLint previous_rb = 0;
    glGetIntegerv(kRenderbufferBinding, &previous_rb);
    glBindRenderbuffer(kRenderbuffer, depth_rb_);
    glRenderbufferStorage(kRenderbuffer, kDepthComponent24, target_w_,
                          target_h_);
    glBindRenderbuffer(kRenderbuffer, static_cast<GLuint>(previous_rb));
    depth_w_ = target_w_;
    depth_h_ = target_h_;
}

void GpuSurface::set_depth_enabled(bool enabled) {
    if (!ready_) return;
    resize_depth_to_target();
    if (enabled) {
        if (!depth_rb_ || depth_w_ != target_w_ || depth_h_ != target_h_) {
            if (!depth_rb_) glGenRenderbuffers(1, &depth_rb_);
            GLint previous_rb = 0;
            glGetIntegerv(kRenderbufferBinding, &previous_rb);
            glBindRenderbuffer(kRenderbuffer, depth_rb_);
            glRenderbufferStorage(kRenderbuffer, kDepthComponent24, target_w_,
                                  target_h_);
            glBindRenderbuffer(kRenderbuffer, static_cast<GLuint>(previous_rb));

            GLint previous_fbo = 0;
            glGetIntegerv(kFramebufferBinding, &previous_fbo);
            if (targets_->main_has_depth) {
                glBindFramebuffer(kFramebuffer, fbo_);
                glFramebufferRenderbuffer(kFramebuffer, kDepthAttachment,
                                          kRenderbuffer, depth_rb_);
            }
            for (auto& [texture, framebuffer] : targets_->framebuffer_of) {
                if (!targets_->depth_of[framebuffer]) continue;
                glBindFramebuffer(kFramebuffer, framebuffer);
                glFramebufferRenderbuffer(kFramebuffer, kDepthAttachment,
                                          kRenderbuffer, depth_rb_);
            }
            glBindFramebuffer(kFramebuffer, static_cast<GLuint>(previous_fbo));
            depth_w_ = target_w_;
            depth_h_ = target_h_;
        }
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
        glEnable(GL_DEPTH_TEST);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
}

void GpuSurface::clear_depth(float value) {
    if (!ready_ || !depth_rb_ || !in_frame_) return;
#if defined(GBARECOMP_GLES)
    glClearDepthf(value);
#else
    glClearDepth(static_cast<GLdouble>(value));
#endif
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
}

void GpuSurface::discard_depth() {
#if defined(GBARECOMP_GLES)
    if (!ready_ || !depth_rb_ || !in_frame_ || gpu_mali_safe_gl()) return;
    const GLenum attachment = kDepthAttachment;
    glInvalidateFramebuffer(kFramebuffer, 1, &attachment);
#endif
}

void GpuSurface::set_scissor(int x, int y, int width, int height) {
    if (!ready_ || !in_frame_) return;
    if (width <= 0 || height <= 0) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 0, 0);
        return;
    }
    const int gl_y = target_h_ - (y + height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, gl_y, width, height);
}

void GpuSurface::clear_scissor() {
    if (!ready_ || !in_frame_) return;
    glDisable(GL_SCISSOR_TEST);
}

void GpuSurface::draw_quads(GpuProgram program, const GpuQuad* quads,
                            std::size_t count, const GpuTexture* textures,
                            std::size_t texture_count) {
    if (!ready_ || !program || !quads || count == 0) return;

    std::vector<float>& vertices = targets_->vertices;
    vertices.clear();
    vertices.reserve(count * kVerticesPerQuad * kFloatsPerVertex);
    for (std::size_t i = 0; i < count; ++i) {
        const GpuQuad& q = quads[i];
        const float corners[6][4] = {
            {q.x,       q.y,       q.u0, q.v0},
            {q.x + q.w, q.y,       q.u1, q.v0},
            {q.x + q.w, q.y + q.h, q.u1, q.v1},
            {q.x,       q.y,       q.u0, q.v0},
            {q.x + q.w, q.y + q.h, q.u1, q.v1},
            {q.x,       q.y + q.h, q.u0, q.v1},
        };
        for (const auto& c : corners) {
            vertices.push_back(c[0]);
            vertices.push_back(c[1]);
            vertices.push_back(c[2]);
            vertices.push_back(c[3]);
            vertices.push_back(q.depth);
            vertices.push_back(q.tint[0]);
            vertices.push_back(q.tint[1]);
            vertices.push_back(q.tint[2]);
            vertices.push_back(q.tint[3]);
        }
    }

    const bool safe = gpu_mali_safe_gl();
    if (safe || !in_frame_ || !targets_->vao_bound) {
        glBindVertexArray(vao_);
        glBindBuffer(kArrayBuffer, vbo_);
        if (in_frame_) targets_->vao_bound = true;
    }
    // New storage each time (the streaming idiom): writing into the buffer
    // an earlier draw of this frame still uses made the phone's driver copy
    // the buffer first (measured: glBufferSubData took 4.5% of the game
    // thread, with about ten draws a frame).
    const std::size_t bytes = vertices.size() * sizeof(float);
    glBufferData(kArrayBuffer, static_cast<ptrdiff_t>(bytes), vertices.data(),
                 kStreamDraw);

    bool changed_active = false;
    for (std::size_t i = 0; i < texture_count; ++i) {
        if (!safe && in_frame_ && i < Targets::kTrackedUnits &&
            targets_->tex_known[i] && targets_->bound_tex[i] == textures[i])
            continue;
        glActiveTexture(static_cast<GLenum>(kTexture0 + i));
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        changed_active = true;
        if (in_frame_ && i < Targets::kTrackedUnits) {
            targets_->bound_tex[i] = textures[i];
            targets_->tex_known[i] = true;
        }
    }
    if (changed_active) glActiveTexture(kTexture0);

    if (safe || !in_frame_ || targets_->bound_program != program) {
        glUseProgram(program);
        if (in_frame_) targets_->bound_program = program;
    }
    glDrawArrays(GL_TRIANGLES, 0,
                 static_cast<GLsizei>(count * kVerticesPerQuad));
#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_SDL2)
    mali_check_errors("draw quads");
#endif
}

void GpuSurface::present_target(int x, int y, int width, int height,
                                int viewport_width, int viewport_height,
                                bool filtered) {
    if (!ready_ || !target_tex_ || width <= 0 || height <= 0) return;

    GLint previous_texture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
    glBindTexture(GL_TEXTURE_2D, target_tex_);
    const GLint filter = filtered ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous_texture));

    float transform[16];
    ortho(transform, static_cast<float>(viewport_width),
          static_cast<float>(viewport_height));
    set_uniform_mat4(blit_program_, "u_transform", transform);
    set_uniform_int(blit_program_, "u_texture", 0);

    GpuQuad quad;
    quad.x = static_cast<float>(x);
    quad.y = static_cast<float>(y);
    quad.w = static_cast<float>(width);
    quad.h = static_cast<float>(height);
    // The offscreen target is drawn bottom-up by GL, so flip it here rather
    // than everywhere that draws into it.
    quad.v0 = 1.0f;
    quad.v1 = 0.0f;
    const GpuTexture textures[1] = {target_tex_};
    draw_quads(blit_program_, &quad, 1, textures, 1);
}

#if defined(__ANDROID__) && defined(GBARECOMP_HAVE_SDL2)
bool mali_write_pixels(const std::string& path, unsigned texture,
                       int width, int height, bool top_down) {
    if (width <= 0 || height <= 0 || !SDL_GL_GetCurrentContext()) return false;
    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4);
    {
        PackState pack;
        if (texture) {
            get_bound_texture_rgba(texture, width, height, rgba.data());
        } else {
            GLint previous = 0;
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            glBindFramebuffer(GL_READ_FRAMEBUFFER, previous);
        }
    }
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        std::fprintf(stderr, "[mali] readback %s error=0x%x\n", path.c_str(), error);
        return false;
    }
    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    if (top_down) {
        for (size_t i = 0; i < rgba.size() / 4; ++i)
            std::memcpy(rgb.data() + i * 3, rgba.data() + i * 4, 3);
    } else {
        rgba_bottom_up_to_rgb(rgba.data(), width, height, rgb.data());
    }
    return write_png(path, rgb.data(), width, height);
}
#endif

bool GpuSurface::read_texture_rgb(GpuTexture texture, int width, int height,
                                  std::uint8_t* out_rgb) {
    if (!ready_ || !texture || width <= 0 || height <= 0 || !out_rgb ||
        !SDL_GL_GetCurrentContext()) return false;

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4u);
    {
        PackState pack;
        if (glGetError() != GL_NO_ERROR || !glIsTexture(texture)) return false;
        glBindTexture(GL_TEXTURE_2D, texture);
        GLint actual_w = 0, actual_h = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_h);
        if (actual_w != width || actual_h != height) return false;
        get_bound_texture_rgba(texture, width, height, rgba.data());
        if (glGetError() != GL_NO_ERROR) return false;
    }
    rgba_bottom_up_to_rgb(rgba.data(), width, height, out_rgb);
    return true;
}

bool GpuSurface::begin_texture_readback(GpuTexture texture, int width,
                                        int height) {
    if (!ready_ || !g_async_readback || !readback_ || !texture ||
        width <= 0 || height <= 0 || !SDL_GL_GetCurrentContext())
        return false;
    const int index = readback_->next;
    readback_->next = 1 - index;
    Readback::Slot& slot = readback_->slots[index];
    if (slot.fence) {
        glDeleteSync(slot.fence);
        slot.fence = nullptr;
    }
    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    {
        PackState pack;
        if (glGetError() != GL_NO_ERROR || !glIsTexture(texture)) return false;
        glBindTexture(GL_TEXTURE_2D, texture);
        GLint actual_w = 0, actual_h = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_h);
        if (actual_w != width || actual_h != height) return false;
        if (!slot.buffer) glGenBuffers(1, &slot.buffer);
        if (!slot.buffer) return false;
        glBindBuffer(kPixelPackBuffer, slot.buffer);
        if (slot.capacity != bytes) {
            glBufferData(kPixelPackBuffer, static_cast<ptrdiff_t>(bytes),
                         nullptr, kStreamRead);
            if (glGetError() != GL_NO_ERROR) {
                slot.capacity = 0;
                return false;
            }
            slot.capacity = bytes;
        }
        // With a pack buffer bound the pointer is an offset into it: the
        // GPU may transfer later, without a client-side fence wait here.
        get_bound_texture_rgba(texture, width, height, nullptr);
        if (glGetError() != GL_NO_ERROR) return false;
    }
    slot.fence = glFenceSync(kSyncGpuCommandsComplete, 0);
    slot.width = width;
    slot.height = height;
    readback_->last = slot.fence ? index : -1;
    return slot.fence != nullptr;
}

bool GpuSurface::finish_texture_readback(int width, int height,
                                         std::uint8_t* out_rgb) {
    if (!ready_ || !readback_ || readback_->last < 0 || !out_rgb ||
        !SDL_GL_GetCurrentContext()) return false;
    Readback::Slot& slot = readback_->slots[readback_->last];
    readback_->last = -1;
    if (!slot.fence || slot.width != width || slot.height != height) {
        if (slot.fence) glDeleteSync(slot.fence);
        slot.fence = nullptr;
        return false;
    }
    // Queued a frame ago, so normally already done. A GPU that is still
    // busy after 50 ms gets the caller's synchronous read instead.
    const GLenum waited = glClientWaitSync(slot.fence, kSyncFlushCommandsBit,
                                           50'000'000ull);
    glDeleteSync(slot.fence);
    slot.fence = nullptr;
    if (waited != kAlreadySignaled && waited != kConditionSatisfied)
        return false;
    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    readback_->rgba.resize(bytes);
    {
        PackState pack;
        if (glGetError() != GL_NO_ERROR) return false;
        glBindBuffer(kPixelPackBuffer, slot.buffer);
        glGetBufferSubData(kPixelPackBuffer, 0, static_cast<ptrdiff_t>(bytes),
                           readback_->rgba.data());
        if (glGetError() != GL_NO_ERROR) return false;
    }
    rgba_bottom_up_to_rgb(readback_->rgba.data(), width, height, out_rgb);
    return true;
}

void GpuSurface::cancel_texture_readback() {
    if (!readback_) return;
    readback_->last = -1;
    if (!SDL_GL_GetCurrentContext()) return;
    for (auto& slot : readback_->slots) {
        if (slot.fence) glDeleteSync(slot.fence);
        slot.fence = nullptr;
    }
}

bool gpu_is_mali() {
    static int state = -1;  // -1 unknown, 0 no, 1 yes
    if (state >= 0) return state != 0;
    const GLubyte* renderer = glGetString(GL_RENDERER);
    if (!renderer) return false;
    const char* text = reinterpret_cast<const char*>(renderer);
    const bool is_mali = contains_mali_ci(text);
    state = is_mali ? 1 : 0;
    if (is_mali) {
        std::fprintf(stderr,
                     "[gpu] Mali GPU detected (%s): enabling Mali compatibility path\n",
                     text);
        std::fflush(stderr);
    }
    return is_mali;
}

bool gpu_mali_safe_gl() {
    static const bool env = env_flag("GSR_MALI_SAFE_GL");
    return env || gpu_is_mali();
}

bool gpu_mali_direct_window() {
    static const bool env = env_flag("GSR_MALI_DIRECT_WINDOW");
    return env || gpu_is_mali();
}

bool gpu_mali_direct_blend() {
    static const bool env = env_flag("GSR_MALI_DIRECT_BLEND");
    return env || gpu_is_mali();
}

bool gpu_simple_shaders() {
    static const bool env = env_flag("GSR_MALI_SIMPLE_SHADERS");
    if (env || gpu_is_mali()) return true;
#if defined(_WIN32)
    static int iris_xe = -1;
    if (iris_xe < 0) {
        const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        if (!renderer || !version) return false;
        // Both games lost the sprite layer with this exact Windows driver.
        iris_xe = std::strcmp(renderer, "Intel(R) Iris(R) Xe Graphics") == 0 &&
                  std::strcmp(version, "4.6.0 - Build 31.0.101.4502") == 0;
        if (iris_xe)
            std::fprintf(stderr, "[gpu] Intel Iris Xe driver 31.0.101.4502: using simple shaders\n");
    }
    return iris_xe != 0;
#else
    return false;
#endif
}

bool gpu_background_fragment_depth() {
    // The existing safe GL switch also exercises this path in desktop replays.
    if (env_flag("GSR_MALI_SAFE_GL")) return true;
#if defined(__ANDROID__)
    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    return renderer && std::strcmp(renderer, "Mali-G52") == 0;
#else
    return false;
#endif
}

}  // namespace gbarecomp
