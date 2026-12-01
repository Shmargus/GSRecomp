// The desktop package is staged beside the launcher so file moves stay on
// the same volume. Only release files are moved, with backups for rollback.
#pragma once

#include "collection_update.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>

#ifdef _WIN32
#include "windows_command_line.h"
#include <bcrypt.h>
#endif

#ifndef __ANDROID__
namespace gsr_collection::desktop_update {
namespace fs = std::filesystem;

inline constexpr char kWorkName[] = ".gsr-update";
#ifdef _WIN32
inline constexpr char kLauncher[] = "GoldenSunLauncher.exe";
inline constexpr char kRunnerName[] = ".gsr-update-runner";
inline constexpr const char* kRuntimeFiles[] = {
    "SDL2.dll", "zlib1.dll", "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"
};

inline HANDLE spawn(const fs::path& program, const std::vector<fs::path>& args,
                    const fs::path& cwd, bool hidden) {
    std::wstring command = gsr::quote_windows_command_arg(program.native());
    for (const auto& arg : args) command += L" " + gsr::quote_windows_command_arg(arg.native());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE,
                        hidden ? CREATE_NO_WINDOW : 0, nullptr, cwd.c_str(), &startup, &process))
        return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

inline bool run_tool(const fs::path& program, const std::vector<fs::path>& args, const fs::path& cwd) {
    const HANDLE process = spawn(program, args, cwd, true);
    if (!process) return false;
    DWORD code = 1;
    const bool ok = WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(process, &code) && code == 0;
    CloseHandle(process);
    return ok;
}

inline bool wait_for_exit(DWORD pid) {
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
    const bool exited = WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0;
    CloseHandle(process);
    return exited;
}

inline bool reparse_point(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}
inline bool verify_digest(const fs::path& archive, const std::string& expected) {
    std::ifstream input(archive, std::ios::binary);
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!input || BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    unsigned char buffer[8192], digest[32];
    while (ok && input) {
        input.read(reinterpret_cast<char*>(buffer), sizeof(buffer));
        const auto count = static_cast<ULONG>(input.gcount());
        if (count) ok = BCryptHashData(hash, buffer, count, 0) >= 0;
    }
    ok = ok && input.eof() && !input.bad() && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return false;
    char hex[65];
    for (std::size_t i = 0; i < sizeof(digest); ++i)
        std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    return expected == hex;
}

#else
inline constexpr char kLauncher[] = "GoldenSunLauncher";

inline pid_t spawn(const fs::path& program, const std::vector<fs::path>& args,
                   const fs::path& cwd, bool quiet) {
    std::vector<std::string> command{program.string()};
    for (const auto& arg : args) command.push_back(arg.string());
    std::vector<char*> argv;
    for (auto& arg : command) argv.push_back(arg.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return -1;
    bool ok = posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str()) == 0;
    if (quiet) {
        for (const int fd : {STDOUT_FILENO, STDERR_FILENO})
            ok = ok && posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", O_WRONLY, 0) == 0;
    }
    pid_t child = -1;
    if (!ok || posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ) != 0)
        child = -1;
    posix_spawn_file_actions_destroy(&actions);
    return child;
}

