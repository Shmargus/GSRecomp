
#include "host_config_ui.h"
#include "game_options.h"
#include "host_window.h"
#include "view_config.h"
#include "runtime_bus_bridge.h"
#include "runtime.h"
#include "companion_bridge.h"

#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <type_traits>
#include <vector>

namespace gbarecomp {
// Defined unconditionally (see host_config_ui.h) so a game runner can assign
// it the same way in every build configuration.
void (*g_config_ui_extra_draw)() = nullptr;
bool (*g_config_ui_extra_wants_keyboard)() = nullptr;
namespace {
const GameOptionSwitch* g_game_switches = nullptr;
int g_game_switch_count = 0;
void (*g_game_page_draw)() = nullptr;
void (*g_music_page_draw)() = nullptr;
void (*g_trackers_page_draw)() = nullptr;
void (*g_cheats_page_draw)() = nullptr;
std::mutex g_menu_art_mutex;
std::array<uint8_t, 256 * 32> g_menu_tiles{};
const void* g_cjk_font = nullptr;
int g_cjk_font_size = 0;
std::vector<uint8_t> g_private_letters;  // 24 bytes a letter
unsigned g_private_first = 0;
std::array<uint8_t, 224> g_menu_widths{};
std::array<uint16_t, 16> g_menu_palette{};
bool g_menu_art_pending = false;
bool g_open_cheats_requested = false;
}  // namespace
namespace {
// English text to translation, built once from the game's table; the first
// entry wins when a key repeats.
std::unordered_map<std::string_view, const char*> g_translations;
}  // namespace
void config_ui_set_cjk_font(const void* data, int size) {
    std::lock_guard<std::mutex> lock(g_menu_art_mutex);
    g_cjk_font = data;
    g_cjk_font_size = data ? size : 0;
}
void config_ui_set_private_letters(unsigned first, const uint8_t* pictures, int count) {
    std::lock_guard<std::mutex> lock(g_menu_art_mutex);
    g_private_first = first;
    g_private_letters.assign(pictures, pictures + count * 24);
}
bool config_ui_private_letter(unsigned code, uint8_t (&picture)[24]) {
    std::lock_guard<std::mutex> lock(g_menu_art_mutex);
    const std::size_t at = std::size_t(code - g_private_first) * sizeof picture;
    if (code < g_private_first || at + sizeof picture > g_private_letters.size()) return false;
    std::memcpy(picture, g_private_letters.data() + at, sizeof picture);
    return true;
}
void config_ui_set_translations(const UiTranslation* table, int count) {
    g_translations.clear();
    for (int i = 0; table && i < count; ++i)
        g_translations.try_emplace(table[i].english, table[i].text);
}
const char* ui_text(const char* english) {
    if (!english || g_translations.empty()) return english;
    const char* id = std::strstr(english, "##");
    if (id == english) return english;
    const std::size_t length = id ? std::size_t(id - english) : std::strlen(english);
    const auto found = g_translations.find(std::string_view(english, length));
    if (found == g_translations.end()) return english;
    if (!id) return found->second;
    // Translated label, same id. Kept for the table's lifetime.
    static std::mutex mutex;
    static std::map<std::string, std::string> labels;
    std::lock_guard<std::mutex> lock(mutex);
    auto [at, added] = labels.try_emplace(english);
    if (added) at->second = std::string(found->second) + id;
    return at->second.c_str();
}
std::string savestate_slot_name(int slot) {
    return std::string(ui_text("Slot")) + " " + std::to_string(slot);
}
std::string savestate_note_text(const ConfigUiState& st) {
    using Note = ConfigUiState::SavestateNote;
    if (st.savestate_note == Note::None) return {};
    return savestate_slot_name(st.savestate_note_slot) + ": " +
           ui_text(st.savestate_note == Note::Saved ? "Saved."
                   : st.savestate_note == Note::SaveFailed
                       ? "Could not save. Check free storage space."
                       : "Could not load this savestate. Your game continues.");
}
void config_ui_set_game_page(void (*draw)()) { g_game_page_draw = draw; }
void config_ui_set_music_page(void (*draw)()) { g_music_page_draw = draw; }
void config_ui_set_trackers_page(void (*draw)()) { g_trackers_page_draw = draw; }
void config_ui_set_cheats_page(void (*draw)()) { g_cheats_page_draw = draw; }
void config_ui_set_game_switches(const GameOptionSwitch* switches, int count) {
    g_game_switches = switches;
    g_game_switch_count = switches ? count : 0;
}
void config_ui_set_menu_art(const uint8_t* tiles, const uint8_t* widths,
                            const uint16_t* palette) {
    if (!tiles || !widths || !palette) return;
    std::lock_guard<std::mutex> lock(g_menu_art_mutex);
    std::memcpy(g_menu_tiles.data(), tiles, g_menu_tiles.size());
    std::memcpy(g_menu_widths.data(), widths, g_menu_widths.size());
    std::memcpy(g_menu_palette.data(), palette, sizeof(g_menu_palette));
    g_menu_art_pending = true;
}
void config_ui_open_cheats() {
    std::lock_guard<std::mutex> lock(g_menu_art_mutex);
    g_open_cheats_requested = true;
    config_ui_set_visible(true);
}
}  // namespace gbarecomp

#ifdef GBARECOMP_HAVE_IMGUI

#include <SDL.h>
#include "gl_platform.h"
#include "touch_ui.h"
#include "touch_controls.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iterator>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "imgui_impl_opengl3.h"
#include "frame_timing.h"
#include "frame_history.h"
#include "temporal_blend.h"

namespace gbarecomp {

namespace {

bool g_ready = false;
bool g_visible = false;
int g_selected_page = 0;
SDL_Renderer* g_renderer = nullptr;
// The MAIN window and its GL context, captured at config_ui_init() (opengl
// path only).
//
// SHUTDOWN-FREEZE-01: with multi-viewport, ImGui may leave a torn-off
// viewport's GL context current at exit. Shutdown therefore makes the MAIN
// context current again first. Otherwise:
//   - ImGui_ImplOpenGL3_Shutdown() deletes GL objects against the wrong
//     context, and
//   - DestroyPlatformWindows() can destroy the context that owns them.
SDL_Window* g_window = nullptr;
SDL_GLContext g_gl_context = nullptr;
// Which ImGui rendering backend is live, set once at config_ui_init() from
// host_window's SDL_GetRendererInfo check. Routes config_ui_draw() and
// config_ui_shutdown() between imgui_impl_opengl3 (multi-viewport) and
// imgui_impl_sdlrenderer2 (docking only).
bool g_use_opengl = false;
SDL_Texture* g_badge_sdl_texture = nullptr;
GLuint g_badge_gl_texture = 0;
ImVec2 g_badge_size;
char g_badge_caption[256] = {};
char g_badge_flourish[256] = {};
SDL_Texture* g_menu_sdl_texture = nullptr;
GLuint g_menu_gl_texture = 0;
bool g_menu_art_ready = false;
bool g_scroll_to_selected_tab = false;
const char* g_context_help = nullptr;
int g_help_page = -1;
int g_video_section = 0;
// The phone menu's unscaled style and the font size it was last fitted to
// (fit_phone_menu).
ImGuiStyle g_phone_base_style;
float g_phone_font_px = 0.0f;
bool g_setting_label_hovered = false;
bool g_help_panel_visible = true;
bool g_fit_default_window = false;
float g_default_fit_height = 0;
ImVec2 g_config_work_pos;
ImVec2 g_config_work_size;
bool g_config_resize_pending = false;
bool g_config_move_pending = false;
const ImVec4 kGold      (0.93f, 0.76f, 0.30f, 1.00f);
const ImVec4 kParchment (0.96f, 0.93f, 0.84f, 1.00f);
const char* const kNavigationHelp =
    "L/R or PgUp/PgDn: Categories\nArrows/D-pad: Move\nEsc/B: Back   Enter/A: Select";

void destroy_menu_texture() {
    if (g_menu_gl_texture) glDeleteTextures(1, &g_menu_gl_texture);
    if (g_menu_sdl_texture) SDL_DestroyTexture(g_menu_sdl_texture);
    g_menu_gl_texture = 0;
    g_menu_sdl_texture = nullptr;
}

bool upload_menu_texture(const uint8_t* tiles, const uint16_t* palette) {
    std::array<uint8_t, 128 * 128 * 4> rgba{};
    for (int tile = 0; tile < 256; ++tile) {
        const int tx = (tile & 15) * 8, ty = (tile >> 4) * 8;
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
            const int pixel = y * 8 + x;
            const uint8_t packed = tiles[tile * 32 + pixel / 2];
            const unsigned index = (pixel & 1) ? packed >> 4 : packed & 15;
            const uint16_t c = palette[index];
            const size_t out = (static_cast<size_t>(ty + y) * 128 + tx + x) * 4;
            rgba[out + 0] = static_cast<uint8_t>(((c & 31) << 3) | ((c & 31) >> 2));
            rgba[out + 1] = static_cast<uint8_t>((((c >> 5) & 31) << 3) | (((c >> 5) & 31) >> 2));
            rgba[out + 2] = static_cast<uint8_t>((((c >> 10) & 31) << 3) | (((c >> 10) & 31) >> 2));
            rgba[out + 3] = index ? 255 : 0;
        }
    }
    destroy_menu_texture();
    if (g_use_opengl) {
        GLint old_texture = 0, old_alignment = 0, old_row_length = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &old_alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &old_row_length);
        glGenTextures(1, &g_menu_gl_texture);
        glBindTexture(GL_TEXTURE_2D, g_menu_gl_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        // SDL leaves its last upload's row stride in the shared GL context.
        // This atlas is tightly packed; using the game texture's stride reads
        // past rgba and corrupts the menu's frame and background.
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 128, 128, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, old_alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, old_row_length);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_texture));
        return g_menu_gl_texture != 0;
    }
    g_menu_sdl_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STATIC, 128, 128);
    if (!g_menu_sdl_texture) return false;
    SDL_SetTextureScaleMode(g_menu_sdl_texture, SDL_ScaleModeNearest);
    SDL_SetTextureBlendMode(g_menu_sdl_texture, SDL_BLENDMODE_BLEND);
    return SDL_UpdateTexture(g_menu_sdl_texture, nullptr, rgba.data(), 128 * 4) == 0;
}

ImTextureID menu_texture_id() {
    return g_use_opengl ? static_cast<ImTextureID>(g_menu_gl_texture)
        : static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(g_menu_sdl_texture));
}

// One palette for all standard widgets, including game-owned F1 controls.
// Opaque native panels keep the running game's artwork out of the controls.
void apply_menu_colors(ImVec4 deep, ImVec4 blue, ImVec4 light,
                       ImVec4 silver, ImVec4 text, ImVec4 shadow) {
    ImVec4* c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = silver;
    c[ImGuiCol_WindowBg] = deep;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = deep;
    c[ImGuiCol_Border] = silver;
    c[ImGuiCol_BorderShadow] = shadow;
    for (ImGuiCol role : {ImGuiCol_FrameBg, ImGuiCol_Button,
                         ImGuiCol_TitleBg, ImGuiCol_TitleBgCollapsed,
                         ImGuiCol_MenuBarBg, ImGuiCol_ScrollbarBg,
                         ImGuiCol_Tab, ImGuiCol_TabUnfocused,
                         ImGuiCol_TableHeaderBg}) c[role] = deep;
    for (ImGuiCol role : {ImGuiCol_FrameBgHovered, ImGuiCol_ButtonHovered,
                         ImGuiCol_Header, ImGuiCol_TitleBgActive,
                         ImGuiCol_ScrollbarGrab, ImGuiCol_SliderGrab,
                         ImGuiCol_TabUnfocusedActive}) c[role] = blue;
    for (ImGuiCol role : {ImGuiCol_FrameBgActive, ImGuiCol_ButtonActive,
                         ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive,
                         ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive,
                         ImGuiCol_SliderGrabActive, ImGuiCol_TabHovered,
                         ImGuiCol_TabActive, ImGuiCol_TextSelectedBg,
                         ImGuiCol_DockingPreview}) c[role] = light;
    c[ImGuiCol_CheckMark] = text;
    c[ImGuiCol_NavHighlight] = text;
    c[ImGuiCol_Separator] = silver;
    c[ImGuiCol_SeparatorHovered] = text;
    c[ImGuiCol_SeparatorActive] = text;
    c[ImGuiCol_ResizeGrip] = silver;
    c[ImGuiCol_ResizeGripHovered] = light;
    c[ImGuiCol_ResizeGripActive] = text;
    c[ImGuiCol_TableBorderStrong] = silver;
    c[ImGuiCol_TableBorderLight] = blue;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(text.x, text.y, text.z, 0.04f);
}

void apply_pending_menu_art() {
    std::array<uint8_t, 256 * 32> tiles{};
    std::array<uint8_t, 224> widths{};
    std::array<uint16_t, 16> palette{};
    const void* cjk_font = nullptr;
    int cjk_font_size = 0;
    std::vector<uint8_t> letters;
    unsigned first_letter = 0;
    {
        std::lock_guard<std::mutex> lock(g_menu_art_mutex);
        if (!g_menu_art_pending) return;
        cjk_font = g_cjk_font;
        cjk_font_size = g_cjk_font_size;
        letters = g_private_letters;
        first_letter = g_private_first;
        tiles = g_menu_tiles;
        widths = g_menu_widths;
        palette = g_menu_palette;
        g_menu_art_pending = false;
    }
    g_menu_art_ready = upload_menu_texture(tiles.data(), palette.data());
    auto palette_color = [&](int i) {
        const unsigned c = palette[i];
        return ImVec4((c & 31) / 31.0f, ((c >> 5) & 31) / 31.0f,
                      ((c >> 10) & 31) / 31.0f, 1.0f);
    };
    apply_menu_colors(palette_color(7), palette_color(4), palette_color(10),
                      palette_color(12), palette_color(1), palette_color(3));

    // ImGui's 1.91 atlas custom-glyph API is used to insert the ROM's 8x8
    // bitmaps, retaining the ROM palette's letter (1) and shadow (3) colors.
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    atlas->Clear();
    const bool cjk = cjk_font != nullptr && cjk_font_size > 0;
    ImFont* font = nullptr;
    if (cjk) {
        // The ROM's 8x8 tile font has no such glyphs, so the menu draws with
        // the game's embedded TrueType font, which stays the game's to free.
        ImFontConfig cjk_cfg;
        cjk_cfg.FontDataOwnedByAtlas = false;
        cjk_cfg.SizePixels = 16.0f;
        cjk_cfg.OversampleH = 1;
        cjk_cfg.OversampleV = 1;
        cjk_cfg.PixelSnapH = true;
        font = atlas->AddFontFromMemoryTTF(const_cast<void*>(cjk_font),
                                           cjk_font_size, 16.0f, &cjk_cfg,
                                           atlas->GetGlyphRangesChineseFull());
    }
    ImFontConfig cfg;
    cfg.SizePixels = 8.0f;
    static const ImWchar no_glyphs[] = {0};
    cfg.GlyphRanges = no_glyphs;
    if (font == nullptr) font = atlas->AddFontDefault(&cfg);
    int rects[224];
    for (int i = 0; i < 224 && !cjk; ++i)
        rects[i] = atlas->AddCustomRectFontGlyph(font,
            static_cast<ImWchar>(32 + i), 8, 8,
            static_cast<float>(widths[i]), ImVec2(0, 0));
    // The ROM's own letters. The embedded font's 12-pixel letters start three
    // rows down its 16-pixel line (measured on its atlas).
    std::vector<int> letter_rects;
    for (size_t i = 0; cjk && i < letters.size() / 24; ++i)
        letter_rects.push_back(atlas->AddCustomRectFontGlyph(font,
            static_cast<ImWchar>(first_letter + i), 12, 12, 12.0f, ImVec2(0, 3)));
    atlas->Build();
    unsigned char* pixels = nullptr;
    int atlas_w = 0, atlas_h = 0;
    atlas->GetTexDataAsRGBA32(&pixels, &atlas_w, &atlas_h);
    for (int i = 0; i < 224 && !cjk; ++i) {
        const ImFontAtlasCustomRect* r = atlas->GetCustomRectByIndex(rects[i]);
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
            const int p = y * 8 + x;
            const uint8_t packed = tiles[(32 + i) * 32 + p / 2];
            const unsigned index = (p & 1) ? packed >> 4 : packed & 15;
            const size_t out = (static_cast<size_t>(r->Y + y) * atlas_w +
                                r->X + x) * 4;
            if (index == 1 || index == 3) {
                const uint16_t c = palette[index];
                pixels[out + 0] = static_cast<uint8_t>(((c & 31) << 3) | ((c & 31) >> 2));
                pixels[out + 1] = static_cast<uint8_t>((((c >> 5) & 31) << 3) | (((c >> 5) & 31) >> 2));
                pixels[out + 2] = static_cast<uint8_t>((((c >> 10) & 31) << 3) | (((c >> 10) & 31) >> 2));
                pixels[out + 3] = 255;
            } else {
                pixels[out + 3] = 0;
            }
        }
    }
    for (size_t i = 0; i < letter_rects.size(); ++i) {
        const ImFontAtlasCustomRect* r = atlas->GetCustomRectByIndex(letter_rects[i]);
        const uint8_t* rows = letters.data() + i * 24;
        for (int y = 0; y < 12; ++y) for (int x = 0; x < 12; ++x) {
            unsigned char* out = pixels + (static_cast<size_t>(r->Y + y) * atlas_w + r->X + x) * 4;
            out[0] = out[1] = out[2] = 255;
            out[3] = (rows[y * 2 + x / 8] >> (7 - x % 8)) & 1 ? 255 : 0;
        }
    }
    font->Scale = cjk ? 1.0f : 2.0f;
    if (g_use_opengl) {
        ImGui_ImplOpenGL3_DestroyFontsTexture();
        ImGui_ImplOpenGL3_CreateFontsTexture();
        GLint old_texture = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);
        glBindTexture(GL_TEXTURE_2D,
                      static_cast<GLuint>(atlas->TexID));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_texture));
    } else {
        ImGui_ImplSDLRenderer2_DestroyFontsTexture();
        ImGui_ImplSDLRenderer2_CreateFontsTexture();
        SDL_SetTextureScaleMode(reinterpret_cast<SDL_Texture*>(
            static_cast<intptr_t>(atlas->TexID)), SDL_ScaleModeNearest);
    }
}

