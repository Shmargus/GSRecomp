// Direct Broken Seal save transfer through the Lost Age's existing link-data importer.
#include "tla_rom_version.h"
#include "tla.h"
#include "env_flag.h"
#include "gs_save.h"
#include "save_extension.h"
#include "gba_bus.h"
#include "runtime.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "seamless.h"
#include "host_config_ui.h"
#include "tla_save_update.h"
#include "../../shared_game/field_character.h"
#include "../../shared_game/menu_text.h"
#include "../../shared_game/tla_tbs_name_glyphs.h"
#include "../../shared_game/save_files.h"
#include "../../shared_game/party_window_fade.h"

#ifdef GBARECOMP_HAVE_IMGUI
#include "imgui.h"
#endif
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <SDL_syswm.h>
#elif defined(__ANDROID__)
#include <SDL_system.h>
#include <jni.h>
#endif

namespace {
void english_transfer_names(std::array<std::uint8_t, gs_save::kTransferBytes>& block);
void english_transfer_names(std::array<std::uint8_t, gs_save::kTransferBytes>& block) {
    // The Lost Age Chinese patch stores names as 16-bit codes at the start of
    // each party record. These are the codes its own fresh save uses for the
    // default names (罗宾, 杰拉德, 伊万, 米雅莉, 加西亚, 加斯敏, 西芭), so the
    // imported party reads exactly like a run that never inherited anything.
    static const std::uint16_t kNames[7][7] = {
        {0x053F, 0x0181, 0},              // 罗宾
        {0x0439, 0x04C1, 0x024E, 0},      // 杰拉德
        {0x08DC, 0x07CF, 0},              // 伊万
        {0x057A, 0x08A4, 0x04E7, 0},      // 米雅莉
        {0x03FC, 0x0814, 0x08A6, 0},      // 加西亚
        {0x03FC, 0x0737, 0x058B, 0},      // 加斯敏
        {0x0814, 0x0124, 0},              // 西芭
    };
    for (int i = 0; i < 7; ++i) {
        std::uint8_t* name = block.data() + 0x520 + i * 0x14C;
        std::memset(name, 0, 14);
        for (int c = 0; c < 7 && kNames[i][c]; ++c) {
            name[c * 2] = std::uint8_t(kNames[i][c] & 0xFF);
            name[c * 2 + 1] = std::uint8_t(kNames[i][c] >> 8);
        }
    }
}

namespace fs = std::filesystem;
bool g_enabled = true, g_headless = false;
struct PickerResult {
    fs::path path;
    std::string error;
    std::atomic<bool> done{false};
};
struct SaveSelection {
    std::shared_ptr<PickerResult> picker;
    std::vector<gs_save::ClearSlot> slots;
    unsigned row = 0;
};
enum class PickerStatus { Waiting, Cancelled, Ready, Error };
enum class ImportStage { Idle, File, Slots, Error, Finish };
struct ImportMenu {
    ImportStage stage = ImportStage::Idle;
    SaveSelection source;
    std::string error;
    std::uint16_t held = 0x3FF;
    bool accepted = false;
    unsigned long long ready_frame = 0;
} g_import_menu;
enum class UpdateStage { Idle, File, Slots, Destination, Confirm, Updated, Error };
struct UpdateMenu {
    UpdateStage stage = UpdateStage::Idle;
    SaveSelection source;
    std::string error;
    std::vector<std::uint8_t> flash, extension;  // files 1-3 and 4-9 as listed
    std::vector<tla_save_update::Slot> destinations;
    unsigned destination = 0;
    unsigned viewport = 0;
} g_update_menu;

bool update_active() { return g_update_menu.stage != UpdateStage::Idle; }
int (*g_next_literal)(std::uint32_t, std::uint32_t, std::uint32_t*) = nullptr;
int (*g_next_alu)(std::uint32_t, std::uint32_t, std::uint32_t*) = nullptr;

// Seamless mode (engine seamless.h): the launcher started this run as The
// Broken Seal ended, with its save file and slot. No key is pressed for the
// player. Each step the game would wait for is taken directly:
//   1. The intro. The game starts in room 0 entrance 1 (0x080C99B4). Right
//      after that (0x080C99D6 calls 0x08038348), the start room becomes the
//      title, room 1 entrance 1, as Start in the intro asks for
//      (0x080D2AA4(1, 1)).
//   2. The title routine 0x0804D5AC takes its own no-saves path and returns
//      New Game (cmp r0,#0 at 0x0804D5C0 compared with r0 itself).
//   3. Felix is named as usual.
//   4. "Load a Golden Sun save file?". Its message (0x08038040 with r0 = 0x24)
//      and window close (0x08038140) do not run, and Yes/No (0x08038378)
//      returns 0, Yes (engine guest_return_now).
//   5. The import takes that file and slot without asking.
// The picture stays black (engine set_screen_veil) except while Felix is
// named, and again from the end of the import, so only the naming shows.
enum class Seamless { Off, Intro, Title, Naming, Question, Close, Done };
Seamless g_seamless = Seamless::Off;
// The Broken Seal's save, from the launcher; empty when it gave none.
fs::path g_broken_seal_save;
// The Lost Age's managed Saves folder, from --save; holds TBS saves too.
fs::path g_tla_save_dir;
unsigned g_seamless_slot = 0;
const std::uint32_t kStartRoomSetPc = TLA_ROM(0x08038348u);  // first call after it
constexpr std::uint32_t kRoomAddr = 0x02000420u;        // u16, entrance +2
constexpr std::uint32_t kEntranceAddr = 0x02000422u;
constexpr std::uint16_t kIntroRoom = 0u, kTitleRoom = 1u, kStartEntrance = 1u;
const std::uint32_t kTitleNoSavesTestPc = TLA_ROM(0x0804D5C0u);
const std::uint32_t kNamingEntryPc = TLA_ROM(0x080382F8u);  // title code's naming call
const std::uint32_t kMessagePc = TLA_ROM(0x08038040u);      // r0 = text ID
const std::uint32_t kQuestionText = TLA_TEXT(0x24u);
const std::uint32_t kYesNoPc = TLA_ROM(0x08038378u);        // 0 = Yes
const std::uint32_t kMessageClosePc = TLA_ROM(0x08038140u);

// Remember when the screen was covered. In the shortest complete Seamless
// run, the wait before naming and the wait during import each took at most
// 555 frames. After 600 frames (10 s), show the screen again so the player
// can finish by hand.
constexpr unsigned long long kNotCovered = ~0ull;
constexpr unsigned long long kCoverLimitFrames = 600;
unsigned long long g_covered_at = kNotCovered;

void cover(bool immediately = false) {
    gbarecomp::set_screen_veil(true, immediately);
    g_covered_at = runtime_current_frame();
}
void uncover() {
    gbarecomp::set_screen_veil(false);
    g_covered_at = kNotCovered;
}

fs::path utf8_path(const char* value) {
    return fs::path(reinterpret_cast<const char8_t*>(value));
}
std::vector<gs_save::ClearSlot> read_slots(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() != std::streamoff(gs_save::kFileBytes)) return {};
    std::vector<std::uint8_t> bytes(gs_save::kFileBytes);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) return {};
    // Files 4..9 live in the companion file beside it (gba/save_extension.h).
    std::vector<std::uint8_t> more;
    std::ifstream companion(gba::save_extension_path(path), std::ios::binary);
    if (companion) more.assign(std::istreambuf_iterator<char>(companion), {});
    return gs_save::cleared_slots(bytes, more);
}