inline bool run_tool(const fs::path& program, const std::vector<fs::path>& args, const fs::path& cwd) {
    const pid_t child = spawn(program, args, cwd, true);
    if (child < 0) return false;
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

inline bool reparse_point(const fs::path& path) {
    return fs::is_symlink(fs::symlink_status(path));
}
#endif

inline bool packaged_install(const fs::path& root, const fs::path& executable) {
    std::error_code error;
    return executable == root / kLauncher && fs::is_directory(root / "games", error);
}

inline fs::path package_root(const fs::path& work) {
    const auto extracted = work / "files";
    if (reparse_point(extracted)) throw std::runtime_error("The package contains a linked folder.");
    if (fs::is_regular_file(extracted / kLauncher)) return extracted;
    const auto wrapped = extracted / "Golden Sun Recompiled";
    if (!reparse_point(wrapped) && fs::is_regular_file(wrapped / kLauncher)) return wrapped;
    throw std::runtime_error("The download does not contain the launcher.");
}

inline bool release_file(const fs::path& relative) {
    auto part = relative.begin();
    const auto first = *part++;
    if (first == "assets" || first == "licenses") return part != relative.end();
    if (first == "games" && part != relative.end()) {
        const auto game = *part++;
        if (game == "mingw64") return part != relative.end();
        if ((game != "The Broken Seal" && game != "The Lost Age") || part == relative.end())
            return false;
        const auto item = *part++;
        if (item == "overlay_toolchain") return part != relative.end();
        if (item == "builder" && part != relative.end()) {
            const auto tool = *part;
            return tool == "data" || tool == "engine" || tool == "toolchain" ||
                   tool == "gsr_builder" || tool == "gsr_builder.exe" ||
                   tool == "gba_recompile" || tool == "gba_recompile.exe";
        }
        if (part != relative.end()) return false;
        if (item == "edition_badge.bmp" || item == "edition_badge.txt" ||
            item == "THIRD_PARTY_NOTICES.txt") return true;
#ifdef _WIN32
        for (const auto* runtime : kRuntimeFiles)
            if (item == runtime) return true;
        return item == "GoldenSunRecomp.exe" || item == "TLARecomp.exe" ||
               item == "GoldenSunEngine.dll" || item == "TLAEngine.dll";
#else
        return item == "GoldenSunRecomp" || item == "TLARecomp";
#endif
    }
    if (relative == kLauncher || relative == "README.txt" ||
        relative == "THIRD_PARTY_NOTICES.txt") return true;
#ifdef _WIN32
    for (const auto* runtime : kRuntimeFiles)
        if (relative == runtime) return true;
#endif
    return false;
}

// Run against the staged release before it is zipped.
inline int check_package(const fs::path& root) {
    if (root.empty()) return 1;
    bool valid = true;
    try {
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            const auto relative = entry.path().lexically_relative(root);
            const bool linked = reparse_point(entry.path());
            if (!linked && entry.is_directory()) continue;
            if (!linked && entry.is_regular_file() &&
                (release_file(relative) || relative == "Music/README.txt"))
                continue;
            std::fprintf(stderr, "Unsupported update package entry: %s\n", relative.string().c_str());
            valid = false;
        }
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "Could not check the update package: %s\n", failure.what());
        return 1;
    }
    return valid ? 0 : 1;
}

inline void stage_package(const fs::path& work, const gsr_online::Release& release) {
    if (!gsr_online::automatic_asset(release))
        throw std::runtime_error("This release does not have a verifiable package.");
    const fs::path archive = work / "release.zip";
#ifdef _WIN32
    wchar_t system[MAX_PATH];
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) throw std::runtime_error("Could not find the Windows system tools.");
    const fs::path bin(system);
    const auto curl = bin / "curl.exe";
#else
    const fs::path curl = "curl";
#endif
    const auto timeout = std::to_string(update_detail::kTimeoutMs / 1000);
    if (!run_tool(curl, {"-q", "--fail", "--silent", "--location", "--proto", "=https",
                         "--proto-redir", "=https", "--connect-timeout", timeout, "--speed-time",
                         timeout, "--speed-limit", "1", "--max-filesize",
                         std::to_string(release.asset_size), "--output", "release.zip",
                         release.asset_url}, work))
        throw std::runtime_error("Could not download the update. Check your connection and free space.");
    if (fs::file_size(archive) != release.asset_size)
        throw std::runtime_error("The downloaded file has the wrong size.");

#ifdef _WIN32
    if (!verify_digest(archive, release.asset_sha256))
        throw std::runtime_error("Could not verify the downloaded file.");
    fs::create_directory(work / "files");
    if (!run_tool(bin / "tar.exe", {"-xf", "release.zip", "-C", "files"}, work))
        throw std::runtime_error("Could not unpack the download. Check that there is free space.");
#else
    {
        std::ofstream checksum(work / "sha256.txt");
        checksum << release.asset_sha256 << "  release.zip\n";
        checksum.close();
        if (!checksum) throw std::runtime_error("Could not write the download checksum.");
    }
    if (!run_tool("sha256sum", {"--check", "sha256.txt"}, work))
        throw std::runtime_error("Could not verify the downloaded file.");
    if (!run_tool("unzip", {"-q", "-o", "release.zip", "-d", "files"}, work))
        throw std::runtime_error("Could not unpack the download. Check that unzip is installed and there is free space.");
#endif
    package_root(work);
    fs::remove(archive);
}

struct Replacement {
    fs::path source, target, backup;
    bool saved = false, installed = false;
};

inline std::vector<Replacement> plan(const fs::path& root, const fs::path& work) {
    const auto source = package_root(work);
    std::vector<Replacement> files;
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
        const auto& path = entry.path();
        if (reparse_point(path)) throw std::runtime_error("The package contains a linked file.");
        if (entry.is_directory()) continue;
        const auto relative = path.lexically_relative(source);
        if (!release_file(relative)) continue;
        if (!entry.is_regular_file()) throw std::runtime_error("The package contains an unsupported file.");
        auto target = root;
        for (const auto& part : relative) {
            target /= part;
            if (reparse_point(target)) throw std::runtime_error("An update destination is a linked file.");
        }
        if (fs::exists(target) && !fs::is_regular_file(target))
            throw std::runtime_error("An update destination is not a regular file.");
        files.push_back({path, target, work / "backup" / relative});
    }
    // Replace the launcher last, after runtime files and builders are ready.
    std::stable_partition(files.begin(), files.end(), [&](const Replacement& f) {
        return f.target != root / kLauncher;
    });
    return files;
}