void draw_menu_tile(ImDrawList* draw, int tile, ImVec2 pos, ImVec2 size,
                    ImU32 tint = IM_COL32_WHITE) {
    if (!g_menu_art_ready) return;
    const ImVec2 uv0((tile & 15) / 16.0f, (tile >> 4) / 16.0f);
    const ImVec2 uv1(uv0.x + 1.0f / 16.0f, uv0.y + 1.0f / 16.0f);
    draw->AddImage(menu_texture_id(), pos, ImVec2(pos.x + size.x, pos.y + size.y),
                   uv0, uv1, tint);
}

void draw_menu_frame(ImVec2 pos, ImVec2 size) {
    // 16 px tiles, enlarged with the menu font on phones (touch_ui.h).
    const float t = 16.0f * ImGui::GetIO().FontGlobalScale;
    if (!g_menu_art_ready || size.x < 2 * t || size.y < 2 * t) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    // Border only: filling here would cover the translucent window beneath it.
    for (float x = pos.x + t; x < pos.x + size.x - t; x += t) {
        draw_menu_tile(draw, 17, ImVec2(x, pos.y), ImVec2(t, t));
        draw_menu_tile(draw, 20, ImVec2(x, pos.y + size.y - t), ImVec2(t, t));
    }
    for (float y = pos.y + t; y < pos.y + size.y - t; y += t) {
        draw_menu_tile(draw, 22, ImVec2(pos.x, y), ImVec2(t, t));
        draw_menu_tile(draw, 23, ImVec2(pos.x + size.x - t, y), ImVec2(t, t));
    }
    draw_menu_tile(draw, 16, pos, ImVec2(t, t));
    draw_menu_tile(draw, 18, ImVec2(pos.x + size.x - t, pos.y), ImVec2(t, t));
    draw_menu_tile(draw, 19, ImVec2(pos.x, pos.y + size.y - t), ImVec2(t, t));
    draw_menu_tile(draw, 21, ImVec2(pos.x + size.x - t,
        pos.y + size.y - t), ImVec2(t, t));
    draw->PopClipRect();
}

// Native 8x8 window pieces form each control, rather than an ImGui outline.
// Separate splitters allow these wrappers inside ImGui's own table channels.
void native_control_frame(ImDrawList* draw, ImVec2 lo, ImVec2 hi, ImU32 face,
                          float frame_edge = 8.0f) {
    draw->AddRectFilled(lo, hi, face);
    if (!g_menu_art_ready) return;
    const float edge = std::min(frame_edge, std::min(hi.x - lo.x, hi.y - lo.y) * 0.5f);
    const ImU32 tint = ImGui::GetColorU32(ImVec4(1, 1, 1, 1));
    const float w = hi.x - lo.x, h = hi.y - lo.y;
    draw_menu_tile(draw, 16, lo, ImVec2(edge, edge), tint);
    draw_menu_tile(draw, 18, ImVec2(hi.x-edge,lo.y), ImVec2(edge,edge), tint);
    draw_menu_tile(draw, 19, ImVec2(lo.x,hi.y-edge), ImVec2(edge,edge), tint);
    draw_menu_tile(draw, 21, ImVec2(hi.x-edge,hi.y-edge), ImVec2(edge,edge), tint);
    draw_menu_tile(draw, 17, ImVec2(lo.x+edge,lo.y), ImVec2(w-2*edge,edge), tint);
    draw_menu_tile(draw, 20, ImVec2(lo.x+edge,hi.y-edge), ImVec2(w-2*edge,edge), tint);
    draw_menu_tile(draw, 22, ImVec2(lo.x,lo.y+edge), ImVec2(edge,h-2*edge), tint);
    draw_menu_tile(draw, 23, ImVec2(hi.x-edge,lo.y+edge), ImVec2(edge,h-2*edge), tint);
}

bool native_button(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    const ImVec4 normal = ImGui::GetStyleColorVec4(ImGuiCol_Button);
    const ImVec4 hovered = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
    const ImVec4 active = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    for (ImGuiCol role : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive})
        ImGui::PushStyleColor(role, ImVec4(0,0,0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    const bool pressed = ImGui::Button(ui_text(label), size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    const bool focus = ImGui::IsItemFocused();
    const ImU32 face = ImGui::GetColorU32(ImGui::IsItemActive() ? active :
        (ImGui::IsItemHovered() || focus) ? hovered : normal);
    layers.SetCurrentChannel(draw, 0);
    native_control_frame(draw, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), face);
    layers.Merge(draw);
    return pressed;
}

// One row at every width. Mouse scrolling, navigation focus and explicit
// category changes all reveal the selected tab without reducing the font.
void tab_strip(const char* id, const char* const* names, int count,
               int& selected, bool reveal = false) {
    const ImGuiStyle& style = ImGui::GetStyle();
    float width = 0;
    for (int i = 0; i < count; ++i)
        width += ImGui::CalcTextSize(ui_text(names[i])).x + style.FramePadding.x * 2 +
            (i ? style.ItemSpacing.x : 0);
    const float height = ImGui::GetFrameHeight() +
        (width > ImGui::GetContentRegionAvail().x ? style.ScrollbarSize : 0);
    if (ImGui::BeginChild(id, ImVec2(0, height), ImGuiChildFlags_NavFlattened,
                         ImGuiWindowFlags_HorizontalScrollbar)) {
        for (int i = 0; i < count; ++i) {
            if (i) ImGui::SameLine();
            const bool active = selected == i;
            ImGui::PushStyleColor(ImGuiCol_Button, active
                ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive) : ImVec4(0, 0, 0, 0));
            if (active) ImGui::PushStyleColor(ImGuiCol_Text, kGold);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
            const bool pressed = active ? native_button(names[i]) : ImGui::Button(ui_text(names[i]));
            if (pressed) selected = i;
            ImGui::PopStyleVar();
            if (active && reveal) ImGui::SetScrollHereX();
            const bool show_help = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
            ImGui::PopStyleColor(active ? 2 : 1);
            if (show_help) ImGui::SetTooltip("%s", ui_text(kNavigationHelp));
        }
    }
    ImGui::EndChild();
}

bool native_selectable(const char* label, bool selected) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    for (ImGuiCol role : {ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive})
        ImGui::PushStyleColor(role, ImVec4(0,0,0,0));
    const bool pressed = ImGui::Selectable((std::string("##")+label).c_str(), selected,
                                           0, ImVec2(0, ImGui::GetFrameHeight()));
    ImGui::PopStyleColor(3);
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const bool highlight = selected || ImGui::IsItemHovered() || ImGui::IsItemFocused();
    const float padding = ImGui::GetStyle().FramePadding.x;
    const ImVec2 text_pos(lo.x + padding, lo.y + (hi.y-lo.y-ImGui::GetFontSize())*0.5f);
    if (highlight) draw->AddText(text_pos, ImGui::GetColorU32(ImGuiCol_Text), ">");
    draw->AddText(ImVec2(text_pos.x + ImGui::CalcTextSize("> ").x, text_pos.y),
                  ImGui::GetColorU32(ImGuiCol_Text), ui_text(label));
    if (highlight) {
        layers.SetCurrentChannel(draw, 0);
        native_control_frame(draw, lo, hi, ImGui::GetColorU32(ImGuiCol_HeaderActive));
    }
    layers.Merge(draw);
    return pressed;
}

bool native_combo(const char* id, const char* value) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 lo = ImGui::GetCursorScreenPos();
    const ImVec2 hi(lo.x + ImGui::CalcItemWidth(), lo.y + ImGui::GetFrameHeight());
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0,0,0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    const bool open = ImGui::BeginCombo(id, nullptr, ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    const float padding = ImGui::GetStyle().FramePadding.x;
    const float y = lo.y + (hi.y-lo.y-ImGui::GetFontSize())*0.5f;
    const float arrow = ImGui::CalcTextSize(">").x;
    draw->PushClipRect(lo, ImVec2(hi.x-padding-arrow-padding,hi.y), true);
    draw->AddText(ImVec2(lo.x+padding,y), ImGui::GetColorU32(ImGuiCol_Text), ui_text(value));
    draw->PopClipRect();
    draw->AddText(ImVec2(hi.x-padding-arrow,y), ImGui::GetColorU32(ImGuiCol_Text), ">");
    layers.SetCurrentChannel(draw, 0);
    native_control_frame(draw, lo, hi, ImGui::GetColorU32(open ? ImGuiCol_FrameBgActive : ImGuiCol_FrameBg));
    layers.Merge(draw);
    if (open) {
        const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        native_control_frame(ImGui::GetWindowDrawList(), pos,
            ImVec2(pos.x+size.x,pos.y+size.y), ImGui::GetColorU32(ImGuiCol_PopupBg));
    }
    return open;
}

template <typename T>
bool native_slider(const char* label, T* value, T lo, T hi, const char* format) {
    char text[64], low[64], high[64];
    std::snprintf(text, sizeof(text), format, *value);
    std::snprintf(low, sizeof(low), format, lo);
    std::snprintf(high, sizeof(high), format, hi);
    const float value_w = std::max({ImGui::CalcTextSize(text).x,
        ImGui::CalcTextSize(low).x, ImGui::CalcTextSize(high).x});
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = std::max(ImGui::GetFontSize(), ImGui::CalcItemWidth() - value_w - gap);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float center_y = start.y + ImGui::GetFrameHeight() / 2;
    const float edge = ImGui::GetFontSize() / 4;
    const ImGuiID id = ImGui::GetCurrentWindow()->GetID(label);
    const bool editing = ImGui::TempInputIsActive(id) ||
        (ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
         ImGui::IsMouseHoveringRect(start, ImVec2(start.x + width, start.y + ImGui::GetFrameHeight()))) ||
        (GImGui->NavActivateId == id && (GImGui->NavActivateFlags & ImGuiActivateFlags_PreferInput));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    // Cache the opaque thumb color before hiding the slider's built-in text.
    const ImVec4 active_grab = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    if (!editing) {
        for (ImGuiCol role : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered,
                             ImGuiCol_FrameBgActive, ImGuiCol_Text})
            ImGui::PushStyleColor(role, ImVec4(0, 0, 0, 0));
    }
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,
        ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,
        active_grab);
    ImGui::SetNextItemWidth(width);
    if (!editing) draw->PushClipRect(ImVec2(start.x, center_y - edge),
        ImVec2(start.x + width, center_y + edge), true);
    bool changed;
    if constexpr (std::is_same_v<T, int>)
        changed = ImGui::SliderInt(label, value, lo, hi, format);
    else
        changed = ImGui::SliderFloat(label, value, lo, hi, format);
    if (!editing) draw->PopClipRect();
    ImGui::PopStyleColor(editing ? 2 : 6);
    std::snprintf(text, sizeof(text), format, *value);
    draw->AddText(ImVec2(start.x + width + gap, center_y - ImGui::GetFontSize() / 2),
        ImGui::GetColorU32(ImGuiCol_Text), text);
    layers.SetCurrentChannel(draw, 0);
    native_control_frame(draw, ImVec2(start.x, center_y - edge * 2),
        ImVec2(start.x + width, center_y + edge * 2),
        ImGui::GetColorU32(ImGuiCol_FrameBg), edge);
    layers.Merge(draw);
    return changed;
}

// Real checkbox input with a smaller square made from the game's frame tiles.
// Keep the normal hit area and row height for mouse/controller accessibility.
bool native_checkbox(const char* id, bool* value) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImDrawListSplitter layers;
    layers.Split(draw, 2);
    layers.SetCurrentChannel(draw, 1);
    for (ImGuiCol role : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered,
                         ImGuiCol_FrameBgActive, ImGuiCol_CheckMark})
        ImGui::PushStyleColor(role, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    const bool changed = ImGui::Checkbox(id, value);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    const ImVec2 start = ImGui::GetItemRectMin();
    const float edge = ImGui::GetFontSize() / 4;
    const float size = ImGui::GetFontSize() + edge * 2;
    const float inset = (ImGui::GetFrameHeight() - size) / 2;
    const ImVec2 lo(start.x + inset, start.y + inset), hi(lo.x + size, lo.y + size);
    const bool focused = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    layers.SetCurrentChannel(draw, 0);
    native_control_frame(draw, lo, hi,
        ImGui::GetColorU32(focused ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), edge);
    layers.SetCurrentChannel(draw, 1);
    if (*value) ImGui::RenderCheckMark(draw, ImVec2(lo.x + edge, lo.y + edge),
        ImGui::GetColorU32(ImGuiCol_CheckMark), ImGui::GetFontSize());
    layers.Merge(draw);
    return changed;
}

// Draw a full native panel behind its contents without adding another scroll
// window or changing widget IDs. The existing page remains the scroll owner.
struct SettingsPanel {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImDrawList* draw = window->DrawList;
    ImDrawListSplitter layers;
    ImVec2 start = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    float right = window->WorkRect.Max.x;
    float padding = ImGui::GetFontSize();
    explicit SettingsPanel(const char* title) {
        layers.Split(draw, 2);
        layers.SetCurrentChannel(draw, 1);
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0, padding));
        ImGui::Indent(padding);
        window->WorkRect.Max.x -= padding;
        ImGui::TextColored(kGold, "%s", ui_text(title));
        ImGui::Spacing();
    }
    ~SettingsPanel() {
        ImGui::Unindent(padding);
        ImGui::Dummy(ImVec2(0, padding));
        ImGui::EndGroup();
        const float bottom = ImGui::GetItemRectMax().y;
        window->WorkRect.Max.x = right;
        layers.SetCurrentChannel(draw, 0);
        native_control_frame(draw, start, ImVec2(start.x + width, bottom),
            ImGui::GetColorU32(ImGuiCol_Header));
        layers.Merge(draw);
    }
};