fs::path base_dir() {
    fs::path base;
    if (char* dir = SDL_GetBasePath()) { base = utf8_path(dir); SDL_free(dir); }
    return base;
}

std::shared_ptr<PickerResult> ready_picker(fs::path path) {
    auto result = std::make_shared<PickerResult>();
    result->path = std::move(path);
    result->done.store(true, std::memory_order_release);
    return result;
}

fs::path detect_save(const fs::path& base) {
    // Prefer The Broken Seal's save in this collection first.
    if (!g_broken_seal_save.empty() && !read_slots(g_broken_seal_save).empty())
        return g_broken_seal_save;
    std::vector<fs::path> folders;
    std::ifstream cache("local/gs-save-path.txt");
    std::string previous;
    if (std::getline(cache, previous) && !previous.empty()) {
        auto path = utf8_path(previous.c_str());
        if (!read_slots(path).empty()) return path;
        if (path.has_parent_path()) folders.push_back(path.parent_path());
    }
    if (g_broken_seal_save.has_parent_path()) folders.push_back(g_broken_seal_save.parent_path());
    if (!g_tla_save_dir.empty()) folders.push_back(g_tla_save_dir);
#ifdef _WIN32
    wchar_t documents[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents)))
        folders.emplace_back(documents);
#elif !defined(__ANDROID__)
    if (const char* home = std::getenv("HOME")) folders.push_back(fs::path(home) / "Documents");
#endif
    std::error_code ec;
    folders.push_back(fs::current_path(ec));
    if (!base.empty()) folders.push_back(base);
    for (const auto& folder : folders) {
        if (folder.empty()) continue;
        std::vector<fs::path> candidates;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string extension = it->path().extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            if (extension == ".sav") candidates.push_back(it->path());
        }
        // Stable choice when more than one Broken Seal file exists; validate contents,
        // because Lost Age saves share the CAMELOT signature.
        std::sort(candidates.begin(), candidates.end());
        for (const auto& path : candidates)
            if (!read_slots(path).empty()) return fs::absolute(path, ec);
        ec.clear();
    }
    return {};
}

#if !defined(_WIN32) && !defined(__ANDROID__)
std::string shell_quote(const std::string& value) {
    std::string out = "'";
    for (char c : value) out += c == '\'' ? "'\\''" : std::string(1, c);
    return out + "'";
}
#endif