inline void replace(const fs::path& source, const fs::path& target, std::error_code& error) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        error = {static_cast<int>(GetLastError()), std::system_category()};
#else
    fs::rename(source, target, error);
#endif
}

enum class InstallResult { Updated, RolledBack, RecoveryNeeded };

template <typename Restart>
InstallResult apply(const fs::path& root, const fs::path& work, Restart restart, std::string& error) {
    std::vector<Replacement> files;
    try {
        files = plan(root, work);
        for (auto& file : files) {
            fs::create_directories(file.target.parent_path());
            if (fs::exists(file.target)) {
                fs::create_directories(file.backup.parent_path());
                std::error_code link_error;
                fs::create_hard_link(file.target, file.backup, link_error);
                if (link_error) fs::copy_file(file.target, file.backup);
                file.saved = true;
            }
            std::error_code replace_error;
            replace(file.source, file.target, replace_error);
            if (replace_error) throw fs::filesystem_error("Could not replace", file.target, replace_error);
            file.installed = true;
        }
        if (!restart()) throw std::runtime_error("Could not restart the launcher.");
        return InstallResult::Updated;
    } catch (const std::exception& failure) {
        error = failure.what();
        bool restored = true;
        for (auto it = files.rbegin(); it != files.rend(); ++it) {
            if (!it->installed) continue;
            std::error_code ec;
            if (it->saved) replace(it->backup, it->target, ec);
            else fs::remove(it->target, ec);
            restored = restored && !ec;
        }
        if (restored) return InstallResult::RolledBack;
        error = "The update could not restore all original files. Backups are in .gsr-update/backup.";
        return InstallResult::RecoveryNeeded;
    }
}

inline void discard(const fs::path& work) {
    std::error_code ignored;
    fs::remove_all(work, ignored);
}

#ifdef _WIN32
inline bool hand_over(const fs::path& root, std::string& error) {
    try {
        // The installer keeps its executable and DLLs open. Keep them outside
        // the staging folder so it can clean up even when an older release starts.
        const auto runner = root / kRunnerName;
        if (reparse_point(runner)) throw std::runtime_error("The update installer folder is linked.");
        discard(runner);
        if (!fs::create_directory(runner))
            throw std::runtime_error("Could not prepare the update installer folder.");
        fs::copy_file(root / kLauncher, runner / kLauncher);
        for (const char* file : kRuntimeFiles)
            if (fs::is_regular_file(root / file)) fs::copy_file(root / file, runner / file);
        if (HANDLE child = spawn(runner / kLauncher,
                                 {"--install-update", std::to_string(GetCurrentProcessId())}, runner, true)) {
            CloseHandle(child);
            return true;
        }
        error = "Could not start the update installer.";
    } catch (const std::exception& failure) { error = failure.what(); }
    return false;
}

inline int run_installer(const fs::path& executable, DWORD parent) {
    const auto runner = executable.parent_path();
    const auto root = runner.parent_path();
    const auto work = root / kWorkName;
    if (runner.filename() != kRunnerName || reparse_point(runner) ||
        reparse_point(work) || !packaged_install(root, root / kLauncher))
        return 1;
    const auto restart = [&] {
        // Older releases reject arguments they do not recognize.
        const HANDLE child = spawn(root / kLauncher, {}, root, false);
        if (child) CloseHandle(child);
        return child != nullptr;
    };
    std::string error;
    if (!parent || !wait_for_exit(parent)) {
        MessageBoxW(nullptr, L"Could not wait for the launcher to close.",
                    L"Golden Sun Recompiled update", MB_OK | MB_ICONERROR);
        return 1;
    }
    const auto result = apply(root, work, restart, error);
    if (result == InstallResult::Updated) {
        discard(work);
        MessageBoxW(nullptr, L"Update installed.", L"Golden Sun Recompiled",
                    MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        return 0;
    }
    MessageBoxA(nullptr, error.c_str(), "Golden Sun Recompiled update", MB_OK | MB_ICONERROR);
    if (result == InstallResult::RolledBack) {
        discard(work);
        restart();
    }
    return 1;
}
#else
inline bool hand_over(const fs::path& root, std::string& error) {
    const auto work = root / kWorkName;
    const auto result = apply(root, work, [&] {
        return spawn(root / kLauncher, {"--update-finished"}, root, false) >= 0;
    }, error);
    if (result == InstallResult::RolledBack) discard(work);
    return result == InstallResult::Updated;
}
#endif

}  // namespace gsr_collection::desktop_update
#endif
