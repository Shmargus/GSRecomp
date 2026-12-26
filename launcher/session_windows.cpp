// Internal Windows game session, embedded in the collection launcher.
//
// The collection launcher (collection_main.cpp) starts it for a game that is
// already built. It checks the ROM played last (or asks for one), imports it
// with its saves, runs the game and offers a bug report afterwards. It has no
// window of its own besides that report window.

#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <commdlg.h>
#include <winhttp.h>

#include "crash_handler.h"
#include "launcher_replay_policy.h"
#include "launcher_session_id.h"
#include "launcher_test_policy.h"
#include "session_environment.h"
#include "launcher_input_record_policy.h"
#include "launcher_common.h"
#include "collection_storage.h"
#include "emulator_save.h"
#include "collection_settings.h"
#include "english_save_test.h"
#include "launcher_online.h"
#include "collection_session.h"
#include "collection_preferences.h"
#include "../engine/src/runtime/handover.h"
#include "../engine/src/runtime/seamless.h"
#include "../engine/src/runtime/soft_reset.h"
#include "../player_builder/bundled_toolchain.h"

#include <algorithm>
#include <functional>
#include <cwctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace gsr_launcher;

// GSR_RELEASE_LAUNCHER (CMake option of the same name, used by
// make_release.ps1): a player build. No diagnostics, no settings file, and
// the game is looked for next to the launcher. The play settings are fixed to
// the ones the game ships with.
#ifdef GSR_RELEASE_LAUNCHER
constexpr bool kReleaseLauncher = true;
#else
constexpr bool kReleaseLauncher = false;
#endif