std::shared_ptr<PickerResult> browse_for_save(SDL_Window* owner_window = nullptr) {
    auto result = std::make_shared<PickerResult>();
    // Headless import checks use TLA_GS_SAVE_TEST_FILE, _SLOT and _WAIT_FRAMES.
    if (g_headless) {
        if (const char* file = std::getenv("TLA_GS_SAVE_TEST_FILE")) result->path = utf8_path(file);
        result->done.store(true, std::memory_order_release);
        return result;
    }
    const fs::path base = base_dir();
    // Capture translated display text before the detached picker thread starts.
    const std::string picker_title = gbarecomp::ui_text("Select your Golden Sun save file");
    const std::string save_filter = gbarecomp::ui_text("Golden Sun save (*.sav)");
    const std::string all_files = gbarecomp::ui_text("All files");
#ifdef _WIN32
    HWND owner = nullptr;
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (SDL_Window* window = owner_window ? owner_window : SDL_GetKeyboardFocus();
        window && SDL_GetWindowWMInfo(window, &info)) owner = info.info.win.window;
#endif
    // Only the private result is shared. Guest memory, SDL and audio remain
    // on the game thread. Closing TLA does not wait for an open file dialog.
    std::thread([result, base, picker_title, save_filter, all_files
#ifdef _WIN32
                 , owner
#endif
    ] {
        try {
            const fs::path detected = detect_save(base);
            if (!detected.empty()) {
                const auto text = detected.u8string();
                std::fprintf(stderr, "[gs-save-import] Preselected %s\n", reinterpret_cast<const char*>(text.c_str()));
            }
#ifdef _WIN32
            const auto wide_text = [](const std::string& text) {
                const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                    static_cast<int>(text.size()), nullptr, 0);
                std::wstring wide(size, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, text.data(),
                    static_cast<int>(text.size()), wide.data(), size);
                return wide;
            };
            const std::wstring title = wide_text(picker_title);
            const std::wstring filter = wide_text(save_filter) + L'\0' + L"*.sav" + L'\0' +
                wide_text(all_files) + L'\0' + L"*.*" + L'\0';
            wchar_t path[32768]{};
            const std::wstring initial = detected.wstring();
            std::copy_n(initial.c_str(), std::min(initial.size(), std::size(path) - 1), path);
            const std::wstring folder = detected.parent_path().wstring();
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = owner;
            ofn.lpstrFilter = filter.c_str();
            ofn.lpstrFile = path;
            ofn.nMaxFile = static_cast<DWORD>(std::size(path));
            ofn.lpstrInitialDir = folder.empty() ? nullptr : folder.c_str();
            ofn.lpstrTitle = title.c_str();
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) result->path = fs::path(path);
            else if (CommDlgExtendedError()) result->error = "Could not open the file browser.";
#elif defined(__ANDROID__)
            std::error_code ec;
            fs::create_directories("local", ec);
            const fs::path destination = fs::absolute("local/imported-gs-save.sav", ec);
            auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
            if (!env || env->PushLocalFrame(8) < 0) {
                result->error = "Could not open the file browser.";
            } else {
                const auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
                const jclass type = activity ? env->GetObjectClass(activity) : nullptr;
                const jmethodID method = type
                    ? env->GetMethodID(type, "pickFileSync", "(Ljava/lang/String;)Ljava/lang/String;")
                    : nullptr;
                if (!method) {
                    result->error = "Could not open the file browser.";
                } else {
                    const auto dest_u8 = destination.u8string();
                    const jstring dest_j = env->NewStringUTF(reinterpret_cast<const char*>(dest_u8.c_str()));
                    const auto picked = static_cast<jstring>(env->CallObjectMethod(activity, method, dest_j));
                    if (env->ExceptionCheck() || !picked) {
                        if (env->ExceptionCheck()) env->ExceptionClear();
                        result->error = "Could not open the file browser.";
                    } else if (const char* utf = env->GetStringUTFChars(picked, nullptr)) {
                        if (*utf) result->path = utf8_path(utf);
                        env->ReleaseStringUTFChars(picked, utf);
                    }
                }
                if (env->ExceptionCheck()) env->ExceptionClear();
                env->PopLocalFrame(nullptr);
            }
#else
            std::string command;
            if (std::system("command -v zenity >/dev/null 2>&1") == 0)
                command = "zenity --file-selection --title=" + shell_quote(picker_title) +
                    " --file-filter=" + shell_quote(save_filter + " | *.sav *.SAV") +
                    " --filename=" + shell_quote(detected.string()) + " 2>/dev/null";
            else if (std::system("command -v kdialog >/dev/null 2>&1") == 0)
                command = "kdialog --getopenfilename " + shell_quote(detected.empty() ? "." : detected.string()) +
                    " " + shell_quote("*.sav *.SAV|" + save_filter) + " --title " + shell_quote(picker_title) + " 2>/dev/null";
            else result->error = "Install zenity or kdialog to browse.";
            if (!command.empty()) {
                if (FILE* pipe = popen(command.c_str(), "r")) {
                    std::string path;
                    char buf[4096];
                    while (std::fgets(buf, sizeof(buf), pipe)) path += buf;
                    if (pclose(pipe) == 0) {
                        while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
                        result->path = fs::path(path);
                    }
                } else result->error = "Could not open the file browser.";
            }
#endif
        } catch (const std::exception&) {
            result->error = "Could not open the file browser.";
        }
        result->done.store(true, std::memory_order_release);
    }).detach();
    return result;
}

PickerStatus poll_picker(SaveSelection& source, std::string& error) {
    if (!source.picker->done.load(std::memory_order_acquire)) return PickerStatus::Waiting;
    if (!source.picker->error.empty()) error = source.picker->error;
    else if (source.picker->path.empty()) return PickerStatus::Cancelled;
    else {
        auto slots = read_slots(source.picker->path);
        if (!slots.empty()) {
            source.slots = std::move(slots);
            source.row = 0;
            return PickerStatus::Ready;
        }
        error = "No Golden Sun Clear Data in this file.";
    }
    return PickerStatus::Error;
}

void begin_import() {
    g_import_menu = {};
    g_import_menu.stage = ImportStage::File;
    g_import_menu.ready_frame = runtime_current_frame();
    if (g_seamless == Seamless::Close) g_seamless = Seamless::Done;
    // Only the new-game workflow may take Seamless's file automatically.
    if (g_seamless == Seamless::Done && !g_broken_seal_save.empty()) {
        g_import_menu.source.picker = ready_picker(g_broken_seal_save);
    } else if (!g_headless) {
        if (const fs::path detected = detect_save(base_dir()); !detected.empty()) {
            const auto text = detected.u8string();
            std::fprintf(stderr, "[gs-save-import] Auto-selected %s\n",
                         reinterpret_cast<const char*>(text.c_str()));
            g_import_menu.source.picker = ready_picker(detected);
        } else {
            g_import_menu.source.picker = browse_for_save();
        }
    } else {
        g_import_menu.source.picker = browse_for_save();
        if (const char* wait = std::getenv("TLA_GS_SAVE_TEST_WAIT_FRAMES"))
            g_import_menu.ready_frame += std::strtoull(wait, nullptr, 10);
    }
}

