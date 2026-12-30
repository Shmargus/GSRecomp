// One collection launcher owns selection, preparation and both game sessions.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "launcher_png.h"
#include "launcher_text.h"
#include "launcher_font.h"
#include "../shared_game/japanese_font.h"
#include "launcher_font_fallback.h"
#include "collection_desktop_update.h"
#ifdef _WIN32
#include "windows_command_line.h"
#endif
#include "collection_storage.h"
#include "collection_settings.h"
#include "english_save_test.h"
#include "save_language_import.h"
#include "collection_session.h"
#include "collection_preferences.h"
#include "collection_view_settings.h"
#include "tracker_settings.h"
#include "music_mod_settings.h"
#include "launcher_common.h"
#include "launcher_test_policy.h"
#include "collection_build.h"
#include "collection_build_state.h"
#include "collection_rom.h"
#include "previous_version_import.h"
#include "launcher_build_progress.h"
#include "../engine/src/gba/sha1.h"
#include "../engine/src/runtime/game_options.h"
#include "../engine/src/runtime/cartridge_art.h"
#include "../engine/src/runtime/handover.h"
#include "../engine/src/runtime/seamless.h"
#include "../shared_game/custom_battle_option.h"
#include "../The Lost Age/src/tla_green_cape.h"
#include "../engine/src/runtime/soft_reset.h"
#ifdef __ANDROID__
#include "android_host.h"
#include "../engine/src/runtime/android_display.h"
#endif
#include "../engine/src/runtime/touch_ui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <dwmapi.h>
#include <SDL_syswm.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gsr_launcher {
// The build check hashes ~1 GB of generated code; Windows' hardware-assisted
// SHA-1 measured ~4x faster than reading through istreambuf into gba::sha1.
// Safe to call from several threads at once.
bool sha1_file(const fs::path& path, std::string* out) {
#ifdef _WIN32
    static const BCRYPT_ALG_HANDLE algorithm = [] {
        BCRYPT_ALG_HANDLE handle = nullptr;
        return BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA1_ALGORITHM, nullptr, 0) < 0 ? nullptr : handle;
    }();
    if (!algorithm) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::vector<UCHAR> buffer(1 << 20);
    for (DWORD read = 0; ok;) {
        if (!ReadFile(file, buffer.data(), DWORD(buffer.size()), &read, nullptr)) ok = false;
        else if (!read) break;
        else ok = BCryptHashData(hash, buffer.data(), read, 0) >= 0;
    }
    UCHAR digest[20];
    ok = ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    CloseHandle(file);
    if (!ok) return false;
    char hex[41];
    for (int i = 0; i < 20; ++i) std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    *out = hex;
    return true;
#else
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    std::vector<char> bytes(std::size_t(input.tellg()));
    input.seekg(0);
    if (!input.read(bytes.data(), std::streamsize(bytes.size()))) return false;
    *out = gba::sha1(bytes.data(), bytes.size()).hex();
    return true;
#endif
}
}

namespace {

enum class CapeDownload { Pending, Ready, Failed };

bool download_green_cape(const fs::path& cache) {
    namespace cape = tla_green_cape;
    namespace http = gsr_collection::update_detail;
    std::string reply;
#ifdef __ANDROID__
    const auto url = std::string("https://") + cape::kPatchHost + cape::kPatchPath;
    if (!gsr_android::download_bytes(url, cape::kPatchSize, http::kTimeoutMs, reply)) return false;
#else
    if (!http::request_get(cape::kPatchHost, cape::kPatchPath, "application/octet-stream", reply))
        return false;
#endif
    if (reply.size() != cape::kPatchSize) return false;
    const auto frames = cape::extract_frames({reply.begin(), reply.end()});
    return !frames.empty() && gba::replace_file(cache, frames.data(), frames.size(), nullptr);
}

#ifdef _WIN32
bool theme_title_bar(SDL_Window* window) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return false;
    const HWND handle = info.info.win.window;
    const BOOL dark = TRUE;
    const COLORREF caption = RGB(10, 23, 25), text = RGB(241, 194, 78), border = RGB(37, 53, 52);
    // Windows SDK DWMWINDOWATTRIBUTE values; older MinGW headers omit these.
    // Unsupported attributes simply retain the system's normal title bar.
    constexpr DWORD immersive_dark = 20, border_color = 34, caption_color = 35, text_color = 36;
    DwmSetWindowAttribute(handle, immersive_dark, &dark, sizeof(dark));
    const HRESULT caption_result = DwmSetWindowAttribute(handle, caption_color, &caption, sizeof(caption));
    const HRESULT text_result = DwmSetWindowAttribute(handle, text_color, &text, sizeof(text));
    DwmSetWindowAttribute(handle, border_color, &border, sizeof(border));
    return SUCCEEDED(caption_result) && SUCCEEDED(text_result);
}
#endif

fs::path executable_file() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return length && length < buffer.size() ? fs::path(std::wstring(buffer.data(), length)) : fs::path{};
#else
    std::error_code ec;
    const auto executable = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : executable;
#endif
}

namespace collection_update {
#ifndef __ANDROID__
namespace desktop = gsr_collection::desktop_update;
#endif

bool can_install([[maybe_unused]] const fs::path& root, const gsr_online::Release& release) {
    if (!gsr_online::ordered_update(release).value_or(false) ||
        !gsr_online::automatic_asset(release)) return false;
#ifdef __ANDROID__
    return true;
#else
    return desktop::packaged_install(root, executable_file());
#endif
}

class Download {
    struct State {
        std::atomic<bool> finished{false};
        std::string error;
    };
    std::shared_ptr<State> state_;

public:
    bool active() const { return static_cast<bool>(state_); }

    void start(const fs::path& root, const gsr_online::Release& release) {
        state_ = std::make_shared<State>();
        try {
            std::thread([state = state_, root, release] {
#ifndef __ANDROID__
                const auto work = root / desktop::kWorkName;
                bool created = false;
#endif
                try {
#ifdef __ANDROID__
                    state->error = gsr_android::download_update(
                        release.asset_url, release.asset_size, release.asset_sha256,
                        gsr_collection::update_detail::kTimeoutMs);
#else
                    created = fs::create_directory(work);
                    if (!created) throw std::runtime_error(
                        "Another update is in progress or left unfinished. You can update from GitHub.");
                    desktop::stage_package(work, release);
#endif
                } catch (const std::exception& failure) {
                    state->error = failure.what();
#ifndef __ANDROID__
                    if (created) desktop::discard(work);
#endif
                }
                state->finished = true;
            }).detach();
        } catch (const std::exception& failure) {
            state_->error = failure.what();
            state_->finished = true;
        }
    }

    bool take(std::string& error) {
        if (!state_ || !state_->finished) return false;
        error = std::move(state_->error);
        state_.reset();
        return true;
    }
};
}  // namespace collection_update

fs::path executable_directory() { return executable_file().parent_path(); }

struct Texture {
    SDL_Texture* texture = nullptr;
    SDL_Texture* glow = nullptr;
    int width = 0, height = 0;
    gbarecomp::cartridge_art::Glow glow_info;  // cartridges only (cartridge_art.h)
    std::vector<unsigned char> pixels;         // cartridges only: the cut-out RGBA
    ~Texture() {
        if (texture) SDL_DestroyTexture(texture);
        if (glow) SDL_DestroyTexture(glow);
    }
    void make_glow(SDL_Renderer* renderer, const std::vector<unsigned char>& rgba) {
        glow_info = gbarecomp::cartridge_art::make_glow(rgba, width, height);
        const int w = glow_info.width + 2 * glow_info.padding;
        const int h = glow_info.height + 2 * glow_info.padding;
        glow = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (glow && SDL_UpdateTexture(glow, nullptr, glow_info.rgba.data(), w * 4) != 0) {
            SDL_DestroyTexture(glow); glow = nullptr;
        }
        if (glow) {
            SDL_SetTextureBlendMode(glow, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(glow, SDL_ScaleModeLinear);
        }
        glow_info.rgba.clear();
        pixels = rgba;
    }
    // The cut-out cartridge as a 32-bit BMP, for a game's black cover.
    bool save_bmp(const fs::path& path) const {
        if (pixels.empty()) return false;
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(
            const_cast<unsigned char*>(pixels.data()), width, height, 32, width * 4,
            SDL_PIXELFORMAT_ABGR8888);
        const bool saved = surface && SDL_SaveBMP(surface, path.string().c_str()) == 0;
        if (surface) SDL_FreeSurface(surface);
        return saved;
    }
    bool load(SDL_Renderer* renderer, const fs::path& path, bool cartridge = false) {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input) return false;
        const auto size = input.tellg();
        if (size <= 0 || size > 64 * 1024 * 1024) return false;
        std::vector<unsigned char> bytes(static_cast<std::size_t>(size)), rgba;
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), size) ||
            !gsr_launcher::decode_png(bytes.data(), bytes.size(), &rgba, &width, &height)) return false;
        // Cutout exports may include large transparent margins. Fit the actual
        // visible cartridge/logo, rather than the export canvas, into the layout.
        int left = width, top = height, right = -1, bottom = -1;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            if (rgba[(std::size_t(y) * width + x) * 4 + 3] > 0) {
                left = std::min(left, x); top = std::min(top, y);
                right = std::max(right, x); bottom = std::max(bottom, y);
            }
        }
        if (right < left || bottom < top) return false;
        const int cropped_width = right - left + 1, cropped_height = bottom - top + 1;
        if (cropped_width != width || cropped_height != height) {
            std::vector<unsigned char> cropped(std::size_t(cropped_width) * cropped_height * 4);
            for (int y = 0; y < cropped_height; ++y)
                std::memcpy(cropped.data() + std::size_t(y) * cropped_width * 4,
                            rgba.data() + (std::size_t(y + top) * width + left) * 4, std::size_t(cropped_width) * 4);
            rgba.swap(cropped); width = cropped_width; height = cropped_height;
        }
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, width, height);
        if (!texture) return false;
        if (SDL_UpdateTexture(texture, nullptr, rgba.data(), width * 4) != 0) {
            SDL_DestroyTexture(texture); texture = nullptr; return false;
        }
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(texture, cartridge ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        if (cartridge) make_glow(renderer, rgba);
        return true;
    }
};

std::vector<fs::path> asset_directories(const fs::path& root) {
    std::vector<fs::path> result{root / "assets"};
#ifdef GSR_COLLECTION_ASSET_DIR
    result.emplace_back(GSR_COLLECTION_ASSET_DIR);
#endif
    result.emplace_back(fs::path(__FILE__).parent_path().parent_path().parent_path() / "assets");
    return result;
}

fs::path collection_root() {
#ifdef __ANDROID__
    return gsr_android::storage_root();
#endif
    const auto directory = executable_directory();
    for (auto at = directory; !at.empty(); at = at.parent_path()) {
        if (fs::is_directory(at / "games") ||
            (fs::is_directory(at / "The Broken Seal") && fs::is_directory(at / "The Lost Age")))
            return at;
        if (at == at.parent_path()) break;
    }
    return directory;
}

bool runtime_saves_in_saves(const fs::path& root, int choice, std::string& error) {
    // The engine file: on Windows the plug-in beside the program
    // (launcher_game.h), on Linux the program itself.
    for (const auto& candidate : {gsr_session::engine(root, choice).parent_path() /
                                  gsr_launcher::kGames[choice].engine}) {
        if (!fs::is_regular_file(candidate)) continue;
        std::ifstream stream(candidate, std::ios::binary);
        const std::string marker = "GBARECOMP_STATE_BASE";
        char chunk[65536];
        std::string tail;
        while (stream) {
            stream.read(chunk, sizeof(chunk));
            tail.append(chunk, static_cast<std::size_t>(stream.gcount()));
            if (tail.find(marker) != std::string::npos) return true;
            if (tail.size() >= marker.size()) tail.erase(0, tail.size() - marker.size() + 1);
        }
        error = gsr_launcher::trf(
            "%s needs an updated game build before playing. Rebuild it so savestates are written only into Saves.",
            gsr_launcher::lt(gsr_launcher::kGames[choice].stem));
        return false;
    }
    return true; // Missing games retain their normal preparation flow.
}

bool game_built(const fs::path& root, int choice, std::stop_token stop = {}) {
    // Packaged games check the release fingerprint; developer trees check the build record.
    if (gsr_collection::CollectionBuild::is_player(root))
        return gsr_launcher::game_code_ready(root, gsr_launcher::kGames[choice]);
    return gsr_collection::developer_build_ready(root, choice, gsr_session::engine(root, choice), stop);
}

// Hashing the generated game code can take seconds on a cold disk. Keep the
// cartridge window responsive while checking, and cancel promptly on close.
class BuildReadiness {
    std::array<std::atomic<int>, 2> results_{{-1, -1}};
    std::jthread worker_;
public:
    void refresh(const fs::path& root) {
        worker_.request_stop();
        if (worker_.joinable()) worker_.join();
        for (auto& result : results_) result.store(-1);
        worker_ = std::jthread([this, root](std::stop_token stop) {
            for (int game = 0; game < 2; ++game) {
                if (stop.stop_requested()) return;
                bool ready = false;
                try { ready = game_built(gsr_session::game_root(root, game), game, stop); }
                catch (const std::exception&) {}
                if (stop.stop_requested()) return;
                results_[game].store(ready ? 1 : 0);
            }
        });
    }
    int result(int game) const { return results_[game].load(); }
};

const char* build_label(const fs::path& game, int choice, bool built) {
    if (built) return gsr_launcher::lt("Ready to play");
    std::error_code ec;
    const auto engine = gsr_session::engine(game, choice);
    return fs::exists(engine, ec) ||
        fs::exists(game / (choice ? "TLAGame.build.txt" : "GoldenSunGame.build.txt"), ec) ||
        fs::exists(game / (choice ? "TLAGame.release.txt" : "GoldenSunGame.release.txt"), ec) ||
        fs::exists(engine.parent_path() / "collection-build.txt", ec) ||
        fs::exists(gsr_session::developer_engine(game, choice).parent_path() / "collection-build.txt", ec)
        ? gsr_launcher::lt("Needs rebuilding") : gsr_launcher::lt("Not built yet");
}


// The game itself recovers a cross-language save at its nearest sanctuary.
// Offer the permanent language-specific copy only after that ROM builds.
bool offer_save_language_import(SDL_Window* window, const fs::path& root, int game,
                                int language, std::string& error) {
    try {
        const auto offer = gsr_collection::pending_save_language_import(root, game, language);
        if (!offer) return true;
        const auto& text = gsr_collection::save_popup_text(game, offer->language);
        const auto message = gsr_collection::save_language_import_message(*offer);
        const SDL_MessageBoxButtonData buttons[] = {
            {0, 1, text.save_convert},
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT,
             0, text.save_skip}
        };
        const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_INFORMATION, window, text.save_title,
                                       message.c_str(), 2, buttons, nullptr};
        int answer = 0;
        if (SDL_ShowMessageBox(&dialog, &answer) != 0) {
            error = "Could not ask about converting your English save.";
            return false;
        }
        return gsr_collection::finish_save_language_import(*offer, answer == 1, error);
    } catch (const std::exception& failure) {
        error = "Could not prepare the save-conversion question: " + std::string(failure.what());
        return false;
    }
}

// Wakes the main loop, which sleeps while a game plays (SDL_WaitEvent).
void wake_main_loop() {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    SDL_PushEvent(&event);
}

class Child {
#ifdef _WIN32
    HANDLE process_ = nullptr;
#else
    pid_t pid_ = -1;
#endif
    // A watcher wakes the main loop when the session ends, so the hidden
    // launcher can sleep until then instead of checking on a timer.
    bool watched_ = false;
    // The game session started last, and how its process ended (-1: unknown).
    int started_game_ = -1;
    int exit_code_ = -1;
    bool finished_ = false;
    fs::path test_state_base_;
public:
    ~Child() {
#ifdef _WIN32
        if (process_) CloseHandle(process_);
#elif !defined(__ANDROID__)
        if (pid_ > 0) waitpid(pid_, nullptr, WNOHANG);
#endif
    }
    bool running() {
#ifdef __ANDROID__
        if (pid_ <= 0) return false;
        if (!gsr_android::take_child_exit(&exit_code_)) return true;
        pid_ = -1;
        finished_ = true;
        return false;
#endif
#ifdef _WIN32
        if (!process_) return false;
        if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) return true;
        DWORD code = 0;
        exit_code_ = GetExitCodeProcess(process_, &code) ? static_cast<int>(code) : -1;
        CloseHandle(process_); process_ = nullptr;
#else
        if (pid_ <= 0) return false;
        int status = 0;
        const auto result = waitpid(pid_, &status, WNOHANG);
        if (result == 0 || (result < 0 && errno == EINTR)) return true;
        exit_code_ = result == pid_ && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        pid_ = -1;
#endif
        finished_ = true;
        return false;
    }
    // Once per finished session: the game it was started for and its exit code.
    bool watched() const { return watched_; }
    bool take_exit(int& game, int& code) {
        if (!finished_) return false;
        finished_ = false; game = started_game_; code = exit_code_;
        return true;
    }
    bool start(const fs::path& root, int choice, std::string& error,
               const gsr_collection::GameSettings* settings = nullptr, int seamless_slot = -1,
               bool restarting = false) {
        if (running()) return false;
        finished_ = false;
        watched_ = false;
#ifdef __ANDROID__
        const auto executable = fs::path("/proc/self/exe");  // unused: the app starts its parts
#else
        const auto executable = executable_file();
#endif
        const auto game = gsr_session::game_root(root, choice);
        std::error_code ec;
        if (!fs::is_regular_file(executable, ec)) {
            error = "The collection launcher is missing. Please extract the complete release.";
            return false;
        }
        if (!fs::is_directory(game, ec)) {
            error = "This game's files are missing. Please extract the complete release.";
            return false;
        }
        gsr_collection::TestProgress test_progress;
#ifdef GSR_COLLECTION_DEV
        if (settings && settings->english_save_test) {
            const bool prepared = restarting && started_game_ == choice && !test_state_base_.empty()
                ? gsr_collection::open_english_save_test(root, choice, test_state_base_, test_progress, error)
                : gsr_collection::create_english_save_test(root, choice, test_progress, error);
            if (!prepared) return false;
        }
#endif
#ifdef _WIN32
        std::wstring arguments = gsr::quote_windows_command_arg(executable.wstring()) +
            L" --session-game " + (choice ? std::wstring(L"LostAge") : std::wstring(L"BrokenSeal")) +
            L" --collection-play --collection-root " + gsr::quote_windows_command_arg(root.wstring());
        if (seamless_slot >= 0) arguments += L" --seamless-slot " + std::to_wstring(seamless_slot);
#ifdef GSR_COLLECTION_DEV
        if (settings) {
            const auto tests = gsr_collection::serialize_tests(*settings);
            arguments += L" --collection-tests " + std::wstring(tests.begin(), tests.end());
            if (!test_progress.state_base.empty())
                arguments += L" --english-save-test " + gsr::quote_windows_command_arg(test_progress.state_base.wstring());
        }
#endif
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            game.c_str(), &startup, &info)) {
            error = "Could not start the game session (Windows error " + std::to_string(GetLastError()) + ").";
            return false;
        }
        CloseHandle(info.hThread); process_ = info.hProcess;
        started_game_ = choice;
        HANDLE watch = nullptr;
        if (DuplicateHandle(GetCurrentProcess(), process_, GetCurrentProcess(), &watch,
                            SYNCHRONIZE, FALSE, 0)) {
            std::thread([watch] {
                WaitForSingleObject(watch, INFINITE);
                CloseHandle(watch);
                wake_main_loop();
            }).detach();
            watched_ = true;
        }