namespace {

// One activation from the collection selector; never a saved preference.
bool g_collection_tests_supplied = false;
gsr_collection::GameSettings g_collection_tests;
fs::path g_english_test_base;
gsr_collection::TestProgress g_test_progress;
fs::path g_collection_root;

// Diagnostic variables are deliberately opt-in. run_game copies the test
// options chosen in the collection launcher (collection_settings.h) into
// these; without collection test settings only run-time code compiling is on.
const auto k_launcher_test_defaults = gsr::launcher_test_defaults();
bool g_test_variables = k_launcher_test_defaults.master;
bool g_test_selfheal_ram = k_launcher_test_defaults.self_heal_ram;
bool g_test_cost_probe = k_launcher_test_defaults.cost_probe;
bool g_test_host_prof = k_launcher_test_defaults.host_prof;
bool g_test_present_cadence = k_launcher_test_defaults.present_cadence;
bool g_test_map_record = k_launcher_test_defaults.map_record;
bool g_test_obj_record = k_launcher_test_defaults.obj_record;
bool g_test_effect_trace = k_launcher_test_defaults.effect_trace;
bool g_test_unpacker_force_fault = k_launcher_test_defaults.unpacker_force_fault;
bool g_test_unpacker_audit = k_launcher_test_defaults.unpacker_audit;

using gsr_session::LauncherAudioSettings;
using gsr_session::load_launcher_audio_settings;

LauncherAudioSettings g_audio_settings{};
// Set by run_game for a Seamless handover or Soft Reset; the session process
// then exits with it.
int g_session_exit_code = 0;
// The Lost Age started by Seamless mode: run_game sends it to The Broken
// Seal's program, still open with its window, instead of starting
// TLARecomp.exe (handover.h).
bool g_handover_next = false;

// What a release launch plays with:
//   - Enhanced Options (expanded view rendering and spell effects), and
//   - the graphics-card field renderer, on its own.
// The console compositor fallback is off. On the Steam Deck it drew a full
// 360x240 picture every frame that was almost never shown, and it made
// widescreen slow. It refused only one frame in ~590,000 across the measured
// sessions. Everything experimental or diagnostic stays off.
LauncherAudioSettings release_launch_settings(const fs::path& root) {
    LauncherAudioSettings settings{};
    settings.gpu_field = true;
    settings.gpu_field_only = true;
    const LauncherAudioSettings saved = load_launcher_audio_settings(root);
    settings.gs_save_import = saved.gs_save_import;
    settings.any_rom = saved.any_rom;
    return settings;
}


std::wstring inherited_environment_value(const wchar_t* name) {
    std::vector<wchar_t> buffer(256);
    for (;;) {
        const DWORD length = GetEnvironmentVariableW(
            name, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size() - 1) {
            return std::wstring(buffer.data(), length);
        }
        buffer.resize(static_cast<std::size_t>(length) + 1);
    }
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      text.data(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                      static_cast<int>(text.size()), nullptr, 0,
                                      nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

// ── Launcher log ───────────────────────────────────────────────────────
// logs\launcher.log: what the launcher itself did, one timestamped line per
// step (ROM picked and checked, game started and how it exited), so a "I
// picked my ROM and nothing happened" report always has a file to look at.
// Started fresh past 256 KB.
fs::path g_launcher_log_path;

void launcher_log(std::wstring line) {
    if (g_launcher_log_path.empty()) return;
    for (wchar_t& c : line)
        if (c == L'\r' || c == L'\n') c = L' ';
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u  ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::ofstream file(g_launcher_log_path, std::ios::binary | std::ios::app);
    if (file) file << stamp << wide_to_utf8(line) << "\r\n";
}

void open_launcher_log(const fs::path& root) {
    const fs::path dir = root / L"logs";
    std::error_code ec;
    fs::create_directories(dir, ec);
    g_launcher_log_path = dir / L"launcher.log";
    const auto size = fs::file_size(g_launcher_log_path, ec);
    if (!ec && size > 256 * 1024) fs::remove(g_launcher_log_path, ec);
    launcher_log(L"---- Launcher " + utf8_to_wide(gsr_online::kReleaseVersion) +
                 L" started (built " __DATE__ " " __TIME__ ") in " + root.wstring());
}

std::wstring read_cached_path(const fs::path& path) {
    const std::string line = read_text(path);
    const std::size_t end = line.find_first_of("\r\n");
    return utf8_to_wide(line.substr(0, end));
}

void write_cached_path(const fs::path& path, const std::wstring& value) {
    // Create local/ on first run so the chosen ROM path can be saved.
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (file) file << wide_to_utf8(value) << '\n';
}

}  // namespace
namespace {

std::wstring pick_file(const wchar_t* title, const wchar_t* filter,
                       const std::wstring& initial_directory) {
    wchar_t buffer[32768] = {};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = static_cast<DWORD>(std::size(buffer));
    dialog.lpstrTitle = title;
    dialog.lpstrInitialDir = initial_directory.empty()
        ? nullptr : initial_directory.c_str();
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return {};
    return buffer;
}

// Asks for the ROM when there is no usable remembered one: a Seamless
// hand-over can reach The Lost Age before its ROM was ever chosen in the
// launcher.
std::wstring choose_rom(const fs::path& root) {
    const fs::path cache = root / L"local" / L"launcher-rom.txt";
    const std::wstring cached = read_cached_path(cache);
    std::wstring initial_directory;
    if (!cached.empty()) initial_directory = fs::path(cached).parent_path();
    const std::wstring candidate = pick_file(
        session_game().rom_prompt_w,
        L"Golden Sun ROM (*.gba)\0*.gba\0All files (*.*)\0*.*\0\0",
        initial_directory);
    if (candidate.empty()) {
        launcher_log(L"Pick ROM: no file chosen.");
        return {};
    }

    std::string error_utf8;
    if (validate_rom(candidate, &error_utf8)) {
        launcher_log(L"Pick ROM: " + candidate + L" - accepted.");
        return candidate;
    }
    const std::wstring error = utf8_to_wide(error_utf8);
    launcher_log(L"Pick ROM: " + candidate + L" - refused: " + error);
    MessageBoxW(nullptr, error.c_str(), session_game().title_w,
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return {};
}

// The ROM picked last time, when it is still there and still the right ROM;
// empty otherwise. The launcher then plays it without asking again.
std::wstring remembered_rom(const fs::path& root) {
    const std::wstring cached = read_cached_path(root / L"local" / L"launcher-rom.txt");
    if (cached.empty()) return {};
    std::string error;
    if (validate_rom(cached, &error)) return cached;
    launcher_log(L"Remembered ROM " + cached + L" can no longer be used: " +
                 utf8_to_wide(error));
    return {};
}

// The ROM, save and savestates of the ROM being played.
gsr_collection::ManagedFiles g_active_files;

bool prepare_collection_rom(const fs::path& root, std::wstring& rom) {
    std::string error;
    gsr_collection::ManagedFiles files;
    if (!validate_rom(rom, &error) ||
        !gsr_collection::import_selected_rom(g_collection_root, fs::path(rom),
                                             session_game().stem, files, error) ||
        !validate_rom(files.rom, &error)) {
        const std::wstring message = L"Your ROM and saves could not be prepared.\n\n" +
                                     utf8_to_wide(error);
        launcher_log(message);
        MessageBoxW(nullptr, message.c_str(), session_game().title_w,
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return false;
    }
    rom = files.rom.wstring();
    write_cached_path(root / L"local" / L"launcher-rom.txt", rom);
    g_active_files = files;
    return true;
}

// The save that goes with the ROM being played (a patched ROM has its own).
fs::path active_save_path() {
    return g_test_progress.save.empty() ? g_active_files.save : g_test_progress.save;
}

// ── Session log capture ────────────────────────────────────────────────
// Saves the game's console output to a log file.
//
// The game program is a console-subsystem exe. This launcher has no console,
// so if the game is started without redirected handles, Windows gives it a
// fresh console window. That window is destroyed the instant the child exits.
// A crash, a freeze killed from Task Manager, or even a clean quit would then
// lose the scrollback.
//
// Instead, the child's stdout and stderr are captured into a timestamped file
// under logs/. Each line is flushed to disk (FILE_FLAG_WRITE_THROUGH +
// FlushFileBuffers) as it is read from the pipe, so a kill during a freeze
// keeps everything written so far.
//
// stdout and stderr go into ONE chronological file, each line tagged
// "[OUT] " or "[ERR] ". That is easier to hand over than two files.
std::wstring make_session_log_path(const fs::path& logs_dir) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, std::size(name), L"session_%04u%02u%02u_%02u%02u%02u.log",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    fs::path path = logs_dir / name;
    std::error_code ec;
    for (unsigned suffix = 1; fs::exists(path, ec); ++suffix)
        path = logs_dir / (fs::path(name).stem().wstring() + L"_" +
                           std::to_wstring(suffix) + L".log");
    return path.wstring();
}

// Clipboard support is best-effort. The launcher's clipboard preference must
// never turn a valid game launch into an error if another application owns
// the clipboard or the allocation/API call fails.
bool copy_session_id_to_clipboard(const std::wstring& log_path) {
    const std::wstring session_id = gsr::session_log_id_from_path(log_path);
    if (session_id.empty()) return false;

    const SIZE_T bytes = (session_id.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    auto* text = static_cast<wchar_t*>(GlobalLock(memory));
    if (!text) {
        GlobalFree(memory);
        return false;
    }
    std::copy(session_id.begin(), session_id.end(), text);
    text[session_id.size()] = L'\0';
    GlobalUnlock(memory);

    // SetClipboardData needs an owner window; a message-only one will do.
    HWND owner = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE,
                                 nullptr, nullptr, nullptr);
    if (!OpenClipboard(owner)) {
        if (owner) DestroyWindow(owner);
        GlobalFree(memory);
        return false;
    }

    bool copied = false;
    if (EmptyClipboard()) {
        if (SetClipboardData(CF_UNICODETEXT, memory)) {
            // Ownership transfers to the clipboard on success.
            memory = nullptr;
            copied = true;
        }
    }
    CloseClipboard();
    if (owner) DestroyWindow(owner);
    if (memory) GlobalFree(memory);
    return copied;
}

bool create_empty_file_exclusive(const fs::path& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

// Thread-safe sink for the two pipe-reader threads below: writes from either
// stream go through write_line, so tagged lines never interleave mid-line.
class SessionLogWriter {
public:
    explicit SessionLogWriter(HANDLE file) : file_(file) {}

    void write_line(const char* tag, const char* data, std::size_t len) {
        std::lock_guard<std::mutex> lock(mutex_);
        DWORD written = 0;
        WriteFile(file_, tag, 6, &written, nullptr);
        if (len > 0) {
            WriteFile(file_, data, static_cast<DWORD>(len), &written, nullptr);
        }
        WriteFile(file_, "\r\n", 2, &written, nullptr);
        // Alongside FILE_FLAG_WRITE_THROUGH: this line is on disk before the
        // reader goes back to blocking on ReadFile, where a kill can land.
        FlushFileBuffers(file_);
    }

private:
    HANDLE file_;
    std::mutex mutex_;
};

// Drains one child pipe on its own thread until EOF (the child closing its
// end, which happens when it exits), tagging and forwarding complete lines to
// `writer`. One thread per pipe avoids the "child blocks writing to a full
// pipe nobody drains" deadlock: ReadFile returns as soon as any bytes are
// available, and the thread never waits on anything the child is blocked on.
void pump_pipe_to_log(HANDLE pipe_read, const char* tag,
                      SessionLogWriter* writer) {
    std::string pending;
    char buffer[4096];
    for (;;) {
        DWORD read = 0;
        const BOOL ok = ReadFile(pipe_read, buffer, sizeof(buffer), &read,
                                 nullptr);
        if (!ok || read == 0) break;  // child exited (EOF) or pipe error
        pending.append(buffer, read);
        std::size_t start = 0;
        for (;;) {
            const std::size_t newline = pending.find('\n', start);
            if (newline == std::string::npos) break;
            std::size_t line_len = newline - start;
            if (line_len > 0 && pending[start + line_len - 1] == '\r') {
                --line_len;  // tolerate the child's own CRLF too
            }
            writer->write_line(tag, pending.data() + start, line_len);
            start = newline + 1;
        }
        pending.erase(0, start);
    }
    if (!pending.empty()) {
        // A final message with no trailing newline (e.g. an abort() print
        // right before the process dies) must not be dropped.
        writer->write_line(tag, pending.data(), pending.size());
    }
    CloseHandle(pipe_read);
}

// Builds the child's environment block. CreateProcess accepts a complete
// block, so we pass one instead of calling SetEnvironmentVariableW. That way
// launcher settings do not leak into the launcher process, or into a later
// child if the UI is reused.
class ChildEnvironment {
public:
    ChildEnvironment() {
        LPWCH source = GetEnvironmentStringsW();
        if (!source) return;
        valid_ = true;
        for (const wchar_t* entry = source; *entry != L'\0';
             entry += std::wcslen(entry) + 1) {
            entries_.emplace_back(entry);
        }
        FreeEnvironmentStringsW(source);
    }

    bool valid() const { return valid_; }

    bool contains(const std::wstring& name) const {
        return find(name) != entries_.end();
    }

    void set(const std::wstring& name, const std::wstring& value) {
        remove(name);
        entries_.push_back(name + L"=" + value);
    }

    void unset(const std::wstring& name) { remove(name); }

    std::vector<wchar_t> block() const {
        std::vector<std::wstring> sorted = entries_;
        std::sort(sorted.begin(), sorted.end(),
                  [](const std::wstring& left, const std::wstring& right) {
                      return _wcsicmp(left.c_str(), right.c_str()) < 0;
                  });

        std::vector<wchar_t> result;
        for (const std::wstring& entry : sorted) {
            result.insert(result.end(), entry.begin(), entry.end());
            result.push_back(L'\0');
        }
        // The environment block is terminated by an additional NUL.
        if (result.empty()) result.push_back(L'\0');
        result.push_back(L'\0');
        return result;
    }

private:
    using EntryList = std::vector<std::wstring>;

    static bool matches_entry(const std::wstring& entry, const std::wstring& name) {
        const std::size_t equals = entry.find(L'=');
        // Entries beginning with '=' are Windows' per-drive current-directory variables.
        return equals != std::wstring::npos &&
               equals != 0 &&
               equals == name.size() &&
               _wcsnicmp(entry.c_str(), name.c_str(), equals) == 0;
    }

    EntryList::iterator find(const std::wstring& name) {
        return std::find_if(entries_.begin(), entries_.end(),
                            [&name](const std::wstring& entry) { return matches_entry(entry, name); });
    }

    EntryList::const_iterator find(const std::wstring& name) const {
        return std::find_if(entries_.begin(), entries_.end(),
                            [&name](const std::wstring& entry) { return matches_entry(entry, name); });
    }

    void remove(const std::wstring& name) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [&name](const std::wstring& entry) { return matches_entry(entry, name); }),
                       entries_.end());
    }

    bool valid_ = false;
    EntryList entries_;
};

// ---- Bug reports (player launcher) -------------------------------------------
// How a player's bug report is made.
//   1. The player presses F12 in the game. The runner writes the last 2
//      seconds of frames (logs/gpu_rewind_NNNN, GSR_FRAME_REWIND, always on
//      in a release) and shows "BUG REPORT SAVED".
//   2. When the game closes, the launcher packs the session's captures (or
//      the crash files, if it crashed), the session log, the settings files
//      and a short system note into one zip in logs/bug_reports.
//   3. The launcher points the player at that zip.
std::string registry_text(const wchar_t* value) {
    wchar_t buffer[256] = {};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
                     L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", value,
                     RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return "?";
    return wide_to_utf8(buffer);
}

// Runs tar.exe (in Windows since 10 version 1803) to write the zip.
bool run_tar(const std::wstring& arguments) {
    wchar_t system_dir[MAX_PATH] = {};
    GetSystemDirectoryW(system_dir, MAX_PATH);
    const std::wstring tar = std::wstring(system_dir) + L"\\tar.exe";
    std::wstring command = L"\"" + tar + L"\" " + arguments;
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(tar.c_str(), mutable_command.data(), nullptr, nullptr,
                        FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process))
        return false;
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return code == 0;
}

// ── Online: HTTPS through WinHTTP ──────────────────────────────────────
// Used for uploading a bug report when the player presses Send report.

struct HttpTarget {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
};

using HttpProgress = std::function<void(std::uint64_t sent)>;

// POSTs the file `upload` over HTTPS; the answer goes into *text. Returns the
// HTTP status, or 0 when there was no answer at all (*error then says why).
int http_post(const HttpTarget& target, const std::vector<std::wstring>& headers,
              const fs::path& upload, std::string* text, const HttpProgress& progress,
              std::wstring* error) {
    struct Handle {
        HINTERNET h = nullptr;
        ~Handle() { if (h) WinHttpCloseHandle(h); }
    } session, connection, request;
    auto fail = [&](const wchar_t* what) {
        const DWORD code = GetLastError();
        *error = std::wstring(what) + L" (error " + std::to_wstring(code) + L")";
        if (code == ERROR_WINHTTP_NAME_NOT_RESOLVED || code == ERROR_WINHTTP_CANNOT_CONNECT)
            *error = L"No internet connection.";
        else if (code == ERROR_WINHTTP_TIMEOUT)
            *error = L"The connection timed out.";
        return 0;
    };
    session.h = WinHttpOpen(L"GoldenSunLauncher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return fail(L"Could not start an internet connection");
    WinHttpSetTimeouts(session.h, 15000, 15000, 60000, 60000);
    connection.h = WinHttpConnect(session.h, target.host.c_str(), target.port, 0);
    if (!connection.h) return fail(L"Could not connect");
    request.h = WinHttpOpenRequest(connection.h, L"POST", target.path.c_str(), nullptr,
                                   WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   WINHTTP_FLAG_SECURE);
    if (!request.h) return fail(L"Could not start the request");
    for (const std::wstring& header : headers)
        WinHttpAddRequestHeaders(request.h, header.c_str(), static_cast<DWORD>(-1L),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    std::error_code ec;
    const std::uint64_t body_size = fs::file_size(upload, ec);
    std::ifstream body(upload, std::ios::binary);
    if (ec || !body) {
        *error = L"The report file could not be read.";
        return 0;
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, static_cast<DWORD>(body_size), 0))
        return fail(L"Could not reach the server");
    std::vector<char> chunk(64 * 1024);
    std::uint64_t sent = 0;
    while (sent < body_size) {
        body.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const DWORD n = static_cast<DWORD>(body.gcount());
        if (n == 0) break;
        DWORD written = 0;
        if (!WinHttpWriteData(request.h, chunk.data(), n, &written))
            return fail(L"Sending stopped");
        sent += written;
        progress(sent);
    }
    if (!WinHttpReceiveResponse(request.h, nullptr)) return fail(L"No answer from the server");

    DWORD status = 0, status_size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                        WINHTTP_NO_HEADER_INDEX);
    std::vector<char> buffer(256 * 1024);
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) return fail(L"The download stopped");
        if (available == 0) break;
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buffer.data(),
                             std::min<DWORD>(available, static_cast<DWORD>(buffer.size())), &got))
            return fail(L"The download stopped");
        if (got == 0) break;
        if (text->size() < 4 * 1024 * 1024) text->append(buffer.data(), got);
    }
    return static_cast<int>(status);
}