void clear_edition_badge() {
    if (g_badge_gl_texture) glDeleteTextures(1, &g_badge_gl_texture);
    if (g_badge_sdl_texture) SDL_DestroyTexture(g_badge_sdl_texture);
    g_badge_gl_texture = 0;
    g_badge_sdl_texture = nullptr;
    g_badge_caption[0] = g_badge_flourish[0] = '\0';
}

// Which bind box is armed, if any. Exactly one capture can be live at a time,
// and while it is, every key/pad press is swallowed and consumed as the bind.
// HotkeyPad is the controller half of a hotkey row (Hotkey is its keyboard
// half: same row, two independent bind boxes).
enum class Capture { None, Key, Pad, Hotkey, HotkeyPad };
Capture g_capture = Capture::None;
// A bind box armed with a controller button (A on the focused box) waits for
// every controller button to be let go. That way the same press is not taken
// as the new binding. The next press binds.
bool g_capture_wait_release = false;

bool gamepad_button_held() {
    for (int k = ImGuiKey_GamepadStart; k <= ImGuiKey_GamepadRStickDown; ++k)
        if (ImGui::IsKeyDown(static_cast<ImGuiKey>(k))) return true;
    return false;
}
int     g_capture_index = -1;
int     g_capture_pad_slot = 0;
bool    g_config_window_recover = false;

// GBA buttons in controller order rather than KEYINPUT bit order, with the
// bit each row maps to. Reads like a pad, not like a hardware register.
const struct { const char* label; int bit; } kButtons[] = {
    { "D-Pad Up",    6 }, { "D-Pad Down",  7 },
    { "D-Pad Left",  5 }, { "D-Pad Right", 4 },
    { "A",           0 }, { "B",           1 },
    { "L",           9 }, { "R",           8 },
    { "Start",       3 }, { "Select",      2 },
};
constexpr int kButtonCount = static_cast<int>(sizeof(kButtons) /
                                              sizeof(kButtons[0]));

const char* key_label(int scancode) {
    if (scancode == 0) return "(unset)";
    const char* n = SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode));
    return (n && *n) ? n : "(unset)";
}

// Guards the literal in host_config_ui.h against SDL's real enum value.
static_assert(kPadTriggerLeftValue == static_cast<int>(SDL_CONTROLLER_BUTTON_MAX),
             "kPadTriggerLeftValue must track SDL_CONTROLLER_BUTTON_MAX so the "
             "synthetic L2/R2 ids never collide with a real pad button");

const char* pad_label(int button) {
    if (button < 0) return "(unset)";
    // L2/R2 and the stick directions are synthetic ids, not an
    // SDL_GameControllerButton; label them from the shared name table
    // ("lefttrigger", "leftstickup", ...), which uses the same lowercase style
    // as SDL's button strings ("leftshoulder", "dpup").
    if (const char* s = pad_synth_name(button)) return s;
    const char* n = SDL_GameControllerGetStringForButton(
        static_cast<SDL_GameControllerButton>(button));
    return (n && *n) ? n : "(unset)";
}

// Hotkeys carry modifiers, so they render as "Shift+P" rather than a bare key.
void hotkey_label(char* out, std::size_t n, int keycode, unsigned mods) {
    if (keycode == 0) { std::snprintf(out, n, "(unset)"); return; }
    std::string prefix;
    if (mods & KMOD_CTRL)  { prefix += ui_text("Ctrl"); prefix += '+'; }
    if (mods & KMOD_ALT)   { prefix += ui_text("Alt"); prefix += '+'; }
    if (mods & KMOD_SHIFT) { prefix += ui_text("Shift"); prefix += '+'; }
    const char* kn = SDL_GetKeyName(static_cast<SDL_Keycode>(keycode));
    std::snprintf(out, n, "%s%s", prefix.c_str(), (kn && *kn) ? ui_text(kn) : "?");
}

// A key or button already bound elsewhere on the Controls or Hotkeys page.
// The new binding waits while the player chooses to remove the other ones or
// keep both. Rows are compared as follows:
//   - keyboard rows by key and modifiers (Controls rows have no modifiers);
//   - controller rows by button.
struct BindUse { Capture kind; int index; int slot; };
struct PendingBind {
    bool open = false;
    Capture kind = Capture::None;
    int index = -1, slot = 0, value = 0;
    unsigned mods = 0;
    std::vector<BindUse> others;
};
PendingBind g_pending_bind;

const char* button_row_label(int bit) {
    for (const auto& b : kButtons)
        if (b.bit == bit) return b.label;
    return "?";
}

std::vector<BindUse> bind_uses(const ConfigUiState* st, Capture kind, int index, int slot,
                               int value, unsigned mods) {
    std::vector<BindUse> out;
    const bool keyboard = kind == Capture::Key || kind == Capture::Hotkey;
    if (keyboard) {
        const int key = kind == Capture::Key
            ? static_cast<int>(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(value))) : value;
        for (int i = 0; i < 10; ++i)
            if (!(kind == Capture::Key && i == index) && st->key_bind[i] && mods == 0 &&
                static_cast<int>(SDL_GetKeyFromScancode(
                    static_cast<SDL_Scancode>(st->key_bind[i]))) == key)
                out.push_back({Capture::Key, i, 0});
        for (int h = 0; h < st->hotkey_count; ++h)
            if (!(kind == Capture::Hotkey && h == index) && st->hotkey_key[h] == key &&
                st->hotkey_mods[h] == mods)
                out.push_back({Capture::Hotkey, h, 0});
    } else {
        for (int alt = 0; alt < 2; ++alt) {
            const int* binds = alt == 0 ? st->pad_bind : st->pad_bind_alt;
            for (int i = 0; i < 10; ++i)
                if (!(kind == Capture::Pad && i == index && alt == slot) && binds[i] == value)
                    out.push_back({Capture::Pad, i, alt});
        }
        for (int h = 0; h < st->hotkey_count; ++h)
            if (!(kind == Capture::HotkeyPad && h == index) && st->hotkey_pad[h] == value)
                out.push_back({Capture::HotkeyPad, h, 0});
    }
    return out;
}

void apply_bind(ConfigUiState* st, Capture kind, int index, int slot, int value, unsigned mods) {
    switch (kind) {
        case Capture::Key: st->key_bind[index] = value; break;
        case Capture::Pad: (slot == 0 ? st->pad_bind : st->pad_bind_alt)[index] = value; break;
        case Capture::Hotkey: st->hotkey_key[index] = value; st->hotkey_mods[index] = mods; break;
        case Capture::HotkeyPad: st->hotkey_pad[index] = value; break;
        default: return;
    }
    st->binds_changed = true;
}

// Unbound: no key is 0, no button -1.
void clear_bind(ConfigUiState* st, const BindUse& use) {
    const bool pad = use.kind == Capture::Pad || use.kind == Capture::HotkeyPad;
    apply_bind(st, use.kind, use.index, use.slot, pad ? -1 : 0, 0);
}

// Bind now, or ask first when the input is already in use.
void request_bind(ConfigUiState* st, Capture kind, int index, int slot, int value, unsigned mods) {
    auto others = bind_uses(st, kind, index, slot, value, mods);
    if (others.empty()) { apply_bind(st, kind, index, slot, value, mods); return; }
    g_pending_bind = {true, kind, index, slot, value, mods, std::move(others)};
}

// Keep explanations in the fixed help panel, for mouse and nav focus alike.
void caption(const char* text) {
    if (g_setting_label_hovered ||
        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
        ImGui::IsItemFocused() || ImGui::IsItemActive()) {
        g_context_help = text;
        if (!g_help_panel_visible) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() +
                std::min(ImGui::CalcTextSize(ui_text("Mute while fast forwarding")).x,
                         ImGui::GetMainViewport()->WorkSize.x - ImGui::GetStyle().WindowPadding.x * 2));
            ImGui::TextUnformatted(ui_text(text));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    g_setting_label_hovered = false;
}

// Every setting uses the same label/value columns. Width follows the actual
// label measurements and available space; long labels wrap on small windows.
void setting_label(const char* label, float minimum_value = 0) {
    const float start = ImGui::GetCursorPosX();
    const float available = ImGui::GetContentRegionAvail().x;
    const float value_min = minimum_value > 0 ? minimum_value :
        ImGui::CalcTextSize(ui_text("3:2 (original) >")).x + ImGui::GetStyle().FramePadding.x * 2;
    const float column = std::min(
        ImGui::CalcTextSize(ui_text("Mute while fast forwarding")).x +
            ImGui::GetStyle().ItemInnerSpacing.x * 2,
        available * 0.46f);
    const bool inline_value = available - column >= value_min;
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(start + (inline_value
        ? column - ImGui::GetStyle().ItemInnerSpacing.x : available));
    ImGui::TextUnformatted(ui_text(label));
    g_setting_label_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::PopTextWrapPos();
    if (inline_value) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(start + column);
        ImGui::SetNextItemWidth(available - column);
    } else {
        // Keep values usable on narrow windows; give labels their own line.
        ImGui::SetNextItemWidth(available);
    }
}

int dpad_slider_step();

bool setting_checkbox(const char* label, bool* value) {
    setting_label(label, ImGui::GetFrameHeight());
    const std::string id = std::string("###") + label;
    bool changed = native_checkbox(id.c_str(), value);
    if (g_setting_label_hovered && !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        *value = !*value;
        changed = true;
    }
    int direction = dpad_slider_step();
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        const ImGuiID owner = ImGui::GetItemID();
        ImGui::SetKeyOwner(ImGuiKey_LeftArrow, owner);
        ImGui::SetKeyOwner(ImGuiKey_RightArrow, owner);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, owner)) direction=-1;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, owner)) direction=1;
    }
    if (direction && *value != (direction>0)) { *value=direction>0; changed=true; }
    if (g_setting_label_hovered || ImGui::IsItemFocused() ||
        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        g_context_help = *value ? "Checked. Select to clear."
                                : "Unchecked. Select to enable.";
    return changed;
}

bool setting_combo(const char* label, const char* value) {
    setting_label(label);
    return native_combo((std::string("##") + label).c_str(), value);
}

bool setting_items(const char* label, int* value, const char* items) {
    const char* current = items;
    for (int i=0; i<*value && *current; ++i) current += std::strlen(current)+1;
    bool changed = false;
    if (setting_combo(label, current)) {
        int i = 0;
        for (const char* item=items; *item; item+=std::strlen(item)+1,++i) {
            if (native_selectable(item, i==*value)) { *value=i; changed=true; }
            if (i==*value) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void section(const char* title) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, kGold);
    ImGui::SeparatorText(ui_text(title));
    ImGui::PopStyleColor();
}

// A bind row: label on the left, a button showing the current binding that
// arms capture when clicked, and a clear button. Returns true if changed.
// By default the value/clear pair sits at table columns 1/2. `column` moves
// it elsewhere: draw_hotkeys_page puts the pad half of a row at columns 3/4,
// beside the keyboard half at 1/2.
bool bind_row(const char* label, const char* value, bool armed,
              Capture kind, int index, bool* cleared, int column = 0) {
    const bool is_pad = (kind == Capture::Pad || kind == Capture::HotkeyPad);
    ImGui::PushID(index * 8 + static_cast<int>(kind));
    if (column == 0) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ui_text(label));
        ImGui::TableSetColumnIndex(1);
    } else {
        ImGui::TableSetColumnIndex(column);
    }

    bool clicked = false;
    if (armed) {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        clicked = native_button(is_pad ? "press a button..." : "press a key...",
                                ImVec2(-FLT_MIN, 0));
        ImGui::PopStyleColor();
    } else {
        clicked = native_button(value, ImVec2(-FLT_MIN, 0));
    }
    ImGui::TableSetColumnIndex(column == 0 ? 2 : column + 1);
    *cleared = native_button(is_pad ? "clear##p" : "clear##k");
    ImGui::PopID();
    return clicked;
}

// D-pad Left/Right change a nav-focused (not yet activated) slider directly.
// Call right after the slider. Returns -1 / +1 per press (with key repeat),
// else 0. The keys are claimed so nav does not also move focus sideways.
int dpad_slider_step() {
    if (!ImGui::IsItemFocused() || ImGui::IsItemActive()) return 0;
    const ImGuiID id = ImGui::GetItemID();
    ImGui::SetKeyOwner(ImGuiKey_GamepadDpadLeft, id);
    ImGui::SetKeyOwner(ImGuiKey_GamepadDpadRight, id);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, id))
        return -1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, id))
        return 1;
    return 0;
}

// What a slider did this frame: `changed` on any new value (drag or D-pad),
// `committed` when the player let go of a drag or stepped with the D-pad.
struct SliderEdit {
    bool changed = false;
    bool committed = false;
};

// The D-pad half of a slider; call right after the ImGui slider.
template <typename T>
SliderEdit finish_slider(bool dragged, T* value, T lo, T hi, T step) {
    SliderEdit edit{dragged, ImGui::IsItemDeactivatedAfterEdit()};
    if (const int dir = dpad_slider_step()) {
        const T v = std::clamp(static_cast<T>(*value + step * dir), lo, hi);
        if (v != *value) {
            *value = v;
            edit.changed = edit.committed = true;
        }
    }
    return edit;
}

SliderEdit slider_int(const char* label, int* value, int lo, int hi, const char* format) {
    setting_label(label);
    return finish_slider(native_slider((std::string("##") + label).c_str(), value, lo, hi, format), value, lo, hi, 1);
}

SliderEdit slider_float(const char* label, float* value, float lo, float hi, float step, const char* format) {
    setting_label(label);
    return finish_slider(native_slider((std::string("##") + label).c_str(), value, lo, hi, format), value, lo, hi, step);
}