#elif defined(__ANDROID__)
        // The session is the app's SessionActivity, in its own process.
        std::vector<std::string> arguments{"--session-game", choice ? "LostAge" : "BrokenSeal",
            "--collection-play", "--collection-root", root.string()};
        if (seamless_slot >= 0) { arguments.push_back("--seamless-slot"); arguments.push_back(std::to_string(seamless_slot)); }
        if (!gsr_android::start_child("session", arguments, {}, {}, {}, &error, game.string())) return false;
        pid_ = 1;
        started_game_ = choice;
        watched_ = true;  // nativeChildExited (android_host.cpp) wakes the loop
#else
        int status_pipe[2];
        if (pipe(status_pipe) != 0) { error = std::strerror(errno); return false; }
        if (fcntl(status_pipe[1], F_SETFD, FD_CLOEXEC) == -1) {
            error = std::strerror(errno); close(status_pipe[0]); close(status_pipe[1]); return false;
        }
        const std::string program = executable.string(), directory = game.string();
        std::vector<std::string> arguments{program, "--session-game", choice ? "LostAge" : "BrokenSeal",
            "--collection-play", "--collection-root", root.string()};
#ifdef GSR_COLLECTION_DEV
        if (settings) {
            arguments.push_back("--collection-tests"); arguments.push_back(gsr_collection::serialize_tests(*settings));
            if (!test_progress.state_base.empty()) {
                arguments.push_back("--english-save-test"); arguments.push_back(test_progress.state_base.string());
            }
        }
#endif
        if (seamless_slot >= 0) { arguments.push_back("--seamless-slot"); arguments.push_back(std::to_string(seamless_slot)); }
        std::vector<char*> argv;
        for (auto& argument : arguments) argv.push_back(argument.data());
        argv.push_back(nullptr);
        pid_ = fork();
        if (pid_ == 0) {
            close(status_pipe[0]);
            if (chdir(directory.c_str()) == 0) execv(program.c_str(), argv.data());
            const int failure = errno;
            const auto ignored = write(status_pipe[1], &failure, sizeof(failure)); (void)ignored;
            _exit(127);
        }
        const int fork_error = errno;
        close(status_pipe[1]);
        if (pid_ < 0) { close(status_pipe[0]); error = std::strerror(fork_error); return false; }
        int failure = 0; ssize_t bytes;
        do { bytes = read(status_pipe[0], &failure, sizeof(failure)); } while (bytes < 0 && errno == EINTR);
        close(status_pipe[0]);
        if (bytes > 0) {
            while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
            pid_ = -1; error = "Could not start the game session: " + std::string(std::strerror(failure)); return false;
        }
        started_game_ = choice;
        // WNOWAIT: waits for the exit without collecting it; running() does.
        std::thread([pid = pid_] {
            siginfo_t info{};
            while (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT) < 0 &&
                   errno == EINTR) {}
            wake_main_loop();
        }).detach();
        watched_ = true;
#endif
        test_state_base_ = test_progress.state_base;
        error.clear();
        return true;
    }
};

struct Box {
    ImVec2 min, max;
    bool contains(float x, float y) const { return x >= min.x && x < max.x && y >= min.y && y < max.y; }
};

void centered_text(ImDrawList* draw, ImFont* font, float size, float center, float top,
                   ImU32 color, const char* text) {
    const auto measured = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    draw->AddText(font, size, {center - measured.x / 2, top}, color, text);
}

void split_controls(ImDrawList* draw, ImFont* font, float size, float center, float top,
                    ImU32 color, const char* left, const char* right, float scale) {
    const float gap = 18 * scale;
    const float left_width = font->CalcTextSizeA(size, FLT_MAX, 0, left).x;
    draw->AddText(font, size, {center - gap - left_width, top}, color, left);
    draw->AddText(font, size, {center + gap, top}, color, right);
}

// Centred text wrapped to `max_lines` lines of at most `max_width`; the last
// line ends in "..." when it does not fit. Returns the box it drew in.
Box wrapped_centered_text(ImDrawList* draw, ImFont* font, float size, float center, float top,
                          float max_width, int max_lines, ImU32 color, const std::string& text) {
    Box box{{center, top}, {center, top}};
    std::size_t at = 0;
    for (int line = 0; line < max_lines && at < text.size(); ++line) {
        while (at < text.size() && text[at] == ' ') ++at;
        std::string piece = text.substr(at);
        const bool last = line + 1 == max_lines;
        if (font->CalcTextSizeA(size, FLT_MAX, 0, piece.c_str()).x > max_width) {
            // Break at the last space that fits, or cut with "..." on the last line.
            std::size_t fit = 0;
            for (std::size_t end = 0; (end = text.find(' ', at + fit + 1)) != std::string::npos;) {
                if (font->CalcTextSizeA(size, FLT_MAX, 0, text.substr(at, end - at).c_str()).x > max_width) break;
                fit = end - at;
            }
            if (last || !fit) {
                while (!piece.empty() && font->CalcTextSizeA(size, FLT_MAX, 0, (piece + "...").c_str()).x > max_width)
                    piece.pop_back();
                while (!piece.empty() && (static_cast<unsigned char>(piece.back()) & 0xC0) == 0x80) piece.pop_back();
                piece += "...";
                at = text.size();
            } else {
                piece = text.substr(at, fit);
                at += fit;
            }
        } else at = text.size();
        const auto measured = font->CalcTextSizeA(size, FLT_MAX, 0, piece.c_str());
        const float y = top + line * size * 1.15f;
        draw->AddText(font, size, {center - measured.x / 2, y}, color, piece.c_str());
        box.min.x = std::min(box.min.x, center - measured.x / 2);
        box.max.x = std::max(box.max.x, center + measured.x / 2);
        box.max.y = y + measured.y;
    }
    return box;
}

// Opens the build log (collection_build.h) in the system's viewer.
void open_build_log(const fs::path& log) {
    if (log.empty()) return;
    const auto path = log.generic_u8string();
    std::string url = "file://";
    if (!path.empty() && path.front() != u8'/') url += '/';
    for (const char8_t c : path) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
            std::strchr("/-_.~:", byte)) url += static_cast<char>(byte);
        else { char hex[4]; std::snprintf(hex, sizeof(hex), "%%%02X", byte); url += hex; }
    }
    SDL_OpenURL(url.c_str());
}

// Shown under the logo: Jim's note to the players. The launcher loads the
// current one from GitHub (launcher_message.txt at the repository root,
// gsr_collection::LauncherMessage); this built-in one shows until it arrives
// and when offline. An empty file shows no message.
const std::string kBuiltInMessageFromJim =
    "Thank you once more for all the reports, it's very helpful! Have a great holiday and new year! <3";

std::string message_from_jim(const std::string& words) {
    return words.empty() ? std::string() : std::string(gsr_launcher::lt("Message from Jim: ")) + "\"" + words + "\"";
}

void golden_title(ImDrawList* draw, ImFont* font, float size, float center, float top, const char* text) {
    const auto measured = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    const ImVec2 position{center - measured.x / 2, top};
    const float edge = size / 30.0f;
    draw->AddText(font, size, {position.x, top + 3 * edge}, IM_COL32(0, 0, 0, 220), text);
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x)
        if (x || y) draw->AddText(font, size, {position.x + x * edge, top + y * edge}, IM_COL32(68, 25, 16, 255), text);
    const ImU32 colors[] = {IM_COL32(255, 241, 170, 255), IM_COL32(241, 194, 78, 255), IM_COL32(198, 134, 41, 255)};
    for (int band = 0; band < 3; ++band) {
        const ImVec4 clip{0, top + measured.y * band / 3, FLT_MAX, top + measured.y * (band + 1) / 3};
        draw->AddText(font, size, position, colors[band], text, nullptr, 0, &clip);
    }
}

// Draws the Romhack button. It sits below the flags under a cartridge, and
// one button serves every supported romhack. It is a small plaque in the
// settings window's teal, edged and lettered in the titles' gold. While a
// romhack is chosen it glows and pulses, as a chosen flag does.
// `left` is its left edge and `grow` is the pulse.
constexpr const char* kRomhackLabel = "Romhack";
float romhack_button_width(ImFont* font, float scale) {
    return font->CalcTextSizeA(13 * scale, FLT_MAX, 0, kRomhackLabel).x + 18 * scale;
}
Box draw_romhack_button(ImDrawList* draw, ImFont* font, float left, float center_y, float scale,
                        bool chosen, bool hovered, float grow) {
    const float w = romhack_button_width(font, scale), h = 20 * scale;
    const float cx = left + w / 2, gw = w * grow, gh = h * grow, round = 5 * scale * grow;
    const ImVec2 a{cx - gw / 2, center_y - gh / 2}, b{cx + gw / 2, center_y + gh / 2};
    if (chosen || hovered) {
        // A soft gold halo, three widening rings.
        for (int ring = 3; ring >= 1; --ring) {
            const float e = ring * 2.5f * scale;
            draw->AddRectFilled({a.x - e, a.y - e}, {b.x + e, b.y + e},
                                IM_COL32(255, 205, 90, chosen ? 30 : 16), round + e);
        }
    }
    draw->AddRectFilled(a, b, chosen ? IM_COL32(64, 44, 15, 245) : hovered ? IM_COL32(30, 46, 42, 245)
                                                                           : IM_COL32(12, 27, 30, 235), round);
    // A bevel: light along the top inside edge, the gold rim around.
    draw->AddLine({a.x + round, a.y + 1.5f * scale}, {b.x - round, a.y + 1.5f * scale},
                  IM_COL32(255, 232, 151, chosen ? 110 : 60), 1.0f * scale);
    draw->AddRect(a, b, chosen || hovered ? IM_COL32(255, 215, 97, 255) : IM_COL32(198, 134, 41, 255),
                  round, 0, 1.4f * scale);
    const float size = 13 * scale * grow;
    golden_title(draw, font, size, cx, center_y - font->CalcTextSizeA(size, FLT_MAX, 0, kRomhackLabel).y / 2,
                 kRomhackLabel);
    return {{cx - w / 2 - 4 * scale, center_y - h / 2 - 4 * scale}, {cx + w / 2 + 4 * scale, center_y + h / 2 + 4 * scale}};
}

float grain(int x, int y) {
    Uint32 value = Uint32(x) * 374761393u + Uint32(y) * 668265263u;
    value = (value ^ (value >> 13)) * 1274126177u;
    return float((value ^ (value >> 16)) & 65535u) / 65535;
}

float cloud(float x, float y) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float dx = x - ix, dy = y - iy;
    const float sx = dx * dx * (3 - 2 * dx), sy = dy * dy * (3 - 2 * dy);
    const float a = grain(ix, iy) * (1 - sx) + grain(ix + 1, iy) * sx;
    const float b = grain(ix, iy + 1) * (1 - sx) + grain(ix + 1, iy + 1) * sx;
    return a * (1 - sy) + b * sy;
}

bool make_background(SDL_Renderer* renderer, Texture& background) {
    background.width = 410; background.height = 300;
    std::vector<unsigned char> pixels(std::size_t(background.width) * background.height * 4);
    for (int y = 0; y < background.height; ++y) for (int x = 0; x < background.width; ++x) {
        // Green (The Broken Seal) eases into blue (The Lost Age) across the middle half.
        const float across = std::clamp((float(x) / (background.width - 1) - 0.25f) * 2, 0.0f, 1.0f);
        const float blue = across * across * (3 - 2 * across);
        const float mist = 0.65f * cloud(x / 48.0f, y / 48.0f) + 0.35f * cloud(x / 12.0f, y / 12.0f);
        const float mottling = (mist - 0.5f) * 15 + (grain(x, y) - 0.5f) * 5;
        const float light = std::sin(float(y) / background.height * 3.14159265f) * 5;
        const float bases[] = {12.0f, 38.0f - 14.0f * blue, 31.0f + 15.0f * blue};
        const auto at = (std::size_t(y) * background.width + x) * 4;
        for (int c = 0; c < 3; ++c) pixels[at + c] = static_cast<unsigned char>(std::clamp(bases[c] + mottling + light, 0.0f, 255.0f));
        pixels[at + 3] = 255;
    }
    background.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, background.width, background.height);
    if (!background.texture || SDL_UpdateTexture(background.texture, nullptr, pixels.data(), background.width * 4) != 0) return false;
    SDL_SetTextureScaleMode(background.texture, SDL_ScaleModeLinear);
    return true;
}

// Draws the flags under each cartridge. There is one flag per language
// revision, showing which ROM the launcher expects (collection_storage.h
// rom_language); `code` is the revision's (launcher_game.h rom_codes).
//   - USA/Europe ("en") is the US and UK flags split on the diagonal.
//   - Spain, Italy, France and Germany use their own flags.
//   - The Brazilian Portuguese patches ("pt") use Brazil's flag.
//   - The Polish translations ("pl") use Poland's flag.
//   - The Arabic translations ("ar"), a language of many countries, use its
//     letter ain in white on green.
//   - Romhacks have no flag. They share the Romhack button beside the flags
//     (draw_romhack_button).
// All flags are drawn here on a 300x200 design grid, with 4x4 samples per
// pixel.
bool make_flag(SDL_Renderer* renderer, const std::string& code, Texture& flag) {
    struct Rgb { float r, g, b; };
    const auto color = [&code](float x, float y) -> Rgb {
        if (code == "pl") return y < 100 ? Rgb{255, 255, 255} : Rgb{220, 20, 60};
        if (code == "pt") {
            // Brazil: a yellow rhombus on green, a blue disc crossed by a
            // white band.
            const float dx = x - 150, dy = y - 100;
            if (dx * dx + dy * dy < 52.0f * 52.0f) {
                const float bx = x - 120, by = y - 210, band = std::sqrt(bx * bx + by * by);
                return band >= 120 && band < 132 ? Rgb{255, 255, 255} : Rgb{0, 39, 118};
            }
            if (std::abs(dx) / 125 + std::abs(dy) / 85 < 1) return {254, 221, 0};
            return {0, 151, 57};
        }
        if (code == "de") return y < 200.0f / 3 ? Rgb{0, 0, 0} : y < 400.0f / 3 ? Rgb{221, 0, 0} : Rgb{255, 206, 0};
        if (code == "fr") return x < 100 ? Rgb{0, 85, 164} : x < 200 ? Rgb{255, 255, 255} : Rgb{239, 65, 53};
        if (code == "it") return x < 100 ? Rgb{0, 146, 70} : x < 200 ? Rgb{255, 255, 255} : Rgb{206, 43, 55};
        if (code == "es") return y < 50 || y >= 150 ? Rgb{170, 21, 27} : Rgb{241, 191, 0};
        if (code == "ja") {  // Japan: a red disc, three fifths of the height
            const float dx = x - 150, dy = y - 100;
            return dx * dx + dy * dy < 60.0f * 60.0f ? Rgb{188, 0, 45} : Rgb{255, 255, 255};
        }
        if (code == "ar") {
            // The letter: a small bowl over a larger one, both open to the right.
            const auto bowl = [x, y](float cx, float cy, float radius, float open_from, float open_to) {
                const float dx = x - cx, dy = y - cy, away = std::sqrt(dx * dx + dy * dy);
                const float angle = std::atan2(dy, dx);  // 0 right, down positive
                return std::abs(away - radius) < 7.5f && !(angle > open_from && angle < open_to);
            };
            const bool ink = bowl(156, 66, 24, -0.75f, 1.35f) || bowl(162, 127, 38, -1.75f, 0.95f);
            return ink ? Rgb{255, 255, 255} : Rgb{0, 122, 61};
        }
        if (code == "cn" || code == "dcd" || code == "dcs") {
            // Red field, one large and four small five-pointed stars.
            const auto star = [](float px, float py, float cx, float cy, float radius) {
                float vx[10], vy[10];
                for (int k = 0; k < 10; ++k) {
                    const float angle = -1.5707963f + k * 0.62831853f;
                    const float r = k % 2 == 0 ? radius : radius * 0.382f;
                    vx[k] = cx + std::cos(angle) * r;
                    vy[k] = cy + std::sin(angle) * r;
                }
                bool inside = false;
                for (int k = 0, j = 9; k < 10; j = k++)
                    if ((vy[k] > py) != (vy[j] > py) &&
                        px < (vx[j] - vx[k]) * (py - vy[k]) / (vy[j] - vy[k]) + vx[k])
                        inside = !inside;
                return inside;
            };
            const float sx[5] = {50, 100, 120, 120, 100};
            const float sy[5] = {50, 20, 42, 72, 92};
            const float sr[5] = {30, 10, 10, 10, 10};
            for (int k = 0; k < 5; ++k)
                if (star(x, y, sx[k], sy[k], sr[k])) return {255, 222, 0};
            return {222, 41, 16};
        }
        if (x / 300 + y / 200 < 1) {  // United States, top left
            if (x < 120 && y < 200 * 7 / 13.0f) {
                const float sx = std::fmod(x, 20.0f) - 10, sy = std::fmod(y, 200 * 7 / 65.0f) - 100 * 7 / 65.0f;
                return sx * sx + sy * sy < 16 ? Rgb{255, 255, 255} : Rgb{60, 59, 110};
            }
            return int(y * 13 / 200) % 2 ? Rgb{255, 255, 255} : Rgb{178, 34, 52};
        }
        // United Kingdom, bottom right
        const float diagonal = std::min(std::abs(200 * x - 300 * y), std::abs(200 * x + 300 * y - 60000)) / 360.6f;
        const float cross = std::min(std::abs(x - 150), std::abs(y - 100));
        if (cross < 20) return {200, 16, 46};
        if (cross < 33.3f) return {255, 255, 255};
        if (diagonal < 6.7f) return {200, 16, 46};
        if (diagonal < 20) return {255, 255, 255};
        return {1, 33, 105};
    };
    flag.width = 48; flag.height = 32;
    std::vector<unsigned char> pixels(std::size_t(flag.width) * flag.height * 4);
    for (int y = 0; y < flag.height; ++y) for (int x = 0; x < flag.width; ++x) {
        Rgb sum{};
        for (int sy = 0; sy < 4; ++sy) for (int sx = 0; sx < 4; ++sx) {
            const Rgb c = color((x + (sx + 0.5f) / 4) * 300 / flag.width, (y + (sy + 0.5f) / 4) * 200 / flag.height);
            sum.r += c.r; sum.g += c.g; sum.b += c.b;
        }
        const auto at = (std::size_t(y) * flag.width + x) * 4;
        pixels[at] = static_cast<unsigned char>(sum.r / 16);
        pixels[at + 1] = static_cast<unsigned char>(sum.g / 16);
        pixels[at + 2] = static_cast<unsigned char>(sum.b / 16);
        pixels[at + 3] = 255;
    }
    flag.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, flag.width, flag.height);
    if (!flag.texture || SDL_UpdateTexture(flag.texture, nullptr, pixels.data(), flag.width * 4) != 0) return false;
    SDL_SetTextureScaleMode(flag.texture, SDL_ScaleModeLinear);
    // The chosen flag glows as the selected cartridge does.
    flag.make_glow(renderer, pixels);
    return true;
}