// ── Bug reports ────────────────────────────────────────────────────────
// The launcher's Send report button uploads the zips to the project's report
// service (The Broken Seal/tools/report_service). Every zip holds the small logs plus at most
// ONE F12 capture (about 7 MB zipped), so each upload stays small; a session
// with three captures makes three zips.

}  // namespace
namespace gsr_launcher {

// The text in a report with the player's Windows user name taken out of
// paths (C:\Users\Name\... becomes C:\Users\<user>\...), so a report never
// shows who sent it.
std::string scrub_user_name(std::string text) {
    auto lower = [](std::string s) {
        for (char& c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    };
    // The account name and the profile folder's name can differ (a Microsoft
    // account's folder is often cut short), so both are taken out.
    std::vector<std::string> names;
    wchar_t user[256] = {};
    if (GetEnvironmentVariableW(L"USERNAME", user, 256) && user[0])
        names.push_back(wide_to_utf8(user));
    wchar_t profile[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) && profile[0]) {
        const std::string folder = wide_to_utf8(fs::path(profile).filename().wstring());
        if (!folder.empty() && lower(folder) != (names.empty() ? "" : lower(names[0])))
            names.push_back(folder);
    }
    std::vector<std::pair<std::string, std::string>> swaps;
    for (const std::string& name : names) {
        for (const char* sep : {"\\", "/", "\\\\"}) {
            swaps.emplace_back(std::string(sep) + "users" + sep + name,
                               std::string(sep) + "Users" + sep + "<user>");
        }
    }
    return scrub_paths(std::move(text), swaps);
}

}  // namespace gsr_launcher
namespace {

// Returns the zips (one per F12 capture, or one when there was none), or
// the folder when zipping failed; empty when there was nothing to report.
std::vector<fs::path> make_bug_report(const fs::path& root, const fs::path& game_dir,
                                      const fs::path& crash_dir,
                                      const std::wstring& log_path,
                                      const std::vector<std::wstring>& rewinds,
                                      bool crashed, DWORD exit_code) {
    const fs::path logs_dir = root / L"logs";
    std::error_code ec;
    const bool unpacker_caught =
        fs::is_regular_file(root / L"unpacker_recovered.txt", ec);
    const auto staged = stage_bug_report(
        {root, game_dir, crash_dir, fs::path(log_path), active_save_path(), crashed,
         g_collection_root / L"Controls"},
        report_info_text(
            "Windows: " + registry_text(L"ProductName") + " " +
                registry_text(L"DisplayVersion") + " (build " +
                registry_text(L"CurrentBuild") + ")",
            rewinds.size(), crashed, unpacker_caught, exit_code));
    const auto& staging = staged.folder;
    if (!staged.errors.empty()) {
        launcher_log(L"Bug report incomplete: " + utf8_to_wide(staged.errors));
        return {staging};
    }
    const auto reports = staging.parent_path();
    const auto name = staging.filename().wstring();

    std::vector<fs::path> zips;
    const std::size_t parts = std::max<std::size_t>(1, rewinds.size());
    for (std::size_t i = 0; i < parts; ++i) {
        const std::wstring suffix =
            parts > 1 ? L"_part" + std::to_wstring(i + 1) + L"of" + std::to_wstring(parts)
                      : L"";
        const fs::path zip = reports / (name + suffix + L".zip");
        fs::remove(zip, ec);
        // The capture goes in as frame differences (launcher_common.h
        // stage_capture), copied into the staged folder for this zip only.
        fs::path capture;
        if (!rewinds.empty()) {
            capture = staging / rewinds[i];
            std::string error;
            if (!stage_capture(logs_dir / rewinds[i], capture, &error)) {
                launcher_log(L"Bug report: " + utf8_to_wide(error));
                fs::remove_all(capture, ec);
                for (const fs::path& made : zips) fs::remove(made, ec);
                return {staging};
            }
        }
        // Each file by name, not ".": entries stored as "./name" make
        // Windows' own zip viewer show the zip as empty.
        std::wstring arguments = L"-a -c -f \"" + zip.wstring() + L"\" -C \"" +
                                 staging.wstring() + L"\"";
        for (const auto& entry : fs::directory_iterator(staging, ec))
            arguments += L" \"" + entry.path().filename().wstring() + L"\"";
        const bool packed = run_tar(arguments) && fs::is_regular_file(zip, ec);
        if (!capture.empty()) fs::remove_all(capture, ec);
        if (!packed) {
            for (const fs::path& made : zips) fs::remove(made, ec);
            fs::remove(zip, ec);
            return {staging};
        }
        zips.push_back(zip);
    }
    fs::remove_all(staging, ec);
    // The captures are in the zips now; they are large, so drop the loose
    // copies.
    for (const std::wstring& dir : rewinds) fs::remove_all(logs_dir / dir, ec);
    return zips;
}

// Seamless mode: The Broken Seal's report from before the hand-over waits in
// this file (its zips, one per line) and is offered with The Lost Age's when
// that session ends, so the hand-over is not interrupted.
fs::path seamless_reports_file(int game) {
    const fs::path root = gsr_session::game_root(g_collection_root, game);
    return root.empty() ? fs::path() : root / L"logs" / L"bug_reports" / L"seamless_pending.txt";
}

void keep_seamless_reports(const std::vector<fs::path>& zips) {
    const fs::path file = seamless_reports_file(0);
    if (file.empty()) return;
    std::ofstream out(file, std::ios::binary | std::ios::app);
    for (const fs::path& zip : zips)
        if (zip.extension() == L".zip") out << wide_to_utf8(zip.wstring()) << "\n";
}

std::vector<fs::path> take_seamless_reports() {
    std::vector<fs::path> zips;
    const fs::path file = seamless_reports_file(0);
    if (file.empty()) return zips;
    std::ifstream in(file, std::ios::binary);
    std::error_code ec;
    for (std::string line; std::getline(in, line);) {
        const fs::path zip(utf8_to_wide(line));
        if (!line.empty() && fs::is_regular_file(zip, ec)) zips.push_back(zip);
    }
    in.close();
    fs::remove(file, ec);
    return zips;
}

// Where players can still upload a report by hand: the Google Form, offered
// when sending fails. The project page links the same form.
constexpr const wchar_t* kBugReportFormUrl =
    L"https://docs.google.com/forms/d/e/"
    L"1FAIpQLScTmnmH6_BXYsYVfIKtjDsN-gLx59mv4pVjYx4ITbH2YGktBw/viewform";

// ── The "Send report" window ───────────────────────────────────────────
// Shown after the game closed with a crash or F12 captures. The player can
// write what happened and press Send, which uploads the report zips to the
// project's report service; nothing is sent otherwise.
constexpr UINT kReportProgressMessage = WM_APP + 20;  // wParam: percent
constexpr UINT kReportDoneMessage = WM_APP + 21;      // wParam: 1 sent
constexpr int kReportEdit = 3001;
constexpr int kReportSend = 3002;
constexpr int kReportClose = 3003;
constexpr int kReportFolder = 3004;
constexpr int kReportReddit = 3005;

struct ReportWindow {
    std::vector<fs::path> reports;
    bool crashed = false;
    bool zipped = false;
    HWND edit = nullptr, reddit = nullptr, status = nullptr, send = nullptr, close = nullptr;
    HFONT font = nullptr;
    std::thread worker;
    std::wstring error;
    bool sent = false;
};
ReportWindow* g_report_window = nullptr;

void report_set_status(const std::wstring& text) {
    if (g_report_window && g_report_window->status)
        SetWindowTextW(g_report_window->status, text.c_str());
}

// The game a report zip belongs to: the one whose logs/bug_reports holds it.
// The Lost Age's report window can carry The Broken Seal's zips from before
// a Seamless hand-over (take_seamless_reports).
const char* report_game(const fs::path& zip) {
    for (int game = 0; game < 2; ++game) {
        const fs::path root = gsr_session::game_root(g_collection_root, game);
        if (!root.empty() && zip.parent_path().lexically_normal() ==
                                 (root / L"logs" / L"bug_reports").lexically_normal())
            return kGames[game].stem;
    }
    return session_game().stem;
}

// Uploads every report zip with the player's description and, when they
// gave one, their Reddit username; runs on its own thread and posts
// kReportProgressMessage / kReportDoneMessage to `window`.
void send_reports(HWND window, std::vector<fs::path> reports, std::string description,
                  std::string reddit, std::wstring* error) {
    HttpTarget target;
    target.host = utf8_to_wide(gsr_online::kReportHost);
    target.path = utf8_to_wide(gsr_online::kReportPath);
    std::uint64_t total = 0, before = 0;
    std::error_code ec;
    for (const fs::path& report : reports) total += fs::file_size(report, ec);
    bool ok = true;
    for (std::size_t i = 0; i < reports.size() && ok; ++i) {
        std::string part = description;
        if (reports.size() > 1)
            part += " [part " + std::to_string(i + 1) + " of " + std::to_string(reports.size()) + "]";
        std::vector<std::wstring> headers = {
            L"X-GSR-Client: GoldenSunLauncher",
            L"X-GSR-Platform: windows",
            L"X-GSR-Game: " + utf8_to_wide(gsr_online::percent_encode(report_game(reports[i]))),
            L"X-GSR-Launcher: " + utf8_to_wide(gsr_online::kReleaseVersion) + L" " +
                utf8_to_wide(__DATE__),
            L"X-GSR-File: " + utf8_to_wide(gsr_online::percent_encode(
                                  wide_to_utf8(reports[i].filename().wstring()), 120)),
            L"X-GSR-Description: " + utf8_to_wide(gsr_online::percent_encode(part)),
            L"Content-Type: application/octet-stream",
        };
        if (!reddit.empty()) headers.push_back(L"X-GSR-Reddit: " + utf8_to_wide(reddit));
        std::string answer;
        const int status = http_post(
            target, headers, reports[i], &answer,
            [&](std::uint64_t done) {
                const int percent = total ? static_cast<int>((before + done) * 100 / total) : 0;
                PostMessageW(window, kReportProgressMessage, static_cast<WPARAM>(percent), 0);
            },
            error);
        before += fs::file_size(reports[i], ec);
        if (status != 200) {
            ok = false;
            if (status != 0) {
                while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r'))
                    answer.pop_back();
                *error = utf8_to_wide(answer.empty() ? "The server said no (" +
                                                           std::to_string(status) + ")."
                                                     : answer);
            }
        }
    }
    PostMessageW(window, kReportDoneMessage, ok ? 1 : 0, 0);
}

LRESULT CALLBACK report_window_proc(HWND window, UINT message, WPARAM w_param,
                                    LPARAM l_param) {
    ReportWindow* state = g_report_window;
    switch (message) {
    case WM_COMMAND: {
        if (!state) break;
        const int id = LOWORD(w_param);
        if (id == kReportFolder) {
            const std::wstring select = L"/select,\"" + state->reports.front().wstring() + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr,
                          SW_SHOWNORMAL);
            return 0;
        }
        if (id == kReportClose) {
            DestroyWindow(window);
            return 0;
        }
        if (id == kReportSend && !state->sent) {
            const int length = GetWindowTextLengthW(state->edit);
            std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
            GetWindowTextW(state->edit, text.data(), length + 1);
            text.resize(static_cast<std::size_t>(length));
            wchar_t reddit[32] = {};
            GetWindowTextW(state->reddit, reddit, 32);
            EnableWindow(state->send, FALSE);
            EnableWindow(state->close, FALSE);
            SendMessageW(state->edit, EM_SETREADONLY, TRUE, 0);
            SendMessageW(state->reddit, EM_SETREADONLY, TRUE, 0);
            report_set_status(L"Sending...");
            launcher_log(L"Bug report: sending " + std::to_wstring(state->reports.size()) +
                         L" file(s).");
            if (state->worker.joinable()) state->worker.join();
            state->error.clear();
            state->worker = std::thread(send_reports, window, state->reports,
                                        wide_to_utf8(text),
                                        gsr_online::reddit_name(wide_to_utf8(reddit)),
                                        &state->error);
            return 0;
        }
        break;
    }
    case kReportProgressMessage:
        report_set_status(L"Sending... " + std::to_wstring(static_cast<int>(w_param)) + L"%");
        return 0;
    case kReportDoneMessage:
        if (!state) return 0;
        if (state->worker.joinable()) state->worker.join();
        EnableWindow(state->close, TRUE);
        if (w_param == 1) {
            state->sent = true;
            launcher_log(L"Bug report: sent.");
            report_set_status(L"Sent. Thank you!");
            SetWindowTextW(state->close, L"Close");
            return 0;
        }
        launcher_log(L"Bug report: sending failed: " + state->error);
        report_set_status(L"Not sent: " + state->error);
        EnableWindow(state->send, TRUE);
        SetWindowTextW(state->send, L"Try again");
        SendMessageW(state->edit, EM_SETREADONLY, FALSE, 0);
        if (MessageBoxW(window,
                        (L"The report could not be sent:\n" + state->error +
                         L"\n\nYou can try again, or upload the zip yourself on the bug "
                         L"report form. Open the form and the folder now?")
                            .c_str(),
                        session_game().title_w, MB_YESNO | MB_ICONWARNING) == IDYES) {
            ShellExecuteW(nullptr, L"open", kBugReportFormUrl, nullptr, nullptr, SW_SHOWNORMAL);
            const std::wstring select = L"/select,\"" + state->reports.front().wstring() + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr,
                          SW_SHOWNORMAL);
        }
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(w_param);
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CLOSE:
        if (state && state->worker.joinable()) return 0;  // wait for the upload
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

// The report window's opening sentence. `unpacker` is the unpacker guard's
// unpacker_recovered.txt (shared_game/unpacker_guard.h).
std::wstring report_heading(bool crashed, bool unpacker) {
    if (unpacker && crashed)
        return L"The game's data unpacker hit a crash and could not recover. A bug "
               L"report was saved; sending it helps a lot in finding the proper fix.";
    if (unpacker)
        return L"The game's data unpacker hit a crash. It was caught and the game kept "
               L"running, and a bug report was saved. Sending it helps a lot in "
               L"finding the proper fix.";
    return crashed ? L"The game closed unexpectedly. A bug report was saved."
                   : L"Your bug report was saved.";
}

void offer_bug_report(const std::vector<fs::path>& reports, bool crashed, bool unpacker) {
    if (reports.empty()) return;
    ReportWindow state;
    state.reports = reports;
    state.crashed = crashed;
    state.zipped = reports.front().extension() == L".zip";
    if (!state.zipped) {
        // The loose files remain available when staging or packing fails.
        const std::wstring text =
            L"A complete bug report could not be prepared:\n\n" +
            reports.front().wstring() +
            L"\n\nCheck report_info.txt or launcher.log for details. Press OK to open "
            L"the report form and this folder.";
        if (MessageBoxW(nullptr, text.c_str(), session_game().title_w,
                        MB_OKCANCEL | MB_SETFOREGROUND | MB_ICONWARNING) == IDOK) {
            ShellExecuteW(nullptr, L"open", kBugReportFormUrl, nullptr, nullptr, SW_SHOWNORMAL);
            ShellExecuteW(nullptr, L"open", L"explorer.exe", reports.front().c_str(), nullptr,
                          SW_SHOWNORMAL);
        }
        return;
    }
    if (!gsr_online::report_upload_enabled()) {
        // A launcher built without the report service (a fork, a developer
        // build): the zips and the form.
        std::wstring text = report_heading(crashed, unpacker) + L"\n\n";
        for (const fs::path& report : reports) text += report.filename().wstring() + L"\n";
        text += L"in " + reports.front().parent_path().wstring() +
                L"\n\nPress OK to open the bug report form and this folder, write a few "
                L"words about what happened and add the zip. Cancel keeps the files "
                L"without sending anything.";
        if (MessageBoxW(nullptr, text.c_str(), session_game().title_w,
                        MB_OKCANCEL | MB_SETFOREGROUND |
                            (crashed || unpacker ? MB_ICONWARNING : MB_ICONINFORMATION)) == IDOK) {
            ShellExecuteW(nullptr, L"open", kBugReportFormUrl, nullptr, nullptr, SW_SHOWNORMAL);
            const std::wstring select = L"/select,\"" + reports.front().wstring() + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr,
                          SW_SHOWNORMAL);
        }
        return;
    }