void fail(const std::string& message) {
    if (g_seamless != Seamless::Off) uncover();
    g_import_menu.error = message;
    g_import_menu.stage = ImportStage::Error;
    std::fprintf(stderr, "[gs-save-import] %s\n", message.c_str());
}
void menu_frame(gba::GbaBus& bus) {
    auto& menu = g_import_menu;
    auto& source = menu.source;
    const auto keys = bus.read16(0x03001154u);
    const auto down = std::uint16_t(keys & ~menu.held);
    menu.held = keys;
    if (menu.stage == ImportStage::File && runtime_current_frame() >= menu.ready_frame) {
        switch (poll_picker(source, menu.error)) {
        case PickerStatus::Waiting:
            return;
        case PickerStatus::Cancelled:
            menu.stage = !source.slots.empty() ? ImportStage::Slots : ImportStage::Finish;
            return;
        case PickerStatus::Error:
            fail(menu.error);
            return;
        case PickerStatus::Ready:
            break;
        }
        if (g_seamless == Seamless::Done) {
            auto it = std::find_if(source.slots.begin(), source.slots.end(), [](const auto& s) {
                return s.slot == g_seamless_slot;
            });
            if (it == source.slots.end()) fail("That slot has no Golden Sun Clear Data.");
            else {
                source.row = unsigned(it - source.slots.begin());
                menu.accepted = true;
                menu.stage = ImportStage::Finish;
            }
        } else {
            menu.stage = ImportStage::Slots;
            if (!g_headless) {
                std::error_code ec;
                fs::create_directories("local", ec);
                std::ofstream cache("local/gs-save-path.txt");
                const auto path = fs::absolute(source.picker->path, ec).u8string();
                cache << reinterpret_cast<const char*>(path.c_str()) << '\n';
            } else if (const char* slot = std::getenv("TLA_GS_SAVE_TEST_SLOT")) {
                auto it = std::find_if(source.slots.begin(), source.slots.end(), [&](const auto& s) {
                    return s.slot == std::strtoul(slot, nullptr, 10);
                });
                if (it == source.slots.end()) fail("That slot has no Golden Sun Clear Data.");
                else source.row = unsigned(it - source.slots.begin());
            }
            std::fprintf(stderr, "[gs-save-import] %zu cleared slots offered at frame %llu.\n",
                         source.slots.size(), runtime_current_frame());
        }
        return; // Opening click must not also select a slot.
    }
    if (menu.stage == ImportStage::Slots) {
        const auto slot_count = unsigned(source.slots.size());
        const auto total = slot_count + (g_headless ? 0u : 1u);
        if (down & 0x40u) source.row = (source.row + total - 1) % total;
        if (down & 0x80u) source.row = (source.row + 1) % total;
        if (down & 1u) {
            if (source.row < slot_count) {
                menu.accepted = true;
                menu.stage = ImportStage::Finish;
            } else {
                menu.stage = ImportStage::File;
                menu.ready_frame = runtime_current_frame();
                source.picker = browse_for_save();
            }
        } else if (down & 2u) menu.stage = ImportStage::Finish;
    } else if (menu.stage == ImportStage::Error && (down & 3u)) {
        menu.stage = (!source.slots.empty() && g_seamless == Seamless::Off)
            ? ImportStage::Slots : ImportStage::Finish;
    }
}

int import_literal(std::uint32_t pc, std::uint32_t original, std::uint32_t* value) {
    if (!update_active() && g_enabled && pc == TLA_ROM(0x080381F8u) && original == TLA_ROM(0x0804D7FDu) &&
        g_cpu.R[14] == TLA_OVL("title", 0x020084DBu) && g_cpu.R[0] == 0) begin_import();
    if (g_import_menu.stage != ImportStage::Idle && pc == TLA_ROM(0x0804D1DAu) && original == 0x03001150u) {
        *value = TLA_ROM(0x080000ACu); // Existing measured no-keys stand-in.
        return 1;
    }
    return g_next_literal ? g_next_literal(pc, original, value) : 0;
}
int import_alu(std::uint32_t pc, std::uint32_t original, std::uint32_t* value) {
    auto& menu = g_import_menu;
    if (pc == kTitleNoSavesTestPc && original == 0u && g_seamless == Seamless::Title) {
        *value = g_cpu.R[0];
        g_seamless = Seamless::Naming;
        std::fprintf(stderr, "[seamless] New Game\n");
        return 1;
    }
    if (menu.stage != ImportStage::Idle) {
        if (gba::GbaBus* bus = gbarecomp::active_bus()) {
            if (pc == TLA_ROM(0x0804D1EAu)) {
                menu_frame(*bus);
                g_cpu.R[2] = menu.stage == ImportStage::Finish ? 1 : 0;
            } else if (pc == TLA_ROM(0x0804D94Au) && bus->read32(g_cpu.R[13] + 24) == TLA_OVL("title", 0x020084DBu)) {
                // After its frame loop and window cleanup, use the original
                // epilogue. Saved r8 is SP+4; saved caller PC is SP+24.
                if (menu.accepted) {
                    const auto& slot = menu.source.slots[menu.source.row];
                    auto transfer = slot.transfer;
                    if (tla_rom::chinese()) english_transfer_names(transfer);
                    std::memcpy(bus->ewram_ptr() + 0x13000, transfer.data(), transfer.size());
                    // A randomized run goes on (the transfer starts at payload +0).
                    tla_new_game_imported_run(transfer.data() + 0x30);
                    bus->write32(g_cpu.R[13] + 4, 0xFFFFFFFFu);
                    std::fprintf(stderr, "[gs-save-import] Imported Clear Data slot %u (level %u).\n", slot.slot, slot.level);
                }
                bus->write32(g_cpu.R[13] + 24, menu.accepted ? TLA_OVL("title", 0x02008525u) : TLA_OVL("title", 0x020084B7u));
                menu.stage = ImportStage::Idle;
                if (g_seamless == Seamless::Done) uncover();
                menu.source.picker.reset();
            }
        }
    }
    return g_next_alu ? g_next_alu(pc, original, value) : 0;
}
// Manual updates are a host menu over a paused game. Only the selected
// battery-save record is replaced; the live guest stays untouched.
bool (*g_next_pause_poll)(bool*) = nullptr;
bool g_update_pause_owned = false, g_update_was_paused = false;