struct InsertionPose { float offset, opacity; };
float smootherstep(float t) {
    const double x = std::clamp(double(t), 0.0, 1.0);
    return float(x * x * x * (x * (x * 6 - 15) + 10));
}
float startup_opacity(float progress, bool fade_only) {
    if (progress < 0) return 1;
    // Let the cartridge lift before fading the whole window into the desktop.
    const float begin = fade_only ? 0.0f : 0.55f;
    return 1 - smootherstep((progress - begin) / (1 - begin));
}
InsertionPose insertion_pose(float progress, float drop, float scale) {
    const float lift = 44 * scale;
    // Ease into the lift and turn directly into the descent. Both segments
    // meet with zero velocity/acceleration, so there is no snap on return.
    if (progress < 0.36f) return {-lift * smootherstep(progress / 0.36f), 1};
    const float t = std::clamp((progress - 0.36f) / 0.64f, 0.0f, 1.0f);
    return {-lift + (drop + lift) * smootherstep(t), 1 - smootherstep((t - 0.18f) / 0.82f)};
}

// Phones enlarge the launcher's dialogs (touch_ui.h); 1 on desktop.
float g_touch_scale = 1.0f;

// The launcher's own fonts: one the system has, then the embedded letters. Of
// merged fonts, ImGui keeps a letter's first one.
ImFont* load_font(ImGuiIO& io, bool heading) {
    const float size = (heading ? 32.0f : 20.0f) * g_touch_scale;
#ifdef _WIN32
    const auto windows = fs::path(std::getenv("WINDIR") ? std::getenv("WINDIR") : "C:/Windows");
    const fs::path paths[] = {windows / "Fonts" / (heading ? "georgiab.ttf" : "segoeui.ttf")};
#elif defined(__ANDROID__)
    // Every Android has these (the system's serif and sans fonts).
    const fs::path paths[] = {fs::path("/system/fonts") / (heading ? "NotoSerif-Bold.ttf" : "Roboto-Regular.ttf")};
#else
    // Debian and Ubuntu, Arch, Fedora.
    const char* name = heading ? "DejaVuSerif-Bold.ttf" : "DejaVuSans.ttf";
    const fs::path paths[] = {fs::path("/usr/share/fonts/truetype/dejavu") / name, fs::path("/usr/share/fonts/TTF") / name,
                              fs::path("/usr/share/fonts") / (heading ? "dejavu-serif-fonts" : "dejavu-sans-fonts") / name};
#endif
    // Latin-1, Latin Extended-A (Polish and friends), punctuation and euro.
    static const ImWchar kLatinRanges[] = {
        0x0020, 0x00FF,
        0x0100, 0x017F,
        0x2010, 0x2027,
        0x20AC, 0x20AC,
        0,
    };
    ImFont* font = nullptr;
    std::error_code ec;
    for (const auto& path : paths)
        if (!font && fs::is_regular_file(path, ec))
            font = io.Fonts->AddFontFromFileTTF(path.string().c_str(), size, nullptr, kLatinRanges);
    const auto embedded = [&](const unsigned char* data, int bytes, float pixels, const ImWchar* ranges) {
        ImFontConfig config;
        config.MergeMode = font != nullptr;
        config.FontDataOwnedByAtlas = false;
        config.PixelSnapH = false;
        ImFont* added = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), bytes, pixels, &config, ranges);
        if (!font) font = added;
    };
    const auto japanese = [&] {
        embedded(gsr::japanese_font::kData, gsr::japanese_font::kSize, size, gsr::japanese_font::kRanges);
    };
    // Chinese and Japanese write some shared letters differently, so the
    // interface's own language comes first.
    const bool japanese_first = !font || gsr_launcher::effective_language() == gsr_launcher::UiLanguage::Japanese;
    if (japanese_first) japanese();
    embedded(gsr_launcher::kChineseFont, gsr_launcher::kChineseFontSize, size, gsr_launcher::kChineseRanges);
    if (!japanese_first) japanese();
    // Any other Chinese text (file and folder names, for one) needs a broad
    // fallback, at a capped size so the font texture stays within limits at
    // phone UI scales.
    if (!heading) {
        static const std::vector<unsigned char> fallback = [] {
            std::vector<unsigned char> data(gsr_launcher::kFallbackFontSize);
            uLongf bytes = static_cast<uLongf>(data.size());
            if (uncompress(data.data(), &bytes, gsr_launcher::kFallbackFontPacked,
                           sizeof(gsr_launcher::kFallbackFontPacked)) != Z_OK) data.clear();
            return data;
        }();
        if (!fallback.empty())
            embedded(fallback.data(), static_cast<int>(fallback.size()), std::min(size, 36.0f), gsr_launcher::kFallbackRanges);
    }
    return font;
}

// Sets (or, given an empty value, removes) a variable the games started from
// here inherit.
void set_environment(const char* name, const fs::path& value) {
#ifdef _WIN32
    const std::wstring wide_name(name, name + std::strlen(name));
    SetEnvironmentVariableW(wide_name.c_str(), value.empty() ? nullptr : value.c_str());
#else
    if (value.empty()) unsetenv(name); else setenv(name, value.c_str(), 1);
#endif
}

bool capture_frame(SDL_Renderer* renderer, const fs::path& path) {
    int width = 0, height = 0;
    if (SDL_GetRendererOutputSize(renderer, &width, &height) != 0) return false;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return false;
    const bool captured = SDL_RenderReadPixels(renderer, nullptr, surface->format->format, surface->pixels, surface->pitch) == 0;
    const bool saved = captured && SDL_SaveBMP(surface, path.string().c_str()) == 0;
    SDL_FreeSurface(surface);
    return saved;
}

// run()'s result when the launcher has to start over with imported settings.
constexpr int kReloadLauncher = -1;

int run(SDL_Window* window, SDL_Renderer* renderer, const fs::path& root, const fs::path& preview,
        int preview_choice = 0, float preview_insertion = -1, int preview_settings = -1) {
    if (preview.empty()) {
        std::error_code error;
        for (const char* folder : {"ROMs", "Saves"}) {
            fs::create_directories(root / folder, error);
            if (error) {
                const std::string message = std::string("Could not create ") + folder + ": " + error.message();
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled", message.c_str(), window);
                return 1;
            }
        }
        for (const char* game : {"The Broken Seal", "The Lost Age"}) {
            std::string message;
            if (!gsr_collection::sync_legacy_states(gsr_collection::managed_paths(root, game), message)) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled", message.c_str(), window);
                return 1;
            }
        }
    }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    g_touch_scale = gbarecomp::touch_ui::scale(window, 20.0f);
    ImFont* body = load_font(io, false);
    ImFont* heading = load_font(io, true);
    bool reload_fonts = false;
    gbarecomp::touch_ui::apply_style(window, g_touch_scale, 20.0f * g_touch_scale);
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);
#ifdef __ANDROID__
    const bool tv_navigation = SDL_IsAndroidTV();
    if (tv_navigation) {
        // The home screen draws its own focus. ImGui needs a visible cursor
        // to accept OK/A on a popup's default item, even before a D-pad move.
        io.ConfigNavCursorVisibleAlways = true;
        ImGui::GetStyle().Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(IM_COL32(255, 224, 128, 255));
        // Android can report both the remote and a controller as gamepads.
        ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);
    }
#else
    constexpr bool tv_navigation = false;
