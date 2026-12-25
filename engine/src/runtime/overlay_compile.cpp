
#include "overlay_compile.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#include "overlay_emit.h"   // emit_overlay_c
#include "crc32.h"          // gba::crc32

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <cerrno>
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
extern char** environ;
#endif

// Baked at configure time (target_compile_definitions): the gbarecomp source
// root, so the runtime compiler can find the overlay shim headers
// (overlay_runtime_arm.h / overlay_abi.h in src/runtime, runtime_arm_types.h in
// src/armv4t) without any source-tree discovery at runtime. A shipped box
// without the source falls back to the bundled headers
// (see overlay_include_args).
#ifndef GBARECOMP_SRC_DIR
#  define GBARECOMP_SRC_DIR "."
#endif

namespace fs = std::filesystem;

namespace gbarecomp {

std::string heal_toolchain_root() {
    const char* e = std::getenv("GBARECOMP_HEAL_TOOLCHAIN");
    if (!e || !e[0]) return "";
    std::error_code ec;
#if defined(__ANDROID__)
    // Android: the app's own Clang and lld are one program in the app's
    // library folder (GBARECOMP_HEAL_LLVM); the root holds what they need
    // (sysroot/ and lib/clang/<version>/), as for the phone's game build
    // (player_builder/builder_main.cpp).
    const char* llvm = std::getenv("GBARECOMP_HEAL_LLVM");
    return llvm && llvm[0] && fs::exists(llvm, ec) &&
           fs::is_directory(fs::path(e) / "sysroot", ec)
        ? std::string(e) : std::string();
#else
#ifdef _WIN32
    const fs::path gxx = fs::path(e) / "bin" / "g++.exe";
#else
    const fs::path gxx = fs::path(e) / "bin" / "g++";
#endif
    return fs::exists(gxx, ec) ? std::string(e) : std::string();
#endif
}

namespace {

constexpr char kPicMetadataMagic[8] = {'G','B','A','P','I','C','5','\0'};
constexpr uint32_t kPicMetadataSchema = 1u;
constexpr uint32_t kMaxPicMetadataBytes = 16u * 1024u;

bool valid_pic_extent(uint32_t pc, bool thumb, uint32_t end) {
    if (end <= pc || end - pc > kMaxPicMetadataBytes) return false;
    const bool iwram = pc >= 0x03000000u && pc < 0x03008000u &&
                       end <= 0x03008000u;
    const bool ewram = pc >= 0x02000000u && pc < 0x02040000u &&
                       end <= 0x02040000u;
    const uint32_t align = thumb ? 2u : 4u;
    return (iwram || ewram) && (pc % align) == 0 &&
           ((end - pc) % align) == 0;
}

bool write_pic_metadata(const fs::path& path, uint32_t pc, bool thumb,
                        uint32_t crc, uint32_t end, const uint8_t* bytes,
                        std::size_t len) {
    const fs::path tmp = path.string() + ".tmp";
    std::FILE* f = std::fopen(tmp.string().c_str(), "wb");
    if (!f) return false;
    const uint32_t mode = thumb ? 1u : 0u;
    const uint32_t size = static_cast<uint32_t>(len);
    bool ok = std::fwrite(kPicMetadataMagic, 1, sizeof(kPicMetadataMagic), f) == sizeof(kPicMetadataMagic);
    for (const uint32_t v : {kPicMetadataSchema, GBA_OVERLAY_ABI_VERSION,
                             pc, end, crc, mode, size}) {
        ok = ok && std::fwrite(&v, sizeof(v), 1, f) == 1;
    }
    ok = ok && std::fwrite(bytes, 1, len, f) == len;
    ok = (std::fclose(f) == 0) && ok;  // always close, or the temp stays locked
    std::error_code ec;
    if (ok) {
#ifdef _WIN32
        ok = MoveFileExW(tmp.wstring().c_str(), path.wstring().c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
        fs::rename(tmp, path, ec);
        ok = !ec;
#endif
    }
    if (!ok) fs::remove(tmp, ec);
    return ok;
}

// Directory of the running executable, for locating release-bundled assets (the
// overlay_toolchain/ the packager stages next to the exe). "" if unresolved.
std::string exe_dir() {
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) return fs::path(buf).parent_path().string();
#else
    std::error_code ec;
#if defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0) return "";
    const fs::path self = fs::canonical(buf, ec);
#else
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
#endif
    if (!ec) return self.parent_path().string();
#endif
    return "";
}

// True under GBARECOMP_HEAL_BACKEND=auto-no-gcc: simulate a shipped, source-less,
// gcc-less player box ON a dev machine: force the bundled tcc + bundled include
// even though the dev source + gcc are present. (resolve_backend() in
// overlay_loader.cpp maps the same value to tcc.)
bool heal_simulate_shipped() {
    const char* be = std::getenv("GBARECOMP_HEAL_BACKEND");
    return be && std::strcmp(be, "auto-no-gcc") == 0;
}

// The C++ compiler used to build overlay DLLs. The Windows default is the msys2
// mingw64 g++; GBARECOMP_HEAL_CXX overrides for non-default installs.
std::string gxx_path() {
    if (const char* e = std::getenv("GBARECOMP_HEAL_CXX")) {
        if (e[0]) return e;
    }
    // Release: the g++ bundled beside the launcher (GBARECOMP_HEAL_TOOLCHAIN).
    const std::string root = heal_toolchain_root();
    if (!root.empty()) {
#ifdef _WIN32
        return (fs::path(root) / "bin" / "g++.exe").generic_string();
#else
        return (fs::path(root) / "bin" / "g++").generic_string();
#endif
    }
#ifdef _WIN32
    return "C:/msys64/mingw64/bin/g++.exe";
#elif defined(__APPLE__)
    // Apple's compiler, which built the game code too (player_builder/).
    return "/usr/bin/clang++";
#else
    return "g++";
#endif
}

// The bundled, toolchain-free C compiler used to build overlay DLLs on a player
// box with no g++. GBARECOMP_HEAL_TCC overrides; otherwise prefer the tcc the
// release packager staged next to the exe (<exe_dir>/overlay_toolchain/tcc/
// tcc.exe), falling back to a `tcc` on PATH for a dev box that has one.
std::string tcc_path() {
    if (const char* e = std::getenv("GBARECOMP_HEAL_TCC")) {
        if (e[0]) return e;
    }
    const std::string ed = exe_dir();
    if (!ed.empty()) {
#ifdef _WIN32
        fs::path cand = fs::path(ed) / "overlay_toolchain" / "tcc" / "tcc.exe";
#else
        fs::path cand = fs::path(ed) / "overlay_toolchain" / "tcc" / "tcc";
#endif
        std::error_code ec;
        if (fs::exists(cand, ec)) return cand.string();
    }
    return "tcc";
}

// Include arguments for compiling an overlay's emitted C. Both gcc and tcc
// use them.
//   - On a dev box, the baked GBARECOMP_SRC_DIR points at the engine source
//     (shim headers in src/runtime and src/armv4t).
//   - On a SHIPPED, source-less box those do not exist. It falls back to the
//     headers the release packager flattened into
//     <exe>/overlay_toolchain/include, beside the bundled tcc.
std::vector<std::string> overlay_include_args() {
    // Android: the game runs inside the app's own process, so the headers'
    // folder is named by the launcher (the game's builder/engine/include).
    if (const char* given = std::getenv("GBARECOMP_HEAL_INCLUDE"); given && given[0])
        return {"-I" + std::string(given)};
    const std::string ed = exe_dir();
    std::vector<std::string> bundled;
    if (!ed.empty())
        bundled.push_back("-I" + (fs::path(ed) / "overlay_toolchain" / "include")
                                     .generic_string());
    // Shipped simulation: ignore the dev source, use the bundled headers.
    if (heal_simulate_shipped() && !bundled.empty()) return bundled;

    const std::string src = GBARECOMP_SRC_DIR;
    const std::vector<std::string> source = {"-I" + src + "/src/runtime",
                                             "-I" + src + "/src/armv4t"};
    std::error_code ec;
    if (fs::exists(fs::path(src) / "src" / "runtime" / "overlay_runtime_arm.h", ec))
        return source;
    if (!bundled.empty()) return bundled;
    return source;  // last resort
}

#ifdef _WIN32
// One argument quoted the way CreateProcess / CommandLineToArgvW split it.
std::string quote_argument(const std::string& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) return arg;
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (const char c : arg) {
        if (c == '\\') { ++backslashes; continue; }
        // Backslashes before a quote are doubled, and the quote escaped.
        out.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        backslashes = 0;
        out += c;
    }
    out.append(backslashes * 2, '\\');  // before the closing quote
    return out + "\"";
}

// Spawn a child process (NOT system()), redirect stdout+stderr to logpath,
// block until exit, return the exit code (-1 on spawn failure).
int run_process(const std::vector<std::string>& args, const std::string& logpath,
                std::string* err) {
    std::string cmdline;
    for (const std::string& arg : args) {
        if (!cmdline.empty()) cmdline += ' ';
        cmdline += quote_argument(arg);
    }
    // The bundled mingw cc1plus needs its own bin\ on PATH for its DLLs.
    static bool path_ready = false;
    if (!path_ready) {
        path_ready = true;
        const std::string root = heal_toolchain_root();
        if (!root.empty()) {
            const std::string bin =
                (fs::path(root) / "bin").make_preferred().string();
            char cur[32768];
            DWORD n = GetEnvironmentVariableA("PATH", cur, sizeof(cur));
            std::string np = bin + ";";
            if (n > 0 && n < sizeof(cur)) np += cur;
            SetEnvironmentVariableA("PATH", np.c_str());
        }
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    HANDLE hlog = CreateFileA(logpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hin = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ, &sa,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = hin;
    si.hStdOutput = hlog;
    si.hStdError  = hlog;

    PROCESS_INFORMATION pi{};
    std::vector<char> cl(cmdline.begin(), cmdline.end());
    cl.push_back('\0');

    BOOL ok = CreateProcessA(nullptr, cl.data(), nullptr, nullptr,
                             /*bInheritHandles=*/TRUE, CREATE_NO_WINDOW,
                             nullptr, nullptr, &si, &pi);
    if (!ok) {
        if (err) *err = "CreateProcess(compiler) failed: " +
                        std::to_string(GetLastError());
        if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
        if (hin  != INVALID_HANDLE_VALUE) CloseHandle(hin);
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
    if (hin  != INVALID_HANDLE_VALUE) CloseHandle(hin);
    return static_cast<int>(code);
}

bool load_and_resolve(const std::string& dll, uint32_t pc,
                      const GbaOverlayCallbacks* cb,
                      void** out_module, void (**out_fn)(void),
                      std::string* err) {
    HMODULE h = LoadLibraryA(dll.c_str());
    if (!h) {
        if (err) *err = "LoadLibrary(" + dll + ") failed: " +
                        std::to_string(GetLastError());
        return false;
    }
    auto abi = reinterpret_cast<uint32_t (*)(void)>(
        reinterpret_cast<void*>(GetProcAddress(h, "overlay_abi")));
    if (!abi || abi() != GBA_OVERLAY_ABI_VERSION) {
        if (err) *err = "ABI mismatch in " + dll + " (dll=" +
                        std::to_string(abi ? abi() : 0u) + " runtime=" +
                        std::to_string(GBA_OVERLAY_ABI_VERSION) +
                        ") — rejecting + deleting stale cache entry";
        FreeLibrary(h);
        DeleteFileA(dll.c_str());
        return false;
    }
    auto init = reinterpret_cast<void (*)(const GbaOverlayCallbacks*)>(
        reinterpret_cast<void*>(GetProcAddress(h, "overlay_init")));
    if (!init) {
        if (err) *err = "no overlay_init in " + dll;
        FreeLibrary(h);
        return false;
    }
    init(cb);

    char fname[24];
    std::snprintf(fname, sizeof(fname), "func_%08X", pc);
    auto fn = reinterpret_cast<void (*)(void)>(
        reinterpret_cast<void*>(GetProcAddress(h, fname)));
    if (!fn) {
        if (err) *err = std::string("no ") + fname + " export in " + dll;
        FreeLibrary(h);
        return false;
    }
    *out_module = reinterpret_cast<void*>(h);
    *out_fn = fn;
    return true;
}
#else
// Spawn the compiler directly (no shell, so no path is ever read as shell
// text), stdout+stderr to logpath, block until exit; return the exit code
// (-1 on spawn failure or a signal).
// `program`, when given, is the file to run while args[0] stays the name it
// is called by (Android's one-program Clang and lld choose by that name).
int run_process(const std::vector<std::string>& args, const std::string& logpath,
                std::string* err, const char* program = nullptr) {
    // The bundled toolchain's PATH and libraries go to the compiler only
    // (hostlib's libz/libzstd must never shadow the game's).
    std::vector<std::string> env;
    const std::string root = heal_toolchain_root();
    std::error_code ec;
    const bool hostlib = !root.empty() &&
                         fs::is_directory(fs::path(root) / "hostlib", ec);
    for (char** e = environ; *e; ++e) {
        const std::string entry = *e;
        if (!root.empty() && entry.rfind("PATH=", 0) == 0) continue;
        if (hostlib && entry.rfind("LD_LIBRARY_PATH=", 0) == 0) continue;
        env.push_back(entry);
    }
    if (!root.empty()) {
        const char* path = std::getenv("PATH");
        env.push_back("PATH=" + root + "/bin" + (path ? std::string(":") + path : ""));
        if (hostlib) env.push_back("LD_LIBRARY_PATH=" + root + "/hostlib");
    }
    std::vector<char*> argv, envp;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    for (const std::string& e : env) envp.push_back(const_cast<char*>(e.c_str()));
    argv.push_back(nullptr);
    envp.push_back(nullptr);

    pid_t pid = 0;
#if defined(__ANDROID__)
    // On Android, posix_spawn forks. That copies the whole game process, and
    // the copy then resets every signal through ART's signal chain, which logs
    // a stack each time. The game thread stalls meanwhile: a phone profile
    // showed the compile thread spending 75% of its time in fork, in every
    // window where the game thread lost most of its time.
    //
    // vfork shares the memory until the compiler starts. The child only opens
    // the log, redirects to it and execs (async-signal-safe calls only).
    const std::string& log = logpath;
    pid = vfork();
    if (pid == 0) {
        const int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
        }
        if (program) execve(program, argv.data(), envp.data());
        else execvpe(argv[0], argv.data(), envp.data());
        _exit(127);
    }
    if (pid < 0) {
        if (err) *err = "cannot start " + args[0] + ": " + std::strerror(errno);
        return -1;
    }
#else
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logpath.c_str(),
                                     O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    const int spawned = program
        ? posix_spawn(&pid, program, &actions, nullptr, argv.data(), envp.data())
        : posix_spawnp(&pid, argv[0], &actions, nullptr,
                       argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    if (spawned != 0) {
        if (err) *err = "cannot start " + args[0] + ": " + std::strerror(spawned);
        return -1;
    }
#endif
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
bool load_and_resolve(const std::string& dll, uint32_t pc,
                      const GbaOverlayCallbacks* cb,
                      void** out_module, void (**out_fn)(void),
                      std::string* err) {
    void* h = dlopen(dll.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        if (err) *err = "dlopen(" + dll + ") failed: " + dlerror();
        return false;
    }
    auto abi = reinterpret_cast<uint32_t (*)(void)>(dlsym(h, "overlay_abi"));
    if (!abi || abi() != GBA_OVERLAY_ABI_VERSION) {
        if (err) *err = "ABI mismatch in " + dll + " (so=" +
                        std::to_string(abi ? abi() : 0u) + " runtime=" +
                        std::to_string(GBA_OVERLAY_ABI_VERSION) +
                        ") — rejecting + deleting stale cache entry";
        dlclose(h);
        unlink(dll.c_str());
        return false;
    }
    auto init = reinterpret_cast<void (*)(const GbaOverlayCallbacks*)>(
        dlsym(h, "overlay_init"));
    if (!init) {
        if (err) *err = "no overlay_init in " + dll;
        dlclose(h);
        return false;
    }
    init(cb);

    char fname[24];
    std::snprintf(fname, sizeof(fname), "func_%08X", pc);
    auto fn = reinterpret_cast<void (*)(void)>(dlsym(h, fname));
    if (!fn) {
        if (err) *err = std::string("no ") + fname + " export in " + dll;
        dlclose(h);
        return false;
    }
    *out_module = h;
    *out_fn = fn;
    return true;
}
#endif

}  // namespace

const char* heal_backend_name(HealBackend b) {
    return b == HealBackend::Tcc ? "tcc" : "gcc";
}

bool overlay_compile_one(const OverlayWorkItem& w,
                         const std::string& cache_dir,
                         const GbaOverlayCallbacks* cb,
                         bool compile_if_missing,
                         HealBackend backend,
                         OverlayCompiled* out,
                         std::string* err) {
    if (!w.bytes || w.size == 0) {
        if (err) *err = "no code image for the overlay function";
        return false;
    }

    // Discover the function extent + emit its C against the live image. The
    // single-seed finder yields the same instruction range the offline corpus
    // would, which is what makes the healed body's per-instruction fingerprint
    // byte-identical to the static build.
    uint32_t end = 0;
    const bool relocatable =
        (w.pc >= 0x02000000u && w.pc < 0x02040000u) ||
        (w.pc >= 0x03000000u && w.pc < 0x03008000u);
    std::string c_text = emit_overlay_c(w.pc, w.thumb, w.bytes, w.size,
                                        w.base, &end, relocatable);
    if (c_text.empty() || end <= w.pc) {
        if (err) *err = "function finder found no entry at the miss PC";
        return false;
    }

    // CRC32 of the compiled-from bytes [pc, end); keys the cache filename so a
    // changed image produces a distinct file (a stale DLL is simply orphaned).
    const uint32_t crc =
        gba::crc32(w.bytes + (w.pc - w.base), end - w.pc);

    char stem[40];
    std::snprintf(stem, sizeof(stem), "%08X_%08X_%c",
                  w.pc, crc, w.thumb ? 't' : 'a');
    const fs::path dir(cache_dir);
#ifdef _WIN32
    const fs::path dll = dir / (std::string(stem) + ".dll");
#else
    const fs::path dll = dir / (std::string(stem) + ".so");
#endif

    std::error_code ec;
    if (!fs::exists(dll, ec)) {
        if (!compile_if_missing) {
            // Warm-scan, load-only: not on disk → let it heal at runtime.
            if (err) *err = "no cached DLL (load-only)";
            return false;
        }
        fs::create_directories(dir, ec);

        const fs::path cpath   = dir / (std::string(stem) + ".c");
        const fs::path logpath = dir / (std::string(stem) + ".log");
        const fs::path dlltmp  = dir / (std::string(stem) + ".dll.tmp");

        {
            std::FILE* f = std::fopen(cpath.string().c_str(), "wb");
            if (!f) {
                if (err) *err = "cannot write " + cpath.string();
                return false;
            }
            std::fwrite(c_text.data(), 1, c_text.size(), f);
            std::fclose(f);
        }

        const std::vector<std::string> inc = overlay_include_args();
        std::vector<std::string> cmd;
        if (backend == HealBackend::Tcc) {
            // tcc is a self-contained C compiler with its own linker and
            // headers, so it needs no host toolchain.
            //   - The overlay is emitted C-clean (the extern "C" wrappers are
            //     __cplusplus-guarded), so tcc builds it as C.
            //   - `tcc -shared` exports the global overlay_abi, overlay_init
            //     and func_<pc> symbols that the loader resolves.
            //   - There is no -O, because tcc has no real optimizer, and no
            //     -x c++, because it is a C compiler.
            cmd = {tcc_path(), "-shared"};
#ifndef _WIN32
            cmd.push_back("-fPIC");
#endif
            cmd.insert(cmd.end(), inc.begin(), inc.end());
            cmd.insert(cmd.end(), {"-o", dlltmp.generic_string(), cpath.generic_string()});
        } else {
            cmd = {gxx_path(), "-O2", "-std=gnu++17", "-fno-exceptions", "-fno-rtti",
                   "-shared"};
            cmd.insert(cmd.end(), inc.begin(), inc.end());
            // -x c++: under gcc the emitted body compiles as C++ to match
            // the static corpus's C++ semantics exactly. Explicit so it
            // never depends on the driver's .c-suffix handling.
            cmd.insert(cmd.end(), {"-o", dlltmp.generic_string(), "-x", "c++",
                                   cpath.generic_string()});
#ifdef _WIN32
            cmd.push_back("-Wl,--export-all-symbols");
#else
            cmd.push_back("-fPIC");
            const std::string root = heal_toolchain_root();
            std::error_code sec;
            if (!root.empty() && fs::is_directory(fs::path(root) / "sysroot", sec))
                cmd.push_back("--sysroot=" + root + "/sysroot");
#endif
        }

#if defined(__ANDROID__)
        int rc = -1;
        if (backend == HealBackend::Tcc) {
            if (err) *err = "no compiler for RAM code on this phone";
            return false;
        } else {
            // The app's Clang compiles, its lld links: the same two steps,
            // target and files as the phone's game build (builder_main.cpp;
            // the link line is the NDK clang++'s for -shared, measured there
            // with -###). The overlay calls the engine only through the
            // callback table, so it links against nothing but the C library.
            const std::string root = heal_toolchain_root();
            const char* llvm = std::getenv("GBARECOMP_HEAL_LLVM");
            const char* target = "aarch64-linux-android28";
            const fs::path sysroot = fs::path(root) / "sysroot";
            fs::path resource = fs::path(root) / "lib" / "clang" / "missing";
            std::error_code rec;
            for (const auto& entry :
                 fs::directory_iterator(fs::path(root) / "lib" / "clang", rec))
                if (entry.is_directory()) resource = entry.path();
            const fs::path obj = dir / (std::string(stem) + ".o");
            cmd = {"clang++", std::string("--target=") + target,
                   "--sysroot=" + sysroot.string(),
                   "-resource-dir=" + resource.string(),
                   "-O2", "-std=gnu++17", "-fno-exceptions", "-fno-rtti", "-fPIC"};
            cmd.insert(cmd.end(), inc.begin(), inc.end());
            cmd.insert(cmd.end(), {"-c", "-o", obj.string(), "-x", "c++", cpath.string()});
            rc = run_process(cmd, logpath.string(), err, llvm);
            if (rc == 0) {
                const fs::path libs = sysroot / "usr" / "lib" / "aarch64-linux-android";
                const fs::path api = libs / "28";
                const fs::path builtins = resource / "lib" / "linux" /
                                          "libclang_rt.builtins-aarch64-android.a";
                const fs::path linklog = dir / (std::string(stem) + ".link.log");
                cmd = {"ld.lld", "-EL", "--fix-cortex-a53-843419", "-z", "now",
                       "-z", "relro", "-z", "max-page-size=16384", "--no-rosegment",
                       "--hash-style=gnu", "--eh-frame-hdr", "-m", "aarch64linux",
                       "-shared", "-o", dlltmp.string(),
                       (api / "crtbegin_so.o").string(), "-L" + api.string(),
                       "-L" + libs.string(), obj.string(), builtins.string(),
                       "-lc", "-ldl", (api / "crtend_so.o").string()};
                rc = run_process(cmd, linklog.string(), err, llvm);
            }
            fs::remove(obj, rec);
        }
#else
        const int rc = run_process(cmd, logpath.string(), err);
#endif
        if (rc != 0) {
            if (err) {
                *err = std::string(heal_backend_name(backend)) + " exit " +
                       std::to_string(rc) + " compiling " + cpath.string() +
                       " — see " + logpath.string();
            }
            fs::remove(dlltmp, ec);
            return false;
        }
        // Atomic publish: only a fully-linked DLL ever appears at the final path.
        fs::rename(dlltmp, dll, ec);
        if (ec) {
            // A racing producer may have published first; tolerate that.
            if (!fs::exists(dll)) {
                if (err) *err = "rename " + dlltmp.string() + " -> " +
                                dll.string() + " failed: " + ec.message();
                return false;
            }
            fs::remove(dlltmp, ec);
        }
    }

    void* module = nullptr;
    void (*fn)(void) = nullptr;
    if (!load_and_resolve(dll.string(), w.pc, cb, &module, &fn, err)) {
        // ABI rejection deletes the stale DLL. An organic heal must rebuild
        // immediately instead of marking this key permanently failed for the
        // session merely because an older cache ABI existed on disk.
        std::error_code retry_ec;
        if (compile_if_missing && !fs::exists(dll, retry_ec)) {
            return overlay_compile_one(w, cache_dir, cb, true, backend,
                                       out, err);
        }
        return false;
    }

    out->pc     = w.pc;
    out->thumb  = w.thumb;
    out->crc    = crc;
    out->end    = end;
    out->relocatable = relocatable;
    if (relocatable) {
        const std::size_t off = static_cast<std::size_t>(w.pc - w.base);
        out->code_bytes = std::make_shared<const std::vector<uint8_t>>(
            w.bytes + off, w.bytes + off + (end - w.pc));
    }
    out->module = module;
    out->fn     = fn;
    if (relocatable) {
        const std::size_t off = static_cast<std::size_t>(w.pc - w.base);
        const fs::path metadata = dll.parent_path() /
            (std::string(stem) + ".pic");
        // Cache acceleration is optional. A write failure never weakens the
        // address-keyed artifact and merely disables future content reuse.
        write_pic_metadata(metadata, w.pc, w.thumb, crc, end,
                           w.bytes + off, end - w.pc);
    }
    return true;
}

bool overlay_load_cached(const std::string& dll_path, uint32_t pc, bool thumb,
                         uint32_t crc, uint32_t end,
                         const GbaOverlayCallbacks* cb,
                         OverlayCompiled* out, std::string* err) {
    void* module = nullptr;
    void (*fn)(void) = nullptr;
    if (!load_and_resolve(dll_path, pc, cb, &module, &fn, err)) {
        return false;
    }
    out->pc     = pc;
    out->thumb  = thumb;
    out->crc    = crc;
    out->end    = end;
    // ABI v4 and earlier fixed-address DLLs are rejected by load_and_resolve.
    // Every ABI-v5 RAM artifact was emitted PIC; immutable artifacts are not.
    out->relocatable =
        (pc >= 0x02000000u && pc < 0x02040000u) ||
        (pc >= 0x03000000u && pc < 0x03008000u);
    out->module = module;
    out->fn     = fn;
    return true;
}

bool overlay_read_relocatable_metadata(
    const std::string& metadata_path, uint32_t pc, bool thumb, uint32_t crc,
    uint32_t end, std::shared_ptr<const std::vector<uint8_t>>* bytes_out) {
    if (!bytes_out || !valid_pic_extent(pc, thumb, end)) return false;
    std::FILE* f = std::fopen(metadata_path.c_str(), "rb");
    if (!f) return false;
    char magic[sizeof(kPicMetadataMagic)]{};
    uint32_t fields[7]{};
    bool ok = std::fread(magic, 1, sizeof(magic), f) == sizeof(magic) &&
              std::fread(fields, sizeof(uint32_t), 7, f) == 7;
    const uint32_t len = end - pc;
    // Raw u32 fields are host-endian by design: cache directories are already
    // OS/architecture namespaced and never portable between targets.
    ok = ok && std::memcmp(magic, kPicMetadataMagic, sizeof(magic)) == 0 &&
         fields[0] == kPicMetadataSchema &&
         fields[1] == GBA_OVERLAY_ABI_VERSION && fields[2] == pc &&
         fields[3] == end && fields[4] == crc &&
         fields[5] == (thumb ? 1u : 0u) && fields[6] == len;
    auto bytes = std::make_shared<std::vector<uint8_t>>(ok ? len : 0u);
    ok = ok && std::fread(bytes->data(), 1, len, f) == len &&
         std::fgetc(f) == EOF;
    std::fclose(f);
    ok = ok && gba::crc32(bytes->data(), bytes->size()) == crc;
    if (!ok) return false;
    *bytes_out = bytes;
    return true;
}

}  // namespace gbarecomp
