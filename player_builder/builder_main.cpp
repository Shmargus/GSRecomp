// gsr_builder -- builds the game library (GoldenSunGame.dll) on the player's PC
// from their ROM. The GSR_BUILDER_TLA variant, tla_builder, does the same for
// The Lost Age (TLAGame.dll); the description below is The Broken Seal's.
//
// The release ships only our own code:
//   - the engine (GoldenSunEngine.dll, run by GoldenSunRecomp.exe),
//   - this builder,
//   - the translator (gba_recompile.exe),
//   - a trimmed compiler, and
//   - the configuration data.
// Everything from Golden Sun, code included, comes from the player's ROM.
// This builder gets it there in three steps:
//
//   1. Check the ROM (SHA-1).
//   2. Translate it into C++, following data/game_code_plan.txt (copied from
//      config/usa). The plan covers:
//        - the main program,
//        - the RAM-copied routines,
//        - the overlays (the game's own decompressor unpacks them, via
//          guest_call.h),
//        - the synthesized variants, and
//        - the particle stamps.
//   3. Compile that with the bundled GCC and link GoldenSunGame.dll against
//      the engine's import library.
//
// The launcher runs it and reads its progress lines from stdout:
//   @stage <text>
//   @progress <done> <total>
//   @done
//   @error <text>
//
// Layout (all of it can be overridden):
//   - <root>/builder/gsr_builder.exe, with data/, engine/ and
//     gba_recompile.exe beside it.
//   - The compiler is the shared games/mingw64 (bundled_toolchain.h). On
//     Linux it is builder/toolchain/, on macOS Apple's own (mac_compiler.h).
//   - The DLL goes to <root>.
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>

#include "block_timing.h"
#include "build_record.h"
#include "guest_call.h"
#include "sha1.h"
#include "any_rom.h"
#include "mac_compiler.h"
#include "../launcher/build_resources.h"
#ifdef _WIN32
#include "bundled_toolchain.h"
#include "../launcher/windows_command_line.h"
#endif

namespace fs = std::filesystem;
using gsr::builder::GuestMachine;

namespace {

// Each supported revision maps to a config folder under data/ and two
// measured ROM routines for stamp generation. USA/Europe uses data/ itself.
struct RomRevision {
    const char* code;
    const char* name;
    const char* sha1;
    std::uint32_t stamp_builder, stamp_allocator;
};
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) {code, name, sha1, stamp_builder, stamp_allocator},

#ifdef GSR_BUILDER_TLA
constexpr RomRevision kRevisions[] = {
#include "../The Lost Age/src/tla_rom_revisions.inc"
};
constexpr const char* kRomSha1 = kRevisions[0].sha1;
constexpr const char* kApiLibrary = "libTLARecomp_api.a";
constexpr const char* kBuildStamp = "TLAGame.build.txt";
constexpr const char* kDefFile = "TLAGame.def";
constexpr const char* kConfigFile = "main.toml";
constexpr const char* kGameName = "Golden Sun: The Lost Age";
constexpr const char* kBuilderName = "tla_builder";
#else
constexpr RomRevision kRevisions[] = {
#include "../The Broken Seal/src/rom_revisions.inc"
};
constexpr const char* kRomSha1 = kRevisions[0].sha1;
constexpr const char* kApiLibrary = "libGoldenSunRecomp_api.a";
constexpr const char* kBuildStamp = "GoldenSunGame.build.txt";
constexpr const char* kDefFile = "GoldenSunGame.def";
constexpr const char* kConfigFile = "game_code_plan.txt";
constexpr const char* kGameName = "Golden Sun";
constexpr const char* kBuilderName = "gsr_builder";
#endif
#undef GSR_ROM_REVISION

// File names that differ between the releases. The engine is a plug-in
// beside the game program on Windows, the program on Linux and macOS.
#ifdef _WIN32
constexpr const char* kExeSuffix = ".exe";
#ifdef GSR_BUILDER_TLA
constexpr const char* kGameLibrary = "TLAGame.dll";
constexpr const char* kEngineFile = "TLAEngine.dll";
#else
constexpr const char* kGameLibrary = "GoldenSunGame.dll";
constexpr const char* kEngineFile = "GoldenSunEngine.dll";
#endif
#elif defined(__ANDROID__)
// On Android, link the game library against the bundled engine passed as
// --engine-library.
constexpr const char* kExeSuffix = "";
#ifdef GSR_BUILDER_TLA
constexpr const char* kGameLibrary = "libTLAGame.so";
constexpr const char* kEngineFile = "libtla_engine.so";
#else
constexpr const char* kGameLibrary = "libGoldenSunGame.so";
constexpr const char* kEngineFile = "libgs_engine.so";
#endif
#elif defined(__APPLE__)
constexpr const char* kExeSuffix = "";
#ifdef GSR_BUILDER_TLA
constexpr const char* kGameLibrary = "libTLAGame.dylib";
constexpr const char* kEngineFile = "TLARecomp";
#else
constexpr const char* kGameLibrary = "libGoldenSunGame.dylib";
constexpr const char* kEngineFile = "GoldenSunRecomp";
#endif
#else
constexpr const char* kExeSuffix = "";
#ifdef GSR_BUILDER_TLA
constexpr const char* kGameLibrary = "libTLAGame.so";
constexpr const char* kEngineFile = "TLARecomp";
#else
constexpr const char* kGameLibrary = "libGoldenSunGame.so";
constexpr const char* kEngineFile = "GoldenSunRecomp";
#endif
#endif

// ---------------------------------------------------------------- output

std::mutex g_out_mutex;
std::ofstream g_log;

void emit(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(g_out_mutex);
    std::fputs(buf, stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    if (g_log) g_log << buf << '\n' << std::flush;
}

void log_line(const std::string& s) {
    std::lock_guard<std::mutex> lock(g_out_mutex);
    if (g_log) g_log << s << '\n' << std::flush;
}

// ---------------------------------------------------------------- files

std::vector<std::uint8_t> read_bytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    const auto size = f.tellg();
    if (size <= 0 || !f.seekg(0)) return {};
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
    if (!f.read(reinterpret_cast<char*>(out.data()), size)) return {};
    return out;
}

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The end of a failed step's own log, copied into build-log.txt so that one
// file is enough to see why a build failed.
void log_tail(const fs::path& log, std::size_t max_lines = 30) {
    std::istringstream in(read_text(log));
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    const std::size_t first = lines.size() > max_lines ? lines.size() - max_lines : 0;
    log_line("---- " + log.filename().string() + (first ? " (last lines)" : "") + " ----");
    for (std::size_t i = first; i < lines.size(); ++i) log_line(lines[i]);
    log_line("----");
}

bool write_bytes(const fs::path& p, const void* data, std::size_t n) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
    f.close();  // close() flushes; a late write error shows up here
    return static_cast<bool>(f);
}

bool write_text(const fs::path& p, const std::string& s) {
    return write_bytes(p, s.data(), s.size());
}

std::string sha1_hex(const void* p, std::size_t n) {
    return gba::sha1(p, n).hex();
}

std::string hex(std::uint32_t v, int width, bool upper) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), upper ? "%0*X" : "%0*x", width, v);
    return buf;
}

// ---------------------------------------------------------------- processes

#ifdef _WIN32
HANDLE g_job = nullptr;  // kills every child if the builder is stopped

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring quote(const std::wstring& a) {
    return gsr::quote_windows_command_arg(a);
}

// Environment for child processes: this one's, with PATH replaced so the
// bundled toolchain (and nothing else on the PC) is found.
std::wstring g_child_env;

void set_child_path(const fs::path& toolchain_bin) {
    std::wstring env;
    LPWCH block = GetEnvironmentStringsW();
    for (LPWCH p = block; *p; p += wcslen(p) + 1) {
        std::wstring var(p);
        if (_wcsnicmp(var.c_str(), L"PATH=", 5) == 0) continue;
        env += var;
        env.push_back(L'\0');
    }
    FreeEnvironmentStringsW(block);
    wchar_t sysdir[MAX_PATH];
    GetSystemDirectoryW(sysdir, MAX_PATH);
    env += L"PATH=" + toolchain_bin.wstring() + L";" + sysdir;
    env.push_back(L'\0');
    env.push_back(L'\0');
    g_child_env = env;
}