#endif
    Texture logo, cartridges[2], background, flags[2][gsr_launcher::kMaxRevisions];
    bool flags_made = make_background(renderer, background);
    for (int g = 0; g < 2; ++g)
        for (int f = 0; flags_made && f < gsr_launcher::rom_revision_count(gsr_launcher::kGames[g]); ++f)
            if (gsr_launcher::rom_has_flag(gsr_launcher::kGames[g], f))
                flags_made = make_flag(renderer, gsr_launcher::kGames[g].rom_codes[f], flags[g][f]);
    if (!flags_made) {
        std::fprintf(stderr, "Cannot create launcher background: %s\n", SDL_GetError());
        ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext();
        return 1;
    }
    const auto directories = asset_directories(root);
    const char* filenames[] = {"launcher_logo.png", "cartridge_broken_seal.png", "cartridge_lost_age.png"};
    Texture* textures[] = {&logo, &cartridges[0], &cartridges[1]};
    for (int i = 0; i < 3; ++i) {
        for (const auto& directory : directories) if (textures[i]->load(renderer, directory / filenames[i], i > 0)) break;
        if (!textures[i]->texture) {
            const std::string message = std::string("Cannot load assets/") + filenames[i] + ". Please extract the complete release.";
            std::fprintf(stderr, "%s\n", message.c_str());
            if (preview.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled", message.c_str(), window);
            ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext();
            return 1;
        }
    }
    std::vector<SDL_GameController*> controllers;
    auto add_controller = [&](int index) {
        if (SDL_IsGameController(index)) if (auto* controller = SDL_GameControllerOpen(index)) controllers.push_back(controller);
    };
    for (int i = 0; i < SDL_NumJoysticks(); ++i) add_controller(i);
    Child child;
    gsr_collection::CollectionBuild builder;
    BuildReadiness readiness;
    std::array<bool, 2> built{};
    std::array<bool, 2> checking_builds{};
    auto refresh_builds = [&] {
        if (preview.empty()) {
            checking_builds = {true, true};
            readiness.refresh(root);
        } else for (int game = 0; game < 2; ++game)
            built[game] = game_built(gsr_session::game_root(root, game), game);
    };
    refresh_builds();
    int building_choice = -1;
    int building_language = -1;
    int build_choice = -1;
    int confirm_build = -1;
    bool request_build_dialog = false, offer_both_builds = false, reduced_build = false;
    // The build window's "Start the game when the build finishes" checkbox;
    // every way of opening that window ticks it.
    bool play_after_build = false;
    // When both games need building, the player may build the other one
    // too: it is built straight after, then play_game starts.
    int then_build = -1, built_previous = -1, play_game = -1;
    bool checking_build_result = false;
    auto settings = preview.empty() ? gsr_collection::load_settings(root) : gsr_collection::CollectionSettings{};
    std::array<gsr_session::LauncherAudioSettings, 2> preferences{};
    std::array<gsr_collection::ViewSettings, 2> view_settings{};
    std::array<gsr_collection::TrackerSettings, 2> trackers{};
    if (preview.empty()) for (int game = 0; game < 2; ++game)
        preferences[game] = gsr_session::load_launcher_audio_settings(gsr_session::game_root(root, game));
    // The interface language (Settings > Language); either game's file holds it.
    if (preview.empty()) gsr_launcher::g_language = gsr_launcher::language_from_code(preferences[0].language);
    reload_fonts = gsr_launcher::g_language != gsr_launcher::UiLanguage::System;
    // Music mod (music_mod_settings.h): found recordings and the saved choice,
    // read at start and whenever Settings opens. A game whose folder holds
    // recordings and that has no saved choice yet asks once.
    const auto options_file = [&](int game) {
        return gsr_session::engine(gsr_session::game_root(root, game), game).parent_path() / "game_options.ini";
    };
    std::array<bool, 2> music_found{}, music_on{}, music_ask{}, area_music_on{};
    const auto refresh_music = [&] {
        for (int game = 0; game < 2; ++game) {
            music_found[game] = gsr_collection::music_mod_available(root, game);
            const auto choice = gsr_collection::music_mod_choice(options_file(game));
            music_on[game] = music_found[game] && choice.value_or(false);
            music_ask[game] = music_found[game] && !choice;
            area_music_on[game] = gsr_collection::music_mod_choice(
                options_file(game), gbarecomp::kOptionAreaMusic).value_or(true);
        }
    };
    if (preview.empty()) refresh_music();
    bool request_music_prompt = music_ask[0] || music_ask[1];
    // Open (or about to open): the launcher behind it takes no input, so the
    // answering click or button never also starts or builds a game.
    bool music_prompt_open = request_music_prompt;
#ifndef __ANDROID__
    // Import from an older version (previous_version_import.h): asked on the
    // first start of a freshly unzipped release, and always in Settings.
    namespace previous_version = gsr_collection::previous_version;
    previous_version::Import previous_import;
    bool request_previous_prompt = preview.empty() && previous_version::first_start(root) &&
        gsr_collection::desktop_update::packaged_install(root, executable_file());
    bool previous_prompt_open = request_previous_prompt, previous_pick = false;
    bool previous_pick_from_prompt = false;
#endif
    bool settings_open = preview_settings >= 0;
    int settings_game = preview_settings >= 0 ? preview_settings : 0;
    bool request_settings = settings_open;
    // The Lost Age's Custom Battle switch, read when Settings opens.
    bool tla_custom_battle = false;
    bool green_cape = false;
    std::shared_ptr<std::atomic<CapeDownload>> cape_download;
    const char* green_cape_problem = nullptr;
    if (preview.empty()) {
        gbarecomp::game_options_load(options_file(1).string());
        green_cape = gbarecomp::game_option_get(tla_green_cape::kOption, 0) != 0;
        gbarecomp::game_options_load(options_file(0).string());
    }
    const auto save_green_cape = [&](bool enabled) {
        const auto options = options_file(1).string();
        gbarecomp::game_options_load(options);
        gbarecomp::game_option_set(tla_green_cape::kOption, enabled ? 1 : 0);
        gbarecomp::game_options_load(options);
        green_cape = gbarecomp::game_option_get(tla_green_cape::kOption, 0) != 0;
        gbarecomp::game_options_load(options_file(0).string());
        green_cape_problem = green_cape == enabled ? nullptr : "Could not save this setting.";
    };
    const auto toggle_green_cape = [&] {
        if (cape_download) return;
        const auto cache = tla_green_cape::cache_path(options_file(1));
        if (green_cape || tla_green_cape::valid_pack(tla_green_cape::read_exact(cache, tla_green_cape::kPackSize))) {
            save_green_cape(!green_cape);
            return;
        }
        green_cape_problem = nullptr;
        cape_download = std::make_shared<std::atomic<CapeDownload>>(CapeDownload::Pending);
        try {
            std::thread([cache, result = cape_download] {
                bool ready = false;
                try { ready = download_green_cape(cache); } catch (...) {}
                *result = ready ? CapeDownload::Ready : CapeDownload::Failed;
            }).detach();
        } catch (...) {
            *cape_download = CapeDownload::Failed;
        }
    };
    Box settings_box{};
    std::error_code edition_error;
    const bool ashley = fs::is_regular_file(
        root / "games" / "The Broken Seal" / "edition_badge.txt", edition_error);
    gsr_collection::ReleaseCheck updates(preview.empty(), ashley);
    collection_update::Download update_download;
    gsr_online::Release release;
    bool quit_while_downloading = false;  // or while importing
    gsr_collection::LauncherMessage online_message(preview.empty());
    std::string jim_message = message_from_jim(kBuiltInMessageFromJim);
    // What's New: the newest release's notes, loaded when first opened.
    gsr_collection::ReleaseNotes notes;
    bool notes_open = false, request_notes = false;
    bool notes_text_focused = false;
    Box notes_box{};
    // The build's pause note, clickable for the build log while it warns.
    Box build_log_box{};
    // Import emulator save, top left (collection_rom.h import_emulator_save).
    Box import_box{};
    bool import_pick = false;
    int selected = preview.empty() ? 0 : preview_choice, axis_direction = 0, axis_y_direction = 0;
    enum class LauncherFocus { TopBar, Cartridge, Flags, Romhack, GreenCape, BottomBar };
    LauncherFocus focus = LauncherFocus::Cartridge;
    int focus_top = 0;   // 0 = Import emulator save, 1 = Settings
    int focus_flag = 0;  // revision index on `selected` game while focus == Flags
    int pending_choice = -1;
    int play_choice = -1;
    int insertion_choice = -1;
    double insertion_started = 0;
    float insertion_scale = 1;
    constexpr double insertion_duration = 1.08;
    constexpr double fade_duration = 0.36;
    bool fade_only = false;
    bool native_fade = preview.empty();
    float window_opacity = 1;
    bool alive = true, hidden = false;
    std::string error;
#ifdef __ANDROID__
    const auto controller_log_file = root / "local" / "controller-log.enabled";
    bool controller_log = fs::exists(controller_log_file);
    const char* mali_env = std::getenv("GSR_MALI_TEST");
    const bool mali_test = mali_env && mali_env[0] != '\0' && mali_env[0] != '0';
    const auto mali_safe_gl_file = root / "local" / "mali-safe-gl.enabled";
    const auto mali_direct_window_file = root / "local" / "mali-direct-window.enabled";
    const auto mali_direct_blend_file = root / "local" / "mali-direct-blend.enabled";
    const auto mali_simple_shaders_file = root / "local" / "mali-simple-shaders.enabled";
    bool mali_safe_gl = mali_test && fs::exists(mali_safe_gl_file);
    bool mali_direct_window = mali_test && fs::exists(mali_direct_window_file);
    bool mali_direct_blend = mali_test && fs::exists(mali_direct_blend_file);
    bool mali_simple_shaders = mali_test && fs::exists(mali_simple_shaders_file);
#endif
    const auto fullscreen_file = root / "local" / "launcher-fullscreen.txt";
    const auto launcher_fullscreen = [&] {
        return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    };
    const auto set_launcher_fullscreen = [&](bool on) {
        if (SDL_SetWindowFullscreen(window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
            error = std::string("Could not change launcher fullscreen: ") + SDL_GetError();
            return false;
        }
        return true;
    };
    const auto remember_launcher_fullscreen = [&](bool on) {
        if (!set_launcher_fullscreen(on) || !preview.empty()) return;
        const std::string value = on ? "1\n" : "0\n";
        if (!gba::replace_file(fullscreen_file, value.data(), value.size(), nullptr))
            error = "Could not save the launcher fullscreen setting.";
    };
    if (preview.empty() && gsr_launcher::read_text(fullscreen_file) == "1\n")
        set_launcher_fullscreen(true);
    Box cartridge_boxes[2]{};
    // Each game's language flags (make_flag); clicking one picks it.
    int rom_language[2] = {preview.empty() ? gsr_collection::rom_language(root,0) : 0,
                           preview.empty() ? gsr_collection::rom_language(root,1) : 0};
    Box flag_boxes[2][gsr_launcher::kMaxRevisions]{};
    // The Romhack button under each cartridge: a list of the romhacks already
    // loaded (romhack_menu: that game, -1 closed), or the file window
    // (romhack_pick: that game, opened between frames).
    Box romhack_boxes[2]{};
    Box green_cape_box{};
    int romhack_menu = -1, romhack_pick = -1;
    bool romhack_open = false, request_romhack = false;
    // A flag, a listed romhack or a loaded one: that revision's own ROM,
    // saves and game build.
    const auto choose_revision = [&](int game, int revision) {
        if (gsr_collection::rom_language(root, game) != revision &&
            !gsr_collection::set_rom_language(root, revision, game)) {
            error = "Could not save the ROM choice.";
            return;
        }
        rom_language[game] = revision;
        selected = game;
        error.clear();
        refresh_builds();
    };
    const auto flag_revisions = [&](int game) {
        return gsr_launcher::flag_revisions(gsr_launcher::kGames[game]);
    };
    // The flags stand in rows of this many: one row of all of them is wider
    // than a game's half of the window. The page has room for two rows.
    constexpr int kFlagsPerRow = 5;
    const auto game_has_romhacks = [&](int game) {
        const auto& identity = gsr_launcher::kGames[game];
        const int count = gsr_launcher::rom_revision_count(identity);
        for (int f = 0; f < count; ++f)
            if (gsr_launcher::rom_in_romhack_menu(identity, f)) return true;
        return false;
    };
    const auto sync_focus_flag = [&](int game) {
        const auto list = flag_revisions(game);
        if (list.empty()) { focus_flag = 0; return; }
        if (std::find(list.begin(), list.end(), rom_language[game]) != list.end())
            focus_flag = rom_language[game];
        else
            focus_flag = list.front();
    };
    const auto move_horizontal = [&](int dir) {
        if (focus == LauncherFocus::TopBar) {
            focus_top = dir > 0 ? 1 : 0;
        } else if (focus == LauncherFocus::Cartridge) {
            selected = dir > 0 ? 1 : 0;
        } else if (focus == LauncherFocus::Flags) {
            auto list = flag_revisions(selected);
            auto it = std::find(list.begin(), list.end(), focus_flag);
            const int idx = it == list.end() ? 0 : int(it - list.begin());
            const int row = idx / kFlagsPerRow, next = idx + dir;
            if (next >= 0 && next < int(list.size()) && next / kFlagsPerRow == row) {
                focus_flag = list[next];
            } else if (selected == (dir > 0 ? 0 : 1)) {
                // Off the row's end: the same row of the other game.
                selected = 1 - selected;
                const auto other = flag_revisions(selected);
                const int last = int(other.size()) - 1;
                const int column = dir > 0 ? 0 : kFlagsPerRow - 1;
                focus_flag = other.empty() ? 0 : other[std::min(row * kFlagsPerRow + column, last)];
            }
        } else if (focus == LauncherFocus::Romhack) {
            if (dir > 0 && game_has_romhacks(1)) selected = 1;
            if (dir < 0 && game_has_romhacks(0)) selected = 0;
        }
    };
    const auto move_vertical = [&](int dir) {
        if (focus == LauncherFocus::TopBar) {
            if (dir > 0) { focus = LauncherFocus::Cartridge; selected = focus_top; }
        } else if (focus == LauncherFocus::Cartridge) {
            if (dir < 0) { focus = LauncherFocus::TopBar; focus_top = selected; }
            else { focus = LauncherFocus::Flags; sync_focus_flag(selected); }
        } else if (focus == LauncherFocus::Flags) {
            const auto list = flag_revisions(selected);
            const int last = int(list.size()) - 1;
            const int idx = int(std::find(list.begin(), list.end(), focus_flag) - list.begin());
            const int row = idx / kFlagsPerRow + dir;
            if (idx <= last && row >= 0 && row <= last / kFlagsPerRow)
                focus_flag = list[std::min(idx + dir * kFlagsPerRow, last)];
            else if (dir < 0) focus = LauncherFocus::Cartridge;
            else if (game_has_romhacks(selected)) focus = LauncherFocus::Romhack;
            else focus = LauncherFocus::BottomBar;
        } else if (focus == LauncherFocus::Romhack) {
            if (dir < 0) { focus = LauncherFocus::Flags; sync_focus_flag(selected); }
            else focus = selected == 1 ? LauncherFocus::GreenCape : LauncherFocus::BottomBar;
        } else if (focus == LauncherFocus::GreenCape) {
            focus = dir < 0 ? LauncherFocus::Romhack : LauncherFocus::BottomBar;
        } else if (focus == LauncherFocus::BottomBar) {
            if (dir < 0) {
                if (selected == 1) focus = LauncherFocus::GreenCape;
                else if (game_has_romhacks(selected)) focus = LauncherFocus::Romhack;
                else { focus = LauncherFocus::Flags; sync_focus_flag(selected); }
            }
        }
    };
    const Uint64 start = SDL_GetPerformanceCounter();
    int result = 0;
    int preview_frames = 0;
#ifdef __ANDROID__
    // Asks for a 60 Hz screen, as the game does. Without the request, a
    // 120 Hz phone ran this window at 120, using 36% of a core while idle on
    // the cartridge screen (Pixel 9 Pro). The request is repeated whenever
    // the window comes back, since Android gives it a new surface.
    bool frame_rate_asked = false;
    // When untouched, the screen draws 30 pictures a second instead of 60.
    // The glow is the only thing moving. Each picture costs mostly:
    //   - handing it to the screen (eglSwapBuffers, 43%), and
    //   - SDL converting the menu's shapes (SDL_RenderGeometryRaw, 23%).
    // (Measured with simpleperf on a Pixel 9 Pro: 40% of a core at 60.)
    // Any event, transition or fade brings back 60, until a second after the
    // last touch or press.
    Uint64 last_input = SDL_GetPerformanceCounter();
    // The visible "Golden Sun Recompiled" folder (android_host.h): asked at
    // each start until allowed; checked again when the app comes back from
    // Android's settings page.
    bool request_files_prompt = preview.empty() && !gsr_android::has_file_access() &&
                                gsr_android::can_ask_file_access();
    bool files_prompt_open = request_files_prompt, files_recheck = false;
#endif
    while (alive) {
        if (cape_download) {
            const auto result = cape_download->load();
            if (result != CapeDownload::Pending) {
                cape_download.reset();
                if (result == CapeDownload::Ready) {
                    save_green_cape(true);
                } else {
                    green_cape_problem = gsr_launcher::lt("Could not reach the download server. Check your connection and try again.");
                }
            }
        }
        if (std::string update_error; update_download.take(update_error)) {
            if (quit_while_downloading) {
#ifndef __ANDROID__
                if (update_error.empty())
                    collection_update::desktop::discard(root / collection_update::desktop::kWorkName);
#endif
                break;
            }
            if (update_error.empty()) {
#ifdef __ANDROID__
                gsr_android::install_update();
#else
                if (collection_update::desktop::hand_over(root, update_error)) break;
#ifdef _WIN32
                collection_update::desktop::discard(root / collection_update::desktop::kWorkName);
#endif
#endif
            }
            if (!update_error.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Update failed", update_error.c_str(), window);
        }
        const bool downloading_update = update_download.active();
#ifndef __ANDROID__
        if (previous_version::Result imported; previous_import.take(imported, error)) {
            if (quit_while_downloading) break;
            if (error.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Golden Sun Recompiled",
                                         previous_version::summary(imported).c_str(), window);
            else
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled",
                    gsr_launcher::trf("Not everything could be brought over. You can try again from Settings.\n\n%s", error.c_str()).c_str(), window);
            result = kReloadLauncher;
            break;
        }
        const bool importing = previous_import.active();
#else
        constexpr bool importing = false;
#endif
#ifdef __ANDROID__
        if (!frame_rate_asked && !hidden) {
            android_set_frame_rate(60.0);
            frame_rate_asked = true;
        }
        if (files_recheck && !hidden) {
            files_recheck = false;
            std::string link_error;
            if (gsr_android::has_file_access() && !gsr_android::link_shared_folders(&link_error))
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Your files", link_error.c_str(), window);
        }
#endif
        if (preview.empty()) for (int game = 0; game < 2; ++game) {
            const int ready = readiness.result(game);
            if (ready >= 0) { built[game] = ready == 1; checking_builds[game] = false; }
        }
        const auto build = builder.snapshot();
        if (building_choice >= 0 && build.finished) {
            const int choice = building_choice;
            if (!checking_build_result) {
                refresh_builds(); checking_build_result = true;
            }
            if (!build.succeeded || !checking_builds[choice]) {
                building_choice = -1; checking_build_result = false;
                if (!build.succeeded || !built[choice]) {
                    const auto& text = gsr_collection::build_popup_text();
                    error = build.error.empty() ? text.build_retry : build.error;
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, text.build_title, error.c_str(), window);
                } else if (!offer_save_language_import(window, root, choice, building_language, error)) {
                    play_after_build = false; then_build = play_game = -1;
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Save conversion", error.c_str(), window);
                } else if (then_build >= 0) {
                    built_previous = choice;
                    build_choice = then_build; then_build = -1;
                    continue;
                } else if (play_after_build) pending_choice = play_game;
                play_after_build = false; then_build = play_game = -1;
            }
        }
        if (hidden && !child.running()) {
            // Seamless mode: The Broken Seal ended after saving its Clear Data
            // (the session exits with the game's code); go straight on to The
            // Lost Age, keeping the window hidden. Failing that, show the window.
            int finished_game = -1, finished_code = -1;
            const bool finished = child.take_exit(finished_game, finished_code);
            if (finished && finished_code == gbarecomp::soft_reset::kExitCode &&
                finished_game >= 0 && finished_game < 2 && preview.empty()) {
                error.clear();
                if (child.start(root, finished_game, error, &settings[finished_game], -1, true)) {
                    SDL_Delay(30); continue;
                }
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Soft Reset", error.c_str(), window);
            }
            const int seamless_slot = finished && finished_game == 0
                ? gbarecomp::seamless::slot_of_exit_code(finished_code) : -1;
            if (seamless_slot >= 0 && preview.empty()) {
                error.clear();
                // The Lost Age shows its cartridge, bouncing as in this
                // selector, on its black cover while it starts (cartridge_art.h).
                std::error_code temp_error;
                const fs::path cover = fs::temp_directory_path(temp_error) / "gsr_cover_cartridge.bmp";
                const bool cover_art = !temp_error && cartridges[1].save_bmp(cover);
                if (cover_art) {
                    set_environment(gbarecomp::cartridge_art::kCoverArtEnv, cover);
                    set_environment(gbarecomp::cartridge_art::kCoverGameEnv, "1");
                }
                const bool started = built[1] && runtime_saves_in_saves(gsr_session::game_root(root, 1), 1, error) &&
                    child.start(root, 1, error, &settings[1], seamless_slot);
                if (cover_art) {
                    set_environment(gbarecomp::cartridge_art::kCoverArtEnv, {});
                    set_environment(gbarecomp::cartridge_art::kCoverGameEnv, {});
                }
                if (started) {
                    selected = 1;
                    SDL_Delay(30); continue;
                }
                if (error.empty()) error = "The Lost Age is not built yet.";
#ifdef _WIN32
                gbarecomp::handover::quit();  // release the waiting Broken Seal program
#endif
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Seamless mode", error.c_str(), window);
            }
            SDL_SetWindowOpacity(window, 1); window_opacity = 1;
            hidden = false; SDL_ShowWindow(window); SDL_RaiseWindow(window);
            axis_direction = 0; axis_y_direction = 0;
            SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
            SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP);
        }
        // A popup closed by Back is still on screen until the next render.
        bool returning_from_popup = false;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
#ifdef __ANDROID__
            last_input = SDL_GetPerformanceCounter();
            gbarecomp::touch_ui::normalize_android_nav_key(event);
            if (event.type == SDL_APP_DIDENTERFOREGROUND ||
                (event.type == SDL_WINDOWEVENT &&
                 (event.window.event == SDL_WINDOWEVENT_SHOWN ||
                  event.window.event == SDL_WINDOWEVENT_RESTORED ||
                  event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)))
                frame_rate_asked = false;
            if (event.type == SDL_APP_DIDENTERFOREGROUND) files_recheck = true;
#endif
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                if (downloading_update || importing) quit_while_downloading = true;
                else alive = false;
            }
            if (event.type == SDL_CONTROLLERDEVICEADDED) add_controller(event.cdevice.which);
            if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
                controllers.erase(std::remove_if(controllers.begin(), controllers.end(), [&](auto* controller) {
                    if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller)) != event.cdevice.which) return false;
                    SDL_GameControllerClose(controller); return true;
                }), controllers.end());
            }
            if (hidden || downloading_update || importing || returning_from_popup) continue;
            const bool back_pressed =
                (event.type == SDL_KEYDOWN && !event.key.repeat && event.key.keysym.sym == SDLK_ESCAPE) ||
                (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_B);
            const auto back_from_popup = [&](bool& open, bool& requested) {
                if (!back_pressed) return;
                open = requested = false;
                returning_from_popup = true;
            };
            if (event.type == SDL_KEYDOWN && !event.key.repeat &&
                event.key.keysym.sym == SDLK_F11) {
                remember_launcher_fullscreen(!launcher_fullscreen());
                continue;
            }
            if (build.running || building_choice >= 0) {
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                    build_log_box.contains(float(event.button.x), float(event.button.y)))
                    open_build_log(build.log);
                if (build_log_box.max.x > build_log_box.min.x &&
                    ((event.type == SDL_KEYDOWN && !event.key.repeat &&
                      (event.key.keysym.sym == SDLK_RETURN || event.key.keysym.sym == SDLK_KP_ENTER ||
                       event.key.keysym.sym == SDLK_SPACE)) ||
                     (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_A)))
                    open_build_log(build.log);
                if ((event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) ||
                    (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_B))
                    { builder.cancel(); play_after_build = false; then_build = -1; }
                continue;
            }
#ifndef __ANDROID__
            if (previous_prompt_open) {
                back_from_popup(previous_prompt_open, request_previous_prompt);
                continue;
            }
#endif
            if (music_prompt_open) {
                back_from_popup(music_prompt_open, request_music_prompt);
                continue;
            }
#ifdef __ANDROID__
            if (files_prompt_open) {
                back_from_popup(files_prompt_open, request_files_prompt);
                continue;
            }
