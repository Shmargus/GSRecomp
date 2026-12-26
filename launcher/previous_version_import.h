// Import from an older version: copies the player's own files out of the
// folder of an earlier release, for players who unzip each release into a new
// folder. The launcher's own update keeps these files by itself
// (collection_desktop_update.h). The old folder is only read, and a file that
// already exists here is never replaced.
#pragma once

#include "collection_desktop_update.h"
#include "collection_rom.h"
#include "collection_session.h"
#include "collection_storage.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <shobjidl.h>
#endif

#ifndef __ANDROID__  // an Android update installs over the old app
namespace gsr_collection::previous_version {

struct Result {
    int copied = 0;
    std::vector<std::string> kept;  // different ones were already here
};

inline fs::path asked_file(const fs::path& root) { return root / "local" / "previous-version-asked.txt"; }

inline bool holds_files(const fs::path& folder) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) return true;
    return false;
}

// A freshly unzipped release: nothing of the player's in it yet.
inline bool first_start(const fs::path& root) {
    std::error_code ec;
    return !fs::exists(asked_file(root), ec) && !holds_files(root / "ROMs") &&
           !holds_files(root / "Saves") && !holds_files(root / "Controls");
}

inline bool version_folder(const fs::path& folder) {
    std::error_code ec;
    const auto has = [&](const fs::path& at) {
        return fs::is_directory(at / "The Broken Seal", ec) && fs::is_directory(at / "The Lost Age", ec);
    };
    return has(folder / "games") || has(folder);
}

// The collection folder the player meant: the picked one, or the "Golden Sun
// Recompiled" folder inside it that the release zips hold.
inline fs::path find_version(const fs::path& picked, const fs::path& root) {
    for (const auto& folder : {picked, picked / "Golden Sun Recompiled"}) {
        if (!version_folder(folder)) continue;
        if (fs::equivalent(folder, root))
            throw std::runtime_error(gsr_launcher::lt("That is the folder of this version. Pick the folder of the older one."));
        return fs::canonical(folder);
    }
    throw std::runtime_error(gsr_launcher::lt("No older version was found in that folder. Pick the folder that holds its GoldenSunLauncher."));
}

namespace detail {
struct Copy { fs::path from, to; };

inline void add_file(std::vector<Copy>& files, const fs::path& from, const fs::path& to) {
    if (fs::is_regular_file(from)) files.push_back({from, to});
}
inline void add_folder(std::vector<Copy>& files, const fs::path& from, const fs::path& to) {
    if (!fs::is_directory(from)) return;
    for (const auto& entry : fs::recursive_directory_iterator(from))
        if (entry.is_regular_file()) files.push_back({entry.path(), to / entry.path().lexically_relative(from)});
}

// A save, its files 4-9 and its savestates belong together: they are copied
// as one, or not at all when this version already has other progress there.
inline void add_saves(std::vector<Copy>& files, const fs::path& from, const fs::path& to,
                      std::vector<std::string>& kept) {
    std::vector<Copy> all;
    add_folder(all, from, to);
    const auto progress = [&](const fs::path& file, const fs::path& folder) {
        return file.parent_path() == folder &&
               storage_detail::progress_suffix(storage_detail::lower(storage_detail::text(file.extension())));
    };
    std::map<fs::path, bool> blocked;  // by game: has other progress here
    if (fs::is_directory(to))
        for (const auto& entry : fs::directory_iterator(to)) {
            if (!progress(entry.path(), to)) continue;
            if (!storage_detail::same_bytes(from / entry.path().filename(), entry.path()))
                blocked[entry.path().stem()] = false;
        }
    for (const auto& file : all) {
        const auto found = progress(file.from, from) ? blocked.find(file.from.stem()) : blocked.end();
        if (found == blocked.end()) { files.push_back(file); continue; }
        if (!found->second) kept.push_back("Saves/" + storage_detail::text(found->first));
        found->second = true;
    }
}

// The ROM a game used last is remembered by its full path, which is in the
// old folder: point it at the copy in this one.
inline void carry_last_rom(const fs::path& from, const fs::path& to, const fs::path& root) {
    if (storage_detail::path_present(to)) return;
    std::string line = gsr_launcher::read_text(from);
    rom_detail::trim_newlines(line);
    line.erase(0, line.find_last_of("/\\") + 1);  // npos + 1 is 0: no folder
    if (line.empty()) return;
    const auto rom = root / "ROMs" / fs::path(reinterpret_cast<const char8_t*>(line.c_str()));
    if (!fs::is_regular_file(rom)) return;
    line = storage_detail::text(rom) + "\n";
    gba::replace_file(to, line.data(), line.size(), nullptr);
}
}  // namespace detail