bool update_pause_poll(bool* paused) {
    const bool previous_changed = g_next_pause_poll && g_next_pause_poll(paused);
    if (update_active()) {
        if (!g_update_pause_owned) {
            g_update_was_paused = *paused;
            g_update_pause_owned = true;
        }
        *paused = true;
        return true;
    }
    if (g_update_pause_owned) {
        g_update_pause_owned = false;
        if (!previous_changed) *paused = g_update_was_paused;
        return true;
    }
    return previous_changed;
}

#ifdef GBARECOMP_HAVE_IMGUI
void (*g_next_extra_draw)() = nullptr;
bool (*g_next_extra_keyboard)() = nullptr;

void close_update() {
    g_update_menu = {};
    ImGui::CloseCurrentPopup();
}

void draw_game_page() {
    gsr::field_character::draw();
    gsr::party_window_fade::draw();
    tla_new_game_draw_page();
    ImGui::BeginDisabled(g_import_menu.stage != ImportStage::Idle || update_active());
    if (ImGui::Button(gbarecomp::ui_text("Update from The Broken Seal..."))) {
        g_update_menu = {};
        const auto* viewport = ImGui::GetWindowViewport();
        g_update_menu.viewport = viewport->ID;
        const fs::path detected = detect_save(base_dir());
        auto slots = detected.empty() ? std::vector<gs_save::ClearSlot>{} : read_slots(detected);
        if (!slots.empty()) {
            g_update_menu.source.slots = std::move(slots);
            g_update_menu.stage = UpdateStage::Slots;
        } else {
            g_update_menu.stage = UpdateStage::File;
            // The SDL2 backend stores a window ID here, not an SDL_Window*.
            const auto window_id = static_cast<Uint32>(reinterpret_cast<std::uintptr_t>(viewport->PlatformHandle));
            g_update_menu.source.picker = browse_for_save(SDL_GetWindowFromID(window_id));
        }
    }
    ImGui::EndDisabled();
    ImGui::TextUnformatted(gbarecomp::ui_text("Choose TBS Clear Data and a saved TLA slot to update."));
    ImGui::TextUnformatted(gbarecomp::ui_text("Available before Isaac's party joins. Your current game stays paused."));
}

bool update_wants_keyboard() {
    return update_active() || (g_next_extra_keyboard && g_next_extra_keyboard());
}

void read_destinations() {
    auto& menu = g_update_menu;
    auto* bus = gbarecomp::active_bus();
    menu.flash = bus ? bus->save().flash_bytes() : std::vector<std::uint8_t>{};
    menu.extension.clear();
    if (bus && bus->save().extension_size() > 0)
        menu.extension.assign(bus->save().extension_data(),
                              bus->save().extension_data() + bus->save().extension_size());
    menu.destinations = tla_save_update::slots(menu.flash);
    for (auto& s : tla_save_update::extension_slots(menu.extension))
        menu.destinations.push_back(std::move(s));
    if (menu.destinations.empty()) {
        menu.error = "No saved TLA adventures were found. Save in the game first.";
        menu.stage = UpdateStage::Error;
    } else menu.stage = UpdateStage::Destination;
}

void commit_update() {
    auto& menu = g_update_menu;
    try {
        auto* bus = gbarecomp::active_bus();
        std::vector<std::uint8_t> updated;
        if (!bus || !g_update_pause_owned) {
            menu.error = "The game could not be paused. Nothing was changed.";
        } else if (bus->save().flash_bytes() != menu.flash ||
                   !std::equal(menu.extension.begin(), menu.extension.end(),
                               bus->save().extension_data(),
                               bus->save().extension_data() + bus->save().extension_size())) {
            menu.error = "The save changed. Please choose the destination again.";
        } else if (const bool extension = menu.destination > unsigned(gsr::save_files::kRows);
                   tla_save_update::prepare(
                       {bus->rom_ptr(), bus->rom_ptr() + bus->rom_size()},
                       {bus->ewram_ptr(), bus->ewram_ptr() + 0x40000},
                       {bus->iwram_ptr(), bus->iwram_ptr() + 0x8000},
                       extension ? menu.extension : menu.flash, menu.destination,
                       menu.source.slots[menu.source.row], updated, menu.error) &&
                   (extension ? gbarecomp::update_extension_save(menu.extension, updated, menu.error)
                              : gbarecomp::update_flash_save(menu.flash, updated, menu.error))) {
            menu.stage = UpdateStage::Updated;
            return;
        }
    } catch (const std::exception&) {
        menu.error = "The update could not finish.";
    }
    menu.stage = UpdateStage::Error;
}