#endif
            if (confirm_build >= 0) {
                if (back_pressed) {
                    confirm_build = -1; request_build_dialog = false;
                    play_after_build = false; then_build = play_game = -1;
                    returning_from_popup = true;
                }
                continue;
            }
            if (notes_open) {
                // ImGui uses the first Back to leave the scrolling child and
                // return to the popup's buttons.
                if (!notes_text_focused) back_from_popup(notes_open, request_notes);
                continue;
            }
            // The romhack list takes the clicks (a click outside closes it).
            if (romhack_open) {
                back_from_popup(romhack_open, request_romhack);
                continue;
            }
            if (insertion_choice < 0 && pending_choice < 0 && !settings_open &&
                event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                notes_box.contains(float(event.button.x), float(event.button.y))) {
                if (preview.empty()) notes.request();
                notes_open = request_notes = true; play_choice = -1; continue;
            }
            if (insertion_choice < 0 && pending_choice < 0 && !settings_open &&
                event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                import_box.contains(float(event.button.x), float(event.button.y))) {
                import_pick = true; play_choice = -1; continue;
            }
            if (settings_open) {
                back_from_popup(settings_open, request_settings);
                continue;
            }
            if (insertion_choice < 0 && pending_choice < 0 &&
                ((event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_F2) ||
                 (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_START) ||
                 (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                  settings_box.contains(float(event.button.x), float(event.button.y))))) {
                settings_game = selected; settings_open = request_settings = true; play_choice = -1; continue;
            }
            if (insertion_choice >= 0 || pending_choice >= 0) {
                if ((event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) ||
                    (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_B)) alive = false;
                continue;
            }
            const bool idle = preview.empty() && !build.running && building_choice < 0 &&
                              pending_choice < 0 && insertion_choice < 0;
            const auto activate_focused = [&] {
                if (focus == LauncherFocus::TopBar) {
                    if (focus_top == 0) {
                        import_pick = true; play_choice = -1;
                    } else {
                        settings_game = selected; settings_open = request_settings = true; play_choice = -1;
                    }
                } else if (focus == LauncherFocus::Cartridge) {
                    if (play_choice < 0) play_choice = selected;
                } else if (focus == LauncherFocus::Flags) {
                    if (idle && focus_flag != rom_language[selected]) choose_revision(selected, focus_flag);
                } else if (focus == LauncherFocus::Romhack) {
                    if (idle) {
                        if (gsr_collection::loaded_romhacks(root, selected).empty()) romhack_pick = selected;
                        else { romhack_menu = selected; romhack_open = request_romhack = true; }
                    }
                } else if (focus == LauncherFocus::GreenCape) {
                    if (idle) toggle_green_cape();
                } else if (focus == LauncherFocus::BottomBar) {
                    if (preview.empty()) notes.request();
                    notes_open = request_notes = true; play_choice = -1;
                }
            };
            const auto back_or_quit = [&] {
                if (focus != LauncherFocus::Cartridge) focus = LauncherFocus::Cartridge;
                else alive = false;
            };
            if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                const auto key = event.key.keysym.sym;
                if (key == SDLK_LEFT || key == SDLK_a) move_horizontal(-1);
                if (key == SDLK_RIGHT || key == SDLK_d) move_horizontal(1);
                if (key == SDLK_UP || key == SDLK_w) move_vertical(-1);
                if (key == SDLK_DOWN || key == SDLK_s) move_vertical(1);
                if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) activate_focused();
                if (key == SDLK_ESCAPE) back_or_quit();
            }
            if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_LEFT) move_horizontal(-1);
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) move_horizontal(1);
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP) move_vertical(-1);
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_DOWN) move_vertical(1);
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_A) activate_focused();
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_B) back_or_quit();
            }
            if (event.type == SDL_CONTROLLERAXISMOTION && event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                const int direction = event.caxis.value > 16000 ? 1 : event.caxis.value < -16000 ? -1 : 0;
                if (direction && direction != axis_direction) move_horizontal(direction);
                axis_direction = direction;
            }
            if (event.type == SDL_CONTROLLERAXISMOTION && event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                const int direction = event.caxis.value > 16000 ? 1 : event.caxis.value < -16000 ? -1 : 0;
                if (direction && direction != axis_y_direction) move_vertical(direction);
                axis_y_direction = direction;
            }
            if (event.type == SDL_MOUSEMOTION &&
                !green_cape_box.contains(float(event.motion.x), float(event.motion.y))) {
                for (int i = 0; i < 2; ++i) if (cartridge_boxes[i].contains(float(event.motion.x), float(event.motion.y))) {
                    selected = i; focus = LauncherFocus::Cartridge;
                }
            }
            int flag_hit = -1, flag_game = -1;
            if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT)
                for (int game = 0; game < 2; ++game)
                    for (int flag = 0; flag < gsr_launcher::kMaxRevisions; ++flag)
                        if (gsr_launcher::kGames[game].rom_sha1s[flag] &&
                            flag_boxes[game][flag].contains(float(event.button.x),float(event.button.y))) {
                            flag_hit = flag; flag_game = game;
                        }
            int romhack_hit = -1;
            if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT)
                for (int game = 0; game < 2; ++game)
                    if (romhack_boxes[game].contains(float(event.button.x), float(event.button.y))) romhack_hit = game;
            if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                green_cape_box.contains(float(event.button.x), float(event.button.y))) {
                if (idle) {
                    selected = 1;
                    focus = LauncherFocus::GreenCape;
                    toggle_green_cape();
                }
            } else if (flag_hit >= 0) {
                if (idle && flag_hit != rom_language[flag_game]) choose_revision(flag_game, flag_hit);
            } else if (romhack_hit >= 0) {
                // The romhacks already loaded, to pick from; with none yet,
                // straight to the file window.
                if (idle) {
                    selected = romhack_hit;
                    if (gsr_collection::loaded_romhacks(root, romhack_hit).empty()) romhack_pick = romhack_hit;
                    else { romhack_menu = romhack_hit; romhack_open = request_romhack = true; }
                }
            } else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
                for (int i = 0; i < 2; ++i) if (cartridge_boxes[i].contains(float(event.button.x), float(event.button.y))) {
                    selected = i; if (play_choice < 0) play_choice = i;
                }
            }
        }
        if (!alive) break;
        if (play_choice >= 0 && preview.empty()) {
            pending_choice = play_choice;
            play_choice = -1;
            error.clear();
        }
        // "Load another romhack" (or the Romhack button with none loaded):
        // the file window, then the picked hack is the game's revision.
        if (romhack_pick >= 0 && preview.empty() && !build.running && building_choice < 0) {
            const int game = romhack_pick; romhack_pick = -1;
            int revision = -1;
            std::string problem;
            if (gsr_collection::load_romhack(window, root, game, revision, problem)) choose_revision(game, revision);
            else if (!problem.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Romhack", problem.c_str(), window);
        }
        if (import_pick) {
            import_pick = false;
            std::string done, problem;
            if (preview.empty() && !build.running && building_choice < 0) {
                if (gsr_collection::import_emulator_save(window, root, done, problem))
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Import emulator save", done.c_str(), window);
                else if (!problem.empty())
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Import emulator save", problem.c_str(), window);
            }
        }
#ifndef __ANDROID__
        if (previous_pick) {
            previous_pick = false;
            fs::path folder;
            std::string problem;
            try {
                if (previous_version::pick_folder(window, root.parent_path(), folder, problem))
                    previous_import.start(previous_version::find_version(folder, root), root);
            } catch (const std::exception& failure) { problem = failure.what(); }
            if (!problem.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled", problem.c_str(), window);
            // Nothing picked on the first start: back to the question.
            if (!previous_import.active() && previous_pick_from_prompt)
                previous_prompt_open = request_previous_prompt = true;
            continue;
        }
#endif
        // Use one completion snapshot so a check finishing between these calls
        // cannot launch the child before presenting the available release.
        const bool updates_done = updates.done();
        bool dialog_open = settings_open || notes_open || romhack_open ||
            confirm_build >= 0 || music_prompt_open;
#ifdef __ANDROID__
        dialog_open |= files_prompt_open;
#else
        dialog_open |= previous_prompt_open || importing;
#endif
        if (updates_done && !downloading_update && !dialog_open && !hidden &&
            !build.running && building_choice < 0 && insertion_choice < 0 &&
            !child.running() && updates.take(release)) {
            const bool automatic = collection_update::can_install(root, release);
            std::string message = gsr_launcher::trf("Golden Sun Recompiled %s is available.", release.tag.c_str());
#ifdef __ANDROID__
            if (automatic) message += std::string("\n\n") + gsr_launcher::lt("Android will ask you to confirm the installation.");
#endif
            const SDL_MessageBoxButtonData buttons[] = {
                {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 2, gsr_launcher::lt("Install update")},
                {0, 1, gsr_launcher::lt("Open GitHub")},
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, gsr_launcher::lt("Not now")}
            };
            const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_INFORMATION, window, gsr_launcher::lt("New release available"),
                                           message.c_str(), automatic ? 3 : 2,
                                           automatic ? buttons : buttons + 1, nullptr};
            int answer = 0;
            if (SDL_ShowMessageBox(&dialog, &answer) == 0 && answer > 0) {
                pending_choice = build_choice = built_previous = -1;
                if (answer == 2) {
                    update_download.start(root, release);
                    continue;
                }
                if (SDL_OpenURL(gsr_online::release_page(release.tag).c_str()) != 0)
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Open GitHub", SDL_GetError(), window);
            }
        }
        // An unbuilt game also waits for the other game's check, to know
        // whether to offer building both.
        if (!downloading_update && pending_choice >= 0 && updates_done && !checking_builds[pending_choice] &&
            (built[pending_choice] || !checking_builds[1 - pending_choice])) {
            const int choice = pending_choice; pending_choice = -1;
            const auto game = gsr_session::game_root(root, choice);
            if (!built[choice]) {
                confirm_build = play_game = choice;
                play_after_build = true;
                then_build = -1;
                offer_both_builds = !built[1 - choice];
                reduced_build = false; request_build_dialog = true;
            } else {
                fs::path rom;
                const bool skip_rom_check = gsr_collection::skip_rom_check_on(root, choice);
                // "Skip the ROM check": ask for the ROM to play every time.
                const bool prepared = gsr_collection::prepare_rom(window, root, choice, rom, error,
                        skip_rom_check, skip_rom_check ? "The ROM to PLAY - " : "", true);
                if (prepared && gsr_collection::rom_language(root, choice) != rom_language[choice]) {
                    // The picked ROM switched revision (Reloaded or back):
                    // that one has its own build, so check it, then play.
                    rom_language[choice] = gsr_collection::rom_language(root, choice);
                    refresh_builds();
                    pending_choice = choice;
                } else if (prepared && runtime_saves_in_saves(game, choice, error)) {
                    fade_only = false;
                    insertion_choice = selected = choice;
                    insertion_started = double(SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
                    insertion_scale = gbarecomp::cartridge_art::pulse(insertion_started);
                }
                if (!error.empty())
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
                        gsr_launcher::lt("Game preparation"), error.c_str(), window);
            }
        }
        if (!downloading_update && build_choice >= 0 && !build.running && building_choice < 0 && preview.empty()) {
            const int choice = build_choice; build_choice = -1;
            const int finished = built_previous; built_previous = -1;
            fs::path rom, clean;
            error.clear();
            // "Skip the ROM check": the clean ROM is asked for first, the
            // played ROM after; the build uses the clean one.
            if (gsr_collection::clean_build_rom(window, root, choice, clean, error) &&
                gsr_collection::prepare_rom(window, root, choice, rom, error, !clean.empty(),
                                            !clean.empty() ? "Step 2 of 2 - the ROM to PLAY (patched or clean) - " : "",
                                            clean.empty(), finished)) {
                // A picked ROM that switched revision (Reloaded) is itself a
                // supported ROM: the build comes from it, not the clean one.
                const int revision = gsr_collection::rom_language(root, choice);
                if (revision != rom_language[choice]) rom_language[choice] = revision;
                else if (!clean.empty()) rom = clean;
                if (builder.start(root, choice, rom, error, reduced_build)) {
                    building_language = gsr_collection::rom_language(root, choice);
                    building_choice = selected = choice;
                    continue;
                }
            }
            play_after_build = false; then_build = play_game = -1;
            if (!error.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
                gsr_collection::build_popup_text().build_title,
                error.c_str(), window);
        }
        const double elapsed = double(SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
        const double transition_duration = fade_only ? fade_duration : insertion_duration;
        if (insertion_choice >= 0 && elapsed - insertion_started >= transition_duration) {
            const int choice = insertion_choice;
            insertion_choice = -1;
            if (child.start(root, choice, error, &settings[choice])) { hidden = true; SDL_HideWindow(window); }
        }
        if (hidden) {
            // A game plays: sleep until it ends or an event arrives.
            if (child.watched()) SDL_WaitEvent(nullptr);
            else SDL_Delay(30);
            continue;
        }
        const float transition_progress = preview_insertion >= 0 ? preview_insertion :
            insertion_choice >= 0 ? std::clamp(float((elapsed - insertion_started) / transition_duration), 0.0f, 1.0f) : -1;
        const float opacity = startup_opacity(transition_progress, fade_only);
        if (native_fade && opacity != window_opacity) {
            native_fade = SDL_SetWindowOpacity(window, opacity) == 0;
            window_opacity = opacity;
        }
        if (pending_choice >= 0) selected = pending_choice;
        if (reload_fonts) {  // the language changed (load_font's order)
            reload_fonts = false;
            io.Fonts->Clear();
            body = load_font(io, false); heading = load_font(io, true);
            ImGui_ImplSDLRenderer2_DestroyFontsTexture();  // NewFrame makes it again
        }
        ImGui_ImplSDLRenderer2_NewFrame(); ImGui_ImplSDL2_NewFrame(); ImGui::NewFrame();
        gbarecomp::touch_ui::drag_scroll(window);
        const float width = io.DisplaySize.x, height = io.DisplaySize.y;
        const float scale = std::min(width / 820.0f, height / 640.0f);
        const float center = width / 2, footer = height - 104 * scale;
        auto* draw = ImGui::GetBackgroundDrawList();
        draw->AddImage(reinterpret_cast<ImTextureID>(background.texture), {0, 0}, {width, height});
        draw->AddRectFilledMultiColor({0, 0}, {width, 214 * scale}, IM_COL32(4, 9, 13, 150), IM_COL32(4, 9, 13, 150), 0, 0);
        const bool starting = preview_insertion >= 0 || insertion_choice >= 0;
        const bool checking = (pending_choice >= 0 && (!updates.done() || checking_builds[pending_choice] ||
                                (!built[pending_choice] && checking_builds[1 - pending_choice]))) ||
                              checking_build_result;
        const float logo_width = std::min({width * 0.68f, 400 * scale, 140 * scale * logo.width / logo.height});
        const float logo_height = logo_width * logo.height / logo.width;
        const float logo_top = 14 * scale;
        draw->AddImage(reinterpret_cast<ImTextureID>(logo.texture), {center - logo_width / 2, logo_top}, {center + logo_width / 2, logo_top + logo_height});
        // Message from Jim, between the logo and the heading: the built-in
        // one until GitHub's arrives.
        if (std::string fetched; online_message.take(fetched)) jim_message = message_from_jim(fetched);
        if (!jim_message.empty())
            wrapped_centered_text(draw, body, 15 * scale, center, 158 * scale, std::min(width - 40 * scale, 760 * scale), 2,
                                  IM_COL32(236, 222, 182, 255), jim_message);
        golden_title(draw, heading, 24 * scale, center, 186 * scale, gsr_launcher::lt("Choose Your Adventure"));
        const double seconds = preview.empty() ? elapsed : 1.0;
        const float pulse = gbarecomp::cartridge_art::pulse(seconds);
        const int inserting = preview_insertion >= 0 ? preview_choice : fade_only ? -1 : insertion_choice;
        const float insertion_progress = transition_progress;
        for (auto& game_flags : flag_boxes) for (auto& flag_box : game_flags) flag_box = {};
        for (auto& romhack_box : romhack_boxes) romhack_box = {};
        green_cape_box = {};
        for (int i = 0; i < 2; ++i) {
            const float x = width * (i ? 0.75f : 0.25f);
            cartridge_boxes[i] = {{i ? center : 0, 208 * scale}, {i ? width : center, footer}};
            golden_title(draw, heading, 29 * scale, x, 232 * scale, gsr_launcher::lt(gsr_launcher::kGames[i].stem));
            const Texture& image = cartridges[i];
            const float base_width = std::min(width * 0.36f, 184 * scale * image.width / image.height);
            const float starting_scale = preview_insertion >= 0 ? pulse : insertion_scale;
            const float sprite_scale = inserting == i ? 1 + (starting_scale - 1) * (1 - smootherstep(insertion_progress / 0.4f)) :
                selected == i ? pulse : 1;
            const float image_width = base_width * sprite_scale;
            const float image_height = image_width * image.height / image.width;
            // Leave room for the higher lift without crossing the game title.
            float image_y = 369 * scale;
            float opacity = inserting >= 0 && inserting != i ? 1 - 0.5f * smootherstep(insertion_progress / 0.25f) : 1.0f;
            if (inserting == i) {
                const auto pose = insertion_pose(insertion_progress, height - image_y + image_height / 2, scale);
                image_y += pose.offset; opacity = pose.opacity;
            }
            // Full width: with no divider, a glow cut at the middle would show a hard edge.
            draw->PushClipRect({0, 200 * scale}, {width, footer}, true);
            // The selected cartridge's glow, motes and bounce (cartridge_art.h,
            // shared with the game's black cover); otherwise the cartridge alone.
            namespace art = gbarecomp::cartridge_art;
            const art::Glow no_glow;
            for (const art::Piece& piece : art::selected(i, x, image_y, image_width, image_height,
                     selected == i && image.glow ? image.glow_info : no_glow, scale, seconds, opacity)) {
                const ImU32 color = IM_COL32(piece.r, piece.g, piece.b, piece.a);
                if (piece.kind == art::Piece::Dot)
                    draw->AddCircleFilled({piece.x0, piece.y0}, piece.x1, color, piece.segments);
                else
                    draw->AddImage(reinterpret_cast<ImTextureID>(piece.kind == art::Piece::Image ? image.texture : image.glow),
                                   {piece.x0, piece.y0}, {piece.x1, piece.y1}, {0, 0}, {1, 1}, color);
            }
            draw->PopClipRect();
            if (!starting) {
                const auto game = gsr_session::game_root(root, i);
                const auto& identity = gsr_launcher::kGames[i];
                std::string label = build.running && building_choice == i ? gsr_launcher::lt("Building...") :
                    checking_builds[i] ? gsr_launcher::lt("Checking build...") : build_label(game, i, built[i]);
                // A chosen romhack is named here, its button being one for all.
                if (gsr_launcher::rom_in_romhack_menu(identity, rom_language[i]))
                    label = std::string(identity.rom_names[rom_language[i]]) + " - " + label;
                const ImU32 label_color = built[i] ? IM_COL32(188, 218, 195, 255) : IM_COL32(241, 194, 78, 255);
                centered_text(draw, body, 20 * scale, x, 460 * scale, label_color, label.c_str());
                // Hidden during a build, whose progress line runs across here.
                if (!build.running) {
                    // The language flags under the build status, in rows, one button each,
                    // and below them the Romhack button for the game's romhacks;
                    // the chosen one glows and bounces as the selected cartridge.
                    namespace art = gbarecomp::cartridge_art;
                    const float flag_w = 30 * scale, flag_h = 20 * scale, gap = 14 * scale;
                    const float flags_top = 495 * scale, row_step = 28 * scale;  // the first row's centre
                    const bool interactive = !settings_open && !notes_open && !music_prompt_open && !romhack_open;
                    const int revisions = gsr_launcher::rom_revision_count(identity);
                    const auto shown_flags = flag_revisions(i);
                    const int flag_count = static_cast<int>(shown_flags.size());
                    const bool has_romhacks = game_has_romhacks(i);
                    const int flag_rows = (flag_count + kFlagsPerRow - 1) / kFlagsPerRow;
                    // The pulse of a chosen flag or romhack: a flag is small beside
                    // a cartridge, so three times the cartridge's (kFlagPulse).
                    constexpr float kFlagPulse = 3;
                    const float chosen_grow = 1 + (pulse - 1) * kFlagPulse;
                    if (has_romhacks) {
                        const float button_w = romhack_button_width(heading, scale);
                        const float left = x - button_w / 2, button_y = flags_top + (flag_rows - 1) * row_step + 29 * scale;
                        const Box hit{{left - 4 * scale, button_y - flag_h / 2 - 4 * scale},
                                      {left + button_w + 4 * scale, button_y + flag_h / 2 + 4 * scale}};
                        const bool chosen = gsr_launcher::rom_in_romhack_menu(identity, rom_language[i]);
                        const bool hover = interactive && ImGui::IsMouseHoveringRect(hit.min, hit.max, false);
                        const bool focused = interactive && focus == LauncherFocus::Romhack && selected == i;
                        romhack_boxes[i] = draw_romhack_button(draw, heading, left, button_y, scale, chosen,
                                                               hover || focused || (romhack_open && romhack_menu == i),
                                                               chosen ? chosen_grow : 1);
                        if (focused) {
                            draw->AddRect(hit.min, hit.max, IM_COL32(255, 224, 128, 235), 6 * scale, 0, 2.0f * scale);
                        }
                        if (hover) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                            std::string tip = chosen ? gsr_launcher::trf("Playing %s", identity.rom_names[rom_language[i]]) + "\n" : "";
                            tip += gsr_launcher::lt("Romhacks:");
                            for (int f = 0; f < revisions; ++f)
                                if (gsr_launcher::rom_in_romhack_menu(identity, f)) tip += std::string(" ") + identity.rom_names[f] + ",";
                            tip.back() = '.';
                            ImGui::SetTooltip("%s", tip.c_str());
                        }
                        if (i == 1 && !checking) {
                            constexpr const char* name = "Green Cape Felix";
                            constexpr const char* credit = "by 0rangaStang";
                            const float y = button_y + 25 * scale;
                            const float name_size = 16 * scale, credit_size = 13 * scale;
                            const float name_w = body->CalcTextSizeA(name_size, FLT_MAX, 0, name).x;
                            const float credit_w = body->CalcTextSizeA(credit_size, FLT_MAX, 0, credit).x;
                            const float square = 16 * scale;
                            const float row_w = square + name_w + credit_w + 14 * scale;
                            const float x0 = x - row_w / 2;
                            green_cape_box = {{x0 - 8 * scale, y - 14 * scale},
                                              {x0 + row_w + 8 * scale, y + 14 * scale}};
                            const bool over = interactive && !cape_download &&
                                ImGui::IsMouseHoveringRect(green_cape_box.min, green_cape_box.max, false);
                            const ImU32 gold = IM_COL32(255, 224, 128, 235);
                            if (over || (interactive && focus == LauncherFocus::GreenCape))
                                draw->AddRect(green_cape_box.min, green_cape_box.max, gold,
                                              5 * scale, 0, 1.8f * scale);
                            const ImVec2 box{x0, y - square / 2};
                            const ImVec2 end{box.x + square, box.y + square};
                            draw->AddRectFilled(box, end, IM_COL32(16, 29, 27, 245), 3 * scale);
                            draw->AddRect(box, end, gold, 3 * scale, 0, 1.4f * scale);
                            if (green_cape) {
                                const ImVec2 tick[] = {{box.x + 3 * scale, y},
                                    {box.x + 7 * scale, y + 4 * scale}, {box.x + 13 * scale, y - 4 * scale}};
                                draw->AddPolyline(tick, 3, IM_COL32(160, 231, 153, 255), 0, 2 * scale);
                            }
                            draw->AddText(body, name_size, {end.x + 6 * scale, y - name_size / 2}, gold, name);
                            draw->AddText(body, credit_size, {x0 + row_w - credit_w, y - credit_size / 2},
                                          IM_COL32(210, 221, 204, 255), credit);
                            if (over) {
                                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                                ImGui::SetTooltip("%s", gsr_launcher::lt("Downloads the field and battle sprites on first use."));
                            }
                            if (cape_download || green_cape_problem)
                                centered_text(draw, body, 13 * scale, x, y + 14 * scale,
                                    IM_COL32(234, 224, 195, 255),
                                    cape_download ? gsr_launcher::lt("Downloading sprites...") : green_cape_problem);
                        }
                    }
                    for (int slot = 0; slot < flag_count; ++slot) {
                        const int f = shown_flags[slot];
                        const int row = slot / kFlagsPerRow, column = slot % kFlagsPerRow;
                        const int in_row = std::min(kFlagsPerRow, flag_count - row * kFlagsPerRow);
                        const float fx = x + (column - (in_row - 1) / 2.0f) * (flag_w + gap);
                        const float flag_y = flags_top + row * row_step;
                        flag_boxes[i][f] = {{fx - flag_w / 2 - 4 * scale, flag_y - flag_h / 2 - 4 * scale},
                                         {fx + flag_w / 2 + 4 * scale, flag_y + flag_h / 2 + 4 * scale}};
                        const bool hover = interactive &&
                            ImGui::IsMouseHoveringRect(flag_boxes[i][f].min, flag_boxes[i][f].max, false);
                        const bool focused = interactive && focus == LauncherFocus::Flags && selected == i && focus_flag == f;
                        const Texture& flag = flags[i][f];
                        // A chosen flag's glow is brighter and wider than the
                        // cartridge's (kFlagGlowAlpha, kFlagGlowSpread).
                        constexpr float kFlagGlowAlpha = 1.6f, kFlagGlowSpread = 1.25f;
                        // Either Chinese Lost Age lights up the one Chinese flag.
                        const bool playing = gsr_launcher::rom_same_flag(identity, f, rom_language[i]);
                        const float grow = playing ? chosen_grow : 1;
                        const art::Glow no_glow;
                        for (const art::Piece& piece : art::selected(0, fx, flag_y, flag_w * grow, flag_h * grow,
                                 playing && flag.glow ? flag.glow_info : no_glow, scale, seconds, 1)) {
                            if (piece.kind == art::Piece::Dot) {
                                draw->AddCircleFilled({piece.x0, piece.y0}, piece.x1,
                                    IM_COL32(piece.r, piece.g, piece.b, piece.a), piece.segments);
                            } else if (piece.kind == art::Piece::GlowImage) {
                                const float cx = (piece.x0 + piece.x1) / 2, cy = (piece.y0 + piece.y1) / 2;
                                const float hw = (piece.x1 - piece.x0) / 2 * kFlagGlowSpread;
                                const float hh = (piece.y1 - piece.y0) / 2 * kFlagGlowSpread;
                                const int alpha = std::min(255, int(piece.a * kFlagGlowAlpha));
                                draw->AddImage(reinterpret_cast<ImTextureID>(flag.glow), {cx - hw, cy - hh},
                                               {cx + hw, cy + hh}, {0, 0}, {1, 1},
                                               IM_COL32(piece.r, piece.g, piece.b, alpha));
                            } else {
                                draw->AddImage(reinterpret_cast<ImTextureID>(flag.texture),
                                               {piece.x0, piece.y0}, {piece.x1, piece.y1}, {0, 0}, {1, 1},
                                               IM_COL32(piece.r, piece.g, piece.b, piece.a));
                            }
                        }
                        if (focused) {
                            draw->AddRect(flag_boxes[i][f].min, flag_boxes[i][f].max,
                                          IM_COL32(255, 224, 128, 240), 4 * scale, 0, 2.0f * scale);
                        }
                        if (hover) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                            ImGui::SetTooltip("%s ROM", identity.rom_names[f]);
                        }
                    }
                }
            }
        }
        if (build.running) {
            // The bottom band, top to bottom: the step (gold), the time
            // against the last build, the bar, then what the build is doing
            // or why it has gone quiet (collection_build.h build_feedback).
            const auto feedback = gsr_collection::build_feedback(build);
            const float text_width = width - 72 * scale;
            const std::string title = std::string(gsr_launcher::lt("Building")) + " " + gsr_launcher::lt(gsr_launcher::kGames[building_choice].stem);
            wrapped_centered_text(draw, body, 18 * scale, center, height - 103 * scale, text_width, 1,
                                  IM_COL32(241, 194, 78, 255),
                                  title + (build.stage.empty() ? "..." : ": " + gsr_collection::build_stage_text(build.stage)));
            wrapped_centered_text(draw, body, 16 * scale, center, height - 80 * scale, text_width, 1,
                                  IM_COL32(240, 232, 210, 255), feedback.summary);
            const float left = 36 * scale, right = width - left;
            const float top = height - 58 * scale, bottom = top + 12 * scale;
            draw->AddRectFilled({left, top}, {right, bottom}, IM_COL32(22, 13, 35, 255), 6 * scale);
            if (build.total > 0) {
                const float fraction = gsr_launcher::progress_fraction(build.done, build.total);
                draw->AddRectFilled({left, top}, {left + (right - left) * fraction, bottom},
                                    IM_COL32(172, 118, 220, 220), 6 * scale);
            } else {
                const float phase = float(0.5 - 0.5 * std::cos(elapsed));
                const float segment = (right - left) / 4;
                const float at = left + (right - left - segment) * phase;
                draw->AddRectFilled({at, top}, {at + segment, bottom}, IM_COL32(172, 118, 220, 220), 6 * scale);
            }
            // A warning takes both lines under the bar (it says how to go on;
            // a click opens the log); otherwise the activity and the controls.
            build_log_box = {};
            const bool warning = feedback.level > 0;
            if (!feedback.detail.empty()) {
                const ImU32 tone = feedback.level == 2 ? IM_COL32(243, 174, 153, 255) :
                                   feedback.level == 1 ? IM_COL32(241, 194, 78, 255) : IM_COL32(200, 192, 220, 255);
                const Box box = wrapped_centered_text(draw, body, 16 * scale, center, height - 42 * scale,
                                                      text_width, warning ? 2 : 1, tone, feedback.detail);
                if (warning) {
                    build_log_box = box;
                    if (ImGui::IsMouseHoveringRect(box.min, box.max, false)) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        ImGui::SetTooltip("%s", gsr_launcher::lt("Open the build log"));
                    }
                }
            }
            if (!warning)
                split_controls(draw, body, 15 * scale, center, height - 21 * scale, IM_COL32(188, 198, 199, 255),
                               gsr_launcher::lt("Keep this window open"), gsr_launcher::lt("Esc / B to cancel"), scale);
        } else if (starting || checking)
            centered_text(draw, body, 18 * scale, center, height - 70 * scale, IM_COL32(221, 218, 195, 255),
                          starting ? gsr_launcher::lt("Starting your adventure...") :
                          pending_choice >= 0 && !updates.done() ? gsr_launcher::lt("Checking for updates...") : gsr_launcher::lt("Checking game build..."));
        if (!error.empty()) centered_text(draw, body, 14 * scale, center, height - 22 * scale, IM_COL32(243, 174, 153, 255), error.c_str());
        // What's New, in the titles' gold, bottom right; hidden while a build
        // or a start uses the bottom of the window.
        notes_box = {};
        import_box = {};
        if (!build.running && !starting && !checking) {
            // Import emulator save, top left, drawn like What's New.
            const char* import_label = gsr_launcher::lt("Import emulator save");
            const float import_size = 18 * scale;
            const ImVec2 import_text = heading->CalcTextSizeA(import_size, FLT_MAX, 0, import_label);
            const ImVec2 import_at{18 * scale, 16 * scale};
            import_box = {{0, 0}, {import_at.x + import_text.x + 8 * scale, import_at.y + import_text.y + 6 * scale}};
            golden_title(draw, heading, import_size, import_at.x + import_text.x / 2, import_at.y, import_label);
            const bool import_focused = !settings_open && !notes_open && !music_prompt_open && !romhack_open &&
                focus == LauncherFocus::TopBar && focus_top == 0;
            const bool import_hovered = !settings_open && !notes_open &&
                ImGui::IsMouseHoveringRect(import_box.min, import_box.max, false);
            if (import_hovered || import_focused) {
                draw->AddLine({import_at.x, import_at.y + import_text.y + 1 * scale},
                              {import_at.x + import_text.x, import_at.y + import_text.y + 1 * scale},
                              IM_COL32(241, 194, 78, 255), 1.4f * scale);
                if (import_focused)
                    draw->AddRect({import_at.x - 6 * scale, import_at.y - 4 * scale},
                                  {import_at.x + import_text.x + 6 * scale, import_at.y + import_text.y + 4 * scale},
                                  IM_COL32(255, 224, 128, 220), 5 * scale, 0, 1.8f * scale);
                if (import_hovered) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::SetTooltip("%s", gsr_launcher::lt("Use a save from mGBA, VisualBoyAdvance or RetroArch"));
                }
            }
            const std::string version = std::string(gsr_launcher::lt("Version ")) + gsr_online::kReleaseVersion;
            const float version_size = 14 * scale;
            const ImVec2 version_text = body->CalcTextSizeA(version_size, FLT_MAX, 0, version.c_str());
            if (error.empty())
                draw->AddText(body, version_size, {18 * scale, height - 16 * scale - version_text.y},
                              IM_COL32(188, 198, 199, 255), version.c_str());
            const char* label = gsr_launcher::lt("What's New!");
            const float size = 18 * scale;
            const ImVec2 text = heading->CalcTextSizeA(size, FLT_MAX, 0, label);
            const ImVec2 at{width - 18 * scale - text.x, height - 16 * scale - text.y};
            notes_box = {{at.x - 8 * scale, at.y - 6 * scale}, {width, height}};
            golden_title(draw, heading, size, at.x + text.x / 2, at.y, label);
            const bool notes_focused = !settings_open && !notes_open && !music_prompt_open && !romhack_open &&
                focus == LauncherFocus::BottomBar;
            const bool notes_hovered = !settings_open && !notes_open &&
                ImGui::IsMouseHoveringRect(notes_box.min, notes_box.max, false);
            if (notes_hovered || notes_focused) {
                draw->AddLine({at.x, at.y + text.y + 1 * scale}, {at.x + text.x, at.y + text.y + 1 * scale},
                              IM_COL32(241, 194, 78, 255), 1.4f * scale);
                if (notes_focused)
                    draw->AddRect({at.x - 6 * scale, at.y - 4 * scale},
                                  {at.x + text.x + 6 * scale, at.y + text.y + 4 * scale},
                                  IM_COL32(255, 224, 128, 220), 5 * scale, 0, 1.8f * scale);
                if (notes_hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
        }
        // A generous hit target surrounds the small, vector-drawn gold cog.
        const float cog_size = std::max(42 * scale, gbarecomp::touch_ui::min_target(window));
        settings_box = {{width - 12 * scale - cog_size, 12 * scale}, {width - 12 * scale, 12 * scale + cog_size}};
        ImGui::SetNextWindowPos(settings_box.min);
        ImGui::SetNextWindowSize({cog_size, cog_size});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("##settings_cog", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
        if (ImGui::InvisibleButton("Settings", {cog_size, cog_size}) &&
            !downloading_update && !starting && !checking && !build.running) {
            settings_game = selected; settings_open = request_settings = true;
        }
        const bool cog_focused = !settings_open && !notes_open && !music_prompt_open && !romhack_open &&
            !downloading_update && !starting && !checking && !build.running &&
            focus == LauncherFocus::TopBar && focus_top == 1;
        const bool cog_hovered = ImGui::IsItemHovered() || cog_focused;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", gsr_launcher::lt("Settings (F2 / Start)"));
        auto* cog = ImGui::GetWindowDrawList();
        const ImVec2 cog_center{width - 33 * scale, 33 * scale};
        const ImU32 bronze = IM_COL32(117, 67, 17, 255);
        const ImU32 gold = cog_hovered ? IM_COL32(255, 215, 97, 255) : IM_COL32(228, 177, 53, 255);
        if (cog_hovered) {
            cog->AddCircleFilled(cog_center, 20 * scale, IM_COL32(255, 193, 61, 22));
            cog->AddCircleFilled(cog_center, 16 * scale, IM_COL32(255, 219, 112, 18));
        }
        if (cog_focused) {
            cog->AddCircle(cog_center, 20 * scale, IM_COL32(255, 224, 128, 235), 32, 2.0f * scale);
        }
        // Thin teeth and a bevelled annulus keep the icon light at small sizes.
        for (int tooth = 0; tooth < 8; ++tooth) {
            const float angle = tooth * 6.2831853f / 8;
            const ImVec2 radial{std::cos(angle), std::sin(angle)}, tangent{-radial.y, radial.x};
            ImVec2 points[4];
            for (int corner = 0; corner < 4; ++corner) {
                const float r = (corner < 2 ? 8.5f : 13.0f) * scale;
                const float t = (corner == 0 || corner == 3 ? -1.4f : 1.4f) * scale;
                points[corner] = {cog_center.x + radial.x * r + tangent.x * t, cog_center.y + radial.y * r + tangent.y * t};
            }
            cog->AddConvexPolyFilled(points, 4, bronze);
            cog->AddLine(points[0], points[3], IM_COL32(255, 232, 151, 255), 0.85f * scale);
            cog->AddLine(points[3], points[2], gold, 1.4f * scale);
            cog->AddLine(points[1], points[2], gold, 1.0f * scale);
        }
        cog->AddCircle({cog_center.x, cog_center.y + 0.7f * scale}, 9 * scale, bronze, 48, 3.0f * scale);
        for (int segment = 0; segment < 48; ++segment) {
            const float a0 = segment * 6.2831853f / 48, a1 = (segment + 1) * 6.2831853f / 48;
            const float shine = (1 - std::sin((a0 + a1) / 2)) / 2;
            const ImU32 metal = IM_COL32(int(174 + 81 * shine), int(114 + 112 * shine), int(27 + 105 * shine), 255);
            cog->AddLine({cog_center.x + std::cos(a0) * 9 * scale, cog_center.y + std::sin(a0) * 9 * scale},
                         {cog_center.x + std::cos(a1) * 9 * scale, cog_center.y + std::sin(a1) * 9 * scale}, metal, 2.1f * scale);
        }
        cog->AddCircle(cog_center, 3.7f * scale, bronze, 32, 1.2f * scale);
        cog->PathArcTo(cog_center, 3.7f * scale, 3.45f, 5.5f, 16);
        cog->PathStroke(IM_COL32(255, 231, 150, 255), 0, 0.8f * scale);
        const ImVec2 glint{cog_center.x - 5.8f * scale, cog_center.y - 6.9f * scale};
        cog->AddLine({glint.x - 2 * scale, glint.y}, {glint.x + 2 * scale, glint.y}, IM_COL32(255, 247, 206, 240), 0.75f * scale);
        cog->AddLine({glint.x, glint.y - 1.5f * scale}, {glint.x, glint.y + 1.5f * scale}, IM_COL32(255, 247, 206, 240), 0.75f * scale);
        ImGui::End(); ImGui::PopStyleVar();
        if (request_settings) {
            if (preview.empty()) for (int game = 0; game < 2; ++game) {
                const auto directory = gsr_session::engine(gsr_session::game_root(root, game), game).parent_path();
                view_settings[game] = gsr_collection::load_view_settings(directory);
                trackers[game] = gsr_collection::load_tracker_settings(directory);
            }
            if (preview.empty()) {
                gbarecomp::game_options_load(options_file(1).string());
                tla_custom_battle = gbarecomp::game_option_get(gsr::custom_battle::kOptionKey, gsr::custom_battle::kOptionDefault) != 0;
                gbarecomp::game_options_load(options_file(0).string());
            }
            if (preview.empty()) refresh_music();
            ImGui::OpenPopup("Settings"); request_settings = false;
        }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        // Phones: Settings fills the screen, in two columns (a centred box
        // sized for a PC window left most of a phone empty).
        constexpr bool phone_settings = gbarecomp::touch_ui::kEnabled;
        if (phone_settings) {
            const float margin = gbarecomp::touch_ui::min_target(window) * 0.25f;
            ImGui::SetNextWindowSize({width - 2 * margin, height - 2 * margin}, ImGuiCond_Always);
        } else {
#ifdef GSR_COLLECTION_DEV
            const float settings_height = 510 * scale;
#else
            const float settings_height = std::max(360.0f, 360 * scale);
#endif
            ImGui::SetNextWindowSize({std::min(width - 32, 550 * scale), std::min(height - 32, settings_height)}, ImGuiCond_Always);
        }
        ImGui::PushStyleColor(ImGuiCol_PopupBg, {0.04f, 0.09f, 0.10f, 0.99f});
        ImGui::PushStyleColor(ImGuiCol_Border, {0.70f, 0.53f, 0.20f, 0.75f});
        ImGui::PushStyleColor(ImGuiCol_CheckMark, {0.95f, 0.76f, 0.31f, 1});
        ImGui::PushStyleColor(ImGuiCol_Button, {0.24f, 0.22f, 0.12f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.40f, 0.32f, 0.14f, 1});
        ImGui::PushStyleColor(ImGuiCol_Header, {0.35f, 0.28f, 0.12f, 1});
        ImGui::PushStyleColor(ImGuiCol_FrameBg, {0.12f, 0.20f, 0.20f, 1});
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, {0.25f, 0.30f, 0.22f, 1});
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, {0.35f, 0.28f, 0.12f, 1});
        ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, {0.01f, 0.02f, 0.03f, 0.65f});
        ImGui::PushFont(body);
        const auto keep_popup_open = [](bool open) {
            if (open) return true;
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return false;
        };
        if (ImGui::BeginPopupModal("Settings", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings) && keep_popup_open(settings_open)) {
            if (!phone_settings) {  // a phone's launcher always fills the screen
                bool fullscreen = launcher_fullscreen();
                if (ImGui::Checkbox(gsr_launcher::lt("Fullscreen launcher"), &fullscreen))
                    remember_launcher_fullscreen(fullscreen);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("F11");
                ImGui::Separator();
            }
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Adventure settings"));
            // Interface language, remembered in each game's settings file (both
            // are read; either one holds it).
            {
                const char* kLanguageNames[] = { gsr_launcher::lt("Follow system"), "English", "Español", "Italiano",
                    "Français", "Deutsch", "Português", "Polski", "中文", "日本語" };
                static_assert(std::size(kLanguageNames) == gsr_launcher::kUiLanguages);
                int language = static_cast<int>(gsr_launcher::g_language);
                // As wide as its longest text, "Follow system" in most languages.
                ImGui::SetNextItemWidth(std::max(200 * scale, ImGui::CalcTextSize(kLanguageNames[0]).x +
                                                 ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x));
                if (ImGui::Combo("##launcher_language", &language, kLanguageNames, gsr_launcher::kUiLanguages)) {
                    gsr_launcher::g_language = static_cast<gsr_launcher::UiLanguage>(language);
                    reload_fonts = true;
                    for (int game = 0; game < 2; ++game) {
                        preferences[game].language = gsr_launcher::language_code(gsr_launcher::g_language);
                        if (preview.empty())
                            gsr_session::save_launcher_audio_settings(gsr_session::game_root(root, game), preferences[game]);
                    }
                }
                ImGui::SameLine();
                ImGui::TextUnformatted(gsr_launcher::lt("Interface language"));
            }
            for (int game = 0; game < 2; ++game) {
                if (game) ImGui::SameLine();
                if (ImGui::Selectable(gsr_launcher::lt(gsr_launcher::kGames[game].stem), settings_game == game, ImGuiSelectableFlags_DontClosePopups,
                                      {ImGui::GetContentRegionAvail().x / (game ? 1 : 2) - (game ? 0 : 8),
                                       std::max(28 * scale, gbarecomp::touch_ui::min_target(window))})) settings_game = selected = game;
            }
            ImGui::Separator();
            // Room for the button row under the options (taller on phones).
            const float reserved = phone_settings
                ? ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 3
                : 48 * scale;
            ImGui::BeginChild("Settings options", {0, -reserved},
                              tv_navigation ? ImGuiChildFlags_NavFlattened : ImGuiChildFlags_None);
            const bool two_columns = phone_settings &&
                ImGui::BeginTable("Settings columns", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame);
            if (two_columns) ImGui::TableNextColumn();
            auto& game = settings[settings_game];
            if (settings_game == 0) {
                // Seamless mode lives in The Broken Seal's own game_options.ini,
                // the file next to its program. It is loaded when this page
                // opens, and again before each write so the game's other keys
                // survive.
                bool seamless_on = gbarecomp::game_option_get(gbarecomp::seamless::kOptionKey, 0) != 0;
                if (ImGui::Checkbox(gsr_launcher::lt("Seamless mode"), &seamless_on) && preview.empty()) {
                    gbarecomp::game_options_load(options_file(0).string());
                    gbarecomp::game_option_set(gbarecomp::seamless::kOptionKey, seamless_on ? 1 : 0);
                    if (seamless_on) {
                        const std::string warning = std::string(
                            gsr_launcher::lt("Build The Lost Age before you finish The Broken Seal: Seamless mode can only go on to The Lost Age when it is ready to play.")) +
                            (built[1] ? "" : std::string("\n\n") + gsr_launcher::lt("The Lost Age is not built yet."));
                        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, gsr_launcher::lt("Seamless mode"), warning.c_str(), window);
                    }
                }
                ImGui::TextWrapped("%s", gsr_launcher::lt("At the end of the game, skip the credits, save to the file you are playing and go straight on to The Lost Age."));
                ImGui::Separator();
            }
            {
                // Custom Battle Mode, in each game's own game_options.ini.
                // The loaded options are The Broken Seal's (Seamless mode
                // above). The Lost Age's value was read when the page opened.
                // A click writes The Lost Age's file, then loads The Broken
                // Seal's options back.
                bool custom_battle_on = settings_game == 0
                    ? gbarecomp::game_option_get(gsr::custom_battle::kOptionKey, gsr::custom_battle::kOptionDefault) != 0
                    : tla_custom_battle;
                if (ImGui::Checkbox(gsr_launcher::lt("Choose Battle Mode opponents"), &custom_battle_on) && preview.empty()) {
                    gbarecomp::game_options_load(options_file(settings_game).string());
                    gbarecomp::game_option_set(gsr::custom_battle::kOptionKey, custom_battle_on ? 1 : 0);
                    if (settings_game == 1) {
                        tla_custom_battle = custom_battle_on;
                        gbarecomp::game_options_load(options_file(0).string());
                    }
                }
                ImGui::TextWrapped("%s", gsr_launcher::lt(settings_game == 0
                    ? "In Battle Mode the receptionist lets you choose how many monsters to fight, each one, and whether they match your party's strength. Unfinished saves offer what you could have met so far; Clear Data offers every opponent."
                    : "In the Battle Arena's Monster Battles the receptionist lets you choose how many monsters to fight, each one, and whether they match your party's strength. Saves offer the monsters you have beaten and everything met up to then, bosses once beaten; Clear Data offers every opponent."));
                ImGui::Separator();
            }
            if (settings_game == 1) {
                if (ImGui::Checkbox(gsr_launcher::lt("Import Golden Sun save files"), &preferences[1].gs_save_import) &&
                    preview.empty() && !gsr_session::save_launcher_audio_settings(
                        gsr_session::game_root(root, 1), preferences[1]))
                    error = "Could not save the import preference.";
                ImGui::Separator();
            }
            if (ImGui::Checkbox(gsr_launcher::lt("Skip the ROM check"), &preferences[settings_game].any_rom) &&
                preview.empty() && !gsr_session::save_launcher_audio_settings(
                    gsr_session::game_root(root, settings_game), preferences[settings_game]))
                error = "Could not save the ROM check preference.";
            ImGui::TextWrapped("%s", gsr_launcher::lt("Accept a ROM other than the supported USA/Europe one, such as a translation or a hack. The game is made for the supported ROM; another one may not work."));
            ImGui::Separator();
            if (two_columns) ImGui::TableNextColumn();  // music and view on the right
            ImGui::BeginDisabled(!music_found[settings_game]);
            if (ImGui::Checkbox(gsr_launcher::lt("Enable Music Mod"), &music_on[settings_game]) && preview.empty() &&
                !gsr_collection::set_music_mod(options_file(settings_game), music_on[settings_game]))
                error = "Could not save the Music mod setting.";
            ImGui::EndDisabled();
            if (music_found[settings_game])
                ImGui::TextWrapped("%s", gsr_launcher::lt(settings_game == 1
                    ? "Play the recordings in Music/TLA instead of the game's music, and those in Music/TBS for the songs carried over from The Broken Seal. Sound effects stay the same. Also in game under F1 > Audio."
                    : "Play the recordings in Music/TBS instead of the game's music. Sound effects stay the same. Also in game under F1 > Audio."));
            else
                ImGui::TextWrapped("%s", gsr_launcher::lt(settings_game == 1
                    ? "No music found. Put recordings in Music/TLA (or Music/TBS) next to the launcher to use a music mod."
                    : "No music found. Put recordings in Music/TBS next to the launcher to use a music mod."));
            if (ImGui::Checkbox(gsr_launcher::lt("Enable area music choices"), &area_music_on[settings_game]) && preview.empty() &&
                !gsr_collection::set_music_mod(options_file(settings_game), area_music_on[settings_game],
                                               gbarecomp::kOptionAreaMusic))
                error = "Could not save area music choices.";
            ImGui::TextWrapped("%s", gsr_launcher::lt("Use the track choices saved under F1 > Music for each area. Works with original music and the Music Mod. Off keeps your choices for later."));
            ImGui::Separator();
            auto& view = view_settings[settings_game];
            const char* view_mode_labels[gbarecomp::kViewModeCount];
            for (int i = 0; i < gbarecomp::kViewModeCount; ++i)
                view_mode_labels[i] = gsr_launcher::lt(gbarecomp::kViewModeLabels[i]);
            const char* aspect_labels[gbarecomp::kViewAspectCount];
            for (int i = 0; i < gbarecomp::kViewAspectCount; ++i)
                aspect_labels[i] = gsr_launcher::lt(gbarecomp::kViewAspectLabels[i]);
            bool view_changed = ImGui::Combo(gsr_launcher::lt("View"), &view.mode,
                view_mode_labels, gbarecomp::kViewModeCount);
            ImGui::BeginDisabled(view.mode == 0);
            view_changed |= ImGui::Combo(gsr_launcher::lt("Aspect ratio"), &view.aspect,
                aspect_labels, gbarecomp::kViewAspectCount);
            ImGui::EndDisabled();
            if (view.mode != 0 && view.aspect == gbarecomp::ViewAspectMinimalSharpPixels) view.sharp_pixels = true;
            ImGui::BeginDisabled(view.mode != 0 && view.aspect == gbarecomp::ViewAspectMinimalSharpPixels);
            view_changed |= ImGui::Checkbox(gsr_launcher::lt("Sharp pixels"), &view.sharp_pixels);
            ImGui::EndDisabled();
            ImGui::TextWrapped("%s", gsr_launcher::lt("Aspect ratios fit inside the selected view. Window follows resizing; Pixel-perfect fit adds only enough scenery to fill the window."));
            if (view_changed && preview.empty() &&
                !gsr_collection::save_view_settings(
                    gsr_session::engine(gsr_session::game_root(root, settings_game), settings_game).parent_path(), view))
                error = "Could not save view settings.";