// Run exe with args; stdout/stderr go to `log` (appended). Returns the exit
// code, or -1 if it could not start.
int run_process(const fs::path& exe, const std::vector<std::string>& args,
                const fs::path& log, const fs::path& cwd = {}) {
    std::wstring cmd = quote(exe.wstring());
    for (const std::string& a : args) cmd += L" " + quote(widen(a));
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out = CreateFileW(log.wstring().c_str(), FILE_APPEND_DATA,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out;
    si.hStdError = out;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    const BOOL ok = CreateProcessW(
        nullptr, buf.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
        g_child_env.empty() ? nullptr : g_child_env.data(),
        cwd.empty() ? nullptr : cwd.wstring().c_str(), &si, &pi);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) return -1;
    if (g_job) AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}
#else
// Children find the bundled toolchain first, then the system's basics.
// The bundled compiler's own libraries (GMP, MPFR, ISL, BFD...) are in
// toolchain/hostlib, because few distros have them at the right versions.
void set_child_path(const fs::path& toolchain_bin) {
    const std::string path = toolchain_bin.string() + ":/usr/bin:/bin";
    setenv("PATH", path.c_str(), 1);
    const fs::path hostlib = toolchain_bin.parent_path() / "hostlib";
    if (fs::is_directory(hostlib)) setenv("LD_LIBRARY_PATH", hostlib.c_str(), 1);
}

// Run exe with args; stdout/stderr go to `log` (appended). Returns the exit
// code, or -1 if it could not start. Every child is killed if the builder
// dies (PR_SET_PDEATHSIG), as the Windows job object does. macOS has no such
// signal: the launcher ends the builder's whole process group.
int run_process(const fs::path& exe, const std::vector<std::string>& args,
                const fs::path& log, const fs::path& cwd = {}) {
    // Everything the child needs is built before fork: the builder runs
    // compilers from several threads, and after fork only async-signal-safe
    // calls are allowed.
    const std::string exe_s = exe.string(), log_s = log.string(),
                      cwd_s = cwd.string();
    std::vector<std::string> owned;
    owned.push_back(exe_s);
    owned.insert(owned.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (std::string& a : owned) argv.push_back(a.data());
    argv.push_back(nullptr);
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
#ifndef __APPLE__
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        if (getppid() != parent) _exit(127);
        const int fd = open(log_s.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        if (!cwd_s.empty() && chdir(cwd_s.c_str()) != 0) _exit(127);
        execv(exe_s.c_str(), argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) {
        const int code = WEXITSTATUS(status);
        return code == 127 ? -1 : code;
    }
    return -1;
}
#endif

#ifdef __ANDROID__
// "Use all cores" (--all-cores): each worker thread keeps to one core, and
// the compilers it starts inherit that. Without it Android's scheduler put
// all 8 compilers of an app build on the 2 fast cores of a Galaxy Tab A9+
// and left its 6 slow cores ~90% idle. Measured there (40 files, 8 workers):
// on the 2 fast cores 104 s, one worker per core 82 s.
// Fastest cores first: worker 0 takes the first (largest) task, and a slow
// core there made the Broken Seal translation 15 s -> 43 s in a real build.
bool g_pin_workers = false;

void pin_worker(int index) {
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (!g_pin_workers || sched_getaffinity(0, sizeof(allowed), &allowed) != 0) return;
    std::vector<std::pair<long, int>> cpus;  // (-max kHz, cpu)
    for (int c = 0; c < CPU_SETSIZE; ++c) {
        if (!CPU_ISSET(c, &allowed)) continue;
        long khz = 0;
        std::ifstream("/sys/devices/system/cpu/cpu" + std::to_string(c) +
                      "/cpufreq/cpuinfo_max_freq") >> khz;
        cpus.push_back({-khz, c});
    }
    if (cpus.empty()) return;
    std::stable_sort(cpus.begin(), cpus.end());
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(cpus[static_cast<std::size_t>(index) % cpus.size()].second, &one);
    sched_setaffinity(0, sizeof(one), &one);  // 0: this thread
}
#endif

// Run `tasks` on `jobs` threads, reporting progress; stops handing out new
// tasks after the first failure and returns its message.
bool run_parallel(const std::vector<std::function<bool(std::string*)>>& tasks,
                  int jobs, std::string* error) {
    const int workers = std::max(1, jobs);
#ifdef __ANDROID__
    // Pinned workers: worker t (fastest core first) takes task t first, so
    // the first, largest tasks never go to whichever slow core wins the race.
    // A real Lost Age build lost 44 s when a slow core took the main program.
    const bool fixed_start = g_pin_workers;
#else
    const bool fixed_start = false;
#endif
    std::atomic<std::size_t> next{fixed_start ? std::size_t(workers) : 0};
    std::atomic<std::size_t> done{0};
    std::atomic<bool> failed{false};
    std::mutex err_mutex;
    const std::size_t total = tasks.size();
    emit("@progress 0 %zu", total);
    auto worker = [&](int index) {
#ifdef __ANDROID__
        pin_worker(index);
#else
        (void)index;
#endif
        bool first = fixed_start;
        for (;;) {
            if (failed) return;
            const std::size_t i = first ? std::size_t(index) : next++;
            first = false;
            if (i >= total) {
                if (i < std::size_t(workers)) continue;  // fewer tasks than workers
                return;
            }
            std::string e;
            if (!tasks[i](&e)) {
                std::lock_guard<std::mutex> lock(err_mutex);
                if (!failed.exchange(true)) *error = e;
                return;
            }
            emit("@progress %zu %zu", ++done, total);
        }
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < workers; ++t) threads.emplace_back(worker, t);
    for (auto& t : threads) t.join();
    return !failed;
}

// ---------------------------------------------------------------- setup

struct Setup {
    fs::path rom;
    fs::path data;        // main.toml, transient-*.toml, overlays/, plan
    fs::path engine;      // include/, the engine's import library (kApiLibrary)
    fs::path toolchain;   // bin/g++.exe (Android: sysroot/ and lib/clang/<v>/)
#ifdef __ANDROID__
    fs::path llvm;            // the app's Clang and lld (one program, libllvm.so)
    fs::path engine_library;  // the app's engine plug-in, kEngineFile
#endif
    fs::path recompiler;  // gba_recompile.exe
    fs::path work;        // generated sources, objects, logs
    fs::path out_dir;     // where the game library goes
    int jobs = 0;
    const RomRevision* revision = &kRevisions[0];
    bool keep_work = false;
    bool generate_only = false;
};

fs::path gen_dir(const Setup& s) { return s.work / "gen"; }

#ifdef __ANDROID__
// The phone's target: 64-bit ARM, the oldest Android the app installs on
// (scripts/android/build_apk.py, MIN_SDK).
constexpr int kAndroidApi = 28;
constexpr const char* kAndroidTarget = "aarch64-linux-android28";
// Clang's own headers and runtime, unpacked by the app beside the sysroot.
fs::path android_resource_dir(const Setup& s) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(s.toolchain / "lib" / "clang", ec))
        if (entry.is_directory()) return entry.path();
    return s.toolchain / "lib" / "clang" / "missing";
}
#endif
fs::path input_dir(const Setup& s) { return s.work / "inputs"; }
fs::path logs_dir(const Setup& s) { return s.work / "logs"; }