void draw_update_dialog() {
    auto& menu = g_update_menu;
    if (g_next_extra_draw) g_next_extra_draw();
    if (!update_active()) return;
    const char* title = gbarecomp::ui_text("Update from The Broken Seal###TlaSaveUpdate");
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    // F1 has its own OS window in windowed OpenGL play. The extra-draw
    // callback otherwise creates this modal in the game window behind it.
    const auto* viewport = ImGui::FindViewportByID(menu.viewport);
    if (!viewport) viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (menu.stage == UpdateStage::File) {
        switch (poll_picker(menu.source, menu.error)) {
        case PickerStatus::Waiting:
            break;
        case PickerStatus::Cancelled:
            if (!menu.source.slots.empty()) {
                menu.stage = UpdateStage::Slots;
                break;
            }
            close_update();
            ImGui::EndPopup();
            return;
        case PickerStatus::Error:
            menu.stage = UpdateStage::Error;
            break;
        case PickerStatus::Ready:
            menu.stage = UpdateStage::Slots;
            break;
        }
    }
    if (menu.stage == UpdateStage::File) {
        ImGui::TextUnformatted(gbarecomp::ui_text("Choose your TBS .sav file in the file browser."));
    } else if (menu.stage == UpdateStage::Slots) {
        ImGui::TextUnformatted(gbarecomp::ui_text("Which TBS Clear Data slot should be imported?"));
        ImGui::TextUnformatted(gbarecomp::ui_text("Challenge Mode files cannot be imported."));
        for (unsigned i = 0; i < menu.source.slots.size(); ++i) {
            const auto& s = menu.source.slots[i];
            const auto label = std::string(gbarecomp::ui_text("TBS Slot ")) + std::to_string(s.slot) + ": " +
                               s.name + gbarecomp::ui_text("  Lv.") + std::to_string(s.level);
            if (ImGui::Selectable(label.c_str(), menu.source.row == i)) menu.source.row = i;
        }
        if (ImGui::Button(gbarecomp::ui_text("Next: choose TLA slot"))) read_destinations();
        ImGui::SameLine();
        if (ImGui::Button(gbarecomp::ui_text("Other save file..."))) {
            menu.stage = UpdateStage::File;
            const auto window_id = static_cast<Uint32>(reinterpret_cast<std::uintptr_t>(viewport->PlatformHandle));
            menu.source.picker = browse_for_save(SDL_GetWindowFromID(window_id));
        }
    } else if (menu.stage == UpdateStage::Destination) {
        ImGui::TextUnformatted(gbarecomp::ui_text("Which saved TLA adventure should receive it?"));
        for (const auto& s : menu.destinations) {
            const auto label = std::string(gbarecomp::ui_text("TLA Slot ")) + std::to_string(s.slot) + ": " + s.name +
                gbarecomp::ui_text("  Lv.") + std::to_string(s.level) + (s.post_reunion ? gbarecomp::ui_text(" (Post-Reunion Data)") : "") +
                (s.locked ? gbarecomp::ui_text(" (Challenge/Random)") : "");
            ImGui::BeginDisabled(s.post_reunion || s.locked);
            if (ImGui::Selectable(label.c_str())) {
                menu.destination = s.slot;
                menu.stage = UpdateStage::Confirm;
            }
            ImGui::EndDisabled();
        }
        ImGui::TextUnformatted(gbarecomp::ui_text("Post-Reunion Data cannot be updated."));
        ImGui::TextUnformatted(gbarecomp::ui_text("Challenge Mode adventures cannot be updated."));
        if (ImGui::Button(gbarecomp::ui_text("Back"))) menu.stage = UpdateStage::Slots;
    } else if (menu.stage == UpdateStage::Confirm) {
        ImGui::Text(gbarecomp::ui_text("Import TBS Slot %u into TLA Slot %u?"), menu.source.slots[menu.source.row].slot, menu.destination);
        ImGui::TextUnformatted(gbarecomp::ui_text("This replaces the transferred TBS data in that saved adventure."));
        ImGui::TextUnformatted(gbarecomp::ui_text("A backup of the save file will be kept before updating."));
        ImGui::TextUnformatted(gbarecomp::ui_text("Your running game and unsaved progress will stay unchanged."));
        ImGui::TextUnformatted(gbarecomp::ui_text("Load the updated slot to use it. Saving over it from this session"));
        ImGui::TextUnformatted(gbarecomp::ui_text("will replace this update with your running game's data."));
        if (ImGui::Button(gbarecomp::ui_text("Update saved slot"))) commit_update();
        ImGui::SameLine();
        if (ImGui::Button(gbarecomp::ui_text("Back"))) menu.stage = UpdateStage::Destination;
    } else if (menu.stage == UpdateStage::Updated) {
        ImGui::Text(gbarecomp::ui_text("TLA Slot %u was updated."), menu.destination);
        ImGui::TextUnformatted(gbarecomp::ui_text("Load that slot to use the updated data."));
        ImGui::TextUnformatted(gbarecomp::ui_text("Your current game and unsaved progress have not changed."));
    } else if (menu.stage == UpdateStage::Error) {
        constexpr const char* prefix = "The save update could not finish: ";
        const std::string error = menu.error.rfind(prefix, 0) == 0
            ? std::string(gbarecomp::ui_text(prefix)) + menu.error.substr(std::strlen(prefix))
            : gbarecomp::ui_text(menu.error.c_str());
        ImGui::TextUnformatted(error.c_str());
    }
    if (menu.stage != UpdateStage::File && ImGui::Button(
            gbarecomp::ui_text(menu.stage == UpdateStage::Updated || menu.stage == UpdateStage::Error ? "Close" : "Cancel"))) close_update();
    ImGui::EndPopup();
}
#endif
} // namespace