    HDC screen = GetDC(nullptr);
    const int dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(nullptr, screen);
    auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };

    const wchar_t class_name[] = L"GoldenSunRecompiledReportWindow";
    WNDCLASSW window_class{};
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpfnWndProc = report_window_proc;
    window_class.lpszClassName = class_name;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    RegisterClassW(&window_class);

    // The unpacker's heading runs to three lines; everything below moves down.
    const int dy = unpacker ? 40 : 0;
    const int width = px(520), height = px(474 + dy);
    RECT frame{0, 0, width, height};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&frame, style, FALSE, WS_EX_APPWINDOW);
    HWND window = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_TOPMOST, class_name, L"Golden Sun Recompiled: bug report",
        style, (GetSystemMetrics(SM_CXSCREEN) - (frame.right - frame.left)) / 2,
        (GetSystemMetrics(SM_CYSCREEN) - (frame.bottom - frame.top)) / 2,
        frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!window) return;
    g_report_window = &state;
    state.font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    auto add = [&](const wchar_t* cls, const std::wstring& text, DWORD extra, int id, int x,
                   int y, int w, int h) {
        HWND child = CreateWindowExW(
            cls == std::wstring(L"EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text.c_str(),
            WS_CHILD | WS_VISIBLE | extra, px(x), px(y), px(w), px(h), window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
            nullptr);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(state.font), TRUE);
        return child;
    };

    std::wstring heading = report_heading(crashed, unpacker);
    heading += L"\nWhat happened, and where in the game? (Optional)";
    add(L"STATIC", heading, 0, 0, 20, 16, 480, 44 + dy);
    state.edit = add(L"EDIT", L"",
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP,
                     kReportEdit, 20, 66 + dy, 480, 110);
    SendMessageW(state.edit, EM_SETLIMITTEXT, 500, 0);
    add(L"STATIC", L"Your Reddit username, if you'd like the developer to reach out to you "
                   L"(optional; leave it blank if not):", 0, 0, 20, 184 + dy, 480, 40);
    state.reddit = add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, kReportReddit, 20, 226 + dy,
                       240, 28);
    SendMessageW(state.reddit, EM_SETLIMITTEXT, 24, 0);
    std::wstring files;
    std::uint64_t bytes = 0;
    std::error_code ec;
    for (const fs::path& report : reports) bytes += fs::file_size(report, ec);
    files = L"Send report uploads " +
            std::wstring(reports.size() > 1 ? std::to_wstring(reports.size()) + L" zips"
                                            : std::wstring(L"the zip")) +
            L" (" + std::to_wstring(std::max<std::uint64_t>(1, bytes / (1024 * 1024))) +
            L" MB) to the developer: logs, captures, saves, settings and Windows version. "
            L"Detailed captures include recent game buttons and HP/PP changes. The Reddit username is included "
            L"only if you typed one. Your Windows user name is taken out. Nothing is "
            L"sent unless you press Send report.";
    add(L"STATIC", files, 0, 0, 20, 266 + dy, 480, 100);
    state.status = add(L"STATIC", L"", 0, 0, 20, 370 + dy, 480, 30);
    state.send = add(L"BUTTON", L"Send report", BS_DEFPUSHBUTTON | WS_TABSTOP, kReportSend, 20,
                     404 + dy, 150, 40);
    state.close = add(L"BUTTON", L"Don't send", WS_TABSTOP, kReportClose, 180, 404 + dy, 130,
                      40);
    add(L"BUTTON", L"Open folder", WS_TABSTOP, kReportFolder, 370, 404 + dy, 130, 40);

    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(state.edit);
    // Until the window closes (WM_DESTROY posts the WM_QUIT that ends this).
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (state.worker.joinable()) state.worker.join();
    g_report_window = nullptr;
    if (state.font) DeleteObject(state.font);
    UnregisterClassW(class_name, GetModuleHandleW(nullptr));
}

