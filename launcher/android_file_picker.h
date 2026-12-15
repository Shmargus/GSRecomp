// In-app file browser for Android TV (and devices without ACTION_OPEN_DOCUMENT).
// Runs a self-contained modal loop on the launcher's existing SDL_Renderer and
// ImGui context, navigable with a TV remote (D-pad + OK/Back) or controller.
#pragma once

#ifdef __ANDROID__

#include <SDL.h>
#include <SDL_system.h>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_sdlrenderer2.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "android_host.h"
#include "touch_ui.h"

namespace gsr_collection::android_file_picker {

namespace fs = std::filesystem;

inline bool extension_matches(const fs::path& path, const std::vector<std::string>& extensions) {
    if (extensions.empty()) return true;
    std::string ext = path.extension().string();
    if (!ext.empty() && ext.front() == '.') ext.erase(ext.begin());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const std::string& wanted : extensions) {
        std::string low = wanted;
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == low) return true;
    }
    return false;
}

inline bool dir_readable(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) return false;
    auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
    (void)it;
    return !ec;
}

inline std::vector<std::pair<std::string, fs::path>> storage_shortcuts(const fs::path& initial) {
    std::vector<std::pair<std::string, fs::path>> out;
    auto add = [&](const std::string& label, const fs::path& path) {
        if (path.empty() || !dir_readable(path)) return;
        std::error_code ec;
        const fs::path canonical = fs::weakly_canonical(path, ec);
        const fs::path key = ec ? path : canonical;
        for (const auto& existing : out) {
            std::error_code ec2;
            const fs::path c2 = fs::weakly_canonical(existing.second, ec2);
            if ((ec2 ? existing.second : c2) == key) return;
        }
        out.emplace_back(label, path);
    };
    add(gsr_launcher::lt("ROMs"), initial);
    const fs::path shared = gsr_android::shared_root();
    if (!shared.empty()) {
        add(gsr_launcher::lt("Shared ROMs"), shared / "ROMs");
        add(gsr_launcher::lt("Shared"), shared);
    }
    add(gsr_launcher::lt("Download"), "/sdcard/Download");
    add(gsr_launcher::lt("Storage"), "/sdcard");
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/storage", fs::directory_options::skip_permission_denied, ec)) {
        const std::string name = entry.path().filename().string();
        if (name == "self" || name == "emulated") continue;
        if (dir_readable(entry.path())) add(name, entry.path());
    }
    return out;
}