#ifndef __ANDROID__  // phones have no tracker windows (gsr::trackers)
            gsr_collection::tracker_settings(
                trackers[settings_game],
                gsr_session::engine(gsr_session::game_root(root, settings_game), settings_game).parent_path(),
                preview.empty(), error);
#endif
            if (two_columns) ImGui::EndTable();
#ifdef __ANDROID__
            const auto flag_toggle = [&](const char* label, const fs::path& file, bool& state, const char* what) {
                if (!ImGui::Checkbox(label, &state)) return;
                std::error_code ec;
                if (state) {
                    if (!gba::replace_file(file, "1", 1, nullptr)) {
                        state = false;
                        error = std::string("Could not enable ") + what + ".";
                    }
                } else {
                    fs::remove(file, ec);
                    if (ec) {
                        state = true;
                        error = std::string("Could not disable ") + what + ".";
                    }
                }
            };
            flag_toggle(gsr_launcher::lt("Log controller input (both games)"), controller_log_file, controller_log, "controller logging");
            if (mali_test) {
                flag_toggle("0.9.1 graphics calls (Mali test)", mali_safe_gl_file, mali_safe_gl, "0.9.1 graphics calls");
                flag_toggle("Draw straight to window (Mali test)", mali_direct_window_file, mali_direct_window, "direct window drawing");
                flag_toggle("Direct blend settings (Mali test)", mali_direct_blend_file, mali_direct_blend, "direct blend settings");
                flag_toggle("Unbatched sprites & BG shader (Mali test)", mali_simple_shaders_file, mali_simple_shaders, "unbatched sprites and single BG shader");
            }