int run_game(const fs::path& root, std::wstring rom) {
    const bool collection_gpu_check = g_collection_tests_supplied &&
        gsr_collection::test_enabled(g_collection_tests, "TLA_GPU_FIELD_CHECK", session_game_index);
    if (g_collection_tests_supplied) {
        g_test_variables = g_collection_tests.test_variables;
        const auto enabled = [](const char* environment) {
            return gsr_collection::test_enabled(g_collection_tests, environment, session_game_index);
        };
        // Run-time code compiling keeps its selected state even when the master switch is off.
        g_test_selfheal_ram = g_collection_tests.tests[gsr_collection::test_index("GBARECOMP_SELFHEAL_RAM")];
        g_test_obj_record = enabled("GSR_OBJ_RECORD");
        g_test_map_record = enabled("GSR_MAP_RECORD");
        g_test_effect_trace = enabled("GSR_EFFECT_TRACE");
        g_test_unpacker_force_fault = enabled("GSR_UNPACKER_FORCE_FAULT");
        g_test_unpacker_audit = enabled("GSR_UNPACKER_AUDIT");
        g_test_cost_probe = enabled("GBARECOMP_COST_PROBE");
        g_test_host_prof = enabled("GBARECOMP_HOST_PROF");
        g_test_present_cadence = enabled("GBARECOMP_PRESENT_CADENCE");
    }
    if (!prepare_collection_rom(root, rom)) return 1;
    const gsr_collection::ManagedFiles& files = g_active_files;
    HANDLE log_file = INVALID_HANDLE_VALUE;
    // Close the session log if it is open, say why, and give up the start.
    auto fail = [&](const std::wstring& text, UINT icon = MB_ICONERROR) {
        if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
        MessageBoxW(nullptr, text.c_str(), session_game().title_w,
                    MB_OK | icon | MB_SETFOREGROUND);
        return 1;
    };
    // Golden Sun's flash save is 64 KiB; the engine refuses a larger .sav
    // (runtime.cpp "save file too large"). An emulator's larger save of this
    // game becomes its 64 KiB image (emulator_save.h); otherwise say why
    // instead of exiting.
    constexpr std::uintmax_t kGameSaveBytes = gsr_collection::emulator_save::kFlashBytes;
    {
        const fs::path save = active_save_path();
        std::error_code save_ec;
        const std::uintmax_t save_size = fs::file_size(save, save_ec);
        std::string repair_error;
        if (!save_ec && save_size > kGameSaveBytes && save == files.save &&
            gsr_collection::emulator_save::repair_oversized(files, save, session_game_index, repair_error))
            launcher_log(L"Start game: emulator save " + save.wstring() + L" converted to 65536 bytes; "
                         L"the original is in Saves\\Imported.");
        else if (!save_ec && save_size > kGameSaveBytes) {
            launcher_log(L"Start game: save file " + save.wstring() + L" is " +
                         std::to_wstring(save_size) +
                         L" bytes, larger than 65536: not started.");
            const std::wstring text =
                L"This save file can't be used\n\n"
                L"This save file was made by an emulator or "
                L"another program, and Golden Sun Recompiled can't read it.\n\n" +
                save.wstring() +
                L"\n\nMove it to another folder or delete it, then start the "
                L"game again. The game will make a new save there.";
            return fail(text, MB_ICONWARNING);
        }
    }
    // The game runs without the BIOS, so no BIOS path is passed.

    const fs::path game = gsr_session::engine(root, session_game_index);
    if (!fs::is_regular_file(game)) {
        const std::wstring exe = session_game().executable_w;
        launcher_log(L"Start game: " + exe + L" not found.");
        return fail(exe + L" was not found. Run the build first.");
    }

    fs::create_directories(root / L"recomp_cache");

    const fs::path logs_dir = root / L"logs";
    std::error_code dir_ec;
    fs::create_directories(logs_dir, dir_ec);
    std::wstring log_path;
    if (!dir_ec) {
        prune_old_logs(logs_dir);
        log_path = make_session_log_path(logs_dir);
        // FILE_FLAG_WRITE_THROUGH: every WriteFile is committed to disk
        // before it returns, not left in the OS cache (see the session log
        // capture note above).
        log_file = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                               nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                               nullptr);
    }
    // A log that can't be opened (full disk, permissions) must not block
    // play: the game then runs with its output unredirected.
    const bool logging = (log_file != INVALID_HANDLE_VALUE);

    // The session log path is not printed anywhere (no console); logs/latest.txt,
    // rewritten on every launch, names the most recent session log.
    if (logging) {
        std::ofstream latest(logs_dir / L"latest.txt", std::ios::binary | std::ios::trunc);
        if (latest) latest << wide_to_utf8(log_path) << '\n';

        if (g_audio_settings.copy_session_id_to_clipboard) {
            // Failure is intentionally silent; logging and launch continue.
            copy_session_id_to_clipboard(log_path);
        }
    }

    ChildEnvironment child_environment;
    if (!child_environment.valid()) {
        launcher_log(L"Start game: the game environment could not be prepared.");
        return fail(L"The game environment could not be prepared.");
    }

    // The variables both platforms set the same way (session_environment.h);
    // what differs on Windows is passed in. The frame
    // timing files and the input recording follow below.
    gsr::ChildEnvironmentPlan plan;
    gsr::CommonEnvironment common;
    common.controls_dir = wide_to_utf8((g_collection_root / L"Controls").wstring());
    fs::create_directories(g_collection_root / "Controls");
    common.state_base = wide_to_utf8((g_test_progress.state_base.empty()
        ? files.state_base : g_test_progress.state_base).wstring());
    common.heal_cache = wide_to_utf8((root / L"recomp_cache").wstring());
    // Release: point the game's run-time code compiler at the bundled g++ (absent on dev).
    const fs::path toolchain = bundled_toolchain(root);
    if (std::filesystem::exists(toolchain / L"bin" / L"g++.exe"))
        common.heal_toolchain = wide_to_utf8(toolchain.wstring());
    if (session_game_index == 1)  // The Lost Age imports Golden Sun saves.
        common.save_import = g_audio_settings.gs_save_import;
    // Drawing the field with the graphics card is a persistent player
    // setting. For any frame the card cannot reproduce, the game falls back
    // to the console compositor. The GPU field check forces the card on and
    // the fallback on.
    common.gpu_field = collection_gpu_check || g_audio_settings.gpu_field;
    // "Draw ONLY with the graphics card" turns the console compositor off:
    // a frame the card refuses is painted a flat colour instead of quietly
    // falling back, because the refusals are exactly what still needs finding.
    common.gpu_field_only = !collection_gpu_check && g_audio_settings.gpu_field &&
                            g_audio_settings.gpu_field_only;
    gsr::add_common_environment(plan, common);
    const auto report_settings = gsr_collection::load_settings(g_collection_root);
    plan.put("GSR_REPORT_HISTORY", report_settings[session_game_index].detailed_reports ? "1" : "0");

    // Replay and recording are mutually exclusive in the runner. Reject an
    // explicit conflict before spawning, rather than allow a partial,
    // misleading session. Input is recorded only when GBARECOMP_INPUT_RECORD
    // is set explicitly and inherited from the environment.
    const std::wstring explicit_input_record =
        inherited_environment_value(L"GBARECOMP_INPUT_RECORD");
    const std::wstring input_replay =
        inherited_environment_value(L"GBARECOMP_INPUT_REPLAY");
    const auto input_record_policy =
        gsr::resolve_launcher_input_record_policy(
            explicit_input_record, !input_replay.empty());
    if (input_record_policy.replay_conflict) {
        return fail(L"GBARECOMP_INPUT_RECORD cannot be used together with "
                    L"GBARECOMP_INPUT_REPLAY.");
    }
    if (input_record_policy.enabled) {
        const fs::path input_path(input_record_policy.path);
        std::error_code input_ec;
        if (!input_path.parent_path().empty())
            fs::create_directories(input_path.parent_path(), input_ec);
        if (input_ec || fs::exists(input_path) ||
            !create_empty_file_exclusive(input_path)) {
            return fail(L"The input recording path could not be created "
                        L"without overwriting an existing file.");
        }
        child_environment.set(L"GBARECOMP_INPUT_RECORD",
                              input_record_policy.path);
    }
    if (logging) {
        const std::string state =
            std::string("[launcher] input_record=") +
            (input_record_policy.enabled ? "ENABLED path=\"" +
                 wide_to_utf8(input_record_policy.path) + "\"\n"
                                         : "DISABLED\n");
        DWORD written = 0;
        WriteFile(log_file, state.data(), static_cast<DWORD>(state.size()),
                  &written, nullptr);
        FlushFileBuffers(log_file);
    }

    // The test options are diagnostics, never part of the faithful default.
    // An option that is off is removed from the child, so a value set from a
    // shell cannot silently turn this into a crutch run. Run-time code
    // compiling is the one option that is on by default. The BIOS logs and
    // the test variables whose launcher box was retired are always removed.
    struct TestOptionValue {
        const char* name;
        bool enabled;
    };
    const TestOptionValue test_option_values[] = {
        {"GBARECOMP_SELFHEAL_RAM", g_test_selfheal_ram},
        {"GSR_OBJ_RECORD", g_test_obj_record},
        {"GSR_MAP_RECORD", g_test_map_record},
        {"GSR_EFFECT_TRACE", g_test_effect_trace},
        {"GSR_UNPACKER_FORCE_FAULT", g_test_unpacker_force_fault},
        {"GSR_UNPACKER_AUDIT", g_test_unpacker_audit},
        {"GBARECOMP_COST_PROBE", g_test_cost_probe},
        {"GBARECOMP_HOST_PROF", g_test_host_prof},
        {"GBARECOMP_PRESENT_CADENCE", g_test_present_cadence},
    };
    const auto test_option_state = [&](const char* name) -> std::optional<bool> {
        for (const TestOptionValue& value : test_option_values)
            if (std::strcmp(value.name, name) == 0) return value.enabled;
        // Every other option only a launch with collection test settings
        // decides (GPU field check, Console sprite memory).
        if (g_collection_tests_supplied)
            return gsr_collection::test_enabled(g_collection_tests, name, session_game_index);
        return std::nullopt;
    };
    // The host profiler names the file it writes its samples to; put it beside
    // this session's log so the two are matched by name.
    std::string host_prof_file;
    if (!log_path.empty()) {
        std::wstring prof_path = log_path;
        const std::size_t dot = prof_path.rfind(L".log");
        if (dot != std::wstring::npos) prof_path.resize(dot);
        host_prof_file = wide_to_utf8(prof_path + L".hostprof.txt");
    }
    gsr::add_test_environment(plan, test_option_state, host_prof_file, !kReleaseLauncher);
    gsr::add_music_environment(plan, g_collection_root, session_game_index);
    if (collection_gpu_check) plan.enabled_tests += ",GSR_GPU_FIELD=1,GSR_GPU_FIELD_ONLY=0";
    gsr::remove_variables(plan, gsr::bios_log_variables);
    for (const std::string& name : plan.unset)
        child_environment.unset(utf8_to_wide(name));
    for (const auto& [name, value] : plan.set)
        child_environment.set(utf8_to_wide(name), utf8_to_wide(value));
    // Record what actually reached the child, so the session log shows
    // whether a diagnostic was set even if the game did not act on it.
    if (logging) {
        std::string enabled_list = plan.enabled_tests;
        if (!enabled_list.empty()) enabled_list += ",";
        enabled_list += "GSR_FRAME_REWIND,GSR_SCREEN_FILTERS,GSR_UNPACKER_CATCH";
        const std::string line =
            std::string("[launcher] test_variables=") +
            (g_test_variables ? "ON" : "OFF") + " set=" + enabled_list + "\n";
        DWORD written = 0;
        WriteFile(log_file, line.data(), static_cast<DWORD>(line.size()),
                  &written, nullptr);
        FlushFileBuffers(log_file);
    }

    if (logging && !kReleaseLauncher) {
        // Respect an explicit developer override inherited by the launcher.
        fs::path events_path = log_path;
        fs::path phase_path = log_path;
        events_path.replace_extension(L".events.csv");
        phase_path.replace_extension(L".phase.csv");
        if (!child_environment.contains(L"GBARECOMP_FRAME_EVENTS"))
            child_environment.set(L"GBARECOMP_FRAME_EVENTS",
                                  events_path.wstring());
        if (!child_environment.contains(L"GBARECOMP_FRAME_PHASE"))
            child_environment.set(L"GBARECOMP_FRAME_PHASE",
                                  phase_path.wstring());
    }

    std::wstring command = L"\"" + game.wstring() + L"\"";
    command += L" --rom \"" + rom + L"\"";
    command += L" --save \"" + active_save_path().wstring() + L"\"";
    // Developer-only replay seam. The normal launcher command is unchanged
    // when these inherited variables are absent. Input replay is already
    // inherited by ChildEnvironment; these controls only bridge the state
    // path and an optional windowed frame budget to the runner CLI.
    gsr::append_developer_replay_arguments(
        command, inherited_environment_value(L"GBARECOMP_LOAD_STATE"),
        inherited_environment_value(L"GBARECOMP_REPLAY_FRAMES"));
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    HANDLE out_read = nullptr, out_write = nullptr;
    HANDLE err_read = nullptr, err_write = nullptr;
    BOOL inherit_handles = FALSE;
    if (logging) {
        SECURITY_ATTRIBUTES pipe_sa{};
        pipe_sa.nLength = sizeof(pipe_sa);
        pipe_sa.bInheritHandle = TRUE;
        if (CreatePipe(&out_read, &out_write, &pipe_sa, 0) &&
            CreatePipe(&err_read, &err_write, &pipe_sa, 0)) {
            // Only the write ends are inherited by the child. If it also
            // inherited the read ends, its copies would keep the pipes open
            // after the real write ends close, and the reader threads would
            // never see EOF.
            SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);
            startup.dwFlags |= STARTF_USESTDHANDLES;
            startup.hStdOutput = out_write;
            startup.hStdError = err_write;
            startup.hStdInput = nullptr;
            inherit_handles = TRUE;
        } else {
            if (out_read) CloseHandle(out_read);
            if (out_write) CloseHandle(out_write);
            if (err_read) CloseHandle(err_read);
            if (err_write) CloseHandle(err_write);
            out_read = out_write = err_read = err_write = nullptr;
        }
    }

    const std::set<std::wstring> rewinds_before = rewind_dirs(logs_dir);
    // After a Seamless hand-over The Lost Age runs in The Broken Seal's
    // program, and its crash handler writes beside that program.
    const fs::path host_dir = g_handover_next
        ? gsr_session::engine(gsr_session::game_root(g_collection_root, 0), 0).parent_path()
        : game.parent_path();
    // A crash file left by an earlier run must not end up in this run's report.
    {
        std::error_code stale_ec;
        for (const fs::path& dir : {game.parent_path(), host_dir}) {
            fs::remove(dir / L"crash_memory.bin", stale_ec);
            fs::remove(dir / L"crash_trail.csv", stale_ec);
            fs::remove(dir / L"crash_context.txt", stale_ec);
        }
        // The unpacker catcher's pair (src/unpacker_catch.h), written in the
        // game's working folder: at most one pair ever exists, from this run.
        fs::remove(root / L"unpacker_catch.txt", stale_ec);
        fs::remove(root / L"unpacker_catch.bin", stale_ec);
        // The unpacker guard's pair (shared_game/unpacker_guard.h), the same way.
        fs::remove(root / L"unpacker_recovered.txt", stale_ec);
        fs::remove(root / L"unpacker_recovered.bin", stale_ec);
        fs::remove(root / L"unpacker_journal.csv", stale_ec);  // Unpacker audit
    }
    const auto launch_time = fs::file_time_type::clock::now();

    PROCESS_INFORMATION process{};
    std::vector<wchar_t> environment_block = child_environment.block();
    // The game is a console-subsystem exe, so Windows would give it a console
    // window. A player release hides it; its output still reaches the
    // session log through the pipes above.
    const DWORD creation_flags = CREATE_UNICODE_ENVIRONMENT |
        (kReleaseLauncher ? CREATE_NO_WINDOW : 0);
    bool handed_over = false;
    if (g_handover_next) {
        gbarecomp::handover::Launch launch;
        launch.plugin = (game.parent_path() / session_game().engine).wstring();
        launch.command_line = command;
        launch.directory = root.wstring();
        launch.environment.assign(environment_block.begin(), environment_block.end());
        handed_over = gbarecomp::handover::run(launch, out_write, err_write,
                                               &process.hProcess, &process.dwProcessId);
        launcher_log(handed_over
            ? L"Seamless: The Lost Age runs in The Broken Seal's window."
            : L"Seamless: no window to hand over to; starting The Lost Age on its own.");
    }
    if (!handed_over &&
        !CreateProcessW(game.c_str(), mutable_command.data(), nullptr, nullptr,
                        inherit_handles, creation_flags,
                        environment_block.data(), root.c_str(), &startup,
                        &process)) {
        const DWORD start_error = GetLastError();
        if (out_read) CloseHandle(out_read);
        if (out_write) CloseHandle(out_write);
        if (err_read) CloseHandle(err_read);
        if (err_write) CloseHandle(err_write);
        launcher_log(L"Start game: Windows could not start " + game.wstring() +
                     L" (error " + std::to_wstring(start_error) + L").");
        return fail(L"Windows could not start the recompiled game.");
    }
    if (process.hThread) CloseHandle(process.hThread);
    launcher_log(L"Start game: running " + game.wstring() + L", session log " +
                 (log_path.empty() ? std::wstring(L"(none)")
                                   : fs::path(log_path).filename().wstring()) + L".");

    if (out_write && err_write) {
        // Our copies of the write ends must close before the readers start:
        // while any write-end handle is open, ReadFile blocks instead of
        // returning EOF.
        CloseHandle(out_write);
        CloseHandle(err_write);
        SessionLogWriter writer(log_file);
        std::thread out_thread(pump_pipe_to_log, out_read, "[OUT] ", &writer);
        std::thread err_thread(pump_pipe_to_log, err_read, "[ERR] ", &writer);
        // Both pipes reach EOF only once the child has exited and released
        // its handles, so joining doubles as the wait for the child, with
        // everything it wrote already logged.
        out_thread.join();
        err_thread.join();
    }
    // Its output ended but the program still runs: The Broken Seal handed
    // over and its program keeps the window for The Lost Age (handover.h).
    DWORD exit_code = 0;
    bool program_waits = false;
    if (WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT) {
        std::int32_t code = 0;
        program_waits = gbarecomp::handover::query(process.dwProcessId, &code);
        if (program_waits) exit_code = static_cast<DWORD>(code);
    }
    if (!program_waits) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &exit_code);
    }
    if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
    log_file=INVALID_HANDLE_VALUE;
    CloseHandle(process.hProcess);

    std::string sync_error;
    const bool saves_synced = gsr_collection::sync_legacy_states(files, sync_error);
    if (!saves_synced) {
        const std::wstring message = L"Your savestates could not be copied into Saves.\n\n" +
                                     utf8_to_wide(sync_error);
        launcher_log(message);
        MessageBoxW(nullptr, message.c_str(), session_game().title_w,
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }

    {
        std::vector<std::wstring> new_rewinds;
        for (const std::wstring& dir : rewind_dirs(logs_dir))
            if (!rewinds_before.count(dir)) new_rewinds.push_back(dir);
        std::error_code time_ec;
        const fs::path crash_dir = handed_over ? host_dir : game.parent_path();
        const fs::path crash_report = crash_dir / L"crash_report.txt";
        const bool crashed = fs::is_regular_file(crash_report, time_ec) &&
            fs::last_write_time(crash_report, time_ec) >= launch_time && !time_ec;
        const bool unpacker = fs::is_regular_file(root / L"unpacker_recovered.txt", time_ec);
        launcher_log(L"Game ended: exit code " + std::to_wstring(exit_code) +
                     (crashed ? L", crashed (crash_report.txt written)" : L"") +
                     (unpacker ? L", unpacker crash caught (unpacker_recovered.txt)" : L"") +
                     L", rewind captures " + std::to_wstring(new_rewinds.size()) + L".");
        // Seamless mode: The Broken Seal wrote its Clear Data and asks for The
        // Lost Age. This is a hand-over, not a failure; the session exits with
        // the same code and the collection window starts the next game.
        const int seamless_slot =
            gbarecomp::seamless::slot_of_exit_code(static_cast<int>(exit_code));
        if (session_game_index == 0 && saves_synced && seamless_slot >= 0) {
            launcher_log(L"Seamless: The Broken Seal saved Clear Data to slot " +
                         std::to_wstring(seamless_slot + 1) + L"; starting The Lost Age.");
            if (kReleaseLauncher && (!new_rewinds.empty() || crashed || unpacker)) {
                const auto reports = make_bug_report(root, game.parent_path(), crash_dir,
                                                     log_path, new_rewinds, crashed, exit_code);
                if (!reports.empty() && reports.front().extension() == L".zip") {
                    keep_seamless_reports(reports);
                    launcher_log(L"Seamless: bug report kept for the end of The Lost Age (" +
                                 std::to_wstring(reports.size()) + L" file(s)).");
                }
            }
            g_session_exit_code = static_cast<int>(exit_code);
            return 0;
        }
        if (program_waits) gbarecomp::handover::quit();
        if (saves_synced && exit_code == gbarecomp::soft_reset::kExitCode)
            g_session_exit_code = static_cast<int>(exit_code);
        if (kReleaseLauncher) {
            std::vector<fs::path> reports;
            if (!new_rewinds.empty() || crashed || unpacker)
                reports = make_bug_report(root, game.parent_path(), crash_dir, log_path,
                                          new_rewinds, crashed, exit_code);
            // A folder (zipping failed) is offered alone; the kept zips then
            // wait for the next session.
            if (session_game_index == 1 &&
                (reports.empty() || reports.front().extension() == L".zip")) {
                const std::vector<fs::path> kept = take_seamless_reports();
                reports.insert(reports.end(), kept.begin(), kept.end());
            }
            offer_bug_report(reports, crashed, unpacker);
        }
    }
    return saves_synced ? 0 : 1;
}

}  // namespace