// Copies everything of the player's from `old_root` to `root`. `progress` is
// given each file's name. Throws on the first file that cannot be copied;
// importing again then copies the rest.
template <typename Progress>
Result import_files(const fs::path& old_root, const fs::path& root, Progress progress) {
    Result result;
    std::vector<detail::Copy> files;
    for (const char* folder : {"ROMs", "Controls", "Music"})
        detail::add_folder(files, old_root / folder, root / folder);
    detail::add_saves(files, old_root / "Saves", root / "Saves", result.kept);
    for (const char* file : {"collection-launcher.ini", "broken-seal-language.txt",
                             "lost-age-language.txt", "launcher-fullscreen.txt"})
        detail::add_file(files, old_root / "local" / file, root / "local" / file);
    detail::add_folder(files, old_root / "local" / "save-language-import", root / "local" / "save-language-import");
    std::array<fs::path, 2> from_game, to_game;
    for (int game = 0; game < 2; ++game) {
        from_game[game] = gsr_session::game_root(old_root, game) / "local";
        to_game[game] = gsr_session::game_root(root, game) / "local";
        detail::add_file(files, from_game[game] / "launcher-settings.ini", to_game[game] / "launcher-settings.ini");
        // The files the game keeps beside its program.
        const auto from = gsr_session::engine(gsr_session::game_root(old_root, game), game).parent_path();
        const auto to = gsr_session::engine(gsr_session::game_root(root, game), game).parent_path();
        for (const char* file : {"config.ini", "game_options.ini", "keybinds.ini", "local/green-cape-felix.bin"})
            detail::add_file(files, from / file, to / file);
    }
    for (const auto& file : files) {
        const auto name = storage_detail::text(file.to.lexically_relative(root).generic_u8string());
        progress(name);
        if (storage_detail::path_present(file.to)) {
            // Every release brings its own Music/README.txt.
            if (!storage_detail::same_bytes(file.from, file.to) && name != "Music/README.txt")
                result.kept.push_back(name);
            continue;
        }
        storage_detail::copy_preserving_time(file.from, file.to);
        ++result.copied;
    }
    for (int game = 0; game < 2; ++game)
        detail::carry_last_rom(from_game[game] / "launcher-rom.txt", to_game[game] / "launcher-rom.txt", root);
    return result;
}

// What the player reads afterwards.
inline std::string summary(const Result& result) {
    if (!result.copied && result.kept.empty())
        return gsr_launcher::lt("There was nothing new to bring over from that folder.");
    std::string message = gsr_launcher::lt(result.copied
        ? "Your files from the older version are now in this one. The old folder is unchanged."
        : "Nothing was brought over.");
    if (!result.kept.empty()) {
        message += std::string("\n\n") + gsr_launcher::lt("This version already had its own copy of these, so they were left alone:");
        constexpr std::size_t kListed = 10;
        for (std::size_t i = 0; i < result.kept.size() && i < kListed; ++i) message += "\n" + result.kept[i];
        if (result.kept.size() > kListed) message += "\n...";
    }
    return message;
}

// The import on its own thread: music alone can be hundreds of megabytes.
class Import {
    struct State {
        std::atomic<bool> finished{false};
        std::mutex mutex;
        std::string file, error;
        Result result;
    };
    std::shared_ptr<State> state_;

public:
    bool active() const { return static_cast<bool>(state_); }
    std::string file() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->file;
    }
    void start(const fs::path& old_root, const fs::path& root) {
        state_ = std::make_shared<State>();
        try {
            std::thread([state = state_, old_root, root] {
                try {
                    state->result = import_files(old_root, root, [&](const std::string& name) {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        state->file = name;
                    });
                } catch (const std::exception& failure) { state->error = failure.what(); }
                state->finished = true;
            }).detach();
        } catch (const std::exception& failure) {
            state_->error = failure.what();
            state_->finished = true;
        }
    }
    bool take(Result& result, std::string& error) {
        if (!state_ || !state_->finished) return false;
        result = std::move(state_->result);
        error = std::move(state_->error);
        state_.reset();
        return true;
    }
};

// The system's folder window. False without an error when the player cancels.
inline bool pick_folder(SDL_Window* window, const fs::path& start, fs::path& selected, std::string& error) {
    const std::string title = gsr_launcher::lt("Pick the folder of your older version");
#ifdef _WIN32
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    const HWND owner = SDL_GetWindowWMInfo(window, &info) ? info.info.win.window : nullptr;
    const HRESULT started = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    HRESULT status = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(status)) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        dialog->SetTitle(fs::path(reinterpret_cast<const char8_t*>(title.c_str())).c_str());
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            dialog->SetFolder(item);
            item->Release();
        }
        status = dialog->Show(owner);
        if (SUCCEEDED(status)) status = dialog->GetResult(&item);
        if (SUCCEEDED(status)) {
            PWSTR path = nullptr;
            status = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
            if (SUCCEEDED(status)) { selected = path; CoTaskMemFree(path); }
            item->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(started)) CoUninitialize();
    if (FAILED(status) && status != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        error = "The folder window failed (" + std::to_string(static_cast<unsigned long>(status)) + ").";
    return SUCCEEDED(status);
#else
    (void)window;
    std::string output;
    const auto zenity = rom_detail::program("zenity"), kdialog = rom_detail::program("kdialog");
    bool accepted;
    if (!zenity.empty()) accepted = rom_detail::run_picker(zenity, {"--file-selection", "--directory",
        "--title=" + title, "--filename=" + start.string() + "/"}, output, error);
    else if (!kdialog.empty()) accepted = rom_detail::run_picker(kdialog, {"--title", title,
        "--getexistingdirectory", start.string()}, output, error);
    else { error = "No file chooser was found. Install zenity or kdialog and try again."; return false; }
    if (accepted) selected = fs::path(output);
    return accepted;
#endif
}

}  // namespace gsr_collection::previous_version
#endif