inline fs::path pick(SDL_Window* window, const std::string& title,
                     const std::vector<std::string>& extensions,
                     const fs::path& initial_folder, const fs::path& copy_destination,
                     bool allow_system_picker) {
    SDL_Renderer* renderer = window ? SDL_GetRenderer(window) : nullptr;
    if (!renderer || !ImGui::GetCurrentContext()) {
        if (!allow_system_picker) return {};
        const std::string picked = gsr_android::pick_file(title, copy_destination);
        return picked.empty() ? fs::path{} : fs::path(picked);
    }

    auto shortcuts = storage_shortcuts(initial_folder);
    fs::path current = !shortcuts.empty() ? shortcuts.front().second : initial_folder;
    if (!dir_readable(current)) current = "/sdcard";

    std::vector<fs::path> dirs, files;
    auto reload = [&] {
        dirs.clear();
        files.clear();
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(current, fs::directory_options::skip_permission_denied, ec)) {
            std::error_code e2;
            if (entry.is_directory(e2) && !e2) dirs.push_back(entry.path());
            else if (entry.is_regular_file(e2) && !e2 && extension_matches(entry.path(), extensions))
                files.push_back(entry.path());
        }
        auto by_name = [](const fs::path& a, const fs::path& b) {
            return a.filename().string() < b.filename().string();
        };
        std::sort(dirs.begin(), dirs.end(), by_name);
        std::sort(files.begin(), files.end(), by_name);
    };
    reload();

    SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
    SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP);

    fs::path chosen;
    bool open = true;
    bool use_system_picker = false;
    while (open) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            gbarecomp::touch_ui::normalize_android_nav_key(event);
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                open = false;
                break;
            }
            if ((event.type == SDL_KEYDOWN && !event.key.repeat && event.key.keysym.sym == SDLK_ESCAPE) ||
                (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_B)) {
                open = false;
                break;
            }
        }
        if (!open) break;

        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        gbarecomp::touch_ui::drag_scroll(window);

        const ImGuiIO& io = ImGui::GetIO();
        const float w = io.DisplaySize.x, h = io.DisplaySize.y;
        const float margin = std::max(24.0f, gbarecomp::touch_ui::min_target(window) * 0.4f);

        ImGui::SetNextWindowPos({margin, margin}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({std::max(200.0f, w - 2 * margin), std::max(200.0f, h - 2 * margin)}, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, {0.04f, 0.09f, 0.10f, 0.99f});
        ImGui::PushStyleColor(ImGuiCol_Border, {0.70f, 0.53f, 0.20f, 0.85f});
        ImGui::PushStyleColor(ImGuiCol_Button, {0.24f, 0.22f, 0.12f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.40f, 0.32f, 0.14f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Header, {0.35f, 0.28f, 0.12f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, {0.45f, 0.36f, 0.16f, 1.0f});

        if (ImGui::Begin("##android_file_picker", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1.0f}, "%s", title.c_str());
            ImGui::TextDisabled("%s", current.string().c_str());
            ImGui::Separator();

            for (std::size_t i = 0; i < shortcuts.size(); ++i) {
                if (i > 0) ImGui::SameLine();
                if (ImGui::Button(shortcuts[i].first.c_str())) {
                    current = shortcuts[i].second;
                    reload();
                }
            }
            ImGui::Separator();

            const float footer_h = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2;
            // Keep the folder shortcuts, file rows and footer in one
            // navigation scope so a D-pad can move out of the list.
            ImGui::BeginChild("##picker_list", {0, -footer_h},
                              ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
            const float row_h = std::max(ImGui::GetTextLineHeightWithSpacing(),
                                         gbarecomp::touch_ui::min_target(window));
            if (current.has_parent_path() && current.parent_path() != current &&
                dir_readable(current.parent_path())) {
                if (ImGui::Selectable("[..] Parent folder", false, 0, {0, row_h})) {
                    current = current.parent_path();
                    reload();
                }
            }
            for (const fs::path& dir : dirs) {
                const std::string label = std::string(gsr_launcher::lt("[Folder] ")) + dir.filename().string();
                if (ImGui::Selectable(label.c_str(), false, 0, {0, row_h})) {
                    if (dir_readable(dir)) {
                        current = dir;
                        reload();
                        break;
                    }
                }
            }
            for (const fs::path& file : files) {
                const std::string label = file.filename().string();
                if (ImGui::Selectable(label.c_str(), false, 0, {0, row_h})) {
                    chosen = file;
                    open = false;
                    break;
                }
            }
            if (dirs.empty() && files.empty()) {
                ImGui::TextWrapped(gsr_launcher::lt("No matching files found here. Copy your files to \"%s\" (or pick another folder above)."),
                                   current.string().c_str());
            }
            ImGui::EndChild();

            ImGui::Separator();
            if (ImGui::Button(gsr_launcher::lt("Cancel"))) open = false;
            if (allow_system_picker) {
                ImGui::SameLine();
                if (ImGui::Button(gsr_launcher::lt("System file picker"))) {
                    use_system_picker = true;
                    open = false;
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", gsr_launcher::lt("D-pad / Stick to move, OK / A to open, Back / B to cancel"));
        }
        ImGui::End();
        ImGui::PopStyleColor(6);

        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 10, 22, 32, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    if (use_system_picker) {
        const std::string picked = gsr_android::pick_file(title, copy_destination);
        return picked.empty() ? fs::path{} : fs::path(picked);
    }
    return chosen;
}

}  // namespace gsr_collection::android_file_picker

#endif