void tla_install_gs_save_import(gbarecomp::RunOptions& options, bool headless) {
    g_enabled = gbarecomp::env_flag("TLA_GS_SAVE_IMPORT", true);
    g_headless = headless;
    namespace sm = gbarecomp::seamless;
    const char* file = std::getenv(sm::kSaveEnv);
    const char* slot = std::getenv(sm::kSlotEnv);
    if (file && *file) g_broken_seal_save = utf8_path(file);
    if (options.launcher_save_path && *options.launcher_save_path)
        g_tla_save_dir = utf8_path(options.launcher_save_path).parent_path();
    if (file && *file && slot && *slot) {
        g_seamless_slot = unsigned(std::strtoul(slot, nullptr, 10));
        g_seamless = Seamless::Intro;
        g_enabled = true;  // Seamless mode is an import
        cover(true);
        std::fprintf(stderr, "[seamless] importing slot %u\n", g_seamless_slot);
    }
    g_next_literal = options.thumb_literal_override;
    options.thumb_literal_override = import_literal;
    g_next_alu = options.thumb_alu_immediate_override;
    options.thumb_alu_immediate_override = import_alu;
#ifdef GBARECOMP_HAVE_IMGUI
    if (!headless) {
        g_next_pause_poll = options.pause_request_poll;
        options.pause_request_poll = update_pause_poll;
        g_next_extra_draw = gbarecomp::g_config_ui_extra_draw;
        g_next_extra_keyboard = gbarecomp::g_config_ui_extra_wants_keyboard;
        gbarecomp::g_config_ui_extra_draw = draw_update_dialog;
        gbarecomp::g_config_ui_extra_wants_keyboard = update_wants_keyboard;
        gbarecomp::config_ui_set_game_page(draw_game_page);
    }
#endif
}
bool tla_gs_save_import_text(std::uint32_t id, std::string& out) {
    if (!g_enabled || id != kQuestionText) return false;
    out = "Load a Golden Sun save file?";
    return true;
}
void tla_gs_save_import_on_entry(std::uint32_t pc) {
    if (g_covered_at != kNotCovered &&
        runtime_current_frame() - g_covered_at > kCoverLimitFrames) {
        std::fprintf(stderr, "[seamless] a step did not come within %llu frames; "
                     "showing the game, the player goes on by hand\n", kCoverLimitFrames);
        uncover();
        g_seamless = Seamless::Off;
        return;
    }
    if (g_enabled && !g_headless && g_seamless == Seamless::Off &&
        tla_new_game_import_question(pc)) return;
    switch (g_seamless) {
    case Seamless::Intro:
        if (pc == kStartRoomSetPc && bus_read_u16(kRoomAddr) == kIntroRoom &&
            bus_read_u16(kEntranceAddr) == kStartEntrance) {
            bus_write_u16(kRoomAddr, kTitleRoom);
            g_seamless = Seamless::Title;
            std::fprintf(stderr, "[seamless] intro skipped\n");
        }
        break;
    case Seamless::Title:  // no saves: the title routine never runs
    case Seamless::Naming:
        if (pc == kNamingEntryPc) {
            g_seamless = Seamless::Naming;
            uncover();
        } else if (pc == kMessagePc && g_cpu.R[0] == kQuestionText &&
                   g_seamless == Seamless::Naming) {
            cover();
            gbarecomp::guest_return_now(pc, 0);
            g_seamless = Seamless::Question;
        }
        break;
    case Seamless::Question:
        if (pc == kYesNoPc) {
            gbarecomp::guest_return_now(pc, 0);
            g_seamless = Seamless::Close;
            std::fprintf(stderr, "[seamless] Golden Sun save: Yes\n");
        }
        break;
    case Seamless::Close:
        if (pc == kMessageClosePc) gbarecomp::guest_return_now(pc, 0);
        break;
    default:
        break;
    }
}
bool tla_gs_save_import_visible() { return g_import_menu.stage != ImportStage::Idle; }