#endif
            if (ImGui::Checkbox(gsr_launcher::lt("Detailed bug reports"), &game.detailed_reports) &&
                preview.empty() && !gsr_collection::save_settings(root, settings))
                error = "Could not save the bug report setting.";
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", gsr_launcher::lt("Include recent game controls, a replay checkpoint and party HP/PP changes in captures."));
#ifndef __ANDROID__
            ImGui::Separator();
            if (ImGui::Button(gsr_launcher::lt("Import from an older version")) && preview.empty()) {
                previous_pick = true; previous_pick_from_prompt = false;
                settings_open = false;
            }
            ImGui::TextWrapped("%s", gsr_launcher::lt("Copies your ROMs, saves, music, controls and settings from the folder of an older version. Files that are already here are never replaced."));
#endif
#ifdef GSR_COLLECTION_DEV
            ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Save testing"));
            if (ImGui::Checkbox("Use English saves (test copy)", &game.english_save_test) &&
                preview.empty() && !gsr_collection::save_settings(root, settings))
                error = "Could not save the English save testing setting.";
            ImGui::TextWrapped("Each launch starts from a fresh copy of this game's English in-game save. "
                "Your normal saves stay untouched. Test saves and new savestates stay in "
                "Saves/English save tests; existing savestates are not copied.");
            ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
#ifdef _WIN32
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Game options"));
            auto& preference = preferences[settings_game];
            bool preferences_changed = ImGui::Checkbox("Draw the field with the graphics card", &preference.gpu_field);
            ImGui::BeginDisabled(!preference.gpu_field);
            preferences_changed |= ImGui::Checkbox("Graphics card only", &preference.gpu_field_only);
            ImGui::EndDisabled();
            if (!preference.gpu_field) preference.gpu_field_only = false;
            preferences_changed |= ImGui::Checkbox("Copy session ID to clipboard", &preference.copy_session_id_to_clipboard);
            if (preferences_changed && preview.empty() &&
                !gsr_session::save_launcher_audio_settings(gsr_session::game_root(root, settings_game), preference))
                error = "Could not save game options.";
            ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