int gsr_session_main(int game, int, char**) {
    session_game_index = game;
    // The only way in: the collection launcher starts this session.
    bool collection_play = false;
    int seamless_slot = -1;
    int argument_count = 0;
    if (wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count)) {
        for (int i = 1; i < argument_count; ++i) {
            if (std::wcscmp(arguments[i], L"--collection-play") == 0)
                collection_play = true;
            else if (std::wcscmp(arguments[i], L"--seamless-slot") == 0) {
                // Slot 0..2 of The Broken Seal's save, from the collection window.
                if (++i < argument_count)
                    seamless_slot = gbarecomp::seamless::parse_slot(arguments[i]);
            }
            else if (std::wcscmp(arguments[i], L"--collection-tests") == 0) {
                if (g_collection_tests_supplied || ++i >= argument_count ||
                    !gsr_collection::parse_tests(wide_to_utf8(arguments[i]),
                                                 g_collection_tests)) {
                    MessageBoxW(nullptr, (L"Collection test settings must contain exactly " + std::to_wstring(gsr_collection::test_options.size() + 1) + L" binary digits.").c_str(),
                                session_game().title_w, MB_OK | MB_ICONERROR);
                    LocalFree(arguments);
                    return 1;
                }
                g_collection_tests_supplied = true;
            }
            else if (std::wcscmp(arguments[i], L"--english-save-test") == 0) {
                if (!g_english_test_base.empty() || ++i >= argument_count ||
                    !fs::path(arguments[i]).is_absolute()) {
                    MessageBoxW(nullptr, L"The English test save needs one absolute path.",
                                session_game().title_w, MB_OK | MB_ICONERROR);
                    LocalFree(arguments);
                    return 1;
                }
                g_english_test_base = arguments[i];
            }
            else if (std::wcscmp(arguments[i], L"--collection-root") == 0) {
                if (++i >= argument_count || !fs::path(arguments[i]).is_absolute()) {
                    MessageBoxW(nullptr, L"The collection folder must be an absolute path.",
                                session_game().title_w, MB_OK | MB_ICONERROR);
                    LocalFree(arguments);
                    return 1;
                }
                g_collection_root = fs::path(arguments[i]).lexically_normal();
            }
        }
        LocalFree(arguments);
    }
    if ((g_collection_tests_supplied || !g_english_test_base.empty()) && (kReleaseLauncher || !collection_play)) {
        MessageBoxW(nullptr, L"Collection test settings require a developer collection launch.",
                    session_game().title_w, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!collection_play || g_collection_root.empty()) {
        MessageBoxW(nullptr, L"Start this game from the collection launcher.",
                    session_game().title_w, MB_OK | MB_ICONERROR);
        return 1;
    }
    const fs::path root = gsr_session::game_root(g_collection_root, session_game_index);
    if (!g_english_test_base.empty()) {
        std::string error;
        if (!gsr_collection::open_english_save_test(g_collection_root, session_game_index,
                                                  g_english_test_base, g_test_progress, error)) {
            MessageBoxW(nullptr, utf8_to_wide(error).c_str(), session_game().title_w, MB_OK | MB_ICONERROR);
            return 1;
        }
    }
    // "Skip the ROM check" (any_rom.h): this session and the game read it
    // from here.
    _putenv_s(gbarecomp::kAnyRomEnv, load_launcher_audio_settings(root).any_rom ? "1" : "0");
    // The Lost Age's game inherits The Broken Seal's save (seamless.h).
    const fs::path gs_save = session_game_index == 1
        ? gsr_session::broken_seal_save(g_collection_root) : fs::path{};
    if (!gs_save.empty())
        SetEnvironmentVariableW(utf8_to_wide(gbarecomp::seamless::kSaveEnv).c_str(),
                                gs_save.c_str());
    fs::current_path(root);
    const std::string crash_root = root.string();
    gbarecomp::crash_handler_install(crash_root.c_str());
    SetProcessDPIAware();
    // Windows shows its "starting" mouse cursor until a new program opens a
    // window or reads a message; this one only waits for the game.
    MSG message{};
    if (PostMessageW(nullptr, WM_NULL, 0, 0)) GetMessageW(&message, nullptr, 0, 0);
    open_launcher_log(root);
    g_audio_settings = kReleaseLauncher ? release_launch_settings(root)
                                        : load_launcher_audio_settings(root);
    std::wstring rom = remembered_rom(root);
    if (seamless_slot >= 0 && session_game_index == 1) {
        if (!rom.empty() && !gs_save.empty()) {
            // Seamless mode: The Broken Seal just saved its Clear Data. The
            // game inherits the save (set above) and the slot from this process.
            launcher_log(L"Seamless: starting The Lost Age with The Broken Seal's save, slot " +
                         std::to_wstring(seamless_slot + 1) + L".");
            SetEnvironmentVariableW(utf8_to_wide(gbarecomp::seamless::kSlotEnv).c_str(),
                                    std::to_wstring(seamless_slot + 1).c_str());
            g_handover_next = true;
        } else {
            gbarecomp::handover::quit();  // release the waiting Broken Seal program
        }
    }
    if (rom.empty()) rom = choose_rom(root);
    else launcher_log(L"Play: using the remembered ROM " + rom + L".");
    int result = 0;
    if (!rom.empty()) {
        // The launcher only starts built games: the build went missing just
        // now. A hand-over skips this check, which reads every game file.
        if (kReleaseLauncher && !g_handover_next && !game_code_ready(root)) {
            launcher_log(L"The game is not built.");
            MessageBoxW(nullptr,
                        L"This game's files are missing or have changed. Choose Rebuild game "
                        L"in the launcher's settings, then play again.",
                        session_game().title_w, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        } else {
            launcher_log(L"Starting the game.");
            result = run_game(root, rom);
        }
    }
    if (g_handover_next) gbarecomp::handover::quit();  // run_game stopped before handing over
    gbarecomp::crash_handler_mark_clean_exit();
    return g_session_exit_code ? g_session_exit_code : result;
}