void draw_controls_page(ConfigUiState* st) {
    if (touch_ui::kEnabled) {
        section("On-screen buttons");
        if (setting_checkbox("Show on-screen buttons", &st->touch_buttons))
            st->video_changed = true;
        if (setting_checkbox("Hide menu button", &st->hide_touch_menu))
            st->video_changed = true;
        caption("Double-tap empty space to show the hidden menu button briefly.");
        bool hide_speed_up = !st->touch_fast_forward;
        if (setting_checkbox("Hide speed-up button", &hide_speed_up)) {
            st->touch_fast_forward = !hide_speed_up;
            st->video_changed = true;
        }
        caption("The >> button switches Fast Forward on and off.");
        if (native_button("Place on-screen buttons")) {
            touch_controls_begin_placing();
            config_ui_set_visible(false);
        }
        caption("Drag each button where you want it, then tap Done. Tap a button and use "
                "Smaller or Bigger to resize it; tick All buttons to resize them all.");
    }
    section("Buttons");
    // Phones have no keyboard, so there is no keyboard column.
    const int first_slot = touch_ui::kEnabled ? 0 : -1;
    const int slots = 2 - first_slot;
    caption(touch_ui::kEnabled
        ? "Tap a box, then press the controller button to use. Back cancels."
        : st->stick_bindings_available
        ? "Use Controller and Alternate for D-pad and stick together. Click a box to bind; Esc cancels."
        : "Click a box, then press the key or controller button to use. Esc cancels.");

    const ImGuiStyle& style = ImGui::GetStyle();
    float button_label_w = 0;
    for (const auto& button : kButtons)
        button_label_w = std::max(button_label_w, ImGui::CalcTextSize(ui_text(button.label)).x);
    const float clear_w = ImGui::CalcTextSize("x").x + style.FramePadding.x * 2;
    const float bind_w = ImGui::CalcTextSize(ui_text("press a button...")).x + style.FramePadding.x * 2;
    const bool stacked = ImGui::GetContentRegionAvail().x <
        button_label_w + (bind_w + clear_w) * slots + style.CellPadding.x * (2 + slots * 4);
    // Both layouts use identical capture and clear handlers.
    auto binding = [&](int bit, int slot) {
        ImGui::PushID(slot);
        const bool keyboard = slot < 0;
        const Capture capture = keyboard ? Capture::Key : Capture::Pad;
        const bool armed = g_capture == capture && g_capture_index == bit &&
            (keyboard || g_capture_pad_slot == slot);
        int& value = keyboard ? st->key_bind[bit] :
            (slot == 0 ? st->pad_bind : st->pad_bind_alt)[bit];
        const int column = stacked ? 1 : (keyboard ? 1 : 1 + 2 * (slot - first_slot));
        if (stacked) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(ui_text(keyboard ? "Keyboard" : slot == 0 ? "Controller" : "Alternate"));
        }
        ImGui::TableSetColumnIndex(column);
        if (armed) ImGui::PushStyleColor(ImGuiCol_Button,
            ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (native_button(armed ? (keyboard ? "press a key..." : "press a button...")
                                 : (keyboard ? key_label(value) : pad_label(value)),
                          ImVec2(-FLT_MIN, 0))) {
            g_capture = armed ? Capture::None : capture;
            g_capture_wait_release = !armed && !keyboard && gamepad_button_held();
            g_capture_index = bit;
            if (!keyboard) g_capture_pad_slot = slot;
        }
        if (armed) ImGui::PopStyleColor();
        ImGui::TableSetColumnIndex(column + 1);
        if (native_button("x")) {
            value = keyboard ? 0 : -1;
            st->binds_changed = true;
        }
        ImGui::PopID();
    };
    if (stacked) {
        for (int i = 0; i < kButtonCount; ++i) {
            ImGui::PushID(i);
            section(kButtons[i].label);
            if (ImGui::BeginTable("binding", 3, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed,
                    ImGui::CalcTextSize(ui_text("Controller")).x);
                ImGui::TableSetupColumn("Binding", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Clear", ImGuiTableColumnFlags_WidthFixed, clear_w);
                for (int slot = first_slot; slot < 2; ++slot) binding(kButtons[i].bit, slot);
                ImGui::EndTable();
            }
            ImGui::PopID();
        }
    } else if (ImGui::BeginTable("binds", 1 + 2 * slots,
        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn(ui_text("Button"), ImGuiTableColumnFlags_WidthFixed, button_label_w);
        static const char* const kSources[] = {"Keyboard", "Controller", "Alternate"};
        for (int source = first_slot + 1; source < 3; ++source) {
            ImGui::TableSetupColumn(ui_text(kSources[source]), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, clear_w);
        }
        ImGui::TableHeadersRow();
        for (int i = 0; i < kButtonCount; ++i) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(ui_text(kButtons[i].label));
            for (int slot = first_slot; slot < 2; ++slot) binding(kButtons[i].bit, slot);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (native_button("Restore defaults")) {
        static const int kDefaultKeys[10] = {
            SDL_SCANCODE_X, SDL_SCANCODE_Z, SDL_SCANCODE_RSHIFT,
            SDL_SCANCODE_RETURN, SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT,
            SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_V,
            SDL_SCANCODE_C,
        };
        static const int kDefaultPads[10] = {
            SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B,
            SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START,
            SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
            SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
            SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
            SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
        };
        for (int i = 0; i < 10; ++i) {
            st->key_bind[i] = kDefaultKeys[i];
            st->pad_bind[i] = kDefaultPads[i];
            st->pad_bind_alt[i] = -1;
        }
        st->binds_changed = true;
    }
}

// The controller half of hotkey row `h` (bind_row's `column`).
void hotkey_pad_cell(ConfigUiState* st, int h, const char* label, int column) {
    bool cleared = false;
    const bool armed = g_capture == Capture::HotkeyPad && g_capture_index == h;
    if (bind_row(label, pad_label(st->hotkey_pad[h]), armed, Capture::HotkeyPad, h, &cleared,
                 column)) {
        if (armed) g_capture = Capture::None;
        else {
            g_capture = Capture::HotkeyPad;
            g_capture_index = h;
            g_capture_wait_release = gamepad_button_held();
        }
    }
    if (cleared) {
        st->hotkey_pad[h] = -1;
        st->binds_changed = true;
    }
}

void draw_hotkeys_page(ConfigUiState* st) {
    section("Hotkeys");
    if (touch_ui::kEnabled) {
        // Phones have no keyboard: one controller column, and no window
        // shortcuts (the game always fills the screen).
        caption("Shortcuts for a controller. Tap a box, then press the controller button to use; "
                "Back cancels. Auto-repeat repeatedly presses A or B while the button is held. "
                "Restart game returns to the start; unsaved progress is lost.");
        if (ImGui::BeginTable("hotkeys", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
            const float clear_w = ImGui::CalcTextSize(ui_text("clear")).x +
                ImGui::GetStyle().FramePadding.x * 2;
            ImGui::TableSetupColumn(ui_text("Action"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
            ImGui::TableSetupColumn(ui_text("Controller"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, clear_w);
            ImGui::TableHeadersRow();
            for (int h = 0; h < st->hotkey_count; ++h) {
                if (h < static_cast<int>(st->hotkey_window_only.size()) && st->hotkey_window_only[h])
                    continue;
                hotkey_pad_cell(st, h, st->hotkey_names ? st->hotkey_names[h] : "?", 0);
            }
            ImGui::EndTable();
        }
        return;
    }
    caption("Shortcuts that work while playing. Each can use a key, a controller button, or both. Auto-repeat repeatedly presses A or B while the shortcut is held. Restart game returns to the start; unsaved progress is lost.");
    const ImGuiStyle& style = ImGui::GetStyle();
    float action_w = 0;
    for (int h = 0; h < st->hotkey_count; ++h)
        action_w = std::max(action_w,
            ImGui::CalcTextSize(ui_text(st->hotkey_names ? st->hotkey_names[h] : "?")).x);
    const float clear_w = ImGui::CalcTextSize(ui_text("clear")).x + style.FramePadding.x * 2;
    const float bind_w = ImGui::CalcTextSize(ui_text("press a button...")).x + style.FramePadding.x * 2;
    const bool stacked = ImGui::GetContentRegionAvail().x <
        action_w + (bind_w + clear_w) * 2 + style.CellPadding.x * 10;
    if (ImGui::BeginTable("hotkeys", stacked ? 3 : 5,
        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn(ui_text("Action"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(ui_text("Keyboard"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, clear_w);
        if (!stacked) {
            ImGui::TableSetupColumn(ui_text("Controller"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, clear_w);
            ImGui::TableHeadersRow();
        }
        for (int h = 0; h < st->hotkey_count; ++h) {
            if (stacked) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushTextWrapPos(0);
                ImGui::TextColored(kGold, "%s", ui_text(st->hotkey_names ? st->hotkey_names[h] : "?"));
                ImGui::PopTextWrapPos();
            }
            // Keyboard half.
            char label[128];
            hotkey_label(label, sizeof(label), st->hotkey_key[h],
                         st->hotkey_mods[h]);
            bool key_cleared = false;
            const bool key_armed =
                (g_capture == Capture::Hotkey && g_capture_index == h);
            if (bind_row(stacked ? "Keyboard" : (st->hotkey_names ? st->hotkey_names[h] : "?"),
                         label, key_armed, Capture::Hotkey, h, &key_cleared)) {
                if (key_armed) g_capture = Capture::None;
                else { g_capture = Capture::Hotkey; g_capture_index = h; }
            }
            if (key_cleared) {
                st->hotkey_key[h] = 0;
                st->hotkey_mods[h] = 0;
                st->binds_changed = true;
            }

            // Controller half: same row, columns 3/4.
            hotkey_pad_cell(st, h, stacked ? "Controller" : "", stacked ? 0 : 3);
        }
        ImGui::EndTable();
    }
}

float display_group_min_width() {
    const ImGuiStyle& style = ImGui::GetStyle();
    return ImGui::CalcTextSize(ui_text("Sharp pixels")).x +
        ImGui::CalcTextSize(ui_text("3:2 (original) >")).x +
        style.FramePadding.x * 2 + style.WindowPadding.x * 2 +
        style.ItemInnerSpacing.x;
}

void draw_video_page(ConfigUiState* st) {
    const char* names[] = {"Display", "Colours", "Effects"};
    const int previous = g_video_section;
    tab_strip("VideoSections", names, 3, g_video_section);
    if (previous != g_video_section) g_context_help = "Choose a setting for help.";
    if (g_video_section == 0) {
        // Two groups only when both can show their longest label and value.
        // This follows the actual font and padding, including display scaling.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float group_min = display_group_min_width();
        const bool side_by_side = ImGui::GetContentRegionAvail().x >=
            group_min * 2 + style.WindowPadding.x * 4;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,
            ImVec2(style.FramePadding.x, 0));
        const bool groups = ImGui::BeginTable("DisplayGroups", side_by_side ? 2 : 1,
            ImGuiTableFlags_SizingStretchSame);
        if (groups) ImGui::TableNextColumn();
        {
            SettingsPanel panel(touch_ui::kEnabled ? "Screen" : "Window");
#if !defined(__ANDROID__)  // a phone's game always fills the screen
            // The slider edits a menu-local copy. host_window republishes
            // st->scale from the live window every frame, which would
            // overwrite a dragged value before release. The copy follows the
            // window only while the slider is idle, and the (expensive)
            // resize is requested once, on release.
            static int pending_scale = 0;
            static bool scale_active = false;
            const int max_scale = std::clamp(st->max_scale, 1, 8);
            if (!scale_active) pending_scale = st->scale;
            pending_scale = std::clamp(pending_scale, 1, max_scale);
            if (st->fullscreen) ImGui::BeginDisabled();
            setting_label("Window size", ImGui::CalcTextSize("8x").x +
                ImGui::GetFontSize() * 2 + ImGui::GetStyle().ItemInnerSpacing.x);
            native_slider("##Window size", &pending_scale, 1, max_scale, "%dx");
            if (!st->fullscreen) {
                const int dir = dpad_slider_step();
                if (dir != 0) {
                    pending_scale = std::clamp(pending_scale + dir, 1, max_scale);
                    if (pending_scale != st->scale) {
                        st->scale = pending_scale;
                        st->video_changed = true;
                    }
                }
            }
            scale_active = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit() && pending_scale != st->scale) {
                st->scale = pending_scale;
                st->video_changed = true;
            }
            if (st->fullscreen) ImGui::EndDisabled();
            caption(st->fullscreen
                ? "Leave fullscreen to change the window size."
                : "Size of the game window. Applied when you let go of the slider.");
            if (setting_checkbox("Fullscreen", &st->fullscreen)) st->video_changed = true;
#endif
            if (setting_checkbox("Show FPS", &st->show_fps)) st->video_changed = true;
            caption("Shows frames drawn per second and game speed in the corner of "
                    "the screen. 100% is full speed.");
            if (touch_ui::kEnabled) {
                if (native_button("Place game screen")) {
                    touch_controls_begin_placing_screen();
                    config_ui_set_visible(false);
                }
                caption("Drag the game picture into any empty space on screen, then tap Done.");
            }
            // Only while a second display is connected (companion_bridge.h).
            if (companion::display_present()) {
                bool second = companion::screen_enabled();
                if (setting_checkbox("Second screen", &second)) companion::set_screen_enabled(second);
                caption("Shows the party, Djinn, items, Psynergy and savestates on the second screen.");
            }
        }
        if (groups) ImGui::TableNextColumn();
        {
            SettingsPanel panel("Picture");
            const bool sharp_fill = st->aspect_view_available && st->widescreen &&
                                    st->aspect == ViewAspectMinimalSharpPixels;
            if (sharp_fill) ImGui::BeginDisabled();
            if (setting_checkbox("Sharp pixels", &st->integer_scale))
                st->video_changed = true;
            if (sharp_fill) ImGui::EndDisabled();
            caption(sharp_fill ? "Pixel-perfect fit uses whole-pixel scaling."
                               : "Keeps pixel sizes uniform. Off scales to fit the selected aspect ratio.");
            if (setting_checkbox("V-Sync", &st->vsync)) st->video_changed = true;
            caption("Synchronizes frames with the display to prevent tearing.");
            // View size sits right above Aspect ratio, which only applies to
            // Wide and Extra Wide.
            if (st->fixed_view_modes_available && st->fixed_view_mode_count > 1 &&
                st->fixed_view_mode_labels) {
                const int mode = std::clamp(st->fixed_view_mode, 0,
                                            st->fixed_view_mode_count - 1);
                if (setting_combo("View size", st->fixed_view_mode_labels[mode])) {
                    for (int i = 0; i < st->fixed_view_mode_count; ++i) {
                        if (native_selectable(st->fixed_view_mode_labels[i], i == mode)) {
                            st->fixed_view_mode = i;
                            st->widescreen = i != 0;
                            st->enhancements_changed = true;
                        }
                        if (i == mode) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                caption("How much of the world you see. Aspect ratio needs Wide "
                        "or Extra Wide.");
            }
            // Only changes the picture in Expanded View (a wider-than-3:2 view).
            const bool aspect_active = st->widescreen_available && st->widescreen;
            const int aspect_count = st->aspect_view_available ? kViewAspectCount : 2;
            const int aspect_choice = std::clamp(st->aspect, 0, aspect_count - 1);
            if (!aspect_active) ImGui::BeginDisabled();
            if (setting_combo("Aspect ratio", kViewAspectLabels[aspect_choice])) {
                for (int i = 0; i < aspect_count; ++i) {
                    if (native_selectable(kViewAspectLabels[i], i == aspect_choice)) {
                        st->aspect = i;
                        if (i == ViewAspectMinimalSharpPixels) st->integer_scale = true;
                        st->video_changed = true;
                    }
                    if (i == aspect_choice) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (!aspect_active) ImGui::EndDisabled();
            caption(aspect_active
                ? (st->aspect_view_available
                    ? "Fits inside the selected view size. Window follows its shape; Pixel-perfect fit adds only enough scenery to fill it."
                    : "4:3 shows the middle of the wide picture; 3:2 shows the full width.")
                : "Choose Wide or Extra Wide to change the aspect ratio.");
        }
        if (groups) ImGui::EndTable();
        ImGui::PopStyleVar();
    } else if (g_video_section == 1) {
        section("Colours");
        const bool colours_available = st->colour_choices && st->colour_choice_count > 0;
        int choice = 0;
        if (colours_available) {
            for (int i = 0; i < st->colour_choice_count; ++i)
                if (st->colour_choices[i].value == st->screen_kind) choice = i;
        }
        if (!colours_available) ImGui::BeginDisabled();
        if (setting_combo("Colours", colours_available
                             ? st->colour_choices[choice].label : "Not yet available")) {
            for (int i = 0; i < st->colour_choice_count; ++i) {
                if (native_selectable(st->colour_choices[i].label, i == choice)) {
                    st->screen_kind = st->colour_choices[i].value;
                    choice = i;
                    st->video_changed = true;
                }
                if (i == choice) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (!colours_available) ImGui::EndDisabled();
        caption(colours_available
            ? "The game's colours were made bright for the dark original GBA "
              "screen. Handheld tones them down like a modern handheld's GBA "
              "mode; Soft, Natural, Warm and Deep calm them less. Custom lets "
              "you set them yourself."
            : "Colour adjustments are not yet available for this game.");
        if (colours_available && st->colour_choices[choice].custom) {
            const SliderEdit sat =
                slider_int("Saturation", &st->color_saturation, 0, 200, "%d%%");
            if (sat.changed) st->video_changed = true;
            if (sat.committed) st->color_save = true;
            caption("100% is the game's own colours, 0% is black and white.");
            const SliderEdit hue = slider_int("Hue", &st->color_hue, -180, 180, "%d");
            if (hue.changed) st->video_changed = true;
            if (hue.committed) st->color_save = true;
            caption("Turns every colour around the colour wheel. 0 is the "
                    "game's own.");
            const SliderEdit bri =
                slider_int("Brightness", &st->color_brightness, 50, 150, "%d%%");
            if (bri.changed) st->video_changed = true;
            if (bri.committed) st->color_save = true;
            caption("100% is the game's own brightness.");
            const SliderEdit warm =
                slider_int("Warmth", &st->color_warmth, 0, 100, "%d%%");
            if (warm.changed) st->video_changed = true;
            if (warm.committed) st->color_save = true;
            caption("Pulls greens toward yellow, like the Warm profile (100%).");
            const SliderEdit dark =
                slider_int("Darkening", &st->color_darken, 0, 50, "%d%%");
            if (dark.changed) st->video_changed = true;
            if (dark.committed) st->color_save = true;
            caption("Deepens the darker colours. Natural uses 10%, Deep 25%.");
        }
        {
            static constexpr const char* kVisionLabels[] = {"Normal", "Deuteranopia",
                                                            "Tritanopia"};
            const int vision = std::clamp(st->color_vision, 0, 2);
            if (setting_combo("Colour vision", kVisionLabels[vision])) {
                for (int i = 0; i < 3; ++i) {
                    if (native_selectable(kVisionLabels[i], i == vision)) {
                        st->color_vision = i;
                        st->video_changed = true;
                    }
                    if (i == vision) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            caption("Adjusts colours to help distinguish them. Deuteranopia: red-green; tritanopia: blue-yellow. Works with all colour profiles and filters.");
        }
    } else {
        section("Screen filter");
        {
            const bool filters_available = st->screen_filters_supported && st->screen_filters_available;
            if (!filters_available) ImGui::BeginDisabled();
            // Labels by gbarecomp::ScreenFilter value; kFilterOrder is the
            // order the list shows them in.
            static constexpr const char* kFilterLabels[] = {
                "Off", "LCD3x", "xBR", "CRT Lottes", "ScaleFX", "Bilinear",
                "Sharp bilinear"};
            static constexpr int kFilterOrder[] = {0, 5, 6, 1, 2, 3, 4};
            static_assert(std::size(kFilterLabels) == gbarecomp::kScreenFilterLast + 1);
            static_assert(std::size(kFilterOrder) == std::size(kFilterLabels));
            const int filter_choice =
                st->screen_filter >= 1 && st->screen_filter <= gbarecomp::kScreenFilterLast
                    ? st->screen_filter : 0;
            if (setting_combo("Filter (test)", kFilterLabels[filter_choice])) {
                for (const int i : kFilterOrder) {
                    if (native_selectable(kFilterLabels[i], i == filter_choice)) {
                        st->screen_filter = i;
                        st->video_changed = true;
                    }
                    if (i == filter_choice) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (!filters_available) ImGui::EndDisabled();
            caption(filters_available
                ? "Test option. Bilinear smooths the picture; sharp bilinear keeps "
                  "pixels crisp with even sizes. LCD3x imitates the GBA screen's "
                  "grid, CRT Lottes an old TV; xBR and ScaleFX smooth the pixel art."
                : (st->screen_filters_supported
                    ? "Enable Screen Filters in the launcher. Requires OpenGL."
                    : "Screen filters are not yet available for this game."));
            // The chosen filter's adjustable values (kScreenFilterParams).
            bool has_params = false;
            ImGui::PushID("screen_filter_params");
            for (int i = 0; filters_available && i < gbarecomp::kScreenFilterParamCount; ++i) {
                const gbarecomp::ScreenFilterParam& p = gbarecomp::kScreenFilterParams[i];
                if (static_cast<int>(p.filter) != filter_choice) continue;
                has_params = true;
                ImGui::PushID(i);
                const SliderEdit edit = slider_float(p.label, &st->screen_filter_params[i],
                                                     p.lo, p.hi, p.step, p.format);
                ImGui::PopID();
                if (edit.changed) st->video_changed = true;
                if (edit.committed) st->screen_filter_save = true;
            }
            if (has_params && native_button("Reset filter settings")) {
                const gbarecomp::ScreenFilterValues defaults = gbarecomp::screen_filter_defaults();
                for (int i = 0; i < gbarecomp::kScreenFilterParamCount; ++i)
                    if (static_cast<int>(gbarecomp::kScreenFilterParams[i].filter) == filter_choice)
                        st->screen_filter_params[i] = defaults[i];
                st->video_changed = true;
                st->screen_filter_save = true;
            }
            ImGui::PopID();
        }

    }
}

void draw_audio_page(ConfigUiState* st) {
    section("Sound");
    if (slider_int("Volume", &st->volume, 0, 100, "%d%%").changed)
        st->audio_changed = true;
    if (setting_checkbox("Mute", &st->mute)) st->audio_changed = true;
    // game_options.ini keys, applied by the games' music driver hooks
    // (local_music_m4a.h). Saved when the slider is let go, not on every step.
    struct PartVolume { const char* label; const char* key; int value; bool held; };
    static PartVolume parts[] = {
        {"Music volume", kOptionMusicVolume, 100, false},
        {"Effects volume", kOptionEffectsVolume, 100, false},
        {"Speech volume", kOptionSpeechVolume, 100, false}};
    for (PartVolume& part : parts) {
        if (!part.held) part.value = std::clamp(game_option_get(part.key, 100), 0, 100);
        const SliderEdit edit = slider_int(part.label, &part.value, 0, 100, "%d%%");
        if (edit.changed) part.held = true;
        if (edit.committed) {
            game_option_set(part.key, part.value);
            part.held = false;
        }
    }
    caption("100% is the game's own level. Speech is the sound of characters talking.");
    // Same game_options.ini key as the launcher's cog; the game reads it live.
    section("Music mod");
    const bool available = local_music_available();
    ImGui::BeginDisabled(!available);
    bool music_mod = available && game_option_get(kOptionMusicMod, 0) != 0;
    if (setting_checkbox("Enable Music Mod", &music_mod))
        game_option_set(kOptionMusicMod, music_mod ? 1 : 0);
    ImGui::EndDisabled();
    caption(available
        ? "Plays the recordings in the collection's Music folder instead of "
          "the game's songs. Sound effects stay the same. Switches straight away."
        : "No music folder found. Put recordings in Music/TBS or Music/TLA "
          "next to the launcher (see MUSIC_MODS.md) and restart the game.");
}

void draw_turbo_page(ConfigUiState* st) {
    section("Fast Forward");
    caption(touch_ui::kEnabled
        ? "The >> button on screen switches Fast Forward on and off; drag it to move it. "
          "A controller can have Fast Forward buttons on the Hotkeys page."
        : "Set the Fast Forward buttons on the Hotkeys page. Hold runs "
          "fast while pressed; Toggle switches it on and off.");
    // 0.1 is ImGui's own controller step for a "%.1f" float slider.
    if (slider_float("Speed", &st->turbo_multiplier, 1.0f,
                     static_cast<float>(kMaxTurboMultiplier), 0.1f, "%.1fx")
            .committed)
        st->speed_changed = true;
    if (setting_checkbox("As fast as possible", &st->uncapped))
        st->speed_changed = true;
    caption("Ignores the speed above and runs as fast as your PC allows.");
    if (setting_checkbox("Mute while fast forwarding", &st->mute_during_turbo))
        st->speed_changed = true;
}

void draw_enhancements_page(ConfigUiState* st) {
    section("Flicker");
    // VFX-FLICKER-02: selective temporal blend ("LCD ghosting").
    // Legacy config values 4..6 are whole-frame modes that are not offered any
    // more. They are migrated through the normal change path, so an old file
    // cannot keep a hidden mode active.
    // The control is greyed, not hidden, while 2x scene interpolation is on
    // (see host_window.cpp's present()).
    static const char kTemporalBlendItems[] =
        "Off\0" "Light\0" "Medium\0" "Strong\0";
    if (st->temporal_blend_index >= 4 &&
        st->temporal_blend_index < gbarecomp::kTemporalBlendItemCount) {
        // Same mapping as host_window.cpp's TemporalBlend load: 4..6 -> 1..3.
        st->temporal_blend_index -= 3;
        st->enhancements_changed = true;
    }
    if (st->temporal_blend_index < 0 || st->temporal_blend_index > 3)
        st->temporal_blend_index = gbarecomp::kTemporalBlendDefaultIndex;
    const bool blocked =
        st->frame_interpolation_available && st->frame_interpolation_2x;
    if (blocked) ImGui::BeginDisabled();
    if (setting_items("Flicker reduction", &st->temporal_blend_index,
                     kTemporalBlendItems))
        st->enhancements_changed = true;
    if (blocked) ImGui::EndDisabled();
    caption(blocked
        ? "Unavailable in the current presentation mode."
        : "Smooths effects that flash every other frame, such as barriers "
          "and the world map, the way the GBA screen did. Normal movement "
          "stays sharp.");

}

void draw_troubleshooting_page(ConfigUiState* st) {
    section("Menu controls");
    ImGui::TextWrapped("%s", ui_text(kNavigationHelp));
    ImGui::TextWrapped("%s", ui_text("Drag the heading to move the menu. Drag its edges or corners to resize it."));
    section("Troubleshooting");
    if (setting_checkbox("Crash log", &st->crash_log))
        st->logging_changed = true;
    caption("Records what the game was doing, so a crash or freeze report "
            "shows where it happened. Slows the game down; turn it on only "
            "if you are hunting a crash.");
}

// A slot's question, drawn over the menu (draw_savestate_question).
struct SavestateQuestion {
    int slot = 0;  // 0: closed
    bool load = false;
};
SavestateQuestion g_savestate_question;

// Nine slots with their date and time. Replacing or loading one asks first.
void draw_savestates_page(ConfigUiState* st) {
    section("Savestates");
    if (const std::string note = savestate_note_text(*st); !note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kGold);
        ImGui::TextWrapped("%s", note.c_str());
        ImGui::PopStyleColor();
    }
    if (!ImGui::BeginTable("Savestates", 4, ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("slot");
    ImGui::TableSetupColumn("time", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("save");
    ImGui::TableSetupColumn("load");
    for (int slot = 1; slot <= kSavestateSlots; ++slot) {
        const std::time_t saved = static_cast<std::time_t>(st->savestate_times[slot - 1]);
        char when[32] = "";
        if (saved)
            if (const std::tm* local = std::localtime(&saved))
                std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", local);
        ImGui::PushID(slot);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(savestate_slot_name(slot).c_str());
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (saved) ImGui::TextUnformatted(when);
        else ImGui::TextDisabled("%s", ui_text("Empty"));
        ImGui::TableNextColumn();
        if (native_button("Save")) {
            if (saved) g_savestate_question = {slot, false};
            else st->savestate_save = slot;
        }
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(!saved);
        if (native_button("Load")) g_savestate_question = {slot, true};
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void draw_savestate_question(ConfigUiState* st) {
    if (!g_savestate_question.slot) return;
    // The quit question takes over; both cannot be open.
    if (st->quit_confirmation == ConfigUiState::QuitConfirmation::Open) {
        g_savestate_question = {};
        return;
    }
    const auto [slot, load] = g_savestate_question;
    const std::string title = savestate_slot_name(slot) + "###SavestateQuestion";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float room = viewport->WorkSize.x -
        2 * (style.WindowPadding.x + style.DisplaySafeAreaPadding.x);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() +
                           std::min(room, ImGui::GetFontSize() * 28));
    ImGui::TextUnformatted(ui_text(load
        ? "Load this savestate? The game goes back to that moment, and so does your in-game save."
        : "Replace this savestate? The old one is lost."));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const bool cancel = native_button("Cancel") ||
        (!ImGui::IsWindowAppearing() &&
         (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
          ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)));
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    const bool confirm = native_button(load ? "Load" : "Replace");
    if (confirm && !cancel) (load ? st->savestate_load : st->savestate_save) = slot;
    if (confirm || cancel) {
        g_savestate_question = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void draw_game_page() {
    section("Game");
    bool confirm_quit = game_option_get(kOptionConfirmQuit, 1) != 0;
    if (setting_checkbox("Confirm before quitting", &confirm_quit))
        game_option_set(kOptionConfirmQuit, confirm_quit ? 1 : 0);
    for (int i = 0; i < g_game_switch_count; ++i) {
        const GameOptionSwitch& s = g_game_switches[i];
        bool on = game_option_get(s.key, 0) != 0;
        if (setting_checkbox(s.label, &on)) game_option_set(s.key, on ? 1 : 0);
        caption(s.caption);
    }
    if (g_game_page_draw) g_game_page_draw();
}

void draw_quit_confirmation(ConfigUiState* st) {
    using Confirmation = ConfigUiState::QuitConfirmation;
    if (st->quit_confirmation != Confirmation::Open) return;
    const char* title = ui_text("Quit Game###QuitConfirmation");
    if (!ImGui::IsPopupOpen(title)) {
        g_capture = Capture::None;
        ImGui::OpenPopup(title);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const ImGuiStyle& style = ImGui::GetStyle();
    // The entire prompt, including both choices, must fit in the 1x window.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(style.FramePadding.x, style.ItemInnerSpacing.y));
    const char* opt_out = ui_text("Don't ask again");
    const char* warning = ui_text(kQuitWarning);
    const ImVec2 maximum_size(
        std::max(1.0f, viewport->WorkSize.x - 2 * style.DisplaySafeAreaPadding.x),
        std::max(1.0f, viewport->WorkSize.y - 2 * style.DisplaySafeAreaPadding.y));
    const float available = std::max(1.0f, maximum_size.x -
        2 * (style.WindowPadding.x + style.PopupBorderSize));
    const float font_size = ImGui::GetFontSize();
    const float button_padding = 4 * style.FramePadding.x + style.ItemSpacing.x;
    const float button_text = ImGui::CalcTextSize(ui_text("Cancel")).x +
        ImGui::CalcTextSize(ui_text("Quit Game")).x;
    const float checkbox_padding = 2 * style.FramePadding.y + style.ItemInnerSpacing.x;
    const float checkbox_text = ImGui::CalcTextSize(opt_out).x + font_size;
    const float fixed_height = 2 * (style.WindowPadding.y +
        style.PopupBorderSize + style.ItemSpacing.y) +
        6 * style.FramePadding.y;
    float font_scale = 1.0f;
    if (available > std::max(button_padding, checkbox_padding) &&
        maximum_size.y > fixed_height) {
        font_scale = std::min({font_scale, (available - button_padding) / button_text,
                               (available - checkbox_padding) / checkbox_text});
        const float warning_height = ImGui::GetFont()->CalcTextSizeA(
            font_size * font_scale, FLT_MAX, available, warning).y;
        const float text_height = warning_height + 3 * font_size * font_scale;
        font_scale *= std::min(1.0f, (maximum_size.y - fixed_height) / text_height);
        // Fractional line heights can leave a scrollbar on an auto-sized
        // popup when ImGui rounds its window dimensions to whole pixels.
        font_scale = std::max(1.0f, std::floor(font_size * font_scale)) / font_size;
    }

    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), maximum_size);
    const bool open = ImGui::BeginPopupModal(title, nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    if (!open) {
        ImGui::PopStyleVar(2);
        return;
    }

    ImGui::SetWindowFontScale(font_scale);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + available);
    ImGui::TextUnformatted(warning);
    ImGui::PopTextWrapPos();
    ImGui::Checkbox(opt_out, &st->quit_dont_ask_again);

    const bool cancel = native_button("Cancel") ||
        (!ImGui::IsWindowAppearing() &&
         (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
          ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)));
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    const bool quit = native_button("Quit Game");
    if (cancel) st->quit_confirmation = Confirmation::Cancel;
    else if (quit) st->quit_confirmation = st->quit_dont_ask_again
        ? Confirmation::QuitAndDisable : Confirmation::Quit;
    if (st->quit_confirmation != Confirmation::Open) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
}

// The question for a key or button already in use: list where, then
// remove it there, keep both, or cancel the new binding.
void draw_bind_conflict(ConfigUiState* st) {
    if (!g_pending_bind.open) return;
    const std::string title = std::string(ui_text("Already in use")) + "###BindConflict";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ImGui::TextUnformatted(ui_text("This key or button is already used by:"));
    for (const BindUse& use : g_pending_bind.others) {
        std::string where;
        if (use.kind == Capture::Key || use.kind == Capture::Pad) {
            where = std::string(ui_text("Controls")) + ": " + ui_text(button_row_label(use.index));
            if (use.kind == Capture::Pad && use.slot == 1)
                where += std::string(" (") + ui_text("Alternate") + ")";
        } else {
            where = std::string(ui_text("Hotkeys")) + ": " +
                ui_text(st->hotkey_names ? st->hotkey_names[use.index] : "?");
        }
        ImGui::BulletText("%s", where.c_str());
    }
    const bool remove = native_button("Remove it there");
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    const bool keep = native_button("Keep both");
    ImGui::SameLine();
    const bool cancel = native_button("Cancel") ||
        (!ImGui::IsWindowAppearing() &&
         (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
          ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)));
    if (remove || keep) {
        if (remove)
            for (const BindUse& use : g_pending_bind.others) clear_bind(st, use);
        apply_bind(st, g_pending_bind.kind, g_pending_bind.index, g_pending_bind.slot,
                   g_pending_bind.value, g_pending_bind.mods);
    }
    if (remove || keep || cancel) {
        g_pending_bind = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// In Challenge Mode (cheats_blocked) every cheat shows its normal value,
// unavailable; the player's own choices stay saved for other files.
void draw_cheats_page(ConfigUiState* st) {
    const bool blocked = cheats_blocked();
    if (blocked) caption("Not available in Challenge Mode.");
    if (blocked) ImGui::BeginDisabled();
    section("Battle cheats");
    bool off = false;
    if (setting_checkbox("Infinite HP", blocked ? &off : &st->infinite_hp)) st->cheats_changed = true;
    if (setting_checkbox("Infinite PP", blocked ? &off : &st->infinite_pp)) st->cheats_changed = true;
    caption("Party HP and PP are restored as the game uses them.");
    static const char* const steps[] = {
        "0x", "0.5x", "1x", "2x", "5x", "10x", "25x", "50x", "100x"};
    static const char* const drop_steps[] = {
        "0x", "0.5x", "1x", "2x", "5x", "10x"};
    auto reward_combo = [](const char* label, const char* key,
                          const char* const* labels, int count) {
        int value = cheat_option_get(key, 2);
        if (value < 0 || value >= count) value = 2;
            if (setting_combo(label, labels[value])) {
            for (int i = 0; i < count; ++i) {
                const bool selected = value == i;
                if (native_selectable(labels[i], selected))
                    game_option_set(key, i);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    };
    reward_combo("Experience", kOptionExpMultiplier, steps, 9);
    reward_combo("Coins", kOptionCoinMultiplier, steps, 9);
    reward_combo("Drop chance", kOptionDropMultiplier, drop_steps, 6);
    caption("Changes rewards after battles. 1x keeps the game's normal rates.");
    section("Field cheats");
    bool debug_rooms = cheat_option_get(kOptionDebugRooms, 0) != 0;
    if (setting_checkbox("Debug rooms in Retreat", blocked ? &off : &debug_rooms))
        game_option_set(kOptionDebugRooms, debug_rooms ? 1 : 0);
    caption("The game's leftover test rooms join the travel list Retreat opens "
            "on the world map.");
    bool through_walls = cheat_option_get(kOptionWalkThroughWalls, 0) != 0;
    if (setting_checkbox("Walk through walls", blocked ? &off : &through_walls))
        game_option_set(kOptionWalkThroughWalls, through_walls ? 1 : 0);
    caption("Walk through walls, cliffs and people on field maps. Save first: "
            "you can get stuck or skip story events.");
    if (g_cheats_page_draw) g_cheats_page_draw();
    if (blocked) ImGui::EndDisabled();
}

void draw_fps_overlay(const ConfigUiState* st) {
    if (!st || !st->show_fps) return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 8.0f,
                                   viewport->WorkPos.y + 8.0f),
                            ImGuiCond_Always);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowBgAlpha(0.70f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##FpsOverlay", nullptr, kFlags)) {
        ImGui::TextColored(kGold, "%.0f FPS", st->fps);
        ImGui::SameLine();
        ImGui::TextColored(kParchment, ui_text("%.0f%% speed"),
                           st->emulation_speed_percent);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// Stays up while the battery save cannot be stored on the PC (runtime.h
// save_write_failing); the runtime keeps retrying and clears it on success.
void draw_save_warning() {
    if (!save_write_failing()) return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + 8.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##SaveWarning", nullptr, kFlags)) {
        ImGui::TextColored(kGold, "%s", ui_text("Progress could not be saved to the PC."));
        ImGui::TextColored(kParchment, "%s",
                           ui_text("Check free disk space. Retrying..."));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void draw_debug_overlay(const ConfigUiState* st) {
    if (!st || !st->debug_overlay || g_visible) return;
    const DebugOverlayState& d = st->debug_overlay_state;
    const bool any_test = d.self_heal_ram || d.cost_probe ||
        d.present_cadence || d.additional_debug_logging;
    const bool any_audio = d.audio_status_available ||
        d.turbo_audio_muted || d.turbo_audio_uncapped;

    // Keep this in the upper-right during gameplay. NoInputs makes it
    // informational only: mouse, keyboard, and controller focus stay in the
    // game. Size/position clamps keep tiny test windows fully covered.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float max_w = viewport->WorkSize.x > 16.0f
        ? viewport->WorkSize.x - 16.0f : viewport->WorkSize.x;
    const float max_h = viewport->WorkSize.y > 16.0f
        ? viewport->WorkSize.y - 16.0f : viewport->WorkSize.y;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 8.0f,
               viewport->WorkPos.y + 8.0f),
        ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                        ImVec2(max_w, max_h));
    ImGui::SetNextWindowBgAlpha(0.76f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##DebugOverlay", nullptr, kFlags)) {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        const float max_x = viewport->WorkPos.x + viewport->WorkSize.x - size.x;
        const float max_y = viewport->WorkPos.y + viewport->WorkSize.y - size.y;
        const float clamped_x = std::clamp(pos.x, viewport->WorkPos.x, max_x);
        const float clamped_y = std::clamp(pos.y, viewport->WorkPos.y, max_y);
        if (clamped_x != pos.x || clamped_y != pos.y)
            ImGui::SetWindowPos(ImVec2(clamped_x, clamped_y));
        if (any_test) {
            ImGui::TextDisabled("Test Variables");
            if (d.self_heal_ram) ImGui::TextUnformatted("Self-heal RAM: on");
            if (d.cost_probe) ImGui::TextUnformatted("Cost Probe: on");
            if (d.present_cadence) ImGui::TextUnformatted("Present Cadence: on");
            if (d.additional_debug_logging)
                ImGui::TextUnformatted("Additional Debug Logging: on");
        }
        if (any_audio) {
            if (any_test) ImGui::Spacing();
            ImGui::TextDisabled("Audio Variables");
            ImGui::TextUnformatted("Audio Engine: GBA");
            if (d.turbo_audio_muted)
                ImGui::TextUnformatted("Mute During Turbo: on");
            if (d.turbo_audio_uncapped)
                ImGui::TextUnformatted("Uncapped Turbo: on");
        }
        if (!any_test && !any_audio)
            ImGui::TextDisabled("None");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

}  // namespace

// Golden Sun look: blue windows, silver borders and crisp square controls.
// The game supplies the original bitmap font, window pieces and palette.
void apply_modern_style() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding    = 0.0f;
    style.ChildRounding     = 0.0f;
    style.FrameRounding     = 0.0f;
    style.PopupRounding     = 0.0f;
    style.ScrollbarRounding = 0.0f;
    style.GrabRounding      = 0.0f;
    style.TabRounding       = 0.0f;
    style.WindowBorderSize  = 2.0f;
    style.ChildBorderSize   = 1.0f;
    style.FrameBorderSize   = 2.0f;
    style.PopupBorderSize   = 2.0f;

    style.AntiAliasedLines = false;
    style.AntiAliasedLinesUseTex = false;
    style.AntiAliasedFill = false;

    style.WindowPadding     = ImVec2(24.0f, 20.0f);
    style.FramePadding      = ImVec2(12.0f, 9.0f);
    style.CellPadding       = ImVec2(6.0f, 5.0f);
    style.ItemSpacing       = ImVec2(9.0f, 7.0f);
    style.ItemInnerSpacing  = ImVec2(7.0f, 5.0f);
    style.IndentSpacing     = 18.0f;
    style.ScrollbarSize     = 14.0f;
    style.GrabMinSize       = 14.0f;
    style.SeparatorTextBorderSize = 2.0f;
    style.SelectableTextAlign = ImVec2(0.0f, 0.5f);

    // Matching fallback until the game publishes its own measured palette.
    apply_menu_colors(ImVec4(0.0f, 0.29f, 0.32f, 1.0f),
                      ImVec4(0.0f, 0.39f, 0.55f, 1.0f),
                      ImVec4(0.03f, 0.52f, 0.74f, 1.0f),
                      ImVec4(0.65f, 0.65f, 0.65f, 1.0f),
                      ImVec4(1, 1, 1, 1), ImVec4(0, 0, 0, 1));
}

bool config_ui_init(SDL_Window* window, SDL_Renderer* renderer,
                     bool use_opengl) {
    if (g_ready || !window || !renderer) return g_ready;
    g_fit_default_window = false;
    g_default_fit_height = 0;
    g_config_work_pos = ImVec2();
    g_config_work_size = ImVec2();
    g_config_resize_pending = false;
    g_config_move_pending = false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;   // we persist settings ourselves, not via imgui.ini
    // Keep the F1 menu usable without a mouse: the sidebar and controls are
    // ordinary ImGui navigation items, driven by keyboard and controller.
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable |
                      ImGuiConfigFlags_NavEnableKeyboard |
                      ImGuiConfigFlags_NavEnableGamepad;
    // Otherwise a press beside a slider (on its label or the window's empty
    // space) drags the whole menu away from the mouse. Windows move by their
    // title bar only.
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigWindowsResizeFromEdges = true;
#if !defined(__ANDROID__)  // a phone has one window
    if (use_opengl) {
        // Real multi-viewport: torn-off panels become their own OS windows,
        // each an SDL window + GL context ImGui creates/destroys itself via
        // the platform backend below.
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    }
#endif
    ImGui::StyleColorsDark();
    apply_modern_style();
    // Phones size the menu per frame from the font in use (fit_phone_menu).
    g_phone_base_style = ImGui::GetStyle();
    bool backend_ok;
    if (use_opengl) {
        backend_ok = ImGui_ImplSDL2_InitForOpenGL(window,
                                                   SDL_GL_GetCurrentContext());
        if (backend_ok) backend_ok = ImGui_ImplOpenGL3_Init(gl_imgui_glsl_version());
    } else {
        backend_ok = ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
        if (backend_ok) backend_ok = ImGui_ImplSDLRenderer2_Init(renderer);
    }
    if (!backend_ok) {
        ImGui::DestroyContext();
        return false;
    }
#ifdef __ANDROID__
    // Android TV reports both the remote and a controller as gamepads; the
    // menus listen to all of them, as the launcher's do.
    if (SDL_IsAndroidTV()) ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);
#endif
    g_renderer = renderer;
    g_use_opengl = use_opengl;
    g_window = window;
    // SHUTDOWN-FREEZE-01: the context ImGui_ImplSDL2_InitForOpenGL() was
    // wired to is the MAIN window's; capture it now, while it is current, so
    // shutdown can restore it.
    g_gl_context = use_opengl ? SDL_GL_GetCurrentContext() : nullptr;
    g_config_window_recover = true;
    g_ready = true;
    return true;
}

void config_ui_shutdown() {
    if (!g_ready) return;
    if (g_use_opengl) {
        // A torn-off viewport's GL context may be current (ImGui switches
        // contexts per viewport). Restore the MAIN context first so
        // ImGui_ImplOpenGL3_Shutdown() deletes its GL objects against the
        // context that owns them, and DestroyPlatformWindows() below tears
        // down the detached viewports while the main context still exists.
        if (g_window && g_gl_context) {
            SDL_GL_MakeCurrent(g_window, g_gl_context);
        }
        clear_edition_badge();
        destroy_menu_texture();
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            ImGui::DestroyPlatformWindows();
        }
        ImGui_ImplOpenGL3_Shutdown();
    } else {
        clear_edition_badge();
        destroy_menu_texture();
        ImGui_ImplSDLRenderer2_Shutdown();
    }
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    g_renderer = nullptr;
    g_window = nullptr;
    g_gl_context = nullptr;
    g_use_opengl = false;
    g_config_window_recover = false;
    g_ready = false;
}

void config_ui_set_edition_badge(const char* bitmap_path, const char* caption,
                                 const char* flourish) {
    if (!g_ready) return;
    clear_edition_badge();
    if (!bitmap_path || !caption || !*caption) return;
    SDL_Surface* bitmap = SDL_LoadBMP(bitmap_path);
    if (!bitmap) return;
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(bitmap, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(bitmap);
    if (!rgba) return;
    if (g_use_opengl) {
        GLint old_texture = 0, old_alignment = 0, old_row_length = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &old_alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &old_row_length);
        glGenTextures(1, &g_badge_gl_texture);
        glBindTexture(GL_TEXTURE_2D, g_badge_gl_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, rgba->w, rgba->h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba->pixels);
        glPixelStorei(GL_UNPACK_ALIGNMENT, old_alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, old_row_length);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_texture));
    } else {
        g_badge_sdl_texture = SDL_CreateTextureFromSurface(g_renderer, rgba);
        if (g_badge_sdl_texture)
            SDL_SetTextureBlendMode(g_badge_sdl_texture, SDL_BLENDMODE_BLEND);
    }
    // Half the supplied bitmap's native size keeps the footer compact.
    g_badge_size = ImVec2(rgba->w / 2.0f, rgba->h / 2.0f);
    SDL_FreeSurface(rgba);
    if (!g_badge_gl_texture && !g_badge_sdl_texture) return;
    std::snprintf(g_badge_caption, sizeof(g_badge_caption), "%s", caption);
    std::snprintf(g_badge_flourish, sizeof(g_badge_flourish), "%s",
                  flourish ? flourish : "");
}

bool config_ui_visible() { return g_ready && g_visible; }

bool config_ui_text_input_active() {
    if (!g_ready || !ImGui::GetCurrentContext()) return false;
    // WantTextInput is updated on NewFrame; inspect the active editor too
    // so a shortcut cannot steal the first character after a mouse click.
    return ImGui::GetIO().WantTextInput ||
        ImGui::GetInputTextState(ImGui::GetActiveID()) != nullptr;
}

void config_ui_draw_menu_frame(float x, float y, float width, float height) {
    draw_menu_frame(ImVec2(x, y), ImVec2(width, height));
}

bool config_ui_slider_int(const char* label, int* value, int lo, int hi, const char* format) {
    return slider_int(label, value, lo, hi, format).changed;
}

void config_ui_set_visible(bool on) {
    if (!g_ready) return;
    if (on && !g_visible) g_config_window_recover = true;
    g_visible = on;
    if (!on) { g_capture = Capture::None; g_pending_bind = {}; g_savestate_question = {}; }
}

void config_ui_toggle() { config_ui_set_visible(!g_visible); }

bool config_ui_handle_event(const SDL_Event* e, bool quit_modal) {
    if (!g_ready || !e) return false;

    // A live capture outranks everything: the very next key or pad press is
    // the binding and must not reach ImGui (which would treat it as UI input)
    // or the guest (which would treat it as gameplay).
    if (!quit_modal && g_visible && g_capture != Capture::None) {
        if (e->type == SDL_KEYDOWN && e->key.repeat == 0) return true;
        if (e->type == SDL_CONTROLLERBUTTONDOWN) return true;
    }

    if (!quit_modal && g_visible && g_capture == Capture::None &&
        !config_ui_text_input_active() &&
        ((e->type == SDL_CONTROLLERBUTTONDOWN &&
          e->cbutton.button == SDL_CONTROLLER_BUTTON_B)
#if defined(__ANDROID__)
         || (e->type == SDL_KEYDOWN && e->key.repeat == 0 &&
             e->key.keysym.sym == SDLK_AC_BACK)
#endif
        ) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        config_ui_set_visible(false);
        return true;
    }

    // SDL_Renderer rewrites the game window's mouse motion into its logical
    // coordinates whenever a logical size is set (the 240x160 view sets one).
    // ImGui reads the real desktop position while no button is held, but only
    // these events during a drag. A dragged slider would then see the pointer
    // jump by the window scale. So give ImGui the same real position it reads
    // between drags.
    SDL_Event event = *e;
    touch_ui::normalize_android_nav_key(event);
    if (event.type == SDL_MOUSEMOTION && g_window &&
        event.motion.windowID == SDL_GetWindowID(g_window)) {
        int global_x = 0, global_y = 0, window_x = 0, window_y = 0;
        SDL_GetGlobalMouseState(&global_x, &global_y);
        SDL_GetWindowPosition(g_window, &window_x, &window_y);
        event.motion.x = global_x - window_x;
        event.motion.y = global_y - window_y;
    }
    ImGui_ImplSDL2_ProcessEvent(&event);

    if (!g_visible) {
        // The F1 menu itself is closed, but game-owned extra content (e.g. a
        // function-call tracer window) may still want the keyboard -- see
        // g_config_ui_extra_wants_keyboard (host_config_ui.h). ImGui already
        // has the event via ProcessEvent above; consume it here too so the
        // host doesn't ALSO feed it to guest keyinput or a hotkey.
        if (!config_ui_text_input_active() &&
            (!g_config_ui_extra_wants_keyboard || !g_config_ui_extra_wants_keyboard()))
            return false;
        switch (e->type) {
            case SDL_KEYDOWN: case SDL_KEYUP: case SDL_TEXTINPUT:
                return true;
            default:
                return false;
        }
    }

    // While visible the menu owns the mouse and keyboard. Window/quit events
    // still belong to the host.
    const ImGuiIO& io = ImGui::GetIO();
    switch (e->type) {
        case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL:
            return io.WantCaptureMouse;
        case SDL_KEYDOWN: case SDL_KEYUP: case SDL_TEXTINPUT:
            return true;
        default:
            return false;
    }
}

// Consume a raw key/pad press into whichever bind box is armed. Called by
// host_window before it does anything else with the event.
bool config_ui_capture_key(ConfigUiState* st, int scancode, int keycode,
                           unsigned mods) {
    if (!g_visible || g_capture == Capture::None) return false;
    if (keycode == SDLK_ESCAPE) { g_capture = Capture::None; return true; }
    if (g_capture == Capture::Key && g_capture_index >= 0) {
        request_bind(st, Capture::Key, g_capture_index, 0, scancode, 0);
    } else if (g_capture == Capture::Hotkey && g_capture_index >= 0) {
        // F2..F10 are the save-state slots; the game handles them before any
        // shortcut, so a shortcut there would never fire. Stay armed.
        if (keycode >= SDLK_F2 && keycode <= SDLK_F10) return true;
        request_bind(st, Capture::Hotkey, g_capture_index, 0, keycode,
                     mods & (KMOD_CTRL | KMOD_ALT | KMOD_SHIFT));
    } else {
        return false;   // a pad box is armed; a key does not satisfy it
    }
    g_capture = Capture::None;
    return true;
}

bool config_ui_capture_pad(ConfigUiState* st, int button) {
    if (!g_visible || g_capture_index < 0) return false;
    // Still the press that armed the box: swallowed, nothing bound.
    if (g_capture_wait_release &&
        (g_capture == Capture::Pad || g_capture == Capture::HotkeyPad)) return true;
    if (pad_is_stick(button) && !st->stick_bindings_available) return false;
    // L2/R2's synthetic ids are hotkey-only, not gameplay binds: a trigger
    // pull while a Controls-page pad box is armed is not consumed. Stick
    // directions (also synthetic ids) are accepted for both.
    const bool is_trigger = (button == kPadTriggerLeft || button == kPadTriggerRight);
    // A button already used elsewhere asks first (draw_bind_conflict):
    // sharing can be intended (Fast Forward hold and toggle on one button).
    if (g_capture == Capture::Pad) {
        if (is_trigger) return false;
        request_bind(st, Capture::Pad, g_capture_index, g_capture_pad_slot, button, 0);
    } else if (g_capture == Capture::HotkeyPad) {
        request_bind(st, Capture::HotkeyPad, g_capture_index, 0, button, 0);
    } else {
        return false;
    }
    g_capture = Capture::None;
    return true;
}

// The phone's menu (touch_ui.h). It fills the screen: first a grid of big
// page tiles, then the chosen page full screen with Back and Resume. The
// pages are the PC menu's own (same settings, same saving). Controls and
// Hotkeys show only their controller columns: a phone has no keyboard.
int g_phone_page = -1;  // -1: the home grid

// Phone (touch_ui.h): the menu's font enlarged by a whole number of its art
// pixels so it stays sharp, and 48 dp rows. Sized from the font actually in
// use, which the game's menu art replaces after start-up. Sizes come from the
// unscaled style each time; colours are kept as they are.
void fit_phone_menu() {
    if (!touch_ui::kEnabled) return;
    // The menu art's 8 px letters (FontSize) draw at Scale 2. The text is
    // a bit smaller than 16 dp so more fits: 12 dp, rounded to a whole number
    // of art pixels so the letters stay sharp. On a 360 dpi phone that is
    // 24 px, three times the art.
    constexpr float kMenuTextDp = 12.0f;
    const ImFont* font = ImGui::GetFont();
    const float px = font ? font->FontSize * font->Scale : 0.0f;
    if (px <= 0.0f || px == g_phone_font_px) return;
    g_phone_font_px = px;
    const float art = font->FontSize;
    const float multiple = std::max(1.0f,
        std::round(kMenuTextDp * touch_ui::density(g_window) / art));
    const float s = multiple * art / px;
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiStyle sized = g_phone_base_style;
    std::copy(std::begin(style.Colors), std::end(style.Colors), std::begin(sized.Colors));
    style = sized;
    ImGui::GetIO().FontGlobalScale = s;
    touch_ui::apply_style(g_window, s, px * s);
}

enum ConfigPage : int {
    kPageSaveCapture = -3,
    kPageQuit = -2,
    kPageHome = -1,
    kPageVideo = 0,
    kPageAudio = 1,
    kPageControls = 2,
    kPageHotkeys = 3,
    kPageSpeed = 4,
    kPageGame = 5,
    kPageCheats = 6,
    kPageHelp = 7,
    kPageMusic = 8,
    kPageTrackers = 9,
    kPageSavestates = 10,
};

struct ConfigPageInfo {
    const char* name;
    ConfigPage id;
    const char* help;
};

constexpr ConfigPageInfo kDesktopPages[] = {
    {"Video",    kPageVideo,    "Choose a setting for help."},
    {"Audio",    kPageAudio,    "Adjust volume and choose original or recorded music."},
    {"Music",    kPageMusic,    "Adjust game-specific music settings."},
    {"Controls", kPageControls, "Select a binding, then press a key or controller button. Esc cancels; x clears a binding."},
    {"Hotkeys",  kPageHotkeys,  "Assign shortcuts for actions while playing. Select a box to change its binding."},
    {"Speed",    kPageSpeed,    "Set the fast-forward speed. Hold or Toggle bindings are on the Hotkeys tab."},
    {"Savestates", kPageSavestates, "Save or load the game at any moment. F2 to F10 load slots 1 to 9; with Shift they save."},
    {"Game",     kPageGame,     "Adjust game options. Changes take effect as you play."},
    {"Cheats",   kPageCheats,   "Change battle cheats and rewards. Normal reward rates are 1x."},
    {"Help",     kPageHelp,     "Turn on crash logging only when investigating a crash or freeze."},
};

const char* config_page_help(int page_id) {
    for (const ConfigPageInfo& p : kDesktopPages)
        if (p.id == page_id) return p.help;
    return kDesktopPages[0].help;
}

void draw_settings_page(ConfigUiState* st, int page_id) {
    switch (page_id) {
        case kPageVideo:
            draw_video_page(st);
            if (g_video_section == 2) draw_enhancements_page(st);
            break;
        case kPageAudio:    draw_audio_page(st); break;
        case kPageControls: draw_controls_page(st); break;
        case kPageHotkeys:  draw_hotkeys_page(st); break;
        case kPageSpeed:    draw_turbo_page(st); break;
        case kPageSavestates: draw_savestates_page(st); break;
        case kPageGame:     draw_game_page(); break;
        case kPageCheats:   draw_cheats_page(st); break;
        case kPageMusic:    if (g_music_page_draw) g_music_page_draw(); break;
        case kPageTrackers: if (g_trackers_page_draw) g_trackers_page_draw(); break;
        default:            draw_troubleshooting_page(st); break;
    }
}

void draw_phone_menu(ConfigUiState* st) {
    struct Tile { const char* name; int id; };  // id: ConfigPage
    Tile tiles[std::size(kDesktopPages) + 3];  // Trackers, Save capture, Quit Game
    int count = 0;
    // First, so a glance at the trackers is the menu button and one tap.
    if (g_trackers_page_draw) tiles[count++] = {"Trackers", kPageTrackers};
    for (const ConfigPageInfo& p : kDesktopPages) {
        if (p.id == kPageMusic && !g_music_page_draw) continue;
        tiles[count++] = {p.name, p.id};
    }
    tiles[count++] = {"Save capture", kPageSaveCapture};  // what F12 saves on a computer
    tiles[count++] = {"Quit Game", kPageQuit};

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::SetNextWindowViewport(viewport->ID);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;
    bool resume = false;
    if (ImGui::Begin("###PhoneMenu", nullptr, flags)) {
        draw_menu_frame(ImGui::GetWindowPos(), ImGui::GetWindowSize());
        const ImGuiStyle& style = ImGui::GetStyle();
        if (st->controller_prompt) {
            // On the first controller connection, ask whether to hide
            // the on-screen buttons.
            ImGui::TextColored(kGold, "%s", ui_text("Controller connected"));
            ImGui::Spacing();
            ImGui::TextWrapped("%s", ui_text("Hide the on-screen buttons? You can show them again in Controls."));
            ImGui::Spacing();
            ImGui::Spacing();
            const float gap = style.ItemSpacing.x * 2;
            const float w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            const float h = touch_ui::min_target(g_window) * 1.5f;
            bool answered = false;
            if (native_button("Hide on-screen buttons", ImVec2(w, h))) {
                st->touch_buttons = false;
                st->video_changed = true;
                answered = true;
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine(0, gap);
            if (native_button("Keep them", ImVec2(w, h))) answered = true;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) answered = true;
            if (answered) {
                st->controller_prompt = false;
                resume = true;
            }
            ImGui::End();
            if (resume) {
                g_phone_page = -1;
                config_ui_set_visible(false);
            }
            return;
        }
        // The header: Back on a page, the title, Resume on the right.
        const char* title = "Settings";
        for (int i = 0; i < count; ++i)
            if (g_phone_page >= 0 && tiles[i].id == g_phone_page) title = tiles[i].name;
        if (g_phone_page >= 0) {
            if (native_button("< Back")) g_phone_page = -1;
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGold, "%s", ui_text(title));
        const float resume_w = ImGui::CalcTextSize(ui_text("Resume")).x + style.FramePadding.x * 2;
        ImGui::SameLine(ImGui::GetContentRegionMax().x - resume_w);
        if (native_button("Resume")) resume = true;
        ImGui::Spacing();

        if (g_phone_page < 0) {
            // Home: up to four tiles a row, as large as the screen allows.
            constexpr int kColumns = 4;
            const int rows = (count + kColumns - 1) / kColumns;
            const ImVec2 avail = ImGui::GetContentRegionAvail();
            const float gap = style.ItemSpacing.x * 2;
            const float tile_w = (avail.x - gap * (kColumns - 1)) / kColumns;
            const float tile_h = std::max(touch_ui::min_target(g_window),
                std::min(tile_w * 0.6f, (avail.y - gap * (rows - 1)) / rows));
            for (int i = 0; i < count; ++i) {
                if (i % kColumns) ImGui::SameLine(0, gap);
                else if (i) ImGui::Dummy(ImVec2(0, gap - style.ItemSpacing.y));
                ImGui::PushID(i);
                if (native_button(tiles[i].name, ImVec2(tile_w, tile_h))) {
                    if (tiles[i].id == -2) {
                        st->request_quit = true;
                    } else if (tiles[i].id == -3) {
                        // Back to the game; the next presented frame saves
                        // the last two seconds as F12 does.
                        frame_history_request_capture();
                        resume = true;
                    } else {
                        g_phone_page = tiles[i].id;
                        // Trackers is the phone's own: no PC tab.
                        if (tiles[i].id != kPageTrackers) g_selected_page = tiles[i].id;
                        ImGui::SetNextWindowScroll(ImVec2(0, 0));
                    }
                }
                ImGui::PopID();
            }
        } else {
            // One page, scrolled with the finger (touch_ui::drag_scroll).
            ImGui::BeginChild("PhonePage", ImVec2(0, 0), ImGuiChildFlags_NavFlattened);
            draw_settings_page(st, g_phone_page);
            ImGui::EndChild();
        }
        // Back (the phone's back gesture arrives as Escape): a page goes
        // home, home resumes the game.
        if (st->quit_confirmation != ConfigUiState::QuitConfirmation::Open &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
            !config_ui_text_input_active() &&
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            if (g_phone_page >= 0) g_phone_page = -1;
            else resume = true;
        }
    }
    ImGui::End();
    if (resume) {
        g_phone_page = -1;
        config_ui_set_visible(false);
    }
}

void config_ui_draw(ConfigUiState* st) {
    if (!g_ready || !st) return;
    // Escape backs out of a popup before closing the whole settings window.
    const bool popup_was_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    // Remember focus before NewFrame/InputText handles Escape and releases it.
    const bool text_input_was_active = config_ui_text_input_active();

    {
        std::lock_guard<std::mutex> lock(g_menu_art_mutex);
        if (g_open_cheats_requested) {
            g_selected_page = kPageCheats;
            g_scroll_to_selected_tab = true;
            config_ui_set_visible(true);
            g_open_cheats_requested = false;
        }
    }
    if (g_use_opengl) {
        ImGui_ImplOpenGL3_NewFrame();
    } else {
        ImGui_ImplSDLRenderer2_NewFrame();
    }
    // Initialize backend device objects before installing the bitmap atlas;
    // first-frame font creation would otherwise replace its nearest filtering.
    apply_pending_menu_art();
    // ImGui reads the controller every frame, menu open or not. Holding its
    // menu button (X, the west face button) opens its own window switcher:
    // an empty F1-style box during play when X is bound to Auto-repeat A.
    // So controller navigation is enabled only while the menu is open.
    {
        ImGuiIO& io = ImGui::GetIO();
        if (g_visible) io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        else           io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    }
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    if (g_capture_wait_release && !gamepad_button_held()) g_capture_wait_release = false;
    touch_ui::drag_scroll(g_window);
    fit_phone_menu();
#if defined(__ANDROID__)
    {
        // Phone check: what sizes the menu (logged once per session).
        static bool logged = false;
        if (!logged) {
            logged = true;
            const ImGuiIO& io = ImGui::GetIO();
            float ddpi = 0, hdpi = 0, vdpi = 0;
            SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(g_window), &ddpi, &hdpi, &vdpi);
            int ww = 0, wh = 0;
            SDL_GetWindowSize(g_window, &ww, &wh);
            std::fprintf(stderr, "[touch-ui] display=%.0fx%.0f fb_scale=%.2f window=%dx%d "
                "dpi=%.0f/%.0f/%.0f font_scale=%.2f font=%.1f\n", io.DisplaySize.x,
                io.DisplaySize.y, io.DisplayFramebufferScale.x, ww, wh, ddpi, hdpi,
                vdpi, io.FontGlobalScale, ImGui::GetFontSize());
        }
    }
#endif

    if (g_visible && touch_ui::kEnabled) {
        draw_phone_menu(st);
    } else if (g_visible) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const bool viewport_changed = g_config_work_size.x != viewport->WorkSize.x ||
            g_config_work_size.y != viewport->WorkSize.y ||
            g_config_work_pos.x != viewport->WorkPos.x ||
            g_config_work_pos.y != viewport->WorkPos.y;
        g_config_work_pos = viewport->WorkPos;
        g_config_work_size = viewport->WorkSize;
        const ImGuiStyle& style = ImGui::GetStyle();
        const float margin = style.WindowPadding.x;
        float preferred_w = margin * 2;
        for (const ConfigPageInfo& p : kDesktopPages)
            preferred_w += ImGui::CalcTextSize(ui_text(p.name)).x + style.FramePadding.x * 2 +
                style.ItemSpacing.x;
        preferred_w = std::max(preferred_w, display_group_min_width() * 2 +
            margin * 6 + style.FramePadding.x * 2 + style.ScrollbarSize);
        const float preferred_h = ImGui::GetFrameHeightWithSpacing() * 15 +
            ImGui::GetTextLineHeightWithSpacing() * 5 + style.WindowPadding.y * 2;
        const ImVec2 minimum(
            ImGui::CalcTextSize((std::string(ui_text("Restore defaults")) + "   " +
                                 ui_text("Quit Game")).c_str()).x + margin * 2,
            ImGui::GetFrameHeightWithSpacing() * 5 + style.WindowPadding.y * 2);
        const bool saved_layout = st->menu_width > 0 && st->menu_height > 0;
        const ImVec2 size(
            std::clamp(saved_layout ? float(st->menu_width) : preferred_w,
                std::min(minimum.x, viewport->WorkSize.x), viewport->WorkSize.x),
            std::clamp(saved_layout ? float(st->menu_height) : preferred_h,
                std::min(minimum.y, viewport->WorkSize.y), viewport->WorkSize.y));
        if (!ImGui::FindWindowByName("Settings###Configuration"))
            g_fit_default_window = !saved_layout;
        ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(
            viewport->WorkPos.x + (saved_layout
                ? std::clamp(float(st->menu_x), 0.0f, viewport->WorkSize.x - size.x)
                : (viewport->WorkSize.x - size.x) * 0.5f),
            viewport->WorkPos.y + (saved_layout
                ? std::clamp(float(st->menu_y), 0.0f, viewport->WorkSize.y - size.y)
                : (viewport->WorkSize.y - size.y) * 0.5f)),
            ImGuiCond_FirstUseEver);
        // Fit the preferred geometry again when space changes, in either
        // direction. A temporary fit must never become the saved preference.
        if (ImGuiWindow* previous = ImGui::FindWindowByName("Settings###Configuration")) {
            const bool recover = viewport_changed || g_config_window_recover;
            const ImVec2 fitted = recover ? size : previous->Size;
            if (fitted.x != previous->Size.x || fitted.y != previous->Size.y)
                ImGui::SetNextWindowSize(fitted);
            const ImVec2 preferred_pos = saved_layout
                ? ImVec2(viewport->WorkPos.x + st->menu_x, viewport->WorkPos.y + st->menu_y)
                : ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - fitted.x) * 0.5f,
                         viewport->WorkPos.y + (viewport->WorkSize.y - fitted.y) * 0.5f);
            const ImVec2 source_pos = recover ? preferred_pos : previous->Pos;
            const ImVec2 pos(
                std::clamp(source_pos.x, viewport->WorkPos.x,
                    viewport->WorkPos.x + viewport->WorkSize.x - fitted.x),
                std::clamp(source_pos.y, viewport->WorkPos.y,
                    viewport->WorkPos.y + viewport->WorkSize.y - fitted.y));
            if (recover || pos.x != previous->Pos.x || pos.y != previous->Pos.y)
                ImGui::SetNextWindowPos(pos);
        }
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(std::min(minimum.x, viewport->WorkSize.x),
                   std::min(minimum.y, viewport->WorkSize.y)), viewport->WorkSize);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) g_fit_default_window = false;
        if (g_fit_default_window && g_default_fit_height > 0) {
            const float height = std::clamp(g_default_fit_height,
                std::min(minimum.y, viewport->WorkSize.y), viewport->WorkSize.y);
            ImGui::SetNextWindowSize(ImVec2(size.x, height));
            ImGui::SetNextWindowPos(ImVec2(
                viewport->WorkPos.x + (viewport->WorkSize.x - size.x) * 0.5f,
                viewport->WorkPos.y + (viewport->WorkSize.y - height) * 0.5f));
        }
        ImGui::SetNextWindowViewport(viewport->ID);
        bool window_open = true;
        if (ImGui::Begin(ui_text("Settings###Configuration"), &window_open,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoDocking)) {
            g_config_window_recover = false;
            ImGuiWindow* root = ImGui::GetCurrentWindow();
            const ImGuiID active = GImGui->ActiveId;
            for (int corner = 0; corner < 4; ++corner)
                g_config_resize_pending |= active == ImGui::GetWindowResizeCornerID(root, corner);
            for (int border = 0; border < 4; ++border)
                g_config_resize_pending |= active == ImGui::GetWindowResizeBorderID(root, ImGuiDir(border));
            g_config_move_pending |= GImGui->MovingWindow == root;
            draw_menu_frame(ImGui::GetWindowPos(), ImGui::GetWindowSize());
            const ImVec2 title_pos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##SettingsDrag",
                ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()));
            if (ImGui::IsItemActivated())
                ImGui::StartMouseMovingWindow(ImGui::GetCurrentWindow());
            ImGui::SetCursorScreenPos(title_pos);
            ImGui::TextColored(kGold, "%s", ui_text("Settings"));
            const char* saved_hint = ui_text("Changes saved automatically");
            const float saved_w = ImGui::CalcTextSize(saved_hint).x;
            if (ImGui::GetContentRegionAvail().x > saved_w + ImGui::GetStyle().ItemSpacing.x) {
                ImGui::SameLine();
                ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - saved_w);
                ImGui::TextDisabled("%s", saved_hint);
            }
            ImGui::Spacing();

            // Horizontal tab strip and one scrollable page. Music is optional.
            ConfigPageInfo pages[std::size(kDesktopPages)];
            int page_count = 0;
            for (const ConfigPageInfo& p : kDesktopPages)
                if (p.id != kPageMusic || g_music_page_draw)
                    pages[page_count++] = p;
            if (g_selected_page == kPageMusic && !g_music_page_draw) g_selected_page = kPageAudio;
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                g_capture == Capture::None && !text_input_was_active) {
                const bool left = ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) ||
                    ImGui::IsKeyPressed(ImGuiKey_PageUp, false);
                const bool right = ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ||
                    ImGui::IsKeyPressed(ImGuiKey_PageDown, false);
                if (left || right) {
                    int current = 0;
                    while (current + 1 < page_count &&
                           pages[current].id != g_selected_page) ++current;
                    current = (current + (right ? 1 : page_count - 1)) % page_count;
                    g_selected_page = pages[current].id;
                    g_scroll_to_selected_tab = true;
                }
            }
            const char* tab_names[std::size(kDesktopPages)];
            int active_tab = 0;
            for (int i = 0; i < page_count; ++i) {
                tab_names[i] = pages[i].name;
                if (pages[i].id == g_selected_page) active_tab = i;
            }
            tab_strip("ConfigTabs", tab_names, page_count, active_tab,
                      g_scroll_to_selected_tab);
            g_selected_page = pages[active_tab].id;
            g_scroll_to_selected_tab = false;
            const bool page_changed = g_help_page != g_selected_page;
            if (page_changed) {
                g_context_help = config_page_help(g_selected_page);
                g_help_page = g_selected_page;
            }
            ImGui::Spacing();

            const bool have_badge = g_badge_caption[0] != '\0';
            const float badge_h = have_badge
                ? std::max(g_badge_size.y, ImGui::GetTextLineHeightWithSpacing() * 2)
                  + ImGui::GetStyle().ItemSpacing.y : 0.0f;
            // A short help footer yields to settings on short windows. Longer
            // explanations remain available by scrolling or tooltip.
            // Budget the Display settings and headings, contextual help
            // and the footer at the current font size, rather than a pixel cutoff.
            const bool compact = ImGui::GetContentRegionAvail().y <
                ImGui::GetFrameHeightWithSpacing() * 7 +
                ImGui::GetTextLineHeightWithSpacing() * 3 +
                ImGui::GetTextLineHeight() + style.FramePadding.y * 2;
            float help_h = ImGui::GetTextLineHeight() + style.FramePadding.y * 2;
            const float footer_h = ImGui::GetFrameHeight() + badge_h +
                style.ItemSpacing.y * 3 + style.SeparatorTextBorderSize;
            const bool show_help = ImGui::GetContentRegionAvail().y >=
                footer_h + help_h + ImGui::GetFrameHeightWithSpacing() * 3;
            if (!show_help) help_h = 0;
            g_help_panel_visible = show_help;
            const float content_h = std::max(ImGui::GetFrameHeight(),
                ImGui::GetContentRegionAvail().y - footer_h - help_h);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                ImVec2(style.ItemSpacing.x, compact ? style.ItemSpacing.y : ImGui::GetTextLineHeight()));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                ImVec2(style.FramePadding.x, style.FramePadding.y));
            ImGui::BeginChild("ConfigContent", ImVec2(0.0f, content_h),
                              ImGuiChildFlags_NavFlattened,
                              ImGuiWindowFlags_AlwaysUseWindowPadding);
            if (page_changed)
                ImGui::SetScrollY(0);
            draw_settings_page(st, g_selected_page);
            const ImGuiWindow* content_window = ImGui::GetCurrentWindow();
            const float content_needed = content_window->DC.CursorMaxPos.y -
                content_window->Pos.y + content_window->Scroll.y + content_window->WindowPadding.y;
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            ImGui::Separator();
            if (show_help) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
                ImGui::BeginChild("SettingHelp", ImVec2(0, help_h),
                                  ImGuiChildFlags_None,
                                  ImGuiWindowFlags_AlwaysUseWindowPadding);
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(ui_text(g_context_help ? g_context_help : "Choose a setting for help."));
                ImGui::PopTextWrapPos();
                if (ImGui::IsItemHovered() && g_context_help)
                    ImGui::SetTooltip("%s", ui_text(g_context_help));
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }
            const char* quit_label = "Quit Game";
            const float quit_w = ImGui::CalcTextSize(ui_text(quit_label)).x +
                                 ImGui::GetStyle().FramePadding.x * 2.0f;
            if (native_button("Back")) window_open = false;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", ui_text(kNavigationHelp));
            const char* footer_hint = ui_text("Esc/B: Back   Enter/A: Select");
            if (ImGui::GetContentRegionMax().x - ImGui::GetCursorPosX() >
                ImGui::CalcTextSize(footer_hint).x + quit_w + style.ItemSpacing.x * 2 +
                ImGui::CalcTextSize(ui_text("Back")).x + style.FramePadding.x * 2) {
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", footer_hint);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s", ui_text(kNavigationHelp));
            }
            ImGui::SameLine(ImGui::GetContentRegionMax().x - quit_w);
            if (native_button(quit_label)) st->request_quit = true;

            if (have_badge) {
                const float gap = ImGui::GetStyle().ItemSpacing.x;
                const float text_w = std::max(ImGui::CalcTextSize(g_badge_caption).x,
                                             ImGui::CalcTextSize(g_badge_flourish).x);
                const float badge_w = text_w + gap + g_badge_size.x;
                ImGui::SetCursorPosX(std::max(ImGui::GetStyle().WindowPadding.x,
                    ImGui::GetContentRegionMax().x - badge_w));
                ImGui::BeginGroup();
                ImGui::Dummy(ImVec2(0, std::max(0.0f,
                    (g_badge_size.y - ImGui::GetTextLineHeightWithSpacing() * 2) / 2)));
                ImGui::TextColored(kGold, "%s", g_badge_caption);
                ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.83f, 1.0f), "%s",
                                   g_badge_flourish);
                ImGui::EndGroup();
                ImGui::SameLine();
                const ImTextureID texture = g_use_opengl
                    ? static_cast<ImTextureID>(g_badge_gl_texture)
                    : static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(g_badge_sdl_texture));
                ImGui::Image(texture, g_badge_size);
            }

            // Measure the actual page and chrome for a compact first-run size.
            // Once fitted (or manually dragged/resized), geometry is user-owned.
            if (g_fit_default_window) {
                g_default_fit_height = std::ceil(
                    root->DC.CursorMaxPos.y - root->Pos.y + root->Scroll.y + root->WindowPadding.y -
                    content_h + content_needed);
                if (std::clamp(g_default_fit_height,
                        std::min(minimum.y, viewport->WorkSize.y), viewport->WorkSize.y) == root->Size.y)
                    g_fit_default_window = false;
            }
            // Only an explicit drag/resize replaces a saved preference. The
            // first default keeps its natural dimensions even when clipped.
            if (!g_fit_default_window && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const ImVec2 pos = ImGui::GetWindowPos(), extent = ImGui::GetWindowSize();
                const int x = saved_layout && !g_config_move_pending ? st->menu_x :
                    int(std::round(pos.x - viewport->WorkPos.x));
                const int y = saved_layout && !g_config_move_pending ? st->menu_y :
                    int(std::round(pos.y - viewport->WorkPos.y));
                const int width = g_config_resize_pending ? int(std::round(extent.x)) :
                    saved_layout ? st->menu_width : int(std::round(preferred_w));
                const int height = g_config_resize_pending ? int(std::round(extent.y)) :
                    saved_layout ? st->menu_height : int(std::round(
                        g_default_fit_height > 0 ? g_default_fit_height : preferred_h));
                if (st->menu_x != x || st->menu_y != y ||
                    st->menu_width != width || st->menu_height != height) {
                    st->menu_x = x; st->menu_y = y;
                    st->menu_width = width; st->menu_height = height;
                    st->menu_layout_changed = true;
                }
                g_config_resize_pending = false;
                g_config_move_pending = false;
            }

            // Esc closes the menu, unless it is cancelling a bind capture.
            if (st->quit_confirmation != ConfigUiState::QuitConfirmation::Open &&
                !popup_was_open && !text_input_was_active && g_capture == Capture::None &&
                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                window_open = false;
        }
        ImGui::End();
        if (!window_open) config_ui_set_visible(false);
    }

    draw_fps_overlay(st);
    draw_save_warning();

    // Unlike the F1 configuration window, this stays visible during normal
    // gameplay whenever the persisted Debug overlay switch is on.
    draw_debug_overlay(st);

    // Game-owned extra ImGui content (see host_config_ui.h). Drawn every
    // frame, independent of g_visible, same as the debug overlay above.
    if (g_config_ui_extra_draw) g_config_ui_extra_draw();
    draw_quit_confirmation(st);
    draw_bind_conflict(st);
    draw_savestate_question(st);
    // Phones: the on-screen buttons and the menu button, over everything.
    if (touch_controls_enabled()) {
        const ImGuiIO& io = ImGui::GetIO();
        touch_controls_draw_overlay(io.DisplaySize.x, io.DisplaySize.y, g_visible);
    }

    ImGui::Render();
    if (g_use_opengl) {
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        // Multi-viewport: render each torn-off panel into its own OS
        // window/GL context. Save the current context and restore it so the
        // caller's SDL_RenderPresent, right after this returns, targets the
        // main window again.
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            SDL_Window* backup_window = SDL_GL_GetCurrentWindow();
            SDL_GLContext backup_context = SDL_GL_GetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            SDL_GL_MakeCurrent(backup_window, backup_context);
        }
    } else {
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), g_renderer);
    }
}

}  // namespace gbarecomp

#else  // !GBARECOMP_HAVE_IMGUI: no-op stubs

namespace gbarecomp {
bool config_ui_init(SDL_Window*, SDL_Renderer*, bool) { return false; }
void config_ui_shutdown() {}
void config_ui_set_edition_badge(const char*, const char*, const char*) {}
bool config_ui_handle_event(const SDL_Event*, bool) { return false; }
bool config_ui_visible() { return false; }
bool config_ui_text_input_active() { return false; }
void config_ui_draw_menu_frame(float, float, float, float) {}
bool config_ui_slider_int(const char*, int*, int, int, const char*) { return false; }
void config_ui_toggle() {}
void config_ui_set_visible(bool) {}
bool config_ui_capture_key(ConfigUiState*, int, int, unsigned) { return false; }
bool config_ui_capture_pad(ConfigUiState*, int) { return false; }
void config_ui_draw(ConfigUiState*) {}
}  // namespace gbarecomp

#endif