#endif
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Developer diagnostics"));
            ImGui::Checkbox("Test variables", &game.test_variables);
            ImGui::TextWrapped("Cost probe, host profiler and present cadence are always on in developer launches. Other diagnostics reset when this launcher closes; self-heal RAM can stay enabled independently.");
            ImGui::Spacing();
            for (std::size_t i = 0; i < gsr_collection::test_options.size(); ++i) {
                const auto& option = gsr_collection::test_options[i];
                const bool supported = option.games & (1u << settings_game);
                const bool always_on = gsr::is_developer_performance_option(option.environment);
                ImGui::BeginDisabled(!supported || always_on || (!game.test_variables && i != 0));
                bool shown = supported && (always_on || game.tests[i]);
                if (ImGui::Checkbox(option.label, &shown) && supported) game.tests[i] = shown;
                if (!supported) {
                    ImGui::SameLine();
                    ImGui::TextDisabled(option.games == 1 ? "(The Broken Seal only)" : "(The Lost Age only)");
                }
                if (i == gsr_collection::test_index("TLA_GPU_FIELD_CHECK") &&
                    ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Enables the GPU field renderer for this check.");
                ImGui::EndDisabled();
            }
#endif
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::BeginDisabled(checking_builds[settings_game] || building_choice >= 0);
            if (ImGui::Button(built[settings_game] ? gsr_launcher::lt("Rebuild game") : gsr_launcher::lt("Build game"))) {
                confirm_build = play_game = settings_game;
                offer_both_builds = false; reduced_build = false; request_build_dialog = true;
                play_after_build = true;  // the build window's checkbox, on each time
                then_build = -1;
                settings_open = false; ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
#ifdef __ANDROID__
            // The visible folder in the phone's file manager; without file
            // access, the prompt that asks for it (omitted on Android TVs
            // that have no All files access screen).
            if (gsr_android::has_file_access() || gsr_android::can_ask_file_access()) {
                ImGui::SameLine();
                if (ImGui::Button(gsr_launcher::lt("Open files folder"))) {
                    if (gsr_android::has_file_access()) gsr_android::open_shared_folder();
                    else files_prompt_open = request_files_prompt = true;
                    settings_open = false; ImGui::CloseCurrentPopup();
                }
            }
#endif
            ImGui::SameLine();
            if (ImGui::Button(gsr_launcher::lt("Done"), {90 * scale, 0})) { settings_open = false; ImGui::CloseCurrentPopup(); }
            if (!phone_settings) { ImGui::SameLine(); ImGui::TextDisabled("%s", gsr_launcher::lt("Esc / B to return")); }
            ImGui::EndPopup();
        }
        settings_open = ImGui::IsPopupOpen("Settings");
        if (request_build_dialog) {
            ImGui::OpenPopup("Game build"); request_build_dialog = false;
        }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({std::min(width - 32, 550 * scale), 0}, ImGuiCond_Always);
        if (ImGui::BeginPopupModal("Game build", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
            if (confirm_build < 0) ImGui::CloseCurrentPopup();
            else {
                const auto& text = gsr_collection::build_popup_text();
                ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", text.build_title);
                ImGui::Separator();
                const auto message = gsr_collection::popup_game_names(offer_both_builds ?
                    text.build_question : text.build_single_question, confirm_build);
                ImGui::TextWrapped("%s", message.c_str());
                ImGui::Spacing();
#ifndef __ANDROID__
                // The limits are Windows job objects / Linux cgroups; a phone
                // has neither (the build would refuse to start).
                ImGui::Checkbox(text.build_less_resources, &reduced_build);
                ImGui::TextWrapped("%s", text.build_resource_notice);
                ImGui::Spacing();
#else
                // A phone setting, not a game one: kept the same for both games.
                if (ImGui::Checkbox(text.build_all_cores, &preferences[confirm_build].all_cores_build) &&
                    preview.empty()) {
                    auto& other = preferences[1 - confirm_build];
                    other.all_cores_build = preferences[confirm_build].all_cores_build;
                    for (int game = 0; game < 2; ++game)
                        if (!gsr_session::save_launcher_audio_settings(
                                gsr_session::game_root(root, game), preferences[game]))
                            error = "Could not save the build preference.";
                }
                ImGui::Spacing();
#endif
                // Asked on every build, ticked each time the window opens.
                ImGui::Checkbox(text.build_play_after, &play_after_build);
                ImGui::Spacing();
                bool start_build = ImGui::Button(offer_both_builds ? text.build_both : text.build_start);
                ImGui::SetItemDefaultFocus();
                bool both = offer_both_builds;
                if (offer_both_builds) {
                    ImGui::SameLine();
                    if (ImGui::Button(text.build_one)) { start_build = true; both = false; }
                }
                ImGui::SameLine();
                const bool cancel = ImGui::Button(text.build_cancel);
                if (start_build) {
                    build_choice = confirm_build;
                    then_build = both ? 1 - confirm_build : -1;
                }
                if (start_build || cancel) {
                    confirm_build = -1;
                    if (cancel) { play_after_build = false; then_build = play_game = -1; }
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        if (request_notes) { ImGui::OpenPopup("What's New"); request_notes = false; }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        const float notes_touch_target = gbarecomp::touch_ui::min_target(window);
        if (phone_settings) {
            const float margin = notes_touch_target * 0.25f;
            ImGui::SetNextWindowSize({width - 2 * margin, height - 2 * margin}, ImGuiCond_Always);
        } else {
            ImGui::SetNextWindowSize({std::min(width - 32, 470 * scale), std::min(height - 32, 400 * scale)}, ImGuiCond_Always);
        }
        notes_text_focused = false;
        if (ImGui::BeginPopupModal("What's New", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) &&
                keep_popup_open(notes_open)) {
            const auto status = notes.status();
            std::string tag, text;
            if (status == gsr_collection::ReleaseNotes::Status::Ready) notes.read(tag, text);
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", tag.empty() ? gsr_launcher::lt("What's New")
                                                                           : gsr_launcher::trf("What's new in %s", tag.c_str()).c_str());
            ImGui::Separator();
            const char* release_label = gsr_launcher::lt("Open release page");
            const char* done_label = gsr_launcher::lt("Done");
            const char* return_hint = gsr_launcher::lt("Esc / B to return");
            const auto& style = ImGui::GetStyle();
            const float actions_width = ImGui::GetContentRegionAvail().x;
            const float release_width = ImGui::CalcTextSize(release_label).x + 2 * style.FramePadding.x;
            const float done_width = std::min(actions_width,
                std::max({90 * scale, notes_touch_target, ImGui::CalcTextSize(done_label).x + 2 * style.FramePadding.x}));
            const float row_width = release_width + style.ItemSpacing.x + done_width;
            const bool stack_actions = row_width > actions_width;
            const bool show_return_hint = !phone_settings &&
                row_width + style.ItemSpacing.x + ImGui::CalcTextSize(return_hint).x <= actions_width;
            // Reserve the action rows and separator using the current touch-scaled style.
            const float reserved = ImGui::GetFrameHeightWithSpacing() * (stack_actions ? 2 : 1)
                + style.ItemSpacing.y * 3;
            ImGui::BeginChild("Release notes", {0, -reserved});
            notes_text_focused = ImGui::IsWindowFocused();
            ImGui::PushTextWrapPos(0);
            if (status == gsr_collection::ReleaseNotes::Status::Ready)
                ImGui::TextUnformatted(text.empty() ? gsr_launcher::lt("This release has no notes.") : text.c_str());
            else if (status == gsr_collection::ReleaseNotes::Status::Failed)
                ImGui::TextUnformatted(gsr_launcher::lt("The changelog could not be loaded. Check your internet connection, or open the release page."));
            else
                ImGui::TextUnformatted(gsr_launcher::lt("Loading the latest changelog..."));
            ImGui::PopTextWrapPos();
            ImGui::EndChild();
            ImGui::Separator();
            if (ImGui::Button(release_label) && SDL_OpenURL(gsr_online::release_page(tag).c_str()) != 0)
                error = std::string("Could not open the release page: ") + SDL_GetError();
            if (!stack_actions) ImGui::SameLine();
            if (ImGui::Button(done_label, {done_width, 0})) { notes_open = false; ImGui::CloseCurrentPopup(); }
            if (show_return_hint) { ImGui::SameLine(); ImGui::TextDisabled("%s", return_hint); }
            ImGui::EndPopup();
        }
        notes_open = ImGui::IsPopupOpen("What's New");
        // The Romhack button's list: the romhacks already loaded (the chosen
        // one highlighted), then the file window for another. Opens above the
        // button, in the settings window's colours.
        if (request_romhack) { ImGui::OpenPopup("Romhacks"); request_romhack = false; }
        if (romhack_menu >= 0) {
            const Box& button = romhack_boxes[romhack_menu];
            ImGui::SetNextWindowPos({(button.min.x + button.max.x) / 2, button.min.y}, ImGuiCond_Always, {0.5f, 1.0f});
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * scale, 10 * scale});
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6 * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.4f * scale);
        if (ImGui::BeginPopup("Romhacks", ImGuiWindowFlags_NoSavedSettings) && keep_popup_open(romhack_open)) {
            const int game = romhack_menu;
            const auto& identity = gsr_launcher::kGames[game >= 0 ? game : 0];
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, gsr_launcher::lt("%s romhacks"), gsr_launcher::lt(gsr_launcher::kGames[game].stem));
            ImGui::Separator();
            const float row = std::max(26 * scale, gbarecomp::touch_ui::min_target(window) * 0.6f);
            for (const int revision : gsr_collection::loaded_romhacks(root, game)) {
                const bool chosen = rom_language[game] == revision;
                if (ImGui::Selectable(identity.rom_names[revision], chosen, 0, {220 * scale, row})) {
                    if (!chosen && !build.running && building_choice < 0) choose_revision(game, revision);
                    romhack_open = false;
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable(gsr_launcher::lt("Load another romhack..."), false, 0, {220 * scale, row})) {
                romhack_pick = game;
                romhack_open = false;
            }
            if (!romhack_open) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(3);
        romhack_open = ImGui::IsPopupOpen("Romhacks");
        if (!romhack_open && !request_romhack) romhack_menu = -1;
#ifndef __ANDROID__
        if (request_previous_prompt) { ImGui::OpenPopup("Older version"); request_previous_prompt = false; }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({std::min(width - 32, 520 * scale), 0}, ImGuiCond_Always);
        if (ImGui::BeginPopupModal("Older version", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings) && keep_popup_open(previous_prompt_open)) {
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Did you use an older version?"));
            ImGui::Separator();
            ImGui::TextWrapped("%s", gsr_launcher::lt("Pick its folder to bring over your ROMs, saves, music, controls and settings. The old folder stays as it is. You can also do this later in the cogwheel settings."));
            ImGui::Separator();
            if (ImGui::Button(gsr_launcher::lt("Pick the old folder"))) {
                previous_pick = previous_pick_from_prompt = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button(gsr_launcher::lt("Start fresh"))) {
                if (!gba::replace_file(previous_version::asked_file(root), "1\n", 2, nullptr))
                    error = "Could not remember your answer.";
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        previous_prompt_open = request_previous_prompt || ImGui::IsPopupOpen("Older version");
        if (importing && !ImGui::IsPopupOpen("Importing")) ImGui::OpenPopup("Importing");
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({std::min(width - 32, 520 * scale), 0}, ImGuiCond_Always);
        if (ImGui::BeginPopupModal("Importing", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::TextUnformatted(gsr_launcher::lt("Copying your files..."));
            if (importing) ImGui::TextWrapped("%s", previous_import.file().c_str());
            ImGui::EndPopup();
        }
        const bool previous_busy = previous_prompt_open || previous_pick || importing;
#else
        constexpr bool previous_busy = false;
#endif
        // First launch with a music mod in place: ask once, remember the answer.
        if (request_music_prompt && !settings_open && !notes_open && !previous_busy) {
            ImGui::OpenPopup("Music mod"); request_music_prompt = false;
        }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({std::min(width - 32, 470 * scale), 0}, ImGuiCond_Always);
        if (ImGui::BeginPopupModal("Music mod", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings) && keep_popup_open(music_prompt_open)) {
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Music mod found"));
            ImGui::Separator();
            const char* games = gsr_launcher::lt(music_ask[0] && music_ask[1] ? "The Broken Seal and The Lost Age"
                                               : music_ask[0] ? "The Broken Seal" : "The Lost Age");
            ImGui::TextWrapped("%s", gsr_launcher::trf("The Music folder holds recordings for %s. Play them instead of the game's own music? Sound effects stay the same. You can change this at any time in the cogwheel settings, or in game under F1 > Audio.", games).c_str());
            ImGui::Separator();
            const auto answer = [&](bool on) {
                for (int game = 0; game < 2; ++game) {
                    if (!music_ask[game]) continue;
                    if (!gsr_collection::set_music_mod(options_file(game), on))
                        error = "Could not save the Music mod setting.";
                    music_on[game] = on;
                    music_ask[game] = false;
                }
                ImGui::CloseCurrentPopup();
            };
            if (ImGui::Button(gsr_launcher::lt("Enable Music Mod"))) answer(true);
            ImGui::SameLine();
            if (ImGui::Button(gsr_launcher::lt("Keep the original music"))) answer(false);
            ImGui::EndPopup();
        }
        music_prompt_open = request_music_prompt || ImGui::IsPopupOpen("Music mod");
#ifdef __ANDROID__
        if (request_files_prompt && !music_prompt_open && !settings_open && !notes_open) {
            ImGui::OpenPopup("Your files"); request_files_prompt = false;
        }
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({std::min(width - 32, 520 * scale), 0}, ImGuiCond_Always);
        if (ImGui::BeginPopupModal("Your files", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings) && keep_popup_open(files_prompt_open)) {
            ImGui::TextColored({0.95f, 0.76f, 0.31f, 1}, "%s", gsr_launcher::lt("Your files"));
            ImGui::Separator();
            ImGui::TextWrapped("%s", gsr_launcher::lt("Golden Sun Recompiled can keep your ROMs, saves and music in a folder called \"Golden Sun Recompiled\" on your device, so you can open it with your file manager or from a PC. Put a save there to bring it into The Lost Age, or recordings for the Music mod.\n\nAndroid will ask you to allow \"All files access\" for this app."));
            ImGui::Separator();
            if (ImGui::Button(gsr_launcher::lt("Allow"))) { gsr_android::ask_file_access(); ImGui::CloseCurrentPopup(); }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button(gsr_launcher::lt("Not now"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        files_prompt_open = request_files_prompt || ImGui::IsPopupOpen("Your files");
#endif
        if (downloading_update && !ImGui::IsPopupOpen("Golden Sun Recompiled update"))
            ImGui::OpenPopup("Golden Sun Recompiled update");
        ImGui::SetNextWindowPos({center, height / 2}, ImGuiCond_Always, {0.5f, 0.5f});
        if (ImGui::BeginPopupModal("Golden Sun Recompiled update", nullptr, ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            if (downloading_update)
                ImGui::TextUnformatted(gsr_launcher::lt("Downloading and verifying the update..."));
            else
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopFont(); ImGui::PopStyleColor(10);
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 10, 22, 32, 255); SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        // Compositors without window opacity still get a smooth fade to black.
        // Preview captures use this same fallback without touching desktop opacity.
        if (!native_fade && opacity < 1) {
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, Uint8(255 * (1 - opacity)));
            SDL_RenderFillRect(renderer, nullptr);
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
        }
        if (!preview.empty() && ++preview_frames >= 3) {
            if (!capture_frame(renderer, preview)) { std::fprintf(stderr, "Preview capture failed: %s\n", SDL_GetError()); result = 1; }
            alive = false;
        }
        SDL_RenderPresent(renderer);
#ifdef __ANDROID__
        const bool untouched =
            double(SDL_GetPerformanceCounter() - last_input) / SDL_GetPerformanceFrequency() > 1.0 &&
            insertion_choice < 0 && opacity >= 1;
        // Present waits for the 60 Hz vsync; 25 ms more skips one.
        SDL_Delay(untouched ? 25 : 8);
#else
        SDL_Delay(8);
#endif
    }
    for (auto* controller : controllers) SDL_GameControllerClose(controller);
    ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext();
    return result;
}
} // namespace

int main(int argc, char** argv) {
    SDL_SetMainReady();
#ifndef __ANDROID__
    if (argc == 2 && std::strcmp(argv[1], "--check-update-package") == 0)
        return collection_update::desktop::check_package(executable_file().parent_path());
    bool finished_update = false;
#ifdef _WIN32
    if (argc == 3 && std::strcmp(argv[1], "--install-update") == 0)
        return collection_update::desktop::run_installer(executable_file(), std::strtoul(argv[2], nullptr, 10));
    if (argc == 3 && std::strcmp(argv[1], "--update-finished") == 0) {
        const auto parent = std::strtoul(argv[2], nullptr, 10);
        finished_update = parent && collection_update::desktop::wait_for_exit(parent);
        argc = 1;
    }
#else
    if (argc == 2 && std::strcmp(argv[1], "--update-finished") == 0) {
        finished_update = true;
        argc = 1;
    }
#endif
#endif
    if (argc >= 2 && std::string(argv[1]) == "--session-game") {
        if (argc < 3) return 1;
        try {
            if (std::string(argv[2]) == "BrokenSeal") return gsr_session_main(0, argc, argv);
            if (std::string(argv[2]) == "LostAge") return gsr_session_main(1, argc, argv);
        } catch (const std::exception& error) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Sun Recompiled", error.what(), nullptr);
        }
        return 1;
    }
#ifdef _WIN32
    // Everything this launcher starts finds it by this (handover.h).
    SetEnvironmentVariableW(gbarecomp::handover::kLauncherEnv,
                            std::to_wstring(GetCurrentProcessId()).c_str());
#endif
    fs::path preview;
    int preview_choice = 0;
    float preview_insertion = -1;
    int preview_settings = -1;
    if (argc >= 3 && std::string(argv[1]) == "--preview") {
        preview = fs::path(reinterpret_cast<const char8_t*>(argv[2]));
        for (int i = 3; i < argc; i += 2) {
            if (i + 1 >= argc) return 1;
            const std::string option = argv[i];
            if (option == "--choice" && (std::string(argv[i + 1]) == "0" || std::string(argv[i + 1]) == "1")) preview_choice = argv[i + 1][0] - '0';
            else if (option == "--settings" && (std::string(argv[i + 1]) == "0" || std::string(argv[i + 1]) == "1")) preview_settings = argv[i + 1][0] - '0';
            else if (option == "--insertion") {
                char* end = nullptr;
                preview_insertion = std::strtof(argv[i + 1], &end);
                if (end == argv[i + 1] || *end || !std::isfinite(preview_insertion) || preview_insertion < 0 || preview_insertion > 1) return 1;
            } else return 1;
        }
    } else if (argc > 1) { std::fprintf(stderr, "Usage: GoldenSunCollection [--preview PATH.bmp [--choice 0|1] [--insertion 0..1] [--settings 0|1]]\n"); return 1; }
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) { std::fprintf(stderr, "%s\n", SDL_GetError()); return 1; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    SDL_Window* window = SDL_CreateWindow("Golden Sun Recompiled", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                          820, 640, SDL_WINDOW_RESIZABLE | (preview.empty() ? SDL_WINDOW_SHOWN : SDL_WINDOW_HIDDEN)
#ifdef __ANDROID__
                                          // The whole screen, under no status bar.
                                          | SDL_WINDOW_FULLSCREEN_DESKTOP
#endif
                                          );
    if (!window) { std::fprintf(stderr, "%s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_SetWindowMinimumSize(window, 640, 470);
#ifdef _WIN32
    theme_title_bar(window);
#endif
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) { std::fprintf(stderr, "%s\n", SDL_GetError()); SDL_DestroyWindow(window); SDL_Quit(); return 1; }
    const auto root = collection_root();
#ifndef __ANDROID__
    if (finished_update && collection_update::desktop::packaged_install(root, executable_file())) {
        const auto work = root / collection_update::desktop::kWorkName;
        if (!collection_update::desktop::reparse_point(work))
            collection_update::desktop::discard(work);
    }
#endif
    int result;
    do result = run(window, renderer, root, preview, preview_choice, preview_insertion, preview_settings);
    while (result == kReloadLauncher);
    SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); SDL_Quit();
    return result;
}