bool recompile(const Setup& s, const std::vector<std::string>& args,
               const std::string& name, std::string* error) {
    std::vector<std::string> a = args;
    a.push_back("--slim");
    const fs::path log = logs_dir(s) / (name + ".log");
    std::error_code ec;
    fs::remove(log, ec);
    const int rc = run_process(s.recompiler, a, log);
    if (rc != 0) {
        log_tail(log);
        *error = "translating " + name + " failed (" + std::to_string(rc) +
                 "); see " + log.string();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- plan

struct PlanStep {
    std::string kind;
    std::vector<std::string> args;
};

std::vector<PlanStep> read_plan(const fs::path& p) {
    std::vector<PlanStep> steps;
    std::istringstream in(read_text(p));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        std::istringstream words(line);
        PlanStep step;
        if (!(words >> step.kind)) continue;
        std::string w;
        while (words >> w) step.args.push_back(w);
        steps.push_back(step);
    }
    return steps;
}

struct Overlay {
    std::string id;
    std::uint32_t rom_offset;
    std::uint32_t start;
    std::uint32_t text_end;
    std::string text_sha1;
};

std::vector<Overlay> read_registry(const fs::path& p) {
    std::vector<Overlay> out;
    // A localized registry keeps the USA ids; overlay-sources.txt beside it
    // gives each one's compressed image in that ROM ("<id> 0x<address>").
    std::map<std::string, std::uint32_t> moved;
    {
        std::istringstream src(read_text(p.parent_path() / "overlay-sources.txt"));
        std::string id, addr;
        while (src >> id >> addr)
            moved[id] = static_cast<std::uint32_t>(std::stoul(addr, nullptr, 16)) - 0x08000000u;
    }
    const std::regex re(
        R"re(^GSR_OVERLAY\((rom_([0-9a-f]+)), (0x[0-9A-Fa-f]+)u, (0x[0-9A-Fa-f]+)u, "([0-9a-f]+)"\))re");
    std::istringstream in(read_text(p));
    std::string line;
    while (std::getline(in, line)) {
        std::smatch m;
        if (!std::regex_search(line, m, re)) continue;
        out.push_back({m[1], static_cast<std::uint32_t>(std::stoul(m[2], nullptr, 16)),
                       static_cast<std::uint32_t>(std::stoul(m[3], nullptr, 16)),
                       static_cast<std::uint32_t>(std::stoul(m[4], nullptr, 16)), m[5]});
        if (const auto it = moved.find(out.back().id); it != moved.end())
            out.back().rom_offset = it->second;
    }
    return out;
}

// ---------------------------------------------------------------- overlays

// Unpacks an overlay from the ROM. These are the two steps of Func_2fb0:
//   1. The decompressor at 0x08002544 (r0 = compressed source,
//      r1 = destination; returns the size).
//   2. The BL fix-up at 0x08002D5C, run over the result.
bool unpack_overlay(const std::vector<std::uint8_t>& rom, const Overlay& o,
                    std::vector<std::uint8_t>* image, std::string* error) {
    GuestMachine m(rom);
    const std::uint32_t dest = o.start;
    std::uint32_t size = 0;
    const std::uint32_t unpack_args[4] = {0x08000000u + o.rom_offset, dest, 0, 0};
    if (!m.call(0x08002544u, unpack_args, &size, error)) return false;
    std::uint32_t ignored = 0;
    const std::uint32_t fix_args[4] = {dest, size, 0, 0};
    if (!m.call(0x08002D5Cu, fix_args, &ignored, error)) return false;
    const std::size_t off = dest - 0x02000000u;
    if (off + size > m.ewram().size()) {
        *error = "overlay " + o.id + " is larger than expected";
        return false;
    }
    image->assign(m.ewram().begin() + static_cast<std::ptrdiff_t>(off),
                  m.ewram().begin() + static_cast<std::ptrdiff_t>(off + size));
    const std::uint32_t text_off = o.start - dest;
    if (o.text_end <= o.start || text_off + (o.text_end - o.start) > image->size() ||
        sha1_hex(image->data() + text_off, o.text_end - o.start) != o.text_sha1) {
        *error = "overlay " + o.id + " did not unpack to the expected code";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- synth

constexpr std::uint32_t kRomBase = 0x08000000u;
constexpr std::uint32_t kRuntimeBase = 0x03000000u;
constexpr std::uint32_t kCopySource = 0x08000770u;
std::uint32_t rom_address(std::uint32_t runtime) { return kCopySource + (runtime - kRuntimeBase); }
std::uint32_t rom_offset(std::uint32_t runtime) { return rom_address(runtime) - kRomBase; }

struct Variant {
    std::string dir, prefix;
    std::vector<std::uint8_t> rom;
    std::string toml;
};

// Fields that vary between the Func_dc8 TOML files. Each file carries the
// patched ROM's identity, the rewritten code span, one ARM entry at its
// start and a resume range covering the span.
struct SynthSpan {
    std::string dir;      // "<kind>_<tag>": input/output folder, symbol prefix, program id
    std::string proof;    // second comment line: what the writer copies
    std::string name;     // [program] name
    std::uint32_t start = 0, end = 0;
    std::string copy_name, copy_note, func_name, func_note, range_note;
};

Variant synth_variant(std::vector<std::uint8_t> patched, const SynthSpan& s) {
    const std::string start = "0x" + hex(s.start, 8, false);
    Variant v;
    v.dir = s.dir;
    v.prefix = "gsr_" + s.dir + "_";
    v.toml =
        "# Private generated input; do not commit.\n"
        "# " + s.proof + "\n"
        "[program]\n"
        "name = \"" + s.name + "\"\n"
        "id = \"golden_sun_usa_" + s.dir + "\"\n"
        "load_address = 0x08000000\n"
        // The whole patched ROM; a patched revision may pass 8 MiB.
        "size = 0x" + hex(static_cast<std::uint32_t>(patched.size()), 8, false) + "\n"
        "entry_pc = " + start + "\n"
        "speculative_literal_harvest = false\n"
        "codegen_shards = 1\n"
        "\n"
        "[identity]\n"
        "sha1 = \"" + sha1_hex(patched.data(), patched.size()) + "\"\n"
        "\n"
        "[[code_copy]]\n"
        "runtime_start = " + start + "\n"
        "source_start = 0x" + hex(rom_address(s.start), 8, false) + "\n"
        "size = 0x" + hex(s.end - s.start, 8, false) + "\n"
        "name = \"" + s.copy_name + "\"\n"
        "note = \"" + s.copy_note + "\"\n"
        "\n"
        "[[extra_func]]\n"
        "addr = " + start + "\n"
        "mode = \"arm\"\n"
        "name = \"" + s.func_name + "\"\n"
        "note = \"" + s.func_note + "\"\n"
        "\n"
        "[[resume_range]]\n"
        "start = " + start + "\n"
        "end = 0x" + hex(s.end, 8, false) + "\n"
        "mode = \"arm\"\n"
        "note = \"" + s.range_note + "\"\n";
    v.rom = std::move(patched);
    return v;
}

// Synthesized Func_dc8 variant, slot 1.
Variant synth_dc8(const std::vector<std::uint8_t>& rom, std::uint32_t tmpl) {
    constexpr std::uint32_t kStart = 0x03000820u, kEntry = 0x03000828u, kEnd = 0x030008CCu;
    std::vector<std::uint8_t> patched = rom;
    const std::uint32_t source = rom_offset(tmpl);
    const std::uint32_t dest = rom_offset(kEntry);
    for (int it = 0; it < 4; ++it) {
        const std::uint32_t base = dest + static_cast<std::uint32_t>(it) * 0x24u;
        std::memcpy(&patched[base], &rom[source], 8);
        std::memcpy(&patched[base + 0x0C], &rom[source + 8], 16);
    }
    const std::string t = hex(tmpl, 8, false);
    const std::string image = sha1_hex(&patched[rom_offset(kEntry)], kEnd - kEntry);
    return synth_variant(std::move(patched), {
        "synth_dc8_" + t,
        "Ring event #3295783 proves ARM writer 0x03000800 and template 0x" + t + ".",
        "Golden Sun synthesized Func_dc8 variant 0x" + t, kStart, kEnd,
        "synthesized_Func_dc8_0x" + t,
        "24-byte template repeated into four code holes; complete executable SHA-1 " + image,
        "Func_dc8_synth_0x" + t,
        "ARM loop header immediately preceding the synthesized span; backedge from 0x030008c4",
        "Whole loop including its 0x03000820 header; valid after writer completes until its "
        "next pass or IWRAM reset"});
}

// Synthesized Func_dc8 variant, slot 2.
Variant synth_dc8b(const std::vector<std::uint8_t>& rom, int variant) {
    constexpr std::uint32_t kLoopStart = 0x03000A58u, kLoopEnd = 0x03000A98u;
    constexpr std::uint32_t kTable = 0x030009C4u;
    constexpr std::uint32_t kHoles[4] = {0x03000A5Cu, 0x03000A68u, 0x03000A74u, 0x03000A80u};
    std::vector<std::uint8_t> patched = rom;
    const std::uint32_t source = rom_offset(kTable) + static_cast<std::uint32_t>(variant) * 8u;
    for (int i = 0; i < 4; ++i)
        std::memcpy(&patched[rom_offset(kHoles[i])], &rom[source + static_cast<std::uint32_t>(i) * 8u], 8);
    const std::string n = std::to_string(variant);
    const std::string image = sha1_hex(&patched[rom_offset(kLoopStart)], kLoopEnd - kLoopStart);
    return synth_variant(std::move(patched), {
        "synth_dc8b_" + n,
        "Writer 0x03000a20..0x03000a50 copies table 0x030009c4 + " + n + " * 8.",
        "Golden Sun synthesized Func_dc8 slot 2 variant " + n, kLoopStart, kLoopEnd,
        "synthesized_Func_dc8_slot2_" + n,
        "Eight table words in four holes; complete executable SHA-1 " + image,
        "Func_dc8_slot2_synth_" + n,
        "Mixer loop head; backedge from 0x03000a94, falls through to 0x03000a98",
        "Whole loop; valid after the writer's pass until its next pass or an IWRAM reset"});
}

// Synthesized Func_dc8 variant, slot 3.
Variant synth_dc8c(const std::vector<std::uint8_t>& rom, int variant) {
    constexpr std::uint32_t kSlotStart = 0x03000BD8u, kSlotEnd = 0x03000C70u;
    constexpr std::uint32_t kTable = 0x08000404u;
    constexpr std::uint32_t kSize = kSlotEnd - kSlotStart;
    std::vector<std::uint8_t> patched = rom;
    std::memcpy(&patched[rom_offset(kSlotStart)],
                &rom[kTable - kRomBase + static_cast<std::uint32_t>(variant) * kSize], kSize);
    const std::string n = std::to_string(variant);
    const std::string image = sha1_hex(&patched[rom_offset(kSlotStart)], kSize);
    return synth_variant(std::move(patched), {
        "synth_dc8c_" + n,
        "0x080037d4 copies table 0x08000404 + " + n + " * 0x98 over 0x03000bd8.",
        "Golden Sun synthesized Func_dc8 slot 3 variant " + n, kSlotStart, kSlotEnd,
        "synthesized_Func_dc8_slot3_" + n,
        "ROM block " + n + " of table 0x08000404; complete executable SHA-1 " + image,
        "Func_dc8_slot3_synth_" + n,
        "Entered by fall-through from 0x03000bd4; leaves to 0x03000c70",
        "Whole block; valid until the next 0x080037d4 copy or an IWRAM reset"});
}

// ---------------------------------------------------------------- stamps

struct StampVariant {
    std::vector<std::uint8_t> bytes;
    std::vector<std::array<int, 4>> inputs;
    std::uint32_t offset = 0;
    std::string sha1;
};

// Particle stamps: every routine that Func_ed408 (ROM 0x080ED408, Thumb)
// builds. Each is run with two measured stand-ins:
//   - the slot allocator 0x080048B0 returns the destination, and
//   - DMA3 copies at once.
bool build_stamps(const std::vector<std::uint8_t>& rom, const RomRevision& rev,
                  std::vector<StampVariant>* out, std::string* error) {
    const std::uint32_t kBuilder = rev.stamp_builder, kAllocator = rev.stamp_allocator;
    constexpr std::uint32_t kDest = 0x03006000u, kSp = 0x03007E00u;
    GuestMachine m(rom);
    m.stub_returning(kAllocator, kDest);
    m.set_instant_dma3(true);
    std::map<std::vector<std::uint8_t>, std::size_t> seen;
    for (int w : {7, 8}) {
        for (int h : {7, 8}) {
            for (int flags = 0; flags < 16; ++flags) {
                for (int mode = 0; mode < 4; ++mode) {
                    m.clear_memory();
                    m.poke32(kSp, static_cast<std::uint32_t>(mode));
                    const std::uint32_t args[4] = {0, static_cast<std::uint32_t>(w),
                                                   static_cast<std::uint32_t>(h),
                                                   static_cast<std::uint32_t>(flags)};
                    std::uint32_t r0 = 0;
                    if (!m.call(kBuilder | 1u, args, &r0, error, kSp, 2000000ull)) {
                        *error = "stamp builder: " + *error;
                        return false;
                    }
                    const auto& iw = m.iwram();
                    std::size_t end = 0x6800;
                    while (end > 0x6000 && iw[end - 1] == 0) --end;
                    std::vector<std::uint8_t> image(iw.begin() + 0x6000, iw.begin() + static_cast<std::ptrdiff_t>(end));
                    while (image.size() % 4) image.push_back(0);
                    auto it = seen.find(image);
                    if (it == seen.end()) {
                        seen[image] = out->size();
                        StampVariant v;
                        v.bytes = image;
                        v.inputs.push_back({w, h, flags, mode});
                        out->push_back(std::move(v));
                    } else {
                        (*out)[it->second].inputs.push_back({w, h, flags, mode});
                    }
                }
            }
        }
    }
    std::uint32_t offset = 0;
    for (StampVariant& v : *out) {
        v.offset = offset;
        v.sha1 = sha1_hex(v.bytes.data(), v.bytes.size());
        offset += static_cast<std::uint32_t>(v.bytes.size());
    }
    return true;
}

std::string stamps_toml(const std::vector<StampVariant>& vs, const std::string& image_sha1,
                        std::size_t size) {
    std::string s =
        "# Private generated input; do not commit. tools/build_stamp_variants.py\n"
        "# Every routine Func_ed408 can build, packed at a generation origin.\n"
        "[program]\n"
        "name = \"Golden Sun particle stamp routines\"\n"
        "id = \"golden_sun_usa_stamps\"\n"
        "load_address = 0x02000000\n"
        "size = 0x" + hex(static_cast<std::uint32_t>(size), 8, false) + "\n"
        "entry_pc = 0x02000000\n"
        "speculative_literal_harvest = false\n"
        "codegen_shards = 4\n"
        "\n"
        "[identity]\n"
        "sha1 = \"" + image_sha1 + "\"\n";
    for (std::size_t i = 0; i < vs.size(); ++i) {
        const auto& v = vs[i];
        const std::uint32_t start = 0x02000000u + v.offset;
        const std::uint32_t end = start + static_cast<std::uint32_t>(v.bytes.size());
        char idx[8];
        std::snprintf(idx, sizeof(idx), "%03zu", i);
        const auto& in = v.inputs[0];
        s += "\n[[extra_func]]\n"
             "addr = 0x" + hex(start, 8, false) + "\n"
             "mode = \"arm\"\n"
             "name = \"stamp_" + std::string(idx) + "\"\n"
             "note = \"Func_ed408 output for r1=" + std::to_string(in[0]) +
             " r2=" + std::to_string(in[1]) + " r3=" + std::to_string(in[2]) +
             " mode=" + std::to_string(in[3]) + " and " +
             std::to_string(v.inputs.size() - 1) + " other input(s)\"\n"
             "\n[[resume_range]]\n"
             "start = 0x" + hex(start, 8, false) + "\n"
             "end = 0x" + hex(end, 8, false) + "\n"
             "mode = \"arm\"\n"
             "note = \"whole routine; every instruction is an entry\"\n";
    }
    return s;
}

std::string stamps_registry(const std::vector<StampVariant>& vs) {
    std::string rows;
    for (std::size_t i = 0; i < vs.size(); ++i) {
        if (i) rows += "\n";
        rows += "    {0x" + hex(vs[i].offset, 5, true) + "u, 0x" +
                hex(static_cast<std::uint32_t>(vs[i].bytes.size()), 3, true) + "u, \"" +
                vs[i].sha1 + "\"},";
    }
    return "// AUTO-GENERATED by tools/build_stamp_variants.py. DO NOT EDIT.\n"
           "// Func_ed408 stamp routines packed at 0x02000000; offsets are from the\n"
           "// image origin, lengths in bytes, SHA-1 over the routine's bytes.\n"
           "#include <cstdint>\n"
           "\n"
           "struct GsrStampVariant {\n"
           "    std::uint32_t offset;\n"
           "    std::uint32_t length;\n"
           "    const char* sha1;\n"
           "};\n"
           "\n"
           "extern \"C\" const GsrStampVariant gsr_stamps_kVariants[] = {\n" +
           rows + "\n};\n"
           "extern \"C\" const unsigned gsr_stamps_kVariantCount = " +
           std::to_string(vs.size()) + "u;\n";
}

// ---------------------------------------------------------------- generate

bool generate(const Setup& s, const std::vector<std::uint8_t>& rom, std::string* error) {
    const auto plan = read_plan(s.data / "game_code_plan.txt");
    if (plan.empty()) {
        *error = "the build plan is missing: " + (s.data / "game_code_plan.txt").string();
        return false;
    }
    const fs::path gen = gen_dir(s), inputs = input_dir(s);
    fs::create_directories(gen);
    fs::create_directories(inputs);
    fs::create_directories(logs_dir(s));
    const std::string rom_path = s.rom.string();
    // Which ROM this library was made from, for the engine (src/rom_version.cpp).
    fs::create_directories(gen / "rom_identity");
    if (!write_text(gen / "rom_identity" / "rom_identity.cpp",
                    std::string("extern \"C\" const char gsr_game_rom_sha1[] = \"") +
                        s.revision->sha1 + "\";\n")) {
        *error = "cannot write the ROM identity";
        return false;
    }

    std::vector<std::function<bool(std::string*)>> tasks;
    for (const PlanStep& step : plan) {
        const auto& a = step.args;
        if (step.kind == "main" && a.size() == 3) {
            tasks.push_back([&s, a, rom_path, gen](std::string* e) {
                return recompile(s, {"--rom", rom_path, "--config", (s.data / a[1]).string(),
                                     "--out", (gen / a[0]).string(), "--max-functions", a[2]},
                                 a[0], e);
            });
        } else if (step.kind == "transient" && (a.size() == 3 || a.size() == 4)) {
            tasks.push_back([&s, a, rom_path, gen](std::string* e) {
                std::vector<std::string> args{"--rom", rom_path, "--config",
                                              (s.data / a[1]).string(), "--out",
                                              (gen / a[0]).string(), "--symbol-prefix", a[2],
                                              "--no-symbol-map"};
                if (a.size() == 4) {
                    args.push_back("--relocatable-image");
                    args.push_back(a[3]);
                }
                return recompile(s, args, a[0], e);
            });
        } else if (step.kind == "overlays") {
            for (const Overlay& o : read_registry(s.data / "overlay-registry.inc")) {
                tasks.push_back([&s, o, &rom, gen, inputs](std::string* e) {
                    std::vector<std::uint8_t> image;
                    if (!unpack_overlay(rom, o, &image, e)) return false;
                    const fs::path bin = inputs / ("overlay_" + o.id + ".bin");
                    if (!write_bytes(bin, image.data(), image.size())) {
                        *e = "cannot write " + bin.string();
                        return false;
                    }
                    return recompile(s, {"--rom", bin.string(), "--rom-base",
                                         "0x" + hex(o.start, 8, true), "--config",
                                         (s.data / "overlays" / (o.id + ".toml")).string(),
                                         "--out", (gen / ("overlay_" + o.id)).string(),
                                         "--symbol-prefix", "gsr_overlay_" + o.id + "_",
                                         "--no-symbol-map"},
                                     "overlay_" + o.id, e);
                });
            }
        } else if ((step.kind == "synth_dc8" || step.kind == "synth_dc8b" ||
                    step.kind == "synth_dc8c") && a.size() == 1) {
            tasks.push_back([&s, step, &rom, gen, inputs](std::string* e) {
                const std::string& arg = step.args[0];
                Variant v = step.kind == "synth_dc8"
                    ? synth_dc8(rom, static_cast<std::uint32_t>(std::stoul(arg, nullptr, 16)))
                    : step.kind == "synth_dc8b" ? synth_dc8b(rom, std::stoi(arg))
                                                : synth_dc8c(rom, std::stoi(arg));
                const fs::path vrom = inputs / (v.dir + ".gba");
                const fs::path vtoml = inputs / (v.dir + ".toml");
                if (!write_bytes(vrom, v.rom.data(), v.rom.size()) || !write_text(vtoml, v.toml)) {
                    *e = "cannot write " + vrom.string();
                    return false;
                }
                return recompile(s, {"--rom", vrom.string(), "--config", vtoml.string(), "--out",
                                     (gen / v.dir).string(), "--symbol-prefix", v.prefix,
                                     "--no-symbol-map"},
                                 v.dir, e);
            });
        } else if (step.kind == "stamps") {
            tasks.push_back([&s, &rom, gen, inputs](std::string* e) {
                std::vector<StampVariant> vs;
                if (!build_stamps(rom, *s.revision, &vs, e)) return false;
                std::vector<std::uint8_t> image;
                for (const auto& v : vs) image.insert(image.end(), v.bytes.begin(), v.bytes.end());
                const std::string image_sha1 = sha1_hex(image.data(), image.size());
                const fs::path bin = inputs / "stamps.bin", toml = inputs / "stamps.toml";
                if (!write_bytes(bin, image.data(), image.size()) ||
                    !write_text(toml, stamps_toml(vs, image_sha1, image.size()))) {
                    *e = "cannot write " + bin.string();
                    return false;
                }
                const fs::path out = gen / "stamps";
                if (!recompile(s, {"--rom", bin.string(), "--rom-base", "0x02000000", "--config",
                                   toml.string(), "--out", out.string(), "--symbol-prefix",
                                   "gsr_stamps_", "--relocatable-image",
                                   "0x02000000:0x" + hex(static_cast<std::uint32_t>(image.size()), 1, true),
                                   "--no-symbol-map"},
                               "stamps", e))
                    return false;
                if (!write_text(out / "stamp_registry.cpp", stamps_registry(vs))) {
                    *e = "cannot write the stamp registry";
                    return false;
                }
                return true;
            });
        } else {
            *error = "unknown build plan line: " + step.kind;
            return false;
        }
    }
    // The main program is by far the largest job: start it first.
    return run_parallel(tasks, s.jobs, error);
}

// ---------------------------------------------------------------- compile

#ifdef GSR_BUILDER_TLA
#include "tla_generate.h"
#endif

bool has_prefix(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// The sources the game build compiles from each generated folder (the
// CMakeLists.txt globs):
//   - recompiled*.cpp and dispatch_table.cpp, in every folder,
//   - symbol_map.cpp, for the main program, and
//   - stamp_registry.cpp, for the stamps.
std::vector<fs::path> game_sources(const fs::path& gen) {
    std::vector<fs::path> out;
    for (const auto& f : fs::recursive_directory_iterator(gen)) {
        if (!f.is_regular_file()) continue;
        const std::string dname = f.path().parent_path().filename().string();
        const std::string n = f.path().filename().string();
        const bool take =
            (has_prefix(n, "recompiled") && f.path().extension() == ".cpp") ||
            n == "dispatch_table.cpp" ||
            (dname == "main" && n == "symbol_map.cpp") ||
            (dname == "stamps" && n == "stamp_registry.cpp") ||
            (dname == "rom_identity" && n == "rom_identity.cpp")
#ifdef GSR_BUILDER_TLA
                || n == "expected.cpp"
#endif
            ;
        if (take) out.push_back(f.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The tables the engine reads from the DLL, by name (CMakeLists.txt's
// .def file): every `extern "C" const ... NAME[] =` in
// dispatch_table*.cpp and stamp_registry.cpp.
std::string make_def(const std::vector<fs::path>& sources) {
    std::string def = std::string("LIBRARY ") + kGameLibrary + "\nEXPORTS\n";
    const std::regex name_re(R"(([A-Za-z_][A-Za-z0-9_]*)(\[\])? =)");
    for (const fs::path& p : sources) {
        const std::string n = p.filename().string();
        if (!has_prefix(n, "dispatch_table") && n != "stamp_registry.cpp" &&
            n != "rom_identity.cpp"
#ifdef GSR_BUILDER_TLA
            && n != "expected.cpp"
#endif
            ) continue;
        std::istringstream in(read_text(p));
        std::string line;
        while (std::getline(in, line)) {
            if (!has_prefix(line, "extern \"C\" const ")) continue;
            std::smatch m;
            if (std::regex_search(line, m, name_re)) def += "    " + m[1].str() + " DATA\n";
        }
    }
    return def;
}

// The block-timing rewrite, over every generated .cpp (block_timing.cpp):
// the same game code the developer build compiles.
bool apply_block_timing(const Setup& s, std::string* error) {
    emit("@stage Preparing the game code");
    gsr::BlockTimingStats st;
    std::size_t files = 0;
    for (const auto& e : fs::recursive_directory_iterator(gen_dir(s))) {
        if (!e.is_regular_file() || e.path().extension() != ".cpp") continue;
        std::string out;
        if (!gsr::block_timing_transform(read_text(e.path()), &out, st)) {
            *error = "block timing: " + e.path().string() +
                     " has no #include \"recompiled.h\"";
            return false;
        }
        if (!write_text(e.path(), out)) {
            *error = "block timing: cannot write " + e.path().string();
            return false;
        }
        ++files;
    }
    log_line("block timing: " + std::to_string(files) + " files, " +
             std::to_string(st.merged) + " instructions merged, " +
             std::to_string(st.kept) + " kept, " +
             std::to_string(st.mem_cycles_inline) + " memory timings inline, " +
             std::to_string(st.cond_inline) + " conditions inline");
    if (st.merged == 0) {
        *error = "block timing matched nothing in the generated code";
        return false;
    }
    return true;
}

// Hashes everything a build depends on: the ROM, generated sources, engine
// headers, compiler, compile arguments and exports. The build is skipped only
// when these inputs match the record and its installed library is intact
// (compile_and_link). An unreadable input gives an empty hash and forces a
// rebuild.
//
// Not covered: the C library headers of the bundled compiler's sysroot. The
// generated code uses fixed-width integers and nothing else from them.
std::string build_inputs_sha1(const Setup& s, const std::string& rom_sha1,
                              const fs::path& compiler,
                              const std::vector<std::string>& compile_args,
                              const std::vector<fs::path>& sources) {
    bool ok = true;
    std::string text = "golden sun recompiled build inputs 1\n";
    text += "rom " + rom_sha1 + "\n";
    text += std::string("library ") + kGameLibrary + "\n";
    auto add_file = [&](const std::string& label, const fs::path& p) {
        const auto bytes = read_bytes(p);
        std::error_code ec;
        if (bytes.empty() && (!fs::is_regular_file(p, ec) || fs::file_size(p, ec) != 0))
            ok = false;
        text += label + " " + sha1_hex(bytes.data(), bytes.size()) + " " +
                std::to_string(bytes.size()) + "\n";
    };
    auto add_tree = [&](const std::string& label, const fs::path& root) {
        std::vector<fs::path> files;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (it->is_regular_file(ec)) files.push_back(it->path());
        }
        if (ec || files.empty()) ok = false;
        std::sort(files.begin(), files.end());
        for (const fs::path& f : files)
            add_file(label + " " + f.lexically_relative(root).generic_string(), f);
    };
    // Hash the compiler driver and g++'s compiler executable.
#ifdef __APPLE__
    // The one that kCompiler runs, so an update of Apple's tools counts.
    (void)compiler;
    add_file("compiler", gsr_mac::installed_compiler());
#else
    add_file("compiler", compiler);
#endif
    {
        std::vector<fs::path> parts;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(s.toolchain / "libexec", ec), end;
             !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) &&
                has_prefix(it->path().filename().string(), "cc1plus"))
                parts.push_back(it->path());
        }
        std::sort(parts.begin(), parts.end());
        for (const fs::path& p : parts) add_file("compiler part " + p.filename().string(), p);
    }
    for (const std::string& a : compile_args) text += "argument " + a + "\n";
    add_tree("header", s.engine / "include");
    add_tree("generated", gen_dir(s));
    // Link inputs include the export table and the engine's library name.
    const std::string def = make_def(sources);
    text += "exports " + sha1_hex(def.data(), def.size()) + "\n";
    text += std::string("engine ") + kEngineFile + "\n";
    return ok ? sha1_hex(text.data(), text.size()) : std::string();
}

bool compile_and_link(const Setup& s, const std::string& rom_sha1,
                      std::string* library_sha1, std::string* inputs_sha1,
                      std::string* error) {
    const fs::path gen = gen_dir(s), obj = s.work / "obj";
    fs::create_directories(obj);
    const auto sources = game_sources(gen);
    if (sources.empty()) {
        *error = "no game code was generated";
        return false;
    }
#ifdef __ANDROID__
    // Android: the app's own Clang. Game code throws nothing and needs no
    // unwind tables or per-function sections (gba_recompile --slim already
    // drops dead functions); leaving them out cut a shard's compile time and
    // object size on the tablet. Keep -fstack-protector-strong: without it
    // some dispatch tail calls compile to bl + ret (scripts/
    // tail_jump_audit.py). The same flags are on the game objects in each
    // game's CMakeLists.txt (if(ANDROID)), which build_apk.py --check-games
    // audits.
    const fs::path gxx = s.llvm;
    const fs::path sysroot = s.toolchain / "sysroot";
    std::vector<std::string> base = {
        "clang++", "--target=" + std::string(kAndroidTarget),
        "--sysroot=" + sysroot.string(),
        "-resource-dir=" + android_resource_dir(s).string(),
        "-fno-exceptions", "-fno-rtti", "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables", "-fstack-protector-strong",
        "-DNDEBUG", "-std=c++20", "-Og", "-g0",
        "-ferror-limit=20",
        "-DGBARECOMP_OUTLINE_BUS=1",
        "-fPIC", "-fno-semantic-interposition",
        "-I" + (gen / "main").string(),
        "-I" + (s.engine / "include").string()};
#else
#ifdef __APPLE__
    const fs::path gxx = gsr_mac::kCompiler;
#else
    const fs::path gxx = s.toolchain / "bin" / (std::string("g++") + kExeSuffix);
#endif
    std::vector<std::string> base = {
        "-O2", "-g", "-DNDEBUG", "-std=c++20", "-Og", "-g0",
        // A broken setup fails in seconds instead of printing errors for
        // an hour per file.
#ifdef __APPLE__
        "-ferror-limit=20",
#else
        "-fmax-errors=20",
#endif
        "-DGBARECOMP_OUTLINE_BUS=1",
#ifndef _WIN32
        // A shared library on Linux must be position-independent; calls
        // between game functions bind inside it (with -Bsymbolic below), as
        // they always do on a Mac.
        "-fPIC",
#ifndef __APPLE__
        "-fno-semantic-interposition",
#endif
#endif
        "-I" + (gen / "main").string(),
        "-I" + (s.engine / "include").string()};
#if !defined(_WIN32) && !defined(__APPLE__)
    // The bundled compiler brings the C library headers and link stubs it
    // needs (a Steam Deck has none installed); a system compiler has its own.
    const fs::path sysroot = s.toolchain / "sysroot";
    if (fs::is_directory(sysroot)) base.push_back("--sysroot=" + sysroot.string());
#endif
#endif  // __ANDROID__

    // Reuse an intact library if the build fingerprint matches.
    *inputs_sha1 = build_inputs_sha1(s, rom_sha1, gxx, base, sources);
    if (!inputs_sha1->empty()) {
        const auto previous =
            gsr_player::read_build_record(read_text(s.out_dir / kBuildStamp));
        if (previous.inputs_sha1 && *previous.inputs_sha1 == *inputs_sha1 &&
            previous.builder == gsr_player::kBuilderVersion &&
            previous.rom_sha1 == rom_sha1 && previous.library_sha1 &&
            !previous.library_sha1->empty()) {
            const auto installed = read_bytes(s.out_dir / kGameLibrary);
            if (!installed.empty() &&
                sha1_hex(installed.data(), installed.size()) == *previous.library_sha1) {
                emit("@stage The game code has not changed");
                log_line("Build inputs " + *inputs_sha1 +
                         " match the installed game library: nothing to compile.");
                *library_sha1 = *previous.library_sha1;
                return true;
            }
        }
    }

    std::vector<fs::path> objects;
    std::vector<std::function<bool(std::string*)>> tasks;
    // Android: the main shards all start with runtime_arm.h and recompiled.h
    // (5 MB for The Broken Seal); parse them once into a precompiled header.
    // Measured on the tablet: 1.6 s to build, 0.8 s saved per main shard on
    // a fast core. Overlays gained nothing from it.
    fs::path main_pch;
#ifdef __ANDROID__
    if (fs::exists(gen / "main" / "recompiled.h")) {
        const fs::path pch_h = obj / "main_pch.h";
        main_pch = obj / "main_pch.pch";
        const fs::path pch_log = logs_dir(s) / "cc_main_pch.log";
        std::vector<std::string> args = base;
        args.insert(args.end(), {"-x", "c++-header", pch_h.string(), "-o",
                                 main_pch.string()});
        std::error_code ec;
        fs::remove(pch_log, ec);
        if (!write_text(pch_h, "#include <cstdint>\n#include \"runtime_arm.h\"\n"
                               "#include \"recompiled.h\"\n")) {
            *error = "cannot write " + pch_h.string();
            return false;
        }
        emit("@stage Preparing the game headers");
        const int rc = run_process(gxx, args, pch_log);
        if (rc != 0) {
            log_tail(pch_log);
            *error = "compiling the main header failed (" + std::to_string(rc) +
                     "); see " + pch_log.string();
            return false;
        }
        fs::remove(pch_log, ec);
    }
#endif
    emit("@stage Compiling the game (%zu files)", sources.size());
    for (const fs::path& src : sources) {
        const std::string name = src.parent_path().filename().string() + "__" +
                                 src.stem().string();
        const fs::path o = obj / (name + ".o");
        objects.push_back(o);
        const bool use_pch = !main_pch.empty() &&
                             src.parent_path().filename() == "main" &&
                             has_prefix(src.filename().string(), "recompiled");
        tasks.push_back([&s, base, gxx, src, o, name, use_pch, main_pch](std::string* e) {
            std::vector<std::string> args = base;
            if (use_pch) args.insert(args.end(), {"-include-pch", main_pch.string()});
            args.insert(args.end(), {"-c", src.string(), "-o", o.string()});
            const fs::path log = logs_dir(s) / ("cc_" + name + ".log");
            std::error_code ec;
            fs::remove(log, ec);
            const int rc = run_process(gxx, args, log);
            if (rc != 0) {
                log_tail(log);
                *e = "compiling " + src.filename().string() + " failed (" +
                     std::to_string(rc) + "); see " + log.string();
                return false;
            }
            fs::remove(log, ec);  // keep only the logs of failures
            return true;
        });
    }
#ifdef __ANDROID__
    // All cores: largest files first (the link keeps `objects` in order), so
    // no big file starts last on a slow core. A real Broken Seal build spent
    // its last ~160 s waiting on 1-3 such files.
    if (g_pin_workers) {
        std::vector<std::pair<std::uintmax_t, std::size_t>> by_size;
        for (std::size_t i = 0; i < sources.size(); ++i) {
            std::error_code ec;
            const auto bytes = fs::file_size(sources[i], ec);
            by_size.push_back({ec ? 0 : bytes, i});
        }
        std::stable_sort(by_size.begin(), by_size.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        std::vector<std::function<bool(std::string*)>> sorted;
        for (const auto& entry : by_size) sorted.push_back(std::move(tasks[entry.second]));
        tasks = std::move(sorted);
    }
#endif
    if (!run_parallel(tasks, s.jobs, error)) return false;

    emit("@stage Linking %s", kGameLibrary);
    const fs::path def = s.work / kDefFile;
    const fs::path rsp = s.work / "objects.rsp";
    std::string list;
    for (const fs::path& o : objects) {
        std::string p = o.generic_string();
        list += "\"" + p + "\"\n";
    }
    if (!write_text(def, make_def(sources)) || !write_text(rsp, list)) {
        *error = "cannot write the link lists in " + s.work.string();
        return false;
    }
    const fs::path dll_tmp = s.work / kGameLibrary;
    const fs::path log = logs_dir(s) / "link.log";
    std::error_code ec;
    fs::remove(log, ec);
#if defined(__ANDROID__)
    // lld directly (the Clang driver would look for a program called
    // ld.lld). The link uses:
    //   - the inputs and options the NDK's clang++ passes for -shared
    //     (measured with -### on NDK r29), plus
    //   - the engine plug-in, which makes the game library load it.
    const fs::path libs = sysroot / "usr" / "lib" / "aarch64-linux-android";
    const fs::path api = libs / std::to_string(kAndroidApi);
    const fs::path builtins = android_resource_dir(s) / "lib" / "linux" /
                              "libclang_rt.builtins-aarch64-android.a";
    const std::vector<std::string> link = {
        "ld.lld", "-EL", "--fix-cortex-a53-843419", "-z", "now", "-z", "relro",
        "-z", "max-page-size=16384", "--no-rosegment", "--use-android-relr-tags",
        "--pack-dyn-relocs=relr", "--hash-style=gnu",
        "-m", "aarch64linux", "-shared", "-soname", kGameLibrary,
        "-o", dll_tmp.string(), (api / "crtbegin_so.o").string(),
        "-L" + (android_resource_dir(s) / "lib" / "linux" / "aarch64").string(),
        "-L" + api.string(), "-L" + libs.string(),
        "@" + rsp.string(), "-Bsymbolic",
        s.engine_library.string(),
        "-lc++_shared", "-lm", builtins.string(), "-l:libunwind.a", "-ldl", "-lc",
        builtins.string(), "-l:libunwind.a", "-ldl", (api / "crtend_so.o").string()};
    const int rc = run_process(gxx, link, log);
#elif defined(_WIN32)
    const int rc = run_process(gxx, {"-shared", "-o", dll_tmp.string(), "@" + rsp.string(),
                                     def.string(),
                                     (s.engine / kApiLibrary).string()},
                               log);
#else
    // ELF needs no export or import list. The library exports every table.
    // What it calls in the engine is found in the game program when the game
    // loads it. (The linker exports each engine symbol that the build's own
    // copy of this library called, and this one calls the same ones.)
#ifdef __APPLE__
    // The same in Apple's terms (scripts/macos_engine_link.cmake). The engine
    // looks for the library by this name.
    std::vector<std::string> link = {"-dynamiclib", "-Wl,-undefined,dynamic_lookup",
                                     "-install_name", std::string("@rpath/") + kGameLibrary,
                                     "-o", dll_tmp.string(), "@" + rsp.string()};
#else
    std::vector<std::string> link = {"-shared", "-Wl,-Bsymbolic", "-o", dll_tmp.string(),
                                     "@" + rsp.string()};
    if (fs::is_directory(sysroot)) link.push_back("--sysroot=" + sysroot.string());
#endif
    const int rc = run_process(gxx, link, log);
#endif
    if (rc != 0) {
        log_tail(log);
        *error = "linking failed (" + std::to_string(rc) + "); see " + log.string();
        return false;
    }
    // Copy beside the installed library, then rename over it in one step, so
    // a failed or interrupted copy leaves the previous library working.
    const fs::path dll = s.out_dir / kGameLibrary;
    fs::path staged = dll;
    staged += ".new";
    const auto linked_size = fs::file_size(dll_tmp, ec);
    if (ec || linked_size == 0) {
        *error = "The linker did not produce a nonempty game library.";
        return false;
    }
    const auto linked = read_bytes(dll_tmp);
    if (linked.size() != linked_size) {
        *error = "Could not read the complete linked game library.";
        return false;
    }
    *library_sha1 = sha1_hex(linked.data(), linked.size());
    fs::copy_file(dll_tmp, staged, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::rename(staged, dll, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(staged, ignored);
        *error = "cannot place " + dll.string() + ": " + ec.message();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- main

fs::path exe_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
#elif defined(__APPLE__)
    char buf[4096];
    std::uint32_t size = sizeof(buf);
    std::error_code ec;
    if (_NSGetExecutablePath(buf, &size) != 0) return {};
    return fs::canonical(buf, ec).parent_path();
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

int usage() {
    std::fprintf(stderr,
        "%s --rom <Golden Sun ROM> [--out <dir>] [--work <dir>]\n"
        "            [--data <dir>] [--engine <dir>] [--toolchain <dir>]\n"
        "            [--recompiler <gba_recompile.exe>] [--jobs N]\n"
        "            [--keep-work] [--generate-only] [--low-resources]\n"
#ifdef __ANDROID__
        "            [--all-cores]\n"
#endif
        , kBuilderName);
    return 2;
}

// A marker file left in every work folder the builder creates. A custom
// --work folder is only ever cleared when it holds this file (or is empty),
// so a mistyped path cannot erase someone's files.
constexpr const char* kWorkMarker = ".gsr_builder_work";

fs::path comparable(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) c = p;
    if (!c.has_filename() && c.has_relative_path()) c = c.parent_path();
    return c;
}

// Whether `inner` is `outer` or lies inside it.
bool path_within(const fs::path& inner, const fs::path& outer) {
    const fs::path a = comparable(inner), b = comparable(outer);
    auto i = a.begin();
    for (auto o = b.begin(); o != b.end(); ++o, ++i) {
        if (i == a.end()) return false;
#ifdef _WIN32
        if (_wcsicmp(i->c_str(), o->c_str()) != 0) return false;
#else
        if (*i != *o) return false;
#endif
    }
    return true;
}

// Returns why the work folder may not be cleared, or empty if it may.
// The folder must not:
//   - hold the builder, the ROM, the release parts or the output, or
//   - sit inside the release parts.
// A custom folder that already has files must carry the marker from an
// earlier build.
std::string work_dir_problem(const Setup& s, const fs::path& here) {
    for (const fs::path* keep : {&here, &s.rom, &s.data, &s.engine, &s.toolchain,
                                 &s.recompiler, &s.out_dir}) {
        if (path_within(*keep, s.work))
            return "The work folder " + s.work.string() + " contains " +
                   keep->string() + ".";
    }
    for (const fs::path* part : {&s.data, &s.engine, &s.toolchain}) {
        if (path_within(s.work, *part))
            return "The work folder " + s.work.string() + " is inside " +
                   part->string() + ".";
    }
    std::error_code ec;
    if (comparable(s.work) == comparable(here / "work") || !fs::exists(s.work, ec))
        return {};
    if (!fs::is_directory(s.work, ec))
        return "The work folder " + s.work.string() + " is a file.";
    if (fs::is_empty(s.work, ec) || fs::exists(s.work / kWorkMarker, ec)) return {};
    return "The work folder " + s.work.string() +
           " already has files the builder did not make. Choose a new or empty folder.";
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** wargv) {
    std::vector<std::string> argv;
    for (int i = 0; i < argc; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<std::size_t>(n > 0 ? n - 1 : 0), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), n, nullptr, nullptr);
        argv.push_back(s);
    }
#else
int main(int argc, char** cargv) {
    std::vector<std::string> argv(cargv, cargv + argc);
#endif
    const fs::path here = exe_dir();
    Setup s;
    s.data = here / "data";
    s.engine = here / "engine";
#ifdef _WIN32
    s.toolchain = bundled_toolchain(here.parent_path());
#elif defined(__APPLE__)
    s.toolchain = "/usr";
#else
    s.toolchain = here / "toolchain";
#endif
    s.recompiler = here / (std::string("gba_recompile") + kExeSuffix);
    s.work = here / "work";
    s.out_dir = here.parent_path();
    bool reduced = false;
    for (std::size_t i = 1; i < argv.size(); ++i) {
        auto next = [&]() -> fs::path {
            return i + 1 < argv.size() ? fs::u8path(argv[++i]) : fs::path();
        };
        const std::string& a = argv[i];
        if (a == "--rom") s.rom = next();
        else if (a == "--out") s.out_dir = next();
        else if (a == "--work") s.work = next();
        else if (a == "--data") s.data = next();
        else if (a == "--engine") s.engine = next();
        else if (a == "--toolchain") s.toolchain = next();
        else if (a == "--recompiler") s.recompiler = next();
#ifdef __ANDROID__
        else if (a == "--llvm") s.llvm = next();
        else if (a == "--engine-library") s.engine_library = next();
        else if (a == "--all-cores") g_pin_workers = true;
#endif
        else if (a == "--jobs" && i + 1 < argv.size()) s.jobs = std::stoi(argv[++i]);
        else if (a == "--keep-work") s.keep_work = true;
        else if (a == "--generate-only") s.generate_only = true;
        else if (a == "--low-resources") reduced = true;
        else return usage();
    }
    if (s.rom.empty()) return usage();
    for (fs::path* p : {&s.rom, &s.data, &s.engine, &s.toolchain, &s.recompiler, &s.work,
                        &s.out_dir}) {
        *p = fs::absolute(*p).lexically_normal().make_preferred();
    }
    const auto resources = gsr_collection::build_resources();
    if (reduced && !gsr_collection::build_limits_active(resources)) {
        emit("@error The 50%% CPU/RAM limits could not be verified. The build was not started. Start the build from the collection launcher; Linux needs user CPU and memory controls.");
        return 1;
    }
    const int budget_jobs = gsr_collection::player_build_jobs(resources, reduced);
    if (s.jobs <= 0) s.jobs = budget_jobs;
    else if (reduced) s.jobs = std::min(s.jobs, budget_jobs);

#ifdef _WIN32
    g_job = CreateJobObjectW(nullptr, nullptr);
    if (g_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
#endif
    set_child_path(s.toolchain / "bin");

    auto fail = [&](const std::string& msg) {
        emit("@error %s", msg.c_str());
        return 1;
    };

    // Check everything before clearing the work folder, so a bad argument
    // fails without deleting anything.
    emit("@stage Checking your ROM");
    const auto rom = read_bytes(s.rom);
    if (rom.empty()) return fail("Could not read the ROM file.");
    const std::string rom_sha1 = sha1_hex(rom.data(), rom.size());
    // The launcher's "Skip the ROM check" lets any ROM through (any_rom.h).
    s.revision = nullptr;
    for (const RomRevision& rev : kRevisions)
        if (rom_sha1 == rev.sha1) s.revision = &rev;
    if (!s.revision) {
        if (!gbarecomp::any_rom_allowed()) {
            std::string message = std::string("Choose a supported ") + kGameName + " ROM:";
            for (const auto& rev : kRevisions) {
                message += " ";
                message += rev.name;
                message += ";";
            }
            message.back() = '.';
            return fail(message);
        }
        s.revision = &kRevisions[0];
    }
    if (s.revision != &kRevisions[0]) {
        s.data /= s.revision->code;
    } else if (!fs::exists(s.data / kConfigFile)) {
#ifdef GSR_BUILDER_TLA
        s.data /= "tla";
#else
        s.data /= "usa";
#endif
    }
#ifdef _WIN32
    const fs::path engine_link_input = s.engine / kApiLibrary;
#else
    const fs::path engine_link_input = s.engine / "include" / "runtime_arm.h";
#endif
#ifdef __ANDROID__
    const fs::path compiler = s.llvm;
    if (s.engine_library.empty() || s.llvm.empty())
        return fail("The app did not pass its compiler and engine (--llvm, --engine-library).");
    for (const fs::path& need : {s.engine_library, android_resource_dir(s)})
        if (!fs::exists(need)) return fail("Missing part of the app: " + need.string());
#elif defined(__APPLE__)
    const fs::path compiler = gsr_mac::kCompiler;
    if (!s.generate_only && gsr_mac::installed_compiler().empty())
        return fail("Apple's Command Line Tools are not installed. Install them with "
                    "\"xcode-select --install\", then build again.");
#else
    const fs::path compiler = s.toolchain / "bin" / (std::string("g++") + kExeSuffix);
#endif
    for (const fs::path& need : {s.recompiler, s.data / kConfigFile}) {
        if (!fs::exists(need)) return fail("Missing part of the release: " + need.string());
    }
    // --generate-only (a developer tree before its first engine build)
    // translates the ROM and needs neither the compiler nor the engine.
    if (!s.generate_only) {
        for (const fs::path& need : {compiler, engine_link_input}) {
            if (!fs::exists(need)) return fail("Missing part of the release: " + need.string());
        }
    }

    const std::string work_problem = work_dir_problem(s, here);
    if (!work_problem.empty()) return fail(work_problem);
    std::error_code ec;
    fs::remove_all(s.work, ec);
    fs::create_directories(s.work);
    write_text(s.work / kWorkMarker, "Made by the Golden Sun Recompiled builder.\n");
    fs::create_directories(logs_dir(s));
    g_log.open(s.work / "build-log.txt", std::ios::trunc);

    std::string error;
    emit("@stage Translating the game from your ROM");
#ifdef GSR_BUILDER_TLA
    if (!fs::is_directory(s.data / "reloc")) return fail("Missing TLA relocation configs.");
    if (!generate_tla(s, rom, &error)) return fail(error);
#else
    if (!generate(s, rom, &error)) return fail(error);
#endif
    if (!s.generate_only) {
        if (!apply_block_timing(s, &error)) return fail(error);
        std::string library_sha1, inputs_sha1;
        if (!compile_and_link(s, rom_sha1, &library_sha1, &inputs_sha1, &error))
            return fail(error);
        // Record the build inputs and the exact library produced by the linker.
#ifdef __ANDROID__
        const auto engine = read_bytes(s.engine_library);
#else
        const auto engine = read_bytes(s.out_dir / kEngineFile);
#endif
        gsr_player::BuildRecord record{
            rom_sha1, gsr_player::kBuilderVersion,
            engine.empty() ? "none" : sha1_hex(engine.data(), engine.size()),
            library_sha1};
        if (!inputs_sha1.empty()) record.inputs_sha1 = inputs_sha1;
        const std::string stamp = gsr_player::write_build_record(record);
        if (!write_text(s.out_dir / kBuildStamp, stamp))
            return fail("Could not save the build record in " + s.out_dir.string() + ".");
        if (!s.keep_work) {
            g_log.close();
            fs::remove_all(gen_dir(s), ec);
            fs::remove_all(input_dir(s), ec);
            fs::remove_all(s.work / "obj", ec);
        }
    }
    emit("@done");
    return 0;
}