bool tla_gs_save_import_paint(std::uint8_t* rgb, std::uint32_t width, std::uint32_t height) {
    const auto& menu = g_import_menu;
    if (menu.stage == ImportStage::Idle) return false;
    // Cover the original method chooser on the native 30x20 tile canvas.
    tla_menu_paint_window(rgb, width, height, 0, 0, 30, 20);
    // In the loaded language (the F1 table, as the game font's Latin-1).
    // The Chinese patch's tile font is not the 8x8 Latin atlas this window
    // draws with, and its menu strings are UTF-8 Chinese; keep these port
    // labels English like the English release (tla_menu_label does that).
    auto text = [&](const std::string& english, int y) {
        const std::string label = tla_menu_label_zh(english.c_str());
        tla_menu_paint_text(rgb, width, height, label,
                            (240 - int(tla_menu_text_width(label))) / 2, y);
    };
    text("Golden Sun Clear Data", 16);
    if (menu.stage == ImportStage::Slots || (menu.stage == ImportStage::Finish && menu.accepted)) {
        const auto slot_count = unsigned(menu.source.slots.size());
        const auto total = slot_count + (g_headless ? 0u : 1u);
        constexpr unsigned kVisibleRows = 5;
        unsigned first = menu.source.row >= kVisibleRows ? menu.source.row - kVisibleRows + 1 : 0;
        if (first + kVisibleRows > total) first = total > kVisibleRows ? total - kVisibleRows : 0;
        const unsigned count = std::min(total - first, kVisibleRows);
        for (unsigned vis = 0; vis < count; ++vis) {
            const unsigned i = first + vis;
            const int row_y = 44 + int(vis) * 18;
            if (i < slot_count) {
                const auto& s = menu.source.slots[i];
                const std::string prefix = std::string(i == menu.source.row ? "> " : "  ") +
                    tla_menu_label_zh("Slot ") + std::to_string(s.slot) + ": ";
                const std::string suffix = "  Lv." + std::to_string(s.level);
                tla_menu_paint_text(rgb, width, height, prefix, 16, row_y);
                int x = 16 + int(tla_menu_text_width(prefix));
                const int suffix_w = int(tla_menu_text_width(suffix));
                const int limit = 16 + 208 - suffix_w;
                // The Chinese patch (built on the Japanese release) keeps the
                // hero name as two-byte glyph codes, e.g. 0x2325 0x2326. The
                // table below maps code - 8738 into the patch's character
                // table; each glyph is 16x16 1bpp.
                bool paired = tla_rom::chinese() && s.name.size() >= 2u &&
                              s.name.size() % 2u == 0u;
                std::size_t pair_count = 0;
                for (std::size_t k = 0; paired && k + 1 < s.name.size(); k += 2u) {
                    const int code = int(std::uint8_t(s.name[k])) |
                                     (int(std::uint8_t(s.name[k + 1])) << 8);
                    if (code == 0) break;
                    if (s.name[k + 1] != 0x23) paired = false;
                    ++pair_count;
                }
                paired = paired && pair_count > 0;
                if (paired) {
                    const auto put = tla_menu_pixel_writer(rgb, width, height);
                    for (std::size_t k = 0; k + 1 < s.name.size(); k += 2u) {
                        const int code = int(std::uint8_t(s.name[k])) |
                                         (int(std::uint8_t(s.name[k + 1])) << 8);
                        const int index = code - 8738;
                        if (code == 0) break;
                        if (x + tla_tbs_names::kGlyphW > limit) break;
                        const unsigned char* glyph =
                            index >= tla_tbs_names::kFirst && index <= tla_tbs_names::kLast
                                ? tla_tbs_names::kGlyphs +
                                      (index - tla_tbs_names::kFirst) * tla_tbs_names::kGlyphBytes
                                : nullptr;
                        const int top = row_y + 3;
                        for (int gy = 0; gy < tla_tbs_names::kGlyphH; ++gy) {
                            const int b0 = glyph ? glyph[gy * 2] : 0;
                            const int b1 = glyph ? glyph[gy * 2 + 1] : 0;
                            for (int gx = 0; gx < tla_tbs_names::kGlyphW; ++gx) {
                                const bool ink = (gx < 8 ? (b0 >> (7 - gx)) : (b1 >> (15 - gx))) & 1;
                                if (!ink) continue;
                                put(x + gx + 1, top + gy + 1, 3);
                                put(x + gx, top + gy, 1);
                            }
                        }
                        x += tla_tbs_names::kGlyphW;
                    }
                } else {
                    std::string name = s.name;
                    const auto end = name.find(char(0));
                    if (end != std::string::npos) name.resize(end);
                    for (char& c : name)
                        if (static_cast<unsigned char>(c) < 0x20u ||
                            static_cast<unsigned char>(c) >= 0x7Fu)
                            c = ' ';
                    while (!name.empty() && x + int(tla_menu_text_width(name)) > limit)
                        name.pop_back();
                    tla_menu_paint_text(rgb, width, height, name, x, row_y);
                    x += int(tla_menu_text_width(name));
                }
                tla_menu_paint_text(rgb, width, height, suffix, x, row_y);
            } else {
                const std::string label = std::string(i == menu.source.row ? "> " : "  ") +
                    tla_menu_label_zh("Other save file...");
                tla_menu_paint_text(rgb, width, height, label, 16, row_y);
            }
        }
        text("A: Select   B: Cancel", 136);
    } else if (menu.stage == ImportStage::Error) {
        // Wider than the window's 224-pixel inside (translations run long):
        // two lines, broken at the last space that fits.
        const std::string error = tla_menu_label_zh(menu.error.c_str());
        std::size_t cut = std::string::npos;
        if (tla_menu_text_width(error) > 224u)
            for (std::size_t at = error.find(' '); at != std::string::npos; at = error.find(' ', at + 1))
                if (tla_menu_text_width(error.substr(0, at)) <= 224u) cut = at;
        const auto line = [&](const std::string& s, int y) {
            tla_menu_paint_text(rgb, width, height, s, (240 - int(tla_menu_text_width(s))) / 2, y);
        };
        if (cut == std::string::npos) line(error, 64);
        else {
            line(error.substr(0, cut), 64);
            line(error.substr(cut + 1), 80);
        }
        text("A / B: Back", 136);
    } else {
        text("Choose a Golden Sun save file", 64);
        text("in the file browser.", 80);
    }
    return true;
}
