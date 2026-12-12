// runtime.cpp - shared BIOS+ROM runner for generated game binaries.
//
// This translation unit does not contain an interpreter. It sets up the
// recomp ABI state (g_cpu, from runtime_arm.h) and drives execution by
// calling runtime_dispatch(pc).
//
// Two kinds of gap are handled very differently (see self_heal.h):
//   * A CODEGEN gap (an IrOp with no lowering): runtime_unimplemented_op
//     aborts loudly. That abort is the gate and is never papered over.
//   * A DISPATCH gap (a function that was undiscovered or excluded):
//     runtime_dispatch_miss SELF-HEALS. It bridges the call through the
//     reference interpreter, logs it loudly, and records it for a reviewed
//     TOML proposal. The run is reported as NOT fully static until coverage
//     closes (see the self-heal coverage banner emitted at exit).
//
// Also in this file:
//   - the TOML config loader and the CLI parser,
//   - BIOS and ROM SHA verification and the ROM header parse,
//   - bus, PPU and EEPROM setup, HostWindow, the BMP dump and the TCP server
//     hook.
// step_once() drives execution through `runtime_dispatch`.

#include "runtime.h"
#include "soft_reset.h"
#include "view_config.h"

// Cost-attribution probe counters, defined in runtime_bus_bridge.cpp
// (GBARECOMP_COST_PROBE=1). Diagnostic-only.
extern "C" unsigned long long g_cost_dispatch_ns;
extern "C" unsigned long long g_cost_dispatch_calls;
extern "C" unsigned long long g_cost_halt_ns = 0;
extern "C" unsigned long long g_cost_halt_calls = 0;
extern "C" unsigned long long g_cost_halt_iters = 0;
extern "C" unsigned long long g_cost_pump_idle_ns;
extern "C" unsigned long long g_cost_pump_idle_calls;
extern "C" unsigned long long g_cost_tick_devices_ns;
extern "C" unsigned long long g_cost_tick_devices_calls;
extern "C" unsigned long long g_cost_ppu_render_ns;
extern "C" unsigned long long g_cost_ppu_render_calls;
extern "C" unsigned long long g_cost_irq_handler_ns;
extern "C" unsigned long long g_cost_irq_handler_calls;

#include "asset_picker.h"
#include "crc32.h"
#include "env_flag.h"
#include "file_replace.h"
#include "save_extension.h"
#include "any_rom.h"
#include "bios_hle.h"
#include "gba_bios.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "gba_vram_trace.h"
#include "gba_rom_header.h"
#include "host_platform.h"
#include "host_window.h"
#include "frame_timing.h"
#include "frame_interpolation.h"
#include "frame_history.h"
#include "host_toast.h"
#include "savestate_slots.h"
#include "report_party_stats.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "host_prof_phase.h"
#include "self_heal.h"
#include "overlay_loader.h"
#include "sha1.h"
#include "snapshot.h"
#include "tcp_debug_server.h"
#ifdef GBA_COSIM
#include "cosim.h"           // cosim_init(): first-divergence oracle TCP server
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <sstream>
#include <fstream>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Authoritative IRQ-entry counter, incremented in runtime_irq (runtime_arm.cpp)
// at the actual vectoring site. The TCP `counters` command surfaces it via
// ctx.irq_entries (the run-loop local never increments: IRQs are taken in
// runtime_tick, not here).
extern "C" unsigned long long g_runtime_irq_entries;
// Set by runtime_should_yield while a host-only frame present runs inside an
// IRQ handler. The callback must not pump input/savestates or unwind there.
extern "C" uint32_t g_runtime_frame_present_in_irq;
extern "C" uint32_t g_runtime_frame_pace_pending;
// Yield unwind hides the resume PC in R15 (runtime_arm.cpp); the loop restores
// it right after runtime_dispatch returns.
extern "C" void runtime_yield_restore_pc(void);

// Present-in-place hook setter (defined in runtime_bus_bridge.cpp). Registering
// a hook makes the per-VBlank frame-present yield present + resume in place
// instead of unwinding the guest stack: see the windowed runner below.
void runtime_set_frame_present_hook(std::function<bool()>);

#ifndef GBARECOMP_DEFAULT_GAME_CONFIG
#define GBARECOMP_DEFAULT_GAME_CONFIG "game.toml"
#endif

#ifndef GBARECOMP_WINDOW_TITLE
#define GBARECOMP_WINDOW_TITLE "gbarecomp"
#endif

#ifndef GBARECOMP_DEFAULT_DEBUG_PORT
#define GBARECOMP_DEFAULT_DEBUG_PORT 0
#endif

namespace gbarecomp {
namespace {

struct Args {
    std::string config = GBARECOMP_DEFAULT_GAME_CONFIG;
    std::string game_short_name;
    std::string bios;
    std::string bios_sha1 = gba::GbaBios::kExpectedSha1;
    // SHA-1 is the gate (40 hex chars, way stronger than a 32-bit
    // CRC). CRC32 is left at 0 = "no check": the asset picker will
    // still compute + display it, but only SHA-1 mismatch raises the
    // warning dialog.
    std::uint32_t bios_crc32 = 0;
    std::string rom;
    std::string rom_sha1;
    std::uint32_t rom_crc32 = 0;  // 0 = no CRC check (per-game TOML fills)
    std::string save_path;
    std::string user_directory; // explicit config and save-state isolation
    std::size_t save_size = 0;
    int steps = 16;
    int frames = -1;
    int scale = 3;
    int tcp_port = 0;
    bool steps_set = false;
    bool frames_set = false;
    bool window_set = false;
    bool quiet = false;
    bool window = false;
    std::string dump_bmp;
    std::string dump_png;    // --dump-png: final framebuffer as PNG (preferred)
    std::string load_state;  // --load-state <path>: headless savestate load
    // [video] screen = raw|unlit|frontlit|backlit|classic: present-time
    // color simulation (see color_lut). Empty = raw (passthrough). The
    // GBARECOMP_SCREEN env var overrides this at launch; --screen overrides
    // the TOML (launcher-driven).
    std::string screen;
    // Launcher-driven presentation settings (CLI only; the pre-boot launcher
    // persists them in its own config.ini and passes them per run).
    bool fullscreen = false;      // --fullscreen: borderless desktop fullscreen
    int  volume = 100;            // --volume 0..100: pushed-sample gain
    bool volume_given = false;    // else the F1 menu's saved [Audio] value
    bool linear_filter = false;   // --linear-filter 1: linear texture scaling
    // [bios] hle = true|false: service SWIs with High-Level Emulation instead
    // of the recompiled real BIOS (LLE).
    //   - Default false = LLE, which is the oracle.
    //   - SWIs that HLE does not implement fall back to LLE even when true.
    //   - --bios-hle, --no-bios-hle and GBARECOMP_BIOS_HLE override it at
    //     launch. See bios_hle.h.
    bool bios_hle = false;
    // [bios] hle_keep_intro = true|false: with HLE on, keep the real
    // recompiled BIOS boot intro (HLE only the SWIs) instead of skipping it.
    //   - Default false: HLE mode also skips the boot. It synthesizes the
    //     post-boot state and jumps to the cart.
    //   - --bios-hle-keep-intro and GBARECOMP_BIOS_HLE_KEEP_INTRO override it.
    //   - Ignored when HLE is off, because LLE always plays the real intro.
    bool bios_hle_keep_intro = false;
    // --no-bios / GBARECOMP_NO_BIOS=1: no BIOS file is resolved, loaded or
    // executed. Boot starts at the cart from the synthesized post-boot state;
    // IRQ entry/exit, Halt and the HLE SWIs are the runtime's own code (see
    // runtime_arm.h "No-BIOS mode").
    bool no_bios = false;
    bool bios_from_cli = false;  // `--bios <path>` was given explicitly
    // Canonical logical output dimensions. 240x160 is the faithful GBA view.
    // The --view-width/--view-height and [video] keys name the actual result;
    // legacy `widescreen=N` inputs are converted immediately to 240 + 2*N so
    // there is never a second source of truth downstream.
    int view_width = 240;
    int view_height = 160;
    // Opt-in policy where the window drawable aspect selects view_width live.
    // Authorization remains game-owned through RunOptions::resize_driven_view.
    bool resize_view = false;
};

std::string trim(std::string_view in) {
    std::size_t first = 0;
    while (first < in.size() &&
           std::isspace(static_cast<unsigned char>(in[first]))) {
        ++first;
    }
    std::size_t last = in.size();
    while (last > first &&
           std::isspace(static_cast<unsigned char>(in[last - 1]))) {
        --last;
    }
    return std::string(in.substr(first, last - first));
}

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string strip_comment(std::string_view line) {
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') quoted = !quoted;
        if (line[i] == '#' && !quoted) return std::string(line.substr(0, i));
    }
    return std::string(line);
}

std::string unquote(std::string v) {
    v = trim(v);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
        return v.substr(1, v.size() - 2);
    }
    return v;
}

bool parse_int(std::string_view text, int* out) {
    std::string s(text);
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 0);
    if (end == s.c_str() || *end != '\0') return false;
    if (v < std::numeric_limits<int>::min() ||
        v > std::numeric_limits<int>::max()) {
        return false;
    }
    *out = static_cast<int>(v);
    return true;
}

bool parse_u64(std::string_view text, uint64_t* out) {
    std::string s(text);
    char* end = nullptr;
    unsigned long long v = std::strtoull(s.c_str(), &end, 0);
    if (end == s.c_str() || *end != '\0') return false;
    *out = static_cast<uint64_t>(v);
    return true;
}

// Parse a hex CRC32 from TOML/CLI. Accepts "0x21A2AE0A", "21A2AE0A",
// "21a2ae0a". Returns 0 on unparseable input (which means "no CRC
// check" downstream: that's the intended fallback).
std::uint32_t parse_hex_u32(const std::string& s) {
    if (s.empty()) return 0;
    const char* p = s.c_str();
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    char* end = nullptr;
    unsigned long long v = std::strtoull(p, &end, 16);
    if (end == p || *end != '\0') return 0;
    if (v > 0xFFFFFFFFull) return 0;
    return static_cast<std::uint32_t>(v);
}

std::string resolve_config_path(const std::filesystem::path& base,
                                const std::string& value) {
    std::filesystem::path p(value);
    if (p.is_relative()) p = base / p;
    return p.lexically_normal().string();
}

bool read_file(const std::string& path, std::vector<uint8_t>* out,
               std::string* err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        if (err) *err = "could not open " + path;
        return false;
    }
    std::streamoff size = f.tellg();
    if (size < 0) {
        if (err) *err = "could not stat " + path;
        return false;
    }
    out->assign(static_cast<std::size_t>(size), 0);
    f.seekg(0, std::ios::beg);
    if (!out->empty()) {
        f.read(reinterpret_cast<char*>(out->data()),
               static_cast<std::streamsize>(out->size()));
    }
    if (!f) {
        if (err) *err = "could not read " + path;
        return false;
    }
    return true;
}

bool write_bmp(const std::string& path, const uint8_t* rgb,
               uint32_t w, uint32_t h) {
    uint32_t row_bytes = w * 3;
    uint32_t padded_row = (row_bytes + 3) & ~3u;
    uint32_t pixel_data_size = padded_row * h;
    uint32_t file_size = 14 + 40 + pixel_data_size;

    std::ofstream f(path, std::ios::binary);
    if (!f) return false;

    auto put_u16 = [&](uint16_t v) {
        uint8_t b[2] = {
            static_cast<uint8_t>(v & 0xFF),
            static_cast<uint8_t>((v >> 8) & 0xFF),
        };
        f.write(reinterpret_cast<const char*>(b), 2);
    };
    auto put_u32 = [&](uint32_t v) {
        uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xFF),
            static_cast<uint8_t>((v >> 8) & 0xFF),
            static_cast<uint8_t>((v >> 16) & 0xFF),
            static_cast<uint8_t>((v >> 24) & 0xFF),
        };
        f.write(reinterpret_cast<const char*>(b), 4);
    };

    f.write("BM", 2);
    put_u32(file_size);
    put_u16(0);
    put_u16(0);
    put_u32(14 + 40);
    put_u32(40);
    put_u32(w);
    put_u32(h);
    put_u16(1);
    put_u16(24);
    put_u32(0);
    put_u32(pixel_data_size);
    put_u32(2835);
    put_u32(2835);
    put_u32(0);
    put_u32(0);

    std::vector<uint8_t> row(padded_row, 0);
    for (int y = static_cast<int>(h) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* src = rgb + (static_cast<uint32_t>(y) * w + x) * 3;
            row[x * 3 + 0] = src[2];
            row[x * 3 + 1] = src[1];
            row[x * 3 + 2] = src[0];
        }
        f.write(reinterpret_cast<const char*>(row.data()), padded_row);
    }
    return static_cast<bool>(f);
}

}  // namespace

// Minimal, dependency-free PNG writer (8-bit RGB). Uses stored/uncompressed
// DEFLATE blocks so we need no zlib: just the shared CRC-32 (gba::crc32, the
// PNG/zlib IEEE poly) and Adler-32. Mirrors the spirit of write_bmp; preferred output for
// visual inspection since the Read tool renders PNG but not BMP. Given
// external linkage (declared in runtime_bus_bridge.h) so game-owned tooling
// outside this translation unit can save a screenshot with the same writer
// run_game() uses for --dump-png.
bool write_png(const std::string& path, const uint8_t* rgb,
               uint32_t w, uint32_t h) {
    std::vector<uint8_t> out;
    auto put_be32 = [&](uint32_t v) {
        out.push_back(static_cast<uint8_t>(v >> 24));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v));
    };
    auto chunk = [&](const char tag[4], const std::vector<uint8_t>& data) {
        put_be32(static_cast<uint32_t>(data.size()));
        std::size_t type_at = out.size();
        out.insert(out.end(), tag, tag + 4);
        out.insert(out.end(), data.begin(), data.end());
        out.push_back(0); out.push_back(0); out.push_back(0); out.push_back(0);
        uint32_t c = gba::crc32(out.data() + type_at, 4 + data.size());
        out[out.size() - 4] = static_cast<uint8_t>(c >> 24);
        out[out.size() - 3] = static_cast<uint8_t>(c >> 16);
        out[out.size() - 2] = static_cast<uint8_t>(c >> 8);
        out[out.size() - 1] = static_cast<uint8_t>(c);
    };

    // PNG signature.
    const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    out.insert(out.end(), sig, sig + 8);

    // IHDR: width, height, bit depth 8, color type 2 (truecolor RGB).
    std::vector<uint8_t> ihdr;
    auto ihdr_be32 = [&](uint32_t v) {
        ihdr.push_back(static_cast<uint8_t>(v >> 24));
        ihdr.push_back(static_cast<uint8_t>(v >> 16));
        ihdr.push_back(static_cast<uint8_t>(v >> 8));
        ihdr.push_back(static_cast<uint8_t>(v));
    };
    ihdr_be32(w); ihdr_be32(h);
    ihdr.push_back(8); ihdr.push_back(2);
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    chunk("IHDR", ihdr);

    // Raw filtered scanlines: each row prefixed with filter byte 0 (None).
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(h) * (1 + static_cast<std::size_t>(w) * 3));
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb + static_cast<std::size_t>(y) * w * 3,
                   rgb + static_cast<std::size_t>(y + 1) * w * 3);
    }

    // zlib stream: 2-byte header + stored DEFLATE blocks + Adler-32 of raw.
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78); zlib.push_back(0x01);
    std::size_t off = 0;
    while (off < raw.size() || raw.empty()) {
        std::size_t n = std::min<std::size_t>(raw.size() - off, 65535);
        bool final = (off + n >= raw.size());
        zlib.push_back(final ? 1 : 0);
        zlib.push_back(static_cast<uint8_t>(n & 0xFF));
        zlib.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
        zlib.push_back(static_cast<uint8_t>(~n & 0xFF));
        zlib.push_back(static_cast<uint8_t>((~n >> 8) & 0xFF));
        zlib.insert(zlib.end(), raw.begin() + off, raw.begin() + off + n);
        off += n;
        if (final) break;
    }
    uint32_t a1 = 1, a2 = 0;
    for (uint8_t b : raw) { a1 = (a1 + b) % 65521; a2 = (a2 + a1) % 65521; }
    uint32_t adler = (a2 << 16) | a1;
    zlib.push_back(static_cast<uint8_t>(adler >> 24));
    zlib.push_back(static_cast<uint8_t>(adler >> 16));
    zlib.push_back(static_cast<uint8_t>(adler >> 8));
    zlib.push_back(static_cast<uint8_t>(adler));
    chunk("IDAT", zlib);
    chunk("IEND", {});

    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(out.data()),
            static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
}

namespace {

bool apply_toml_file(const std::filesystem::path& path, Args* args,
                     std::string* default_region, std::string* err) {
    std::ifstream f(path);
    if (!f) {
        if (err) *err = "could not open config " + path.string();
        return false;
    }

    const std::filesystem::path base = path.parent_path();
    std::string section;
    std::string raw;
    while (std::getline(f, raw)) {
        std::string line = trim(strip_comment(raw));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(std::string_view(line).substr(1, line.size() - 2));
            continue;
        }

        std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(std::string_view(line).substr(0, eq));
        std::string val = unquote(line.substr(eq + 1));
        if (val == "TBD") val.clear();

        if (section == "game" && key == "short_name") {
            args->game_short_name = val;
        } else if (section == "game" && key == "default_region") {
            if (default_region) *default_region = val;
        } else if (section == "bios" && key == "path" && !val.empty()) {
            args->bios = resolve_config_path(base, val);
        } else if (section == "bios" && key == "sha1") {
            args->bios_sha1 = lower_ascii(val);
        } else if (section == "bios" && key == "crc32") {
            args->bios_crc32 = parse_hex_u32(val);
        } else if (section == "rom" && key == "path" && !val.empty()) {
            args->rom = resolve_config_path(base, val);
        } else if (section == "rom" && key == "sha1") {
            args->rom_sha1 = lower_ascii(val);
        } else if (section == "rom" && key == "crc32") {
            args->rom_crc32 = parse_hex_u32(val);
        } else if (section == "save" && key == "path" && !val.empty()) {
            args->save_path = resolve_config_path(base, val);
        } else if (section == "save" && key == "size" && !val.empty()) {
            uint64_t n = 0;
            if (!parse_u64(val, &n) ||
                n > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
                if (err) *err = "invalid [save].size value in " + path.string();
                return false;
            }
            args->save_size = static_cast<std::size_t>(n);
        } else if (section == "video" && key == "screen") {
            args->screen = val;
        } else if (section == "video" && key == "view_width") {
            int n = 0;
            if (parse_int(val.c_str(), &n) && n >= 240) args->view_width = n;
        } else if (section == "video" && key == "view_height") {
            int n = 0;
            if (parse_int(val.c_str(), &n) && n >= 160) args->view_height = n;
        } else if (section == "video" && key == "resize_view") {
            args->resize_view = (val == "true" || val == "1");
        } else if (section == "video" && key == "widescreen") {
            int n = 0;
            int width = 240;
            if (parse_int(val.c_str(), &n) &&
                legacy_extra_to_view_width(n, &width)) {
                args->view_width = width;
            }
        } else if (section == "bios" && key == "hle") {
            args->bios_hle = (val == "true" || val == "1");
        } else if (section == "bios" && key == "hle_keep_intro") {
            args->bios_hle_keep_intro = (val == "true" || val == "1");
        }
    }
    return true;
}

void find_config_arg(int argc, char** argv, Args* args) {
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "--config" && i + 1 < argc) {
            args->config = argv[++i];
            continue;
        }
        if ((s == "--bios" || s == "--rom" || s == "--bios-sha1" ||
             s == "--rom-sha1" || s == "--steps" || s == "--frames" ||
             s == "--scale" || s == "--tcp" || s == "--dump-bmp" ||
             s == "--dump-png" || s == "--load-state" ||
              s == "--view-width" || s == "--view-height" ||
              s == "--widescreen" ||
             s == "--save" || s == "--save-path" || s == "--user-directory") &&
            i + 1 < argc) {
            ++i;
            continue;
        }
        if (!s.empty() && s[0] != '-') {
            args->config = s;
        }
    }
}

bool load_config(Args* args, std::string* err) {
    if (args->config.empty()) return true;
    std::filesystem::path config_path(args->config);
    if (!std::filesystem::exists(config_path)) {
        if (args->config == std::string(GBARECOMP_DEFAULT_GAME_CONFIG)) {
            return true;
        }
        if (err) *err = "config file does not exist: " + args->config;
        return false;
    }

    config_path = std::filesystem::absolute(config_path).lexically_normal();
    std::string default_region;
    if (!apply_toml_file(config_path, args, &default_region, err)) return false;

    if (!default_region.empty()) {
        std::vector<std::filesystem::path> overlays;
        overlays.push_back(config_path.parent_path() / "config" /
                           (default_region + ".toml"));
        if (!args->game_short_name.empty()) {
            overlays.push_back(config_path.parent_path() / "config" /
                               (args->game_short_name + "_" +
                                default_region + ".toml"));
            std::string compact = args->game_short_name;
            compact.erase(std::remove(compact.begin(), compact.end(), '_'),
                          compact.end());
            if (compact != args->game_short_name) {
                overlays.push_back(config_path.parent_path() / "config" /
                                   (compact + "_" + default_region + ".toml"));
            }
        }
        for (const auto& overlay : overlays) {
            if (std::filesystem::exists(overlay)) {
                if (!apply_toml_file(overlay, args, nullptr, err)) return false;
            }
        }
    }
    return true;
}

bool parse_cli(int argc, char** argv, Args* args, std::string* err) {
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        auto need_value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                if (err) *err = std::string("missing value for ") + name;
                return nullptr;
            }
            return argv[++i];
        };

        if (s == "--config") {
            if (!need_value("--config")) return false;
            continue;
        }
        if (s == "--bios") {
            const char* v = need_value("--bios");
            if (!v) return false;
            args->bios = v;
            args->bios_from_cli = true;
            continue;
        }
        if (s == "--rom") {
            const char* v = need_value("--rom");
            if (!v) return false;
            args->rom = v;
            continue;
        }
        if (s == "--bios-sha1") {
            const char* v = need_value("--bios-sha1");
            if (!v) return false;
            args->bios_sha1 = lower_ascii(v);
            continue;
        }
        if (s == "--rom-sha1") {
            const char* v = need_value("--rom-sha1");
            if (!v) return false;
            args->rom_sha1 = lower_ascii(v);
            continue;
        }
        if (s == "--steps") {
            const char* v = need_value("--steps");
            if (!v) return false;
            if (!parse_int(v, &args->steps)) {
                if (err) *err = "invalid --steps value";
                return false;
            }
            args->steps_set = true;
            continue;
        }
        if (s == "--frames") {
            const char* v = need_value("--frames");
            if (!v) return false;
            if (!parse_int(v, &args->frames)) {
                if (err) *err = "invalid --frames value";
                return false;
            }
            args->frames_set = true;
            continue;
        }
        if (s == "--scale") {
            const char* v = need_value("--scale");
            if (!v) return false;
            if (!parse_int(v, &args->scale)) {
                if (err) *err = "invalid --scale value";
                return false;
            }
            continue;
        }
        if (s == "--tcp") {
            const char* v = need_value("--tcp");
            if (!v) return false;
            if (!parse_int(v, &args->tcp_port)) {
                if (err) *err = "invalid --tcp value";
                return false;
            }
            args->quiet = true;
            continue;
        }
        if (s == "--dump-bmp") {
            const char* v = need_value("--dump-bmp");
            if (!v) return false;
            args->dump_bmp = v;
            continue;
        }
        if (s == "--dump-png") {
            const char* v = need_value("--dump-png");
            if (!v) return false;
            args->dump_png = v;
            continue;
        }
        if (s == "--load-state") {
            const char* v = need_value("--load-state");
            if (!v) return false;
            args->load_state = v;
            continue;
        }
        if (s == "--view-width") {
            const char* v = need_value("--view-width");
            if (!v) return false;
            if (!parse_int(v, &args->view_width) || args->view_width < 240) {
                if (err) *err = "invalid --view-width value (expected >= 240)";
                return false;
            }
            continue;
        }
        if (s == "--view-height") {
            const char* v = need_value("--view-height");
            if (!v) return false;
            if (!parse_int(v, &args->view_height) || args->view_height < 160) {
                if (err) *err = "invalid --view-height value (expected >= 160)";
                return false;
            }
            continue;
        }
        if (s == "--resize-view") {
            args->resize_view = true;
            continue;
        }
        if (s == "--widescreen") {
            const char* v = need_value("--widescreen");
            if (!v) return false;
            int extra = 0;
            if (!parse_int(v, &extra) ||
                !legacy_extra_to_view_width(extra, &args->view_width)) {
                if (err) *err = "invalid --widescreen value (expected >= 0)";
                return false;
            }
            continue;
        }
        if (s == "--user-directory") {
            const char* v = need_value("--user-directory"); if (!v) return false;
            args->user_directory = v;
            if (!std::filesystem::path(v).is_absolute()) { if (err) *err = "--user-directory must be absolute"; return false; }
            continue;
        }
        if (s == "--save" || s == "--save-path") {
            const char* v = need_value(s.c_str());
            if (!v) return false;
            args->save_path = v;
            continue;
        }
        if (s == "--screen") {
            const char* v = need_value("--screen");
            if (!v) return false;
            args->screen = v;   // CLI wins over TOML; GBARECOMP_SCREEN env still overrides
            continue;
        }
        if (s == "--fullscreen") {
            args->fullscreen = true;
            continue;
        }
        if (s == "--volume") {
            const char* v = need_value("--volume");
            if (!v) return false;
            if (!parse_int(v, &args->volume) || args->volume < 0 || args->volume > 100) {
                if (err) *err = "invalid --volume value (expected 0..100)";
                return false;
            }
            args->volume_given = true;
            continue;
        }
        if (s == "--linear-filter") {
            const char* v = need_value("--linear-filter");
            if (!v) return false;
            int lf = 0;
            if (!parse_int(v, &lf)) {
                if (err) *err = "invalid --linear-filter value (expected 0 or 1)";
                return false;
            }
            args->linear_filter = lf != 0;
            continue;
        }
        if (s == "--quiet") {
            args->quiet = true;
            continue;
        }
        if (s == "--bios-hle") {
            args->bios_hle = true;
            continue;
        }
        if (s == "--no-bios-hle") {
            args->bios_hle = false;
            continue;
        }
        if (s == "--bios-hle-keep-intro") {
            args->bios_hle_keep_intro = true;
            continue;
        }
        if (s == "--no-bios") {
            args->no_bios = true;
            continue;
        }
        if (s == "--window") {
            args->window = true;
            args->window_set = true;
            args->quiet = true;
            continue;
        }
        if (s == "--no-window") {
            args->window = false;
            args->window_set = true;
            continue;
        }
        if (s == "--help" || s == "-h") {
            continue;
        }
        if (!s.empty() && s[0] != '-') {
            continue;
        }
        if (err) *err = "unknown argument " + s;
        return false;
    }
    return true;
}

// Initialize the C-ABI CPU state (visible to recompiled code) to
// GBA reset: SVC mode, I/F masked, ARM state, PC=0, SP set to
// the post-BIOS stack base (recompiled BIOS will reprogram banked
// SPs to their canonical values).
void reset_recomp_cpu() {
    runtime_trace_reset();
    runtime_ram_code_dirty_reset();
    for (int i = 0; i < 16; ++i) g_cpu.R[i] = 0;
    for (int i = 0; i < ARM_BANK_COUNT; ++i) {
        g_cpu.banked_sp[i] = 0;
        g_cpu.banked_lr[i] = 0;
        g_cpu.banked_spsr[i] = 0;
    }
    for (int i = 0; i < 5; ++i) { g_cpu.r8_12_user[i] = 0; g_cpu.r8_12_fiq[i] = 0; }
    g_cpu.R[13] = 0x03007FE0;
    g_cpu.cpsr = CPSR_I_BIT | CPSR_F_BIT | 0x13u /* SVC */;
    // Seed the banked stack pointers with the canonical GBA post-reset values
    // (GBATEK "GBA Reset"). Hardware, mGBA and the bios_smoke interpreter
    // oracle all leave these values after BIOS reset.
    // If the banks were 0, the first `msr cpsr,#0x1f` of the BIOS reset path
    // (System mode, BIOS 0x90) would bank in SP=0 instead of 0x03007F00. The
    // run would then diverge from the oracle at cycle 16.
    g_cpu.banked_sp[ARM_BANK_SUPERVISOR] = 0x03007FE0;
    g_cpu.banked_sp[ARM_BANK_IRQ]        = 0x03007FA0;
    g_cpu.banked_sp[ARM_BANK_USER]       = 0x03007F00;
}

std::size_t count_nonzero(const uint8_t* p, std::size_t n) {
    std::size_t c = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (p[i] != 0) ++c;
    }
    return c;
}

}  // namespace

// Opt-in view-area expansion master switch + parameters (the runner owns
// enhancement policy). Legacy injectors may continue to read g_ws_extra for a
// symmetric view; new code should use the explicit output/side dimensions.
// The inactive state is the faithful 240x160 view.
extern "C" unsigned g_ws_active = 0;
extern "C" unsigned g_ws_extra  = 0;
extern "C" unsigned g_ws_extra_left  = 0;
extern "C" unsigned g_ws_extra_right = 0;
extern "C" unsigned g_ws_extra_top   = 0;
extern "C" unsigned g_ws_extra_bottom = 0;
extern "C" unsigned g_ws_view_width  = 240;
extern "C" unsigned g_ws_view_height = 160;

namespace {
std::atomic<int> g_requested_exit_code{-1};
std::function<bool(bool extension, const std::vector<std::uint8_t>&,
                   const std::vector<std::uint8_t>&, std::string&)> g_update_save;
std::atomic<bool> g_save_write_failing{false};
bool update_save(bool extension, const std::vector<std::uint8_t>& expected,
                 const std::vector<std::uint8_t>& replacement, std::string& error) {
    if (g_update_save) return g_update_save(extension, expected, replacement, error);
    error = "The game's save file is unavailable.";
    return false;
}
std::atomic<int> g_view_aspect_request{-1};
std::atomic<int> g_view_aspect_current{0};
std::atomic<int> g_view_aspect_choices{0};
}  // namespace
void request_exit(int code) { g_requested_exit_code.store(code); }
void request_view_aspect(int aspect) {
    g_view_aspect_request.store(aspect, std::memory_order_relaxed);
}
int take_view_aspect_request() {
    return g_view_aspect_request.exchange(-1, std::memory_order_relaxed);
}
void publish_view_aspect(int aspect, int choices) {
    g_view_aspect_current.store(aspect, std::memory_order_relaxed);
    g_view_aspect_choices.store(choices, std::memory_order_relaxed);
}
int view_aspect() { return g_view_aspect_current.load(std::memory_order_relaxed); }
int view_aspect_choices() { return g_view_aspect_choices.load(std::memory_order_relaxed); }
bool update_flash_save(const std::vector<std::uint8_t>& expected,
                       const std::vector<std::uint8_t>& replacement,
                       std::string& error) {
    return update_save(false, expected, replacement, error);
}
bool update_extension_save(const std::vector<std::uint8_t>& expected,
                           const std::vector<std::uint8_t>& replacement,
                           std::string& error) {
    return update_save(true, expected, replacement, error);
}
bool save_write_failing() { return g_save_write_failing.load(); }

int run_game(int argc, char** argv, const RunOptions& opts) {
    // Game runners install this before entering run_game(). Clear it on every
    // return path so a later game launched in the same process cannot call a
    // stale game-specific copied-code dispatcher.
    struct RamDispatchHookReset {
        ~RamDispatchHookReset() { g_runtime_ram_dispatch_hook = nullptr; }
    } ram_dispatch_hook_reset;

    // run_game is normally process-terminal, but tests and launchers may invoke
    // it more than once. Game-owned enhancement hooks never leak into a later
    // faithful run in the same process.
    gba::g_rom_read32_override = nullptr;
    gba::g_ws_tilemap_provider = nullptr;
    gba::g_ws_obj_x_provider = nullptr;
    gba::g_ws_obj_y_provider = nullptr;
    gba::g_ws_obj_attr_x_provider = nullptr;
    gba::g_ws_bg_x_provider = nullptr;
    gba::g_ws_bg_sample_provider = nullptr;
    gba::g_ws_ewram_write_observer = nullptr;
    g_runtime_fast_ewram_write_observer = nullptr;
    g_runtime_fast_iwram_write_observer = nullptr;
    for (auto& word : g_runtime_fast_iwram_watch) word = 0u;
    // vram_trace owns these callback slots separately from the runtime hook
    // globals; clear them too before a reused-process faithful run.
    gba::vram_trace::set_dma_descriptor_observer(nullptr);
    gba::vram_trace::set_oam_shadow_write_observer(nullptr);
    gba::vram_trace::set_oam_shadow_write_range_predicate(nullptr);
    gba::g_ws_margin_policy = nullptr;
    gba::g_ws_bg_x_provider_layers = 0xFu;
    gba::g_ws_bg_sample_provider_layers = 0u;
    gba::g_ws_defer_native_rows = 0;
    gba::g_ws_authored_margin_layers = 0;
    gba::g_ws_pillarbox = 0;
    gba::g_ws_pillarbox_left = 0;
    gba::g_ws_pillarbox_right = 0;
    runtime_fn_entry_observers_reset();
    g_runtime_thumb_alu_imm_override = nullptr;
    g_runtime_thumb_literal_override = nullptr;
    g_runtime_conditional_branch_override = nullptr;
    g_runtime_swi_override = nullptr;
    Args args;

    // Seed built-in defaults from the caller (the per-game runner).
    // CLI / TOML can still override these.
    if (opts.builtin_game_name && *opts.builtin_game_name) {
        args.game_short_name = opts.builtin_game_name;
    }
    if (opts.builtin_rom_sha1 && *opts.builtin_rom_sha1) {
        args.rom_sha1 = lower_ascii(opts.builtin_rom_sha1);
    }
    if (opts.builtin_rom_crc32 != 0) {
        args.rom_crc32 = opts.builtin_rom_crc32;
    }

    find_config_arg(argc, argv, &args);

    std::string err;
    // load_config is tolerant of a missing TOML: standalone .exe
    // releases ship without one and rely on the built-in defaults
    // above plus the picker. A malformed TOML still fails hard.
    if (!load_config(&args, &err)) {
        std::error_code ec;
        if (std::filesystem::exists(args.config, ec)) {
            std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
            return 1;
        }
    }
    if (!parse_cli(argc, argv, &args, &err)) {
        std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
        return 1;
    }

    if (opts.no_bios_by_default && !args.bios_from_cli) args.no_bios = true;
    args.no_bios = gbarecomp::env_flag("GBARECOMP_NO_BIOS", args.no_bios);
#if !defined(GBARECOMP_HAVE_BIOS_RECOMP)
    // This build carries no recompiled BIOS, so a BIOS-backed run cannot
    // execute. Say so instead of starting one that would stop at boot.
    if (!args.no_bios) {
        if (args.bios_from_cli ||
            std::getenv("GBARECOMP_NO_BIOS") != nullptr) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] this build contains no BIOS "
                         "code; a BIOS-backed run needs a build configured "
                         "with GBARECOMP_LINK_BIOS=ON\n");
            return 1;
        }
        args.no_bios = true;
    }
#endif

    // Resolve BIOS via the picker chain (argv path -> sidecar cache ->
    // Win32 file dialog). Released binaries don't ship a default path
    // that exists, so the picker is what makes a fresh install work
    // without a CLI argument. CRC32 + SHA-1 mismatch is a soft warning
    // so the user can boot with an uncatalogued region/revision; wrong
    // size is a hard fail (see asset_picker.cpp). Skipped entirely in
    // no-BIOS mode: no BIOS path is asked for, opened or checked.
    if (!args.no_bios) {
        AssetSpec spec;
        spec.display_name   = "GBA BIOS";
        spec.dialog_filter  = "GBA BIOS (*.bin;*.BIN)\0*.bin;*.BIN\0"
                              "All Files (*.*)\0*.*\0";
        spec.dialog_title   = "Select your GBA BIOS dump (gba_bios.bin)";
        spec.cache_filename = "bios.cfg";
        spec.expected_size  = gba::GbaBios::kSize;
        spec.expected_sha1  = args.bios_sha1.empty()
                                ? gba::GbaBios::kExpectedSha1
                                : args.bios_sha1.c_str();
        spec.expected_crc32 = args.bios_crc32;
        auto r = resolve_asset(args.bios, spec, argv[0]);
        if (!r.ok) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] BIOS resolution failed: %s\n",
                         r.error.c_str());
            return 1;
        }
        args.bios = r.path;
    }

    // Resolve ROM the same way. The per-game TOML supplies the
    // expected hash + (optionally) CRC32: both come pre-filled via
    // load_config.
    if (args.rom_sha1.empty()) {
        std::fprintf(stderr,
                     "[gbarecomp:runtime] missing expected ROM SHA-1; "
                     "refusing to launch (per-game TOML must set "
                     "[rom].sha1)\n");
        return 1;
    }
    {
        AssetSpec spec;
        spec.display_name   = args.game_short_name.empty()
                                ? "game ROM" : args.game_short_name.c_str();
        spec.dialog_filter  = "GBA ROM (*.gba;*.GBA)\0*.gba;*.GBA\0"
                              "All Files (*.*)\0*.*\0";
        spec.dialog_title   = "Select the game ROM (.gba)";
        spec.cache_filename = "rom.cfg";
        spec.expected_size  = 0;  // GBA ROMs vary in size; SHA-1 covers it
        spec.expected_sha1  = args.rom_sha1.c_str();
        spec.expected_crc32 = args.rom_crc32;
        auto r = resolve_asset(args.rom, spec, argv[0]);
        if (!r.ok) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] ROM resolution failed: %s\n",
                         r.error.c_str());
            return 1;
        }
        args.rom = r.path;
    }

    if (!args.steps_set && !args.frames_set && args.tcp_port <= 0) {
        // Auto-window when nothing was specified and SDL is built in.
        if (!args.window_set && HostWindow::is_available()) {
            args.window = true;
            args.quiet = true;
        }
        // Headless fallback: one frame is enough to validate the runtime
        // came up. Explicit --window runs stay open-ended (let the user
        // close the window).
        if (!args.window) {
            args.frames = 1;
            args.frames_set = true;
        }
    }
    if (!args.steps_set && (args.window || args.frames >= 0 || args.tcp_port > 0)) {
        args.steps = std::numeric_limits<int>::max() / 2;
    }

    // The picker may warn-and-try so a user can select another file, but the
    // execution gate is strict: never run code from a BIOS whose SHA-1 differs
    // from the configured identity. GbaBios performs the authoritative check.
    gba::GbaBios bios;
    if (!args.no_bios &&
        !bios.load_from_file(args.bios, args.bios_sha1, &err)) {
        std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
        return 1;
    }

    std::vector<uint8_t> rom;
    if (!read_file(args.rom, &rom, &err)) {
        std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
        return 1;
    }
    if (rom.size() < 0xC0 || rom.size() > gba::kRomMaxSize) {
        std::fprintf(stderr,
                     "[gbarecomp:runtime] invalid ROM size: %zu bytes\n",
                     rom.size());
        return 1;
    }
    std::string rom_sha1 = lower_ascii(gba::sha1(rom.data(), rom.size()).hex());
    if (rom_sha1 != lower_ascii(args.rom_sha1)) {
        std::fprintf(stderr,
                     "[gbarecomp:runtime] ROM SHA-1 mismatch: got %s expected %s%s\n",
                     rom_sha1.c_str(), args.rom_sha1.c_str(),
                     any_rom_allowed() ? " (ROM check off in the launcher: going on)" : "");
        if (!any_rom_allowed()) return 1;
    }

    gba::RomHeader header = gba::parse_rom(rom.data(), rom.size());
    if (!header.ok) {
        std::fprintf(stderr, "[gbarecomp:runtime] invalid ROM header: %s\n",
                     header.error.c_str());
        return 1;
    }

    if (!args.quiet) {
        if (args.no_bios)
            std::printf("bios_loaded none (no-BIOS mode)\n");
        else
            std::printf("bios_loaded sha1=%s size=%zu\n",
                        bios.sha1_hex().c_str(), gba::GbaBios::kSize);
        std::printf("rom_loaded sha1=%s size=%zu title=\"%s\" code=%s "
                    "entry=0x%08x save=%s signature=%s\n",
                    rom_sha1.c_str(), rom.size(), header.game_title.c_str(),
                    header.game_code.c_str(), header.entry_target,
                    gba::save_type_name(header.save_type),
                    header.save_signature.c_str());
    }

    gba::GbaBus bus;
    gba::GbaPpu ppu;
    if (!args.no_bios) bus.set_bios(&bios);

    // BIOS backend select: LLE (recompiled BIOS, the default + oracle) vs HLE
    // (SWIs serviced in-runtime, unimplemented ones falling back to LLE).
    // Config default from [bios].hle / --bios-hle; GBARECOMP_BIOS_HLE overrides
    // (0 forces LLE, any other value forces HLE). Installs the runtime_swi hook.
    // The boot-skip decision (below, after reset_recomp_cpu) reads args.bios_hle
    // + args.bios_hle_keep_intro, so resolve the env overrides into args here.
    args.bios_hle = gbarecomp::env_flag("GBARECOMP_BIOS_HLE", args.bios_hle);
    args.bios_hle_keep_intro = gbarecomp::env_flag(
        "GBARECOMP_BIOS_HLE_KEEP_INTRO", args.bios_hle_keep_intro);
    // No-BIOS mode needs the HLE SWIs and has no intro to keep.
    if (args.no_bios) {
        args.bios_hle = true;
        args.bios_hle_keep_intro = false;
    }
    gba::bios_hle_set_mode(args.bios_hle ? gba::BiosHleMode::On
                                         : gba::BiosHleMode::Off);
    if (!args.quiet)
        std::printf("bios_backend=%s\n",
                    gba::bios_hle_mode_name(gba::bios_hle_mode()));

    // Co-simulation "interp" backend select. When GBARECOMP_FORCE_INTERP is set,
    // the main loop interprets every main-thread guest instruction instead of
    // dispatching generated code (device/IRQ/BIOS/clock path unchanged). This is
    // the interp side of the recomp-vs-interp first-divergence oracle; the recomp
    // side is the same binary with the flag unset.
    g_force_interp = 0;
    if (gbarecomp::env_flag("GBARECOMP_FORCE_INTERP")) g_force_interp = 1;
    const bool strict_requested = gbarecomp::env_flag("GBARECOMP_STRICT_STATIC");
    const char* frame_capture_env = std::getenv("GBARECOMP_FRAMEDUMP_DIR");
    const bool explicit_capture = !args.dump_bmp.empty() ||
                                  !args.dump_png.empty();
    const bool fixed_widescreen_allowed =
        (opts.max_view_width > 240 || opts.max_view_height > 160) &&
        !strict_requested && !(frame_capture_env && frame_capture_env[0]) &&
        !explicit_capture;
    if (g_force_interp && strict_requested) {
        std::fprintf(stderr,
                     "force_interp=REJECTED strict static mode requires the "
                     "generated native backend\n");
        return 1;
    }
    if (!args.quiet) {
        std::printf("force_interp=%s\n",
                    g_force_interp ? "ENABLED" : "DISABLED");
        if (g_force_interp)
            std::printf("force-interp: main-thread instructions interpreted "
                        "(recomp backend disabled)\n");
    }

#ifdef GBA_COSIM
    // Start the first-divergence oracle TCP server before the guest runs. The
    // checkpoint hook in runtime_tick parks the guest at cycle-stride boundaries.
    cosim_init();
#endif

    // GBARECOMP_WS_WIP is an explicit development override for exercising the
    // generic expanded renderer in games that have not advertised capability.
    // Production authorization comes only from RunOptions::max_view_width.
    const bool ws_wip_enabled = gbarecomp::env_flag("GBARECOMP_WS_WIP");

    args.resize_view = gbarecomp::env_flag("GBARECOMP_RESIZE_VIEW", args.resize_view);
    const bool resize_view_enabled =
        args.resize_view && opts.resize_driven_view &&
        (opts.max_resize_view_width > 240 ||
         opts.max_resize_view_height > 160) && args.window &&
        !strict_requested &&
        !(frame_capture_env && frame_capture_env[0]) && !explicit_capture;
    if (args.resize_view && !args.quiet) {
        std::fprintf(stderr,
            "[gbarecomp:runtime] resize-driven request: capability=%s "
            "window=%s max=%u enabled=%s\n",
            opts.resize_driven_view ? "yes" : "no",
            args.window ? "yes" : "no",
            static_cast<unsigned>(opts.max_resize_view_width),
            resize_view_enabled ? "yes" : "no");
    }
    if (args.resize_view && !resize_view_enabled && !args.quiet) {
        if (!opts.resize_driven_view ||
            (opts.max_resize_view_width <= 240 &&
             opts.max_resize_view_height <= 160)) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] resize-driven view requested, but this "
                "game has not opted in; rendering faithful/fixed view\n");
        } else if (!args.window) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] resize-driven view requires a host "
                "window; rendering the configured fixed view\n");
        }
    }

    // View-area expansion (opt-in enhancement). The canonical setting is a
    // total logical width/height. GBARECOMP_VIEW_WIDTH/HEIGHT override the
    // matching CLI/[video] values. The old GBARECOMP_WIDESCREEN=N form remains
    // a compatibility alias for 240 + 2*N width. Only opted-in games can
    // expand.
    {
        // Windowed resize-driven sessions may use --view-width/height to choose
        // their initial shape before live resizing takes over. Fullscreen
        // adaptive sessions start native and let the host display select the
        // first expanded width, so a saved fixed aspect cannot influence them.
        int requested_width =
            (resize_view_enabled && args.fullscreen) ? 240 : args.view_width;
        int requested_height =
            (resize_view_enabled && args.fullscreen) ? 160 : args.view_height;
        bool modern_env_valid = false;
        if (const char* e = std::getenv("GBARECOMP_VIEW_WIDTH")) {
            int n = 0;
            if (parse_int(e, &n) && n >= 240) {
                requested_width = n;
                modern_env_valid = true;
            } else if (!args.quiet) {
                std::fprintf(stderr,
                    "[gbarecomp:runtime] ignoring invalid "
                    "GBARECOMP_VIEW_WIDTH='%s' (expected >= 240)\n", e);
            }
        }
        if (!modern_env_valid) {
            if (const char* e = std::getenv("GBARECOMP_WIDESCREEN")) {
                int n = 0;
                int width = 240;
                if (parse_int(e, &n) &&
                    legacy_extra_to_view_width(n, &width)) {
                    requested_width = width;
                }
            }
        }
        if (const char* e = std::getenv("GBARECOMP_VIEW_HEIGHT")) {
            int n = 0;
            if (parse_int(e, &n) && n >= 160) {
                requested_height = n;
            } else if (!args.quiet) {
                std::fprintf(stderr,
                    "[gbarecomp:runtime] ignoring invalid "
                    "GBARECOMP_VIEW_HEIGHT='%s' (expected >= 160)\n", e);
            }
        }
        if (!fixed_widescreen_allowed) {
            requested_width = 240;
            requested_height = 160;
        }
        const ViewGeometry geometry = resolve_view_geometry(
            requested_width, requested_height,
            fixed_widescreen_allowed ? opts.max_view_width : 240,
            fixed_widescreen_allowed ? opts.max_view_height : 160,
            fixed_widescreen_allowed && ws_wip_enabled,
            gba::GbaPpu::kMaxRenderWidth,
            gba::GbaPpu::kMaxRenderHeight);
        if (geometry.width == 240 && geometry.height == 160 &&
            (requested_width != 240 || requested_height != 160) &&
            !ws_wip_enabled && opts.max_view_width <= 240 &&
            opts.max_view_height <= 160 && !args.quiet) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] extended view requested at %dx%d, "
                "but this game has not opted in; rendering faithful 240x160\n",
                requested_width, requested_height);
        } else if ((geometry.width < static_cast<unsigned>(requested_width) ||
                    geometry.height < static_cast<unsigned>(requested_height)) &&
                   !args.quiet) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] requested view %dx%d exceeds this "
                "game's validated maximum; clamping to %ux%u\n",
                requested_width, requested_height,
                geometry.width, geometry.height);
        }
        ppu.set_view_margins(geometry.extra_left, geometry.extra_right,
                             geometry.extra_top, geometry.extra_bottom);
        args.view_width = static_cast<int>(ppu.render_width());
        args.view_height = static_cast<int>(ppu.render_height());
        g_ws_extra_left  = static_cast<unsigned>(ppu.view_extra_left());
        g_ws_extra_right = static_cast<unsigned>(ppu.view_extra_right());
        g_ws_extra_top = static_cast<unsigned>(ppu.view_extra_top());
        g_ws_extra_bottom = static_cast<unsigned>(ppu.view_extra_bottom());
        // Legacy single-margin consumers use the larger side for odd widths so
        // 241x160 cannot appear inactive merely because the left split is 0.
        g_ws_extra = std::max(g_ws_extra_left, g_ws_extra_right);
        g_ws_view_width = ppu.render_width();
        g_ws_view_height = ppu.render_height();
        g_ws_active = ppu.view_expanded() ? 1u : 0u;
        if (ppu.view_expanded() && opts.extended_view_init) {
            opts.extended_view_init(ppu.view_extra_left(),
                                    ppu.view_extra_right(),
                                    ppu.view_extra_top(),
                                    ppu.view_extra_bottom());
        }
        if (ppu.view_expanded() && !args.quiet) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] extended view ON: requested=%dx%d "
                "effective=%ux%u margins=%u/%u; set --view-width 240 for "
                "the faithful view\n",
                requested_width, requested_height,
                ppu.render_width(), ppu.render_height(),
                static_cast<unsigned>(ppu.view_extra_left()),
                static_cast<unsigned>(ppu.view_extra_right()));
        }
    }
    try { if (opts.rom_patch) opts.rom_patch(&rom); }
    catch (const std::exception& error) {
        std::fprintf(stderr,"[gbarecomp:runtime] ROM data patch rejected: %s\n",error.what());
        gbarecomp::overlay_loader_shutdown();
        runtime_shutdown();
        return 1;
    }
    bus.set_rom(rom.data(), rom.size());
    if (header.save_type == gba::SaveType::SRAM) {
        std::size_t sram_bytes = args.save_size ? args.save_size : (32 * 1024);
        bus.save().configure_sram(sram_bytes);

        if (args.save_path.empty()) {
            std::filesystem::path save_path(args.rom);
            save_path.replace_extension(".sav");
            args.save_path = save_path.string();
        }

        std::error_code ec;
        if (!args.save_path.empty() &&
            std::filesystem::exists(args.save_path, ec)) {
            std::vector<uint8_t> save_bytes;
            if (!read_file(args.save_path, &save_bytes, &err)) {
                std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
                return 1;
            }
            if (save_bytes.size() > bus.save().sram_size()) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] save file too large: %s "
                             "(%zu bytes, SRAM is %zu bytes)\n",
                             args.save_path.c_str(), save_bytes.size(),
                             bus.save().sram_size());
                return 1;
            }
            if (!bus.save().load_sram_bytes(save_bytes.data(),
                                            save_bytes.size())) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] failed to load SRAM save %s\n",
                             args.save_path.c_str());
                return 1;
            }
            if (!args.quiet) {
                std::printf("save_loaded path=\"%s\" size=%zu/%zu\n",
                            args.save_path.c_str(), save_bytes.size(),
                            bus.save().sram_size());
            }
        }
    } else if (header.save_type == gba::SaveType::EEPROM) {
        std::size_t eeprom_bytes = args.save_size ? args.save_size : (8 * 1024);
        bus.save().configure_eeprom(eeprom_bytes);

        if (args.save_path.empty()) {
            std::filesystem::path save_path(args.rom);
            save_path.replace_extension(".sav");
            args.save_path = save_path.string();
        }

        std::error_code ec;
        if (!args.save_path.empty() &&
            std::filesystem::exists(args.save_path, ec)) {
            std::vector<uint8_t> save_bytes;
            if (!read_file(args.save_path, &save_bytes, &err)) {
                std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
                return 1;
            }
            if (save_bytes.size() > bus.save().eeprom_size()) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] save file too large: %s "
                             "(%zu bytes, EEPROM is %zu bytes)\n",
                             args.save_path.c_str(), save_bytes.size(),
                             bus.save().eeprom_size());
                return 1;
            }
            if (!bus.save().load_eeprom_bytes(save_bytes.data(),
                                              save_bytes.size())) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] failed to load EEPROM save "
                             "%s\n", args.save_path.c_str());
                return 1;
            }
            if (!args.quiet) {
                std::printf("save_loaded path=\"%s\" size=%zu/%zu\n",
                            args.save_path.c_str(), save_bytes.size(),
                            bus.save().eeprom_size());
            }
        }
    } else if (header.save_type == gba::SaveType::Flash1M ||
               header.save_type == gba::SaveType::Flash512) {
        // FLASH (every pret Gen3 game). Without this, IdentifyFlash fails,
        // gFlashMemoryPresent stays FALSE and AgbMain's
        // `SetMainCallback2(NULL)` gate blanks the screen: the game never
        // boots past the copyright screen.
        std::size_t flash_bytes =
            (header.save_type == gba::SaveType::Flash1M) ? 0x20000u : 0x10000u;
        if (args.save_size) flash_bytes = args.save_size;
        bus.save().configure_flash(flash_bytes);

        if (args.save_path.empty()) {
            std::filesystem::path save_path(args.rom);
            save_path.replace_extension(".sav");
            args.save_path = save_path.string();
        }

        std::error_code ec;
        if (!args.save_path.empty() &&
            std::filesystem::exists(args.save_path, ec)) {
            std::vector<uint8_t> save_bytes;
            if (!read_file(args.save_path, &save_bytes, &err)) {
                std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
                return 1;
            }
            if (save_bytes.size() > bus.save().flash_size()) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] save file too large: %s "
                             "(%zu bytes, flash is %zu bytes)\n",
                             args.save_path.c_str(), save_bytes.size(),
                             bus.save().flash_size());
                return 1;
            }
            if (!bus.save().load_flash_bytes(save_bytes.data(),
                                             save_bytes.size())) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] failed to load flash save "
                             "%s\n", args.save_path.c_str());
                return 1;
            }
            if (!args.quiet) {
                std::printf("save_loaded path=\"%s\" size=%zu/%zu\n",
                            args.save_path.c_str(), save_bytes.size(),
                            bus.save().flash_size());
            }
        }
    }
    // Battery extension (gba_save.h): a companion file beside the .sav.
    if (opts.save_extension_bytes > 0 && !args.save_path.empty()) {
        bus.save().configure_extension(opts.save_extension_bytes);
        const std::string ext_path = gba::save_extension_path(args.save_path);
        std::error_code ext_ec;
        if (std::filesystem::exists(ext_path, ext_ec)) {
            std::vector<uint8_t> ext_bytes;
            if (!read_file(ext_path, &ext_bytes, &err)) {
                std::fprintf(stderr, "[gbarecomp:runtime] %s\n", err.c_str());
                return 1;
            }
            if (ext_bytes.size() > bus.save().extension_size()) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] save extension too large: %s "
                             "(%zu bytes, limit is %zu bytes)\n",
                             ext_path.c_str(), ext_bytes.size(),
                             bus.save().extension_size());
                return 1;
            }
            if (!bus.save().load_extension_bytes(ext_bytes.data(),
                                                 ext_bytes.size())) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] failed to load save "
                             "extension %s\n", ext_path.c_str());
                return 1;
            }
            if (!args.quiet) {
                std::printf("save_extension_loaded path=\"%s\" size=%zu\n",
                            ext_path.c_str(), ext_bytes.size());
            }
        }
    }
    bus.io().set_ppu(&ppu);
    bus.io().set_bus(&bus);

    // A save file is only ever replaced whole (file_replace.h): a crash or
    // failed write keeps the previous save. We flush periodically during
    // play (see the loop), not just once on exit. On failure the save stays
    // dirty, so the next flush tries again.
    auto write_save = [&](const std::string& path, const uint8_t* data,
                          std::size_t size, const char* what) -> bool {
        if (!gba::replace_file(path, data, size, &err)) {
            std::fprintf(stderr, "[gbarecomp:runtime] %s: %s\n", what,
                         err.c_str());
            return false;
        }
        if (!args.quiet) {
            std::printf("%s_flushed path=\"%s\" size=%zu\n", what,
                        path.c_str(), size);
        }
        return true;
    };
    auto flush_save = [&]() -> bool {
        if (args.save_path.empty()) return true;
        bool all_ok = true;
        const bool has_save =
            bus.save().sram_enabled() || bus.save().eeprom_enabled() ||
            bus.save().flash_enabled();
        if (has_save && bus.save().dirty()) {
            const std::vector<uint8_t> save_bytes = bus.save().sram_enabled()
                ? bus.save().sram_bytes()
                : (bus.save().flash_enabled() ? bus.save().flash_bytes()
                                              : bus.save().eeprom_bytes());
            if (write_save(args.save_path, save_bytes.data(), save_bytes.size(), "save"))
                bus.save().clear_dirty();
            else
                all_ok = false;
        }
        // The battery extension goes to its own companion file.
        if (bus.save().extension_dirty()) {
            if (write_save(gba::save_extension_path(args.save_path),
                           bus.save().extension_data(),
                           bus.save().extension_size(), "save_extension"))
                bus.save().clear_extension_dirty();
            else
                all_ok = false;
        }
        // Shown in game until a later flush stores everything (the dirty
        // parts are retried; see the loop).
        g_save_write_failing.store(!all_ok);
        return all_ok;
    };

    g_update_save = [&](bool extension, const auto& expected, const auto& replacement,
                        std::string& error) {
        auto swap = [&](const auto& from, const auto& to) {
            return extension ? bus.save().replace_extension_bytes(from, to)
                             : bus.save().replace_flash_bytes(from, to);
        };
        if (args.save_path.empty() || !swap(expected, replacement)) {
            error = "The save changed or is still being written. Please try again.";
            return false;
        }
        // Keep the complete pre-edit image (the battery file, or the
        // companion holding files 4-9), including every slot. Never reuse
        // an existing backup name.
        const std::string path = extension ? gba::save_extension_path(args.save_path)
                                           : args.save_path;
        std::string backup = path + ".before-update.bak";
        std::error_code backup_ec;
        for (unsigned n = 1; std::filesystem::exists(backup, backup_ec) && !backup_ec; ++n)
            backup = path + ".before-update-" + std::to_string(n) + ".bak";
        if (backup_ec || !gba::replace_file(backup, expected.data(), expected.size(), &error)) {
            swap(replacement, expected);
            error = "The backup could not be written. Nothing was updated.";
            return false;
        }
        if (flush_save()) return true;
        swap(replacement, expected);
        error = "The update could not be written. The previous save is backed up beside the save file.";
        return false;
    };
    struct SaveEditorScope {
        ~SaveEditorScope() { g_update_save = {}; }
    } save_editor_scope;

    set_active_bus(&bus);
    set_active_ppu(&ppu);
    runtime_init(&bus);
    reset_recomp_cpu();
    self_heal_reset();  // fresh coverage tally for this machine bring-up

    // Boot HLE: skip the BIOS intro. On a fresh boot (never when resuming a
    // savestate) with HLE on and no keep-intro opt-out, synthesize the post-boot
    // handoff state and jump to the cart entry instead of running the recompiled
    // boot ROM. LLE (default) always plays the real intro; the recompiled BIOS
    // stays linked for IRQ dispatch (vector 0x18) + SWI fallback either way.
    runtime_set_no_bios(args.no_bios ? 1 : 0);
    const bool boot_skip = args.bios_hle && !args.bios_hle_keep_intro &&
                           args.load_state.empty();
    if (boot_skip) gba::bios_hle_boot_skip(0x08000000u);
    if (boot_skip && args.no_bios) {
        // What the BIOS leaves besides the CPU state: POSTFLG set, and the
        // protected-read value latched at its final `bx` to the cart
        // (GBATEK). SOUNDBIAS already resets to its post-boot 0x200.
        bus_write_u8(0x04000300u, 1u);
        bus.set_bios_open_bus(0xE129F000u);
    }
    if (!args.quiet && args.load_state.empty())
        std::printf("bios_boot=%s\n",
                    args.no_bios ? "none (no-BIOS mode, cart entry)"
                    : boot_skip  ? "HLE (intro skipped)"
                                 : "LLE (real intro)");
    // Stamp the persisted miss/coverage logs with the game's identity so they
    // are never ambiguous about their source (and so per-game default
    // filenames don't clobber each other).
    gbarecomp::self_heal_set_program_identity(
        header.game_title.c_str(), header.game_code.c_str(), rom_sha1.c_str());
    // Stage-2 self-heal: wire the on-the-fly recompiler (gated behind
    // GBARECOMP_SELFHEAL_RECOMPILE; no-op + a clear banner when off). The cache
    // is keyed by the cart SHA-1 so a different ROM gets a fresh DLL set; the
    // BIOS snapshot is the immutable code image for BIOS-region heals.
    gbarecomp::overlay_loader_init("recomp_cache", rom_sha1,
                                   args.no_bios ? nullptr : &bios);

    // A game-specific address observer is safe only for the exact built-in
    // ROM identity those addresses describe. The bounded multiplexer keeps it
    // compatible with coverage and widescreen provenance probes.
    if (opts.function_entry_observer && opts.builtin_rom_sha1 &&
        lower_ascii(opts.builtin_rom_sha1) == rom_sha1) {
        if (!runtime_fn_entry_observer_add(opts.function_entry_observer)) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] function observer table full; "
                "game observer disabled\n");
        }
    }
    if (opts.builtin_rom_sha1 &&
        lower_ascii(opts.builtin_rom_sha1) == rom_sha1) {
        g_runtime_thumb_alu_imm_override = opts.thumb_alu_immediate_override;
        g_runtime_thumb_literal_override = opts.thumb_literal_override;
        g_runtime_conditional_branch_override =
            opts.conditional_branch_override;
        g_runtime_swi_override = opts.swi_override;
    }

    // ── Recompiler exec gate ──────────────────────────────────────
    //
    // The runtime is recompiler-driven (self-healing: self_heal.h).
    // step_once() calls runtime_dispatch(PC) for whatever the recompiled
    // CPU's PC currently is. A codegen gap (runtime_unimplemented_op) aborts
    // loudly; that abort is the gate. A dispatch miss is bridged and
    // reported by runtime_dispatch_miss (see the file header).
    uint64_t taken = 0;
    uint64_t cycles_elapsed = 0;
    uint32_t last_step_cycles = 0;
    uint64_t vblank_count = 0;
    uint64_t vblank_irqs_raised = 0;
    uint64_t irq_entries = 0;
    uint64_t halt_steps = 0;
    uint64_t swi_entries = 0;
    int frames_presented = 0;
    bool host_quit = false;
    // Pause hotkey (config.ini [KeyMap] Pause, default Shift+P): while set,
    // the run loop stops stepping the guest but keeps pumping input and
    // re-presenting the last frame.
    bool host_paused = false;
    bool quit_confirmation_pending = false;

    // Cost-attribution probe (GBARECOMP_COST_PROBE=1), see
    // runtime_bus_bridge.cpp. Times the runtime_dispatch call itself, which
    // includes everything invoked transitively from generated code (PPU
    // scanline composition, audio/timer/DMA ticks, bus slow path, IRQ
    // delivery) - the "guest_us" total this probe's other buckets subtract
    // from. Diagnostic-only. Declared ahead of pump_idle, which uses it.
    static const bool cost_probe_on = gbarecomp::env_flag("GBARECOMP_COST_PROBE");

    // Bounded per-presented-frame attribution for the same top-level
    // runtime_dispatch spans already timed by Cost Probe. This is deliberately
    // local to the runner: no generated code or shared ABI sees it, and no
    // guest bytes are inspected or retained.
    struct DispatchFrameAttribution {
        std::uint32_t count = 0;
        std::uint64_t total_ns = 0;
        std::uint64_t max_ns = 0;
        std::uint32_t max_start_pc = 0;
        std::uint32_t max_end_pc = 0;
        std::uint8_t max_start_mode = 0;
        std::uint8_t max_end_mode = 0;

        void reset() { *this = {}; }

        void record(std::uint32_t start_pc, std::uint8_t start_mode,
                    std::uint32_t end_pc, std::uint8_t end_mode,
                    std::uint64_t elapsed_ns) {
            if (count != UINT32_MAX) ++count;
            if (UINT64_MAX - total_ns < elapsed_ns) total_ns = UINT64_MAX;
            else total_ns += elapsed_ns;
            if (elapsed_ns > max_ns) {
                max_ns = elapsed_ns;
                max_start_pc = start_pc;
                max_start_mode = start_mode;
                max_end_pc = end_pc;
                max_end_mode = end_mode;
            }
        }
    } dispatch_frame_attribution;

    auto pump_idle = [&](uint32_t max_cycles) -> uint32_t {
        const auto _pi_t0 = cost_probe_on
            ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        uint32_t chunk = ppu.cycles_until_next_event();
        uint32_t until_timer = bus.io().cycles_until_next_timer_event();
        uint32_t until_sample = bus.audio().cycles_until_next_sample();
        if (until_timer < chunk) chunk = until_timer;
        if (until_sample < chunk) chunk = until_sample;
        if (chunk == 0 || chunk == 0xFFFFFFFFu) chunk = 1;
        if (chunk > max_cycles) chunk = max_cycles;
        // Real elapsed hardware time (CPU is halted, nothing executing);
        // use the unscaled door so GBARECOMP_CPU_OVERCLOCK never desyncs
        // PPU/audio/timer cadence during HALT. See runtime_bus_bridge.cpp.
        runtime_tick_realtime(chunk);
        cycles_elapsed += chunk;
        last_step_cycles += chunk;
        if (cost_probe_on) {
            g_cost_pump_idle_ns += static_cast<unsigned long long>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - _pi_t0).count());
            ++g_cost_pump_idle_calls;
        }
        return chunk;
    };

    auto sync_frame_counter = [&]() {
        vblank_count = ppu.frame_count();
    };

    // Per-game default filenames (overridable by env) so concurrent / serial
    // runs of different games don't clobber each other's miss logs: the cause
    // of "which game is this frag from?" ambiguity. Tag = sanitized 4-char game
    // code (e.g. BPEE), falling back to "unknown".
    auto game_tag = [&]() {
        std::string t;
        for (char c : header.game_code)
            if (std::isalnum(static_cast<unsigned char>(c))) t += c;
        return t.empty() ? std::string("unknown") : t;
    };
    // Emitted once at shutdown, on every exit path:
    //   - the self-heal coverage banner and the reviewed TOML proposal, and
    //   - when GBARECOMP_FP_SAVE names a path, a dump of the always-on
    //     per-instruction fingerprint ring.
    // The fingerprint ring records from machine reset, with no arm-then-run
    // gap. Writing it out is therefore a pure query of recorded history: two
    // builds run identically produce files that match bit for bit.
    // (Arm with GBARECOMP_INSN_TRACE=1.)
    auto emit_exit_diagnostics = [&]() {
        const std::string tag = game_tag();
        const std::string default_frag = "recomp_master_misses_" + tag + ".toml.frag";
        const std::string default_cov  = "recomp_coverage_" + tag + ".json";
        const char* frag = std::getenv("GBARECOMP_MISS_FRAG");
        gbarecomp::self_heal_write_report(
            frag ? frag : default_frag.c_str());
        // Machine-readable coverage summary for the build loop / CI (written
        // every exit, FULLY_STATIC included). Override path with env.
        const char* cov = std::getenv("GBARECOMP_COVERAGE_JSON");
        gbarecomp::self_heal_write_coverage_json(
            cov ? cov : default_cov.c_str());
        if (const char* fp = std::getenv("GBARECOMP_FP_SAVE")) {
            uint32_t n = runtime_fp_save_file(fp);
            std::printf("fp_ring_saved path=\"%s\" records=%u\n", fp, n);
        }
        if (const char* bpc = std::getenv("GBARECOMP_BIOS_PC_LOG")) {
            uint32_t n = runtime_bios_pc_log_save_file(bpc);
            std::printf("bios_pc_log_saved path=\"%s\" entries=%u samples=%llu\n",
                        bpc, n, runtime_bios_pc_log_sample_count());
        }
        if (const char* brl = std::getenv("GBARECOMP_BIOS_READ_LOG")) {
            uint32_t n = gba::bios_read_log_save_file(brl);
            std::printf("bios_read_log_saved path=\"%s\" rows=%u\n", brl, n);
        }
        if (const char* il = std::getenv("GBARECOMP_IRQ_LOG")) {
            uint32_t n = runtime_irq_log_save_file(il);
            std::printf("irq_log_saved path=\"%s\" records=%u\n", il, n);
        }
        if (const char* sl = std::getenv("GBARECOMP_SWI_LOG")) {
            uint32_t n = runtime_swi_log_save_file(sl);
            std::printf("swi_log_saved path=\"%s\" records=%u\n", sl, n);
        }
        if (const char* fc = std::getenv("GBARECOMP_FUNC_COVERAGE")) {
            uint32_t n = runtime_coverage_save_file(fc);
            std::printf("func_coverage_saved path=\"%s\" functions=%u\n", fc, n);
        }
        if (const char* iw = std::getenv("GBARECOMP_IWRAM_DUMP")) {
            std::ofstream dump(iw, std::ios::binary | std::ios::trunc);
            dump.write(reinterpret_cast<const char*>(bus.iwram_ptr()),
                       32 * 1024);
            if (dump) {
                std::printf("iwram_dump_saved path=\"%s\" bytes=32768\n", iw);
            } else {
                std::fprintf(stderr,
                    "[gbarecomp:runtime] could not write IWRAM dump \"%s\"\n",
                    iw);
            }
        }
    };

    auto step_once = [&]() -> bool {
        last_step_cycles = 0;
        // Game-thread-only: fold any worker-finished native overlays into the
        // dispatch table so the next runtime_dispatch can use them. Cheap when
        // idle (a single atomic load); see overlay_loader.cpp.
        gbarecomp::overlay_drain_ready();
        if (bus.io().halted()) {
            ++halt_steps;
            const auto _halt_t0 = cost_probe_on
                ? std::chrono::steady_clock::now()
                : std::chrono::steady_clock::time_point{};
            gbarecomp::HostProfPhaseScope _hp_halt(gbarecomp::kHpHaltPump);
            uint64_t _halt_iters = 0;
            uint32_t idle_budget = gba::GbaPpu::kCyclesPerFrame;
            while (bus.io().halted() && idle_budget != 0) {
                uint32_t chunk = pump_idle(idle_budget);
                idle_budget -= chunk;
                ++_halt_iters;
            }
            if (cost_probe_on) {
                g_cost_halt_ns += static_cast<unsigned long long>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - _halt_t0).count());
                g_cost_halt_calls += 1;
                g_cost_halt_iters += _halt_iters;
            }
            ++taken;
            sync_frame_counter();
            return true;
        }

        // Co-simulation "interp" backend: interpret one guest instruction rather
        // than dispatching generated code. Reuses runtime_tick/runtime_swi so the
        // device/IRQ/BIOS/clock path is identical to the recomp backend; only
        // main-thread instruction execution differs.
        if (g_force_interp) {
            runtime_force_interp_step();
        } else if (cost_probe_on) {
            const std::uint32_t dispatch_start_pc = g_cpu.R[15] & ~1u;
            const std::uint8_t dispatch_start_mode =
                (g_cpu.cpsr & CPSR_T_BIT) != 0 ? 1u : 0u;
            const auto _t0 = std::chrono::steady_clock::now();
            runtime_dispatch(g_cpu.R[15]);
            runtime_flush_deferred();
            runtime_yield_restore_pc();
            const std::uint64_t dispatch_elapsed_ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - _t0).count());
            g_cost_dispatch_ns += dispatch_elapsed_ns;
            ++g_cost_dispatch_calls;
            dispatch_frame_attribution.record(
                dispatch_start_pc, dispatch_start_mode,
                g_cpu.R[15] & ~1u,
                (g_cpu.cpsr & CPSR_T_BIT) != 0 ? 1u : 0u,
                dispatch_elapsed_ns);
        } else {
            runtime_dispatch(g_cpu.R[15]);
            runtime_flush_deferred();
            runtime_yield_restore_pc();
        }
        // A top-level generated body may return here for host scheduling
        // without taking the guest return path. Let transient-RAM bookkeeping
        // retire only that outer-boundary state; nested calls still unwind via
        // runtime_call_should_return/runtime_call_cancel_return.
        if (g_runtime_guest_step_boundary_hook)
            g_runtime_guest_step_boundary_hook();
        if (g_runtime_ram_image_boundary_probe)
            g_runtime_ram_image_boundary_probe(
                1u, g_cpu.R[15] & ~1u, runtime_call_stack_depth());
        ++taken;
        sync_frame_counter();
        return true;
    };
    // Advance until the PPU reaches the next VBlank start (scanline
    // 159->160), NOT the scanline wrap (227->0).
    //
    // The interpreter oracle (tools/bios_smoke step_one_frame) and mGBA
    // (runFrame) both return at VBlank start. Stopping on ppu.frame_count()
    // instead (it increments at the wrap) parked the recomp about 68
    // scanlines, one frame of game logic, later than the oracles. Memory
    // diffed at the same step index then showed a spurious "recomp is a frame
    // ahead".
    //
    // g_runtime_vblank_starts counts VBlank-start events. Stopping on its
    // increment puts the recomp at the same PPU phase as both oracles. See
    // runtime_bus_bridge.cpp.
    auto step_frame = [&]() -> bool {
        uint64_t start_vbl = g_runtime_vblank_starts;
        constexpr uint64_t kMaxDispatchesPerFrame = 2'000'000ull;
        for (uint64_t i = 0; i < kMaxDispatchesPerFrame; ++i) {
            if (!step_once()) return false;
            if (g_runtime_vblank_starts != start_vbl) return true;
        }
        return false;
    };

    // ── Save-state hooks ───────────────────────────────────────────
    // Only ever invoked at a clean dispatch boundary: TCP commands run
    // between step calls, and the host-window hotkey is sampled at the
    // top of a loop iteration (never mid-runtime_dispatch). See
    // src/debug/snapshot.h for why that boundary is the only safe one.
    auto make_snapshot_ctx = [&]() {
        debug::SnapshotContext sc;
        sc.bus            = &bus;
        sc.ppu            = &ppu;
        sc.rom_sha1       = rom_sha1.c_str();
        sc.taken          = &taken;
        sc.cycles_elapsed = &cycles_elapsed;
        sc.vblank_count   = &vblank_count;
        return sc;
    };
    auto do_savestate_save = [&](const std::string& path,
                                 std::string& e) -> bool {
        return debug::save_state(path.c_str(), make_snapshot_ctx(), &e);
    };
    const char* report_history_env = std::getenv("GSR_REPORT_HISTORY");
    const bool detailed_reports = args.window && report_history_env &&
                                  std::strcmp(report_history_env, "1") == 0 &&
                                  !std::getenv("GBARECOMP_INPUT_REPLAY");
    struct PartyStatsScope {
        explicit PartyStatsScope(bool enabled) { report_party_stats_reset(enabled); }
        ~PartyStatsScope() { report_party_stats_reset(false); }
    } party_stats_scope(detailed_reports);

    struct ReportCheckpoint {
        std::vector<uint8_t> state;
        uint64_t dispatch;
        uint64_t frame;
        unsigned long long vblank;
        uint64_t cycle;
        HostWindow::AudioBridgeStats audio;
    };
    struct ReportInput {
        uint64_t dispatch;
        uint64_t cycle;
        uint64_t frame;
        uint16_t keys;
        uint16_t host_keys;
        uint16_t host_pressed;
        unsigned cheats;
    };
    std::deque<ReportCheckpoint> report_checkpoints;
    std::deque<ReportInput> report_inputs;
    uint16_t report_host_keys = 0x03FFu;
    uint64_t report_last_sample_frame = 0;

    auto record_report_input = [&](bool checkpoint_start, uint16_t host_pressed) {
        if (report_checkpoints.empty()) return;
        const auto keys = static_cast<uint16_t>(bus.io().read16(gba::IoReg::KEYINPUT) & 0x03FFu);
        const unsigned cheats = unsigned(runtime_get_infinite_hp()) |
                               (unsigned(runtime_get_infinite_pp()) << 1);
        if (checkpoint_start || host_pressed || report_inputs.back().keys != keys ||
            report_inputs.back().host_keys != report_host_keys ||
            report_inputs.back().cheats != cheats) {
            ReportInput row{taken, g_runtime_cycles, ppu.frame_count(),
                            keys, report_host_keys, host_pressed, cheats};
            if (!checkpoint_start && report_inputs.back().dispatch == taken &&
                report_inputs.back().cycle == row.cycle) {
                row.host_pressed |= report_inputs.back().host_pressed;
                report_inputs.back() = row;
            } else {
                report_inputs.push_back(row);
            }
        }
    };

    auto maintain_report_checkpoints = [&](const HostWindow& win) {
        const auto frame = ppu.frame_count();
        if (report_checkpoints.empty() || frame != report_last_sample_frame) {
            report_party_stats_sample();
            report_last_sample_frame = frame;
        }
        if (!report_checkpoints.empty() &&
            frame - report_checkpoints.back().frame < FrameHistory::kFrames) return;
        if (report_checkpoints.size() == 2) report_checkpoints.pop_front();
        report_checkpoints.push_back({debug::capture_state(make_snapshot_ctx()), taken,
                                      frame, g_runtime_vblank_starts, g_runtime_cycles,
                                      win.audio_bridge_stats()});
        while (!report_inputs.empty() &&
               report_inputs.front().dispatch < report_checkpoints.front().dispatch)
            report_inputs.pop_front();
        record_report_input(true, 0);
    };

    auto write_report_history = [&](const std::string& folder, const HostWindow& win) {
        if (report_checkpoints.empty() || report_inputs.empty()) return;
        const auto& checkpoint = report_checkpoints.front();
        const std::filesystem::path directory(folder);
        const auto state_path = directory / "report_before.state";
        const auto inputs_path = directory / "report_inputs.csv";
        const auto stats_path = directory / "report_party_stats.csv";
        std::ostringstream input;
        input << "# gbarecomp-cycle-keyinput-v2\n"
              << "# state=report_before.state\n"
              << "# start_dispatch=" << checkpoint.dispatch << "\n"
              << "# end_dispatch=" << taken << "\n";
        const auto write_audio = [&](const char* point, const HostWindow::AudioBridgeStats& audio) {
            if (!audio.available) return;
            input << "# audio_" << point << " resets=" << audio.resets
                  << " underrun_events=" << audio.underruns
                  << " overflow_source_frames=" << audio.overflow_frames
                  << " concealment_output_frames=" << audio.concealed_frames << '\n';
        };
        write_audio("checkpoint", checkpoint.audio);
        write_audio("capture", win.audio_bridge_stats());
        input << "# cycle,keyinput_active_low,cheats,dispatch,frame,host_keys_active_low,host_pressed_mask\n";
        for (const auto& row : report_inputs) {
            input << row.cycle - checkpoint.cycle << ",0x" << std::hex << row.keys << std::dec
                  << ',' << row.cheats << ',' << row.dispatch << ',' << row.frame << ",0x" << std::hex
                  << row.host_keys << ",0x" << row.host_pressed << std::dec << '\n';
        }
        const auto input_bytes = input.str();
        std::string error;
        if (!gba::replace_file(state_path, checkpoint.state.data(), checkpoint.state.size(), &error) ||
            !gba::replace_file(inputs_path,
                               reinterpret_cast<const uint8_t*>(input_bytes.data()),
                               input_bytes.size(), &error)) {
            std::error_code ec;
            std::filesystem::remove(state_path, ec);
            std::fprintf(stderr, "[F12] could not write report replay: %s\n", error.c_str());
        }
        report_party_stats_sample();
        bool stats_written = false;
        if (std::FILE* stats = std::fopen(stats_path.string().c_str(), "wb")) {
            stats_written = report_party_stats_write(stats, checkpoint.vblank);
            stats_written = std::fclose(stats) == 0 && stats_written;
        }
        if (!stats_written) {
            std::error_code ec;
            std::filesystem::remove(stats_path, ec);
            std::fprintf(stderr, "[F12] could not write report party stats\n");
        }
    };

    // A present-in-place capture can run inside guest code or an IRQ.
    // Only the outer run loop can turn its request into a loadable state.
    auto finish_report_savestates = [&](const HostWindow& win) {
        for (const auto& request : take_report_savestate_requests()) {
            const auto frame = runtime_current_frame();
            std::string error;
            bool saved = false;
            if (request.state_epoch == g_runtime_state_epoch) {
                saved = do_savestate_save(request.folder + "/report.state", error);
                if (detailed_reports) write_report_history(request.folder, win);
            } else {
                error = "another savestate was loaded before the dispatch boundary";
            }
            const std::string info_path = request.folder + "/report_state.txt";
            bool info_written = false;
            if (std::FILE* info = std::fopen(info_path.c_str(), "wb")) {
                const int written = saved
                    ? std::fprintf(info, "status=saved\nfile=report.state\nguest_frame=%llu\n", frame)
                    : std::fprintf(info, "status=failed\nreason=%s\n", error.c_str());
                info_written = std::fclose(info) == 0 && written >= 0;
            }
            if (!saved)
                std::fprintf(stderr, "[F12] savestate failed for %s: %s\n",
                             request.folder.c_str(), error.c_str());
            if (!info_written)
                std::fprintf(stderr, "[F12] could not write %s\n", info_path.c_str());
        }
    };
    auto do_savestate_load = [&](const std::string& path,
                                 std::string& e) -> bool {
        if (!debug::load_state(path.c_str(), make_snapshot_ctx(), &e)) {
            return false;
        }
        sync_frame_counter();  // realign vblank_count with restored PPU
        // Re-origin the fingerprint cycle clock + ring at the load point so the
        // recomp and interp oracle share a cycle origin for diff_cycle_trace.py.
        // (The snapshot's absolute cycle count is irrelevant; we diff relative to
        // the load. The interp re-origins its own cycles_elapsed identically.)
        g_runtime_cycles = 0;
        runtime_fp_reset();
        ++g_runtime_state_epoch;
        if (detailed_reports) {
            report_checkpoints.clear();
            report_inputs.clear();
            report_host_keys = 0x03FFu;
            report_party_stats_reset(true);
        }
        // Re-arm the diagnostic pool-LDM provenance window before any resumed
        // guest execution. This resets host-side evidence only; the restored
        // guest RAM is neither scrubbed nor rewritten.
        runtime_pool_ldm_probe_restore_boundary();
        dispatch_frame_attribution.reset();
        // The load just moved runtime_current_frame() discontinuously (the
        // snapshot's own recorded frame count, not a delta from whatever this
        // process had ticked so far). Anything treating frame numbers as a
        // continuous elapsed-time axis within an open span (e.g. the function
        // tracer's capture windows) must resynchronize now, before any more
        // frames are observed. See set_savestate_load_hook's comment.
        notify_savestate_loaded();
        return true;
    };

    // ── Differential-oracle WRAM trace (gbaref/snesref/mdref method) ──
    // GBARECOMP_WRAM_TRACE=path writes one JSONL record per changed work-RAM
    // byte per frame, in the same shape gbaref (the libretro GBA reference)
    // writes. oracle/ref_diff.py can then compare the recompiled run against
    // a known-good core. It needs no savestate alignment and no scripted
    // boot, because it compares by value and order, not by frame number.
    //
    // This block is defined before the TCP block so it fires in every drive
    // mode (TCP, each step, windowed play and headless) with full region
    // parity.
    //
    // Why gbaref and not the interpreter: the interpreter (bios_smoke) shares
    // the src/gba/* device models with this runtime, so it cannot settle
    // device or bus bugs. gbaref can.
    //
    // Limit the range with GBARECOMP_WRAM_TRACE_LO/_HI (GBA absolute
    // addresses).
    std::FILE* wram_trace_log = nullptr;
    uint32_t wram_trace_lo = 0x00000000u, wram_trace_hi = 0xFFFFFFFFu;
    bool wram_trace_primed = false;
    uint64_t wram_trace_frame = 0;
    uint64_t wram_last_traced = ppu.frame_count();
    // Full-parity region set: every WRITABLE GBA region mGBA exposes via its
    // libretro memory map, so gbaref and this trace cover the same address space
    // (BIOS/ROM are const: skipped). base, host ptr, length, prev-frame shadow.
    struct TraceRegion { uint32_t base; const uint8_t* ptr; std::size_t len;
                         std::vector<uint8_t> prev; };
    std::vector<TraceRegion> wram_regions;
    if (const char* wp = std::getenv("GBARECOMP_WRAM_TRACE")) {
        wram_trace_log = std::fopen(wp[0] ? wp : "gbarecomp_trace.jsonl", "w");
        if (const char* lo = std::getenv("GBARECOMP_WRAM_TRACE_LO"))
            wram_trace_lo = static_cast<uint32_t>(std::strtoul(lo, nullptr, 0));
        if (const char* hi = std::getenv("GBARECOMP_WRAM_TRACE_HI"))
            wram_trace_hi = static_cast<uint32_t>(std::strtoul(hi, nullptr, 0));
        auto reg = [&](uint32_t base, const uint8_t* ptr, std::size_t len) {
            // Only materialize regions overlapping [lo,hi] to keep traces small.
            if (base > wram_trace_hi || base + len <= wram_trace_lo) return;
            wram_regions.push_back({base, ptr, len, std::vector<uint8_t>(len, 0)});
        };
        reg(0x02000000u, bus.ewram_ptr(),   256 * 1024);
        reg(0x03000000u, bus.iwram_ptr(),    32 * 1024);
        reg(0x04000000u, bus.io().raw(),     gba::GbaIo::kIoSize);
        reg(0x05000000u, bus.pal_ptr(),       1 * 1024);
        reg(0x06000000u, bus.vram_ptr(),     96 * 1024);
        reg(0x07000000u, bus.oam_ptr(),       1 * 1024);
    }
    auto wram_trace_tick = [&]() {
        if (!wram_trace_log) return;
        for (auto& rg : wram_regions) {
            for (std::size_t i = 0; i < rg.len; ++i) {
                uint8_t v = rg.ptr[i];
                if (v != rg.prev[i]) {
                    uint32_t a = rg.base + static_cast<uint32_t>(i);
                    if (wram_trace_primed && a >= wram_trace_lo && a <= wram_trace_hi)
                        std::fprintf(wram_trace_log,
                            "{\"f\":%llu,\"adr\":\"0x%08x\",\"old\":\"0x%02x\","
                            "\"val\":\"0x%02x\"}\n",
                            static_cast<unsigned long long>(wram_trace_frame),
                            a, rg.prev[i], v);
                    rg.prev[i] = v;
                }
            }
        }
        wram_trace_primed = true;
        ++wram_trace_frame;
        // Flush every frame: when the bug HANGS, no further frame presents, so
        // the process is killed: the last pre-hang frame must already be on disk.
        std::fflush(wram_trace_log);
    };

    if (args.tcp_port > 0) {
        // ── Free-run threading model ───────────────────────────────────────
        // The game core runs on a dedicated thread. The TCP server runs on
        // this (main) thread.
        //   - A synchronous `step` (oracle lockstep) signals the game thread
        //     and waits, so existing diff and lockstep scripts behave as they
        //     always did.
        //   - `continue` lets the game free-run. That frees the server thread
        //     to answer observation commands (registers, read_*, symbol,
        //     misses) even while the game thread is wedged in a busy-spin
        //     freeze. A hung core therefore stays fully inspectable. Without
        //     this, a step that never returns would take the whole debugger
        //     down with it.
        //
        // Observation reads g_cpu and the bus without locking. Aligned 32-bit
        // reads do not tear on x86, and the GBARECOMP_SAMPLE sampler already
        // relies on this.
        //
        // Mutating ops (savestate/load) need the game parked at a frame
        // boundary, the only place the host call-return stack is consistent.
        // park_and_wait below enforces this.
        enum RunState { RS_PAUSED = 0, RS_RUNNING = 1, RS_STEP = 2, RS_QUIT = 3 };
        std::mutex              ctl_m;
        std::condition_variable ctl_cv;
        int  ctl_state     = RS_PAUSED;
        bool ctl_parked    = true;
        bool ctl_step_done = false;
        bool ctl_step_ok   = true;

        std::thread game_thread([&]() {
            for (;;) {
                int st;
                {
                    std::unique_lock<std::mutex> lk(ctl_m);
                    ctl_parked = (ctl_state == RS_PAUSED);
                    if (ctl_parked) ctl_cv.notify_all();
                    ctl_cv.wait_for(lk, std::chrono::milliseconds(4),
                                    [&] { return ctl_state != RS_PAUSED; });
                    st = ctl_state;
                }
                if (st == RS_QUIT) break;
                if (st == RS_PAUSED) continue;
                // RS_RUNNING / RS_STEP: run one frame. May wedge inside a freeze
                // (step_frame never returns); the server thread stays live for
                // observation regardless. set_keyinput writes bus.io directly and
                // persists, so input set before `continue` holds across frames.
                bool ok = step_frame();
                if (ok) wram_trace_tick();
                std::lock_guard<std::mutex> lk(ctl_m);
                if (st == RS_STEP) {
                    ctl_step_ok   = ok;
                    ctl_step_done = true;
                    ctl_state     = RS_PAUSED;
                    ctl_cv.notify_all();
                } else if (!ok) {           // RUNNING hit an abnormal stop → park
                    ctl_state = RS_PAUSED;
                    ctl_cv.notify_all();
                }
            }
        });

        // Park the game at a frame boundary (best-effort, timeout). Returns true
        // if parked; false if the core is wedged/running past the timeout (then a
        // mutating op must refuse: you cannot snapshot a mid-dispatch hung core).
        auto park_and_wait = [&](int timeout_ms) -> bool {
            std::unique_lock<std::mutex> lk(ctl_m);
            if (ctl_state == RS_RUNNING) ctl_state = RS_PAUSED;
            ctl_cv.notify_all();
            return ctl_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                                   [&] { return ctl_parked; });
        };

        debug::TcpDebugServer server;
        debug::TcpDebugServer::Context ctx;
        // ctx.cpu is the armv4t interpreter CPU type; the recomp
        // runtime exposes g_cpu through recomp_cpu instead.
        ctx.cpu = nullptr;
        ctx.recomp_cpu = &g_cpu;
        ctx.runtime_trace_copy = runtime_trace_copy_recent;
        ctx.bus = &bus;
        ctx.ppu = &ppu;
        // Synchronous step: drive ONE frame on the game thread and wait for it.
        // Same observable semantics as the old in-line step (the WRAM trace fires
        // on the game thread inside step). Oracle lockstep scripts are unaffected.
        ctx.step = [&]() -> bool {
            std::unique_lock<std::mutex> lk(ctl_m);
            ctl_step_done = false;
            ctl_state     = RS_STEP;
            ctl_cv.notify_all();
            ctl_cv.wait(lk, [&] { return ctl_step_done; });
            return ctl_step_ok;
        };
        ctx.step_inst = step_once;
        ctx.savestate_save = [&](const std::string& p, std::string& e) -> bool {
            if (!park_and_wait(2000)) {
                e = "core not parked (running/wedged) — pause first";
                return false;
            }
            return do_savestate_save(p, e);
        };
        ctx.savestate_load = [&](const std::string& p, std::string& e) -> bool {
            if (!park_and_wait(2000)) {
                e = "core not parked (running/wedged) — pause first";
                return false;
            }
            return do_savestate_load(p, e);
        };
        ctx.fp_save = [](const std::string& p) {
            return runtime_fp_save_file(p.c_str());
        };
        ctx.misses_query = []() {
            return gbarecomp::self_heal_misses_json();
        };
        ctx.resume = [&]() {
            std::lock_guard<std::mutex> lk(ctl_m);
            ctl_state = RS_RUNNING;
            ctl_cv.notify_all();
        };
        ctx.pause = [&]() { park_and_wait(2000); };
        ctx.run_status = [&]() -> std::string {
            int st; bool pk;
            { std::lock_guard<std::mutex> lk(ctl_m); st = ctl_state; pk = ctl_parked; }
            const char* name = st == RS_RUNNING ? "running"
                             : st == RS_STEP    ? "stepping"
                             : st == RS_QUIT    ? "quit" : "paused";
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                "{\"ok\":true,\"run\":\"%s\",\"parked\":%s,\"pc\":\"0x%08X\","
                "\"cpsr\":\"0x%08X\",\"frame\":%llu,\"vblank_starts\":%llu}",
                name, pk ? "true" : "false",
                static_cast<unsigned>(g_cpu.R[15]),
                static_cast<unsigned>(g_cpu.cpsr),
                static_cast<unsigned long long>(ppu.frame_count()),
                static_cast<unsigned long long>(g_runtime_vblank_starts));
            return std::string(buf);
        };
        // The recomp vectors IRQs in runtime_irq (runtime_arm.cpp), called from
        // runtime_tick, NOT in this run loop, so the local irq_entries never
        // increments. Surface the authoritative global counter from the actual
        // delivery site instead.
        (void)irq_entries;
        ctx.irq_entries = reinterpret_cast<uint64_t*>(&g_runtime_irq_entries);
        ctx.swi_entries = &swi_entries;
        ctx.halt_steps = &halt_steps;
        ctx.vblank_irqs_raised = &vblank_irqs_raised;
        ctx.steps = &taken;
        // Use g_runtime_cycles for instruction traces and interpreter diffs.
        // The local `cycles_elapsed` only advances in pump_idle and is still used
        // by savestates.
        ctx.cycles_elapsed = reinterpret_cast<uint64_t*>(&g_runtime_cycles);
        ctx.last_step_cycles = &last_step_cycles;
        ctx.sync_frames = &vblank_count;
        bool ok = server.run(args.tcp_port, ctx);
        // Server returned (client sent `quit`). Stop the game thread. If it is
        // wedged in a freeze it will not observe RS_QUIT until the frame returns
        // (it never will), but a clean quit is always issued while parked, so
        // join() returns; a wedged session is ended with taskkill instead.
        {
            std::lock_guard<std::mutex> lk(ctl_m);
            ctl_state = RS_QUIT;
            ctl_cv.notify_all();
        }
        if (game_thread.joinable()) game_thread.join();
        bool save_ok = flush_save();
        gbarecomp::overlay_loader_shutdown();  // join worker + drain before banner
        emit_exit_diagnostics();
        runtime_shutdown();
        return (ok && save_ok) ? 0 : 1;
    }

    HostWindow win;
    std::vector<uint8_t> live_fb;
    std::vector<uint8_t> paused_fb;  // paused_overlay's copy
    // Frame dump: per-present dump of the exact composed bytes handed to
    // SDL (`live_fb`). Gated by GBARECOMP_FRAMEDUMP_DIR; START = first guest
    // frame to capture, COUNT = how many; quits after COUNT are written. This
    // is the authoritative delivered-content record (any content-level split
    // shows here; a scanout-only tear would not).
    const char* framedump_dir = frame_capture_env;
    const bool frame_interpolation_allowed =
        opts.frame_interpolation_available && !strict_requested &&
        !(framedump_dir && framedump_dir[0]);
    const bool enhanced_timing_allowed = enhanced_timing_is_available(
        opts.enhanced_timing_available, strict_requested,
        framedump_dir && framedump_dir[0]);
    FrameInterpolation frame_interpolation;
    bool frame_interpolation_requested = false;
    bool enhanced_timing_requested = false;
    bool enhanced_timing_env_present = false;
    bool enhanced_timing_env_requested = false;
    bool fast_forward_active = false;
    bool turbo_uncapped_active = false;
    float turbo_multiplier_active = 4.0f;
    TurboPresentDecimator turbo_present_decimator;
    // Cached outcome of turbo_present_decimator.should_present().
    // The frame-render-gate hook computes it once per guest frame, before
    // that frame's own scanlines render. The present hook below reuses it
    // unchanged. should_present() is stateful (it mutates), so it must be
    // called exactly once per frame, not at frame start and again at frame
    // end.
    bool turbo_frame_should_present = true;
    unsigned long long turbo_presented_frames = 0;
    unsigned long long turbo_skipped_frames = 0;
    FrameInterpolation::Midpoint interpolation_midpoint;
    std::vector<uint8_t> interpolation_fb;
    std::vector<uint8_t> endpoint_fb;
    struct InterpolationFallbackStat {
        const char* reason;
        unsigned long long count;
    };
    InterpolationFallbackStat interpolation_fallback_stats[] = {
        {"history not ready", 0},
        {"canonical endpoint mismatch", 0},
        {"canonical endpoint not verified", 0},
        {"DISPCNT changed", 0},
        {"BG control changed", 0},
        {"VRAM changed", 0},
        {"palette changed", 0},
        {"per-line DISPCNT changed", 0},
        {"per-line BG control changed", 0},
        {"unsupported frame", 0},
    };
    unsigned long long interpolation_degraded_frames = 0;
    unsigned long long interpolation_midpoint_frames = 0;
    struct FrameSnapshotHookReset {
        ~FrameSnapshotHookReset() { set_frame_snapshot_hook({}); }
    } frame_snapshot_hook_reset;
    set_frame_snapshot_hook([&]() {
        if (!frame_interpolation_requested || ppu.view_expanded()) return;
        frame_interpolation.capture(
            bus.io().read16(0x000), bus.io().raw(), 0x400,
            bus.vram_ptr(), 96 * 1024, bus.oam_ptr(), 1024,
            bus.pal_ptr(), 1024, ppu.latched_native_line_io(),
            ppu.latched_native_line_io_valid(),
            ppu.latched_native_affine_line_refs(),
            ppu.latched_native_affine_line_ref_valid());
    });
    if (const char* e = std::getenv("GBARECOMP_FRAME_INTERPOLATION")) {
        frame_interpolation_requested =
            frame_interpolation_allowed && e[0] && e[0] != '0';
    }
    if (const char* e = std::getenv("GBARECOMP_ENHANCED_TIMING")) {
        enhanced_timing_env_present = true;
        enhanced_timing_env_requested = e[0] && e[0] != '0';
        enhanced_timing_requested = enhanced_timing_initial_requested(
            enhanced_timing_allowed, true, enhanced_timing_env_requested,
            false);
        if (enhanced_timing_env_requested && !enhanced_timing_allowed) {
            std::fprintf(stderr,
                "[enhanced-timing] requested but forced OFF by %s\n",
                strict_requested ? "strict-static acceptance"
                                 : "frame capture or game policy");
        }
    }
    uint64_t framedump_start = 0;
    int framedump_max = 200;
    int framedump_written = 0;
    if (const char* e = std::getenv("GBARECOMP_FRAMEDUMP_START"))
        framedump_start = std::strtoull(e, nullptr, 0);
    if (const char* e = std::getenv("GBARECOMP_FRAMEDUMP_COUNT"))
        framedump_max = std::atoi(e);
    // ── HP-002 frame-phase ring ─────────────────────────────────────────
    // An always-on ring that records, for every presented frame, where the
    // wall time went between two consecutive presents:
    //   - guest execution,
    //   - view sync plus render or latched copy,
    //   - the SDL present,
    //   - the audio push (the mutex is shared with the SDL callback),
    //   - the input pump,
    //   - the pacer wait, and
    //   - the game-thread overlay-compile delta.
    // It is a query instrument for the roughly periodic present gaps over
    // 25 ms (ISSUES.md HP-002). For any late frame, the dominant column names
    // the culprit phase.
    // GBARECOMP_FRAME_PHASE=<path> dumps the ring as CSV when the runner
    // exits. Recording is unconditional.
    struct FramePhaseSample {
        uint64_t frame = 0;
        uint32_t guest_us = 0;    // guest resumed -> present block entered
        uint32_t dispatch_count = 0;
        uint32_t dispatch_total_us = 0;
        uint32_t dispatch_max_us = 0;
        uint32_t dispatch_max_start_pc = 0;
        uint32_t dispatch_max_end_pc = 0;
        uint8_t dispatch_max_start_mode = 0;
        uint8_t dispatch_max_end_mode = 0;
        uint32_t irq_handler_us = 0;
        uint32_t irq_handler_calls = 0;
        uint32_t tick_devices_us = 0;
        uint32_t tick_devices_calls = 0;
        uint32_t ppu_render_us = 0;
        uint32_t ppu_render_calls = 0;
        uint32_t halt_pump_us = 0;
        uint32_t halt_pump_calls = 0;
        uint32_t halt_pump_iters = 0;
        uint32_t pump_idle_us = 0;
        uint32_t pump_idle_calls = 0;
        uint32_t render_us = 0;   // view sync + latched copy / fresh render
        uint32_t present_us = 0;  // win.present (+ framedump in loop path)
        uint32_t audio_us = 0;
        uint32_t pump_us = 0;
        uint32_t pump_setup_us = 0;
        uint32_t pump_events_us = 0;
        uint32_t pump_input_us = 0;
        uint32_t pump_apply_us = 0;
        uint32_t pump_finalize_us = 0;
        uint32_t pump_event_count = 0;
        uint32_t pump_poll_us = 0;
        uint32_t pump_sdl_pump_us = 0;
        uint32_t pump_sdl_peep_us = 0;
        uint32_t pump_dispatch_us = 0;
        uint32_t pump_event_max_us = 0;
        uint32_t pump_event_max_type = 0;
        uint32_t pump_event_max_subtype = 0;
        uint32_t pacer_us = 0;
        uint32_t compile_us = 0;  // overlay game-thread compile this frame
        // Cost probe only: emulated cycles advanced, and calls to the
        // per-instruction helpers (CostBk in host_prof_phase.h).
        uint64_t guest_cycles = 0;
        uint32_t bk[kBkCount] = {};
    };
    struct FramePhaseRing {
        enum : int { kSize = 16384 };  // local class: no static data members
        std::vector<FramePhaseSample> ring;
        uint64_t total = 0;
        uint64_t prev_exit_ns = 0;
        unsigned long long prev_compile_ns = 0;
        unsigned long long prev_irq_handler_ns = 0;
        unsigned long long prev_irq_handler_calls = 0;
        unsigned long long prev_tick_devices_ns = 0;
        unsigned long long prev_tick_devices_calls = 0;
        unsigned long long prev_ppu_render_ns = 0;
        unsigned long long prev_ppu_render_calls = 0;
        unsigned long long prev_halt_pump_ns = 0;
        unsigned long long prev_halt_pump_calls = 0;
        unsigned long long prev_halt_pump_iters = 0;
        unsigned long long prev_pump_idle_ns = 0;
        unsigned long long prev_pump_idle_calls = 0;
        unsigned long long prev_cycles = 0;
        unsigned long long prev_bk[kBkCount] = {};
        static uint64_t now_ns() {
            return static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
        }
        static uint32_t us(uint64_t a, uint64_t b) {
            return b > a ? static_cast<uint32_t>((b - a) / 1000ull) : 0u;
        }
        static uint32_t bounded_us(uint64_t ns) {
            const uint64_t value = ns / 1000ull;
            return value > UINT32_MAX ? UINT32_MAX
                                      : static_cast<uint32_t>(value);
        }
        static uint32_t bounded_count(uint64_t count) {
            return count > UINT32_MAX ? UINT32_MAX
                                      : static_cast<uint32_t>(count);
        }
        static uint64_t counter_delta(unsigned long long current,
                                      unsigned long long previous) {
            return current >= previous ? current - previous : 0ull;
        }
        void record(uint64_t frame, uint64_t t0, uint64_t t1, uint64_t t2,
                    uint64_t t3, uint64_t t4, uint64_t t5,
                    DispatchFrameAttribution& dispatch,
                    bool cost_probe_on,
                    uint32_t pre_pacer_us = 0,
                    const HostWindow::Events* host_events = nullptr) {
            if (ring.empty()) ring.resize(kSize);
            FramePhaseSample s;
            s.frame = frame;
            s.guest_us = prev_exit_ns ? us(prev_exit_ns, t0) : 0;
            s.dispatch_count = dispatch.count;
            s.dispatch_total_us = bounded_us(dispatch.total_ns);
            s.dispatch_max_us = bounded_us(dispatch.max_ns);
            s.dispatch_max_start_pc = dispatch.max_start_pc;
            s.dispatch_max_end_pc = dispatch.max_end_pc;
            s.dispatch_max_start_mode = dispatch.max_start_mode;
            s.dispatch_max_end_mode = dispatch.max_end_mode;
            if (cost_probe_on) {
                s.irq_handler_us = bounded_us(counter_delta(
                    g_cost_irq_handler_ns, prev_irq_handler_ns));
                s.irq_handler_calls = bounded_count(counter_delta(
                    g_cost_irq_handler_calls, prev_irq_handler_calls));
                s.tick_devices_us = bounded_us(counter_delta(
                    g_cost_tick_devices_ns, prev_tick_devices_ns));
                s.tick_devices_calls = bounded_count(counter_delta(
                    g_cost_tick_devices_calls, prev_tick_devices_calls));
                s.ppu_render_us = bounded_us(counter_delta(
                    g_cost_ppu_render_ns, prev_ppu_render_ns));
                s.ppu_render_calls = bounded_count(counter_delta(
                    g_cost_ppu_render_calls, prev_ppu_render_calls));
                s.halt_pump_us = bounded_us(counter_delta(
                    g_cost_halt_ns, prev_halt_pump_ns));
                s.halt_pump_calls = bounded_count(counter_delta(
                    g_cost_halt_calls, prev_halt_pump_calls));
                s.halt_pump_iters = bounded_count(counter_delta(
                    g_cost_halt_iters, prev_halt_pump_iters));
                s.pump_idle_us = bounded_us(counter_delta(
                    g_cost_pump_idle_ns, prev_pump_idle_ns));
                s.pump_idle_calls = bounded_count(counter_delta(
                    g_cost_pump_idle_calls, prev_pump_idle_calls));
                prev_irq_handler_ns = g_cost_irq_handler_ns;
                prev_irq_handler_calls = g_cost_irq_handler_calls;
                prev_tick_devices_ns = g_cost_tick_devices_ns;
                prev_tick_devices_calls = g_cost_tick_devices_calls;
                prev_ppu_render_ns = g_cost_ppu_render_ns;
                prev_ppu_render_calls = g_cost_ppu_render_calls;
                prev_halt_pump_ns = g_cost_halt_ns;
                prev_halt_pump_calls = g_cost_halt_calls;
                prev_halt_pump_iters = g_cost_halt_iters;
                prev_pump_idle_ns = g_cost_pump_idle_ns;
                prev_pump_idle_calls = g_cost_pump_idle_calls;
                for (int i = 0; i < kBkCount; ++i) {
                    s.bk[i] = bounded_count(
                        counter_delta(g_cost_bk[i], prev_bk[i]));
                    prev_bk[i] = g_cost_bk[i];
                }
                s.guest_cycles = counter_delta(g_runtime_cycles, prev_cycles);
                prev_cycles = g_runtime_cycles;
            }
            const uint32_t render_and_pre_pacer_us = us(t0, t1);
            s.render_us = render_and_pre_pacer_us > pre_pacer_us
                ? render_and_pre_pacer_us - pre_pacer_us : 0;
            s.present_us = us(t1, t2);
            s.audio_us = us(t2, t3);
            s.pump_us = us(t3, t4);
            if (host_events) {
                s.pump_setup_us = host_events->pump_setup_us;
                s.pump_events_us = host_events->pump_events_us;
                s.pump_input_us = host_events->pump_input_us;
                s.pump_apply_us = host_events->pump_apply_us;
                s.pump_finalize_us = host_events->pump_finalize_us;
                s.pump_event_count = host_events->pump_event_count;
                s.pump_poll_us = host_events->pump_poll_us;
                s.pump_sdl_pump_us = host_events->pump_sdl_pump_us;
                s.pump_sdl_peep_us = host_events->pump_sdl_peep_us;
                s.pump_dispatch_us = host_events->pump_dispatch_us;
                s.pump_event_max_us = host_events->pump_event_max_us;
                s.pump_event_max_type = host_events->pump_event_max_type;
                s.pump_event_max_subtype = host_events->pump_event_max_subtype;
            }
            s.pacer_us = us(t4, t5) + pre_pacer_us;
            const unsigned long long cc = overlay_game_thread_compile_ns();
            s.compile_us = static_cast<uint32_t>(
                (cc - prev_compile_ns) / 1000ull);
            prev_compile_ns = cc;
            prev_exit_ns = t5;
            // Host profiler: samples after this point belong to the next row.
            gbarecomp::host_prof_note_row_recorded(frame);
            ring[total % kSize] = s;
            ++total;
            dispatch.reset();
            // Always-on summary for bug reports: where each frame's time
            // went, once a minute and at exit.
            if (!summary_start_ns) summary_start_ns = t5;
            ++summary_frames;
            summary_guest_us += s.guest_us;
            summary_render_us += s.render_us;
            summary_present_us += s.present_us;
            summary_pacer_us += s.pacer_us;
            summary_other_us += s.audio_us + s.pump_us;
            if (t5 - summary_start_ns >= 60ull * 1000000000ull)
                print_summary(t5);
        }
        uint64_t summary_start_ns = 0;
        uint64_t summary_frames = 0;
        uint64_t summary_guest_us = 0;
        uint64_t summary_render_us = 0;
        uint64_t summary_present_us = 0;
        uint64_t summary_pacer_us = 0;
        uint64_t summary_other_us = 0;
        void print_summary(uint64_t end_ns) {
            if (!summary_frames || end_ns <= summary_start_ns) return;
            const double secs = (end_ns - summary_start_ns) / 1e9;
            const double n = static_cast<double>(summary_frames);
            std::fprintf(stderr,
                "[frame-time] %.0f s: %llu frames (%.1f per second); "
                "ms per frame: game %.2f, picture %.2f, "
                "to screen %.2f, pacing wait %.2f, input+audio %.2f\n",
                secs, static_cast<unsigned long long>(summary_frames),
                n / secs, summary_guest_us / n / 1000.0,
                summary_render_us / n / 1000.0,
                summary_present_us / n / 1000.0,
                summary_pacer_us / n / 1000.0,
                summary_other_us / n / 1000.0);
            std::fflush(stderr);
            summary_start_ns = end_ns;
            summary_frames = 0;
            summary_guest_us = summary_render_us = summary_present_us = 0;
            summary_pacer_us = summary_other_us = 0;
        }
        void dump() const {
            const char* p = std::getenv("GBARECOMP_FRAME_PHASE");
            if (!p || !*p || total == 0) return;
            std::FILE* f = std::fopen(p, "w");
            if (!f) return;
            std::fprintf(f, "frame,guest_us,dispatch_count,dispatch_total_us,"
                            "dispatch_max_us,dispatch_max_start_pc,"
                            "dispatch_max_start_mode,dispatch_max_end_pc,"
                            "dispatch_max_end_mode,irq_handler_us,"
                            "irq_handler_calls,tick_devices_us,"
                            "tick_devices_calls,ppu_render_us,"
                            "ppu_render_calls,halt_pump_us,"
                            "halt_pump_calls,halt_pump_iters,pump_idle_us,"
                            "pump_idle_calls,render_us,present_us,audio_us,"
                            "pump_us,pump_setup_us,pump_events_us,"
                            "pump_input_us,pump_apply_us,pump_finalize_us,"
                            "pump_event_count,pump_poll_us,pump_sdl_pump_us,"
                            "pump_sdl_peep_us,pump_dispatch_us,"
                            "pump_event_max_us,pump_event_max_type,"
                            "pump_event_max_subtype,"
                            "pacer_us,compile_us,guest_cycles");
            for (int i = 0; i < kBkCount; ++i)
                std::fprintf(f, ",n_%s", kCostBkNames[i]);
            std::fputc('\n', f);
            const uint64_t n = std::min<uint64_t>(total, kSize);
            for (uint64_t i = 0; i < n; ++i) {
                const FramePhaseSample& s = ring[(total - n + i) % kSize];
                std::fprintf(f, "%llu,%u,%u,%u,%u,%08X,%s,%08X,%s,"
                                "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,"
                                "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,"
                                "%u,%u,%u,%u,%u,%u,%u,%u",
                    static_cast<unsigned long long>(s.frame), s.guest_us,
                    s.dispatch_count, s.dispatch_total_us,
                    s.dispatch_max_us, s.dispatch_max_start_pc,
                    s.dispatch_max_start_mode ? "thumb" : "arm",
                    s.dispatch_max_end_pc,
                    s.dispatch_max_end_mode ? "thumb" : "arm",
                    s.irq_handler_us, s.irq_handler_calls,
                    s.tick_devices_us, s.tick_devices_calls,
                    s.ppu_render_us, s.ppu_render_calls,
                    s.halt_pump_us, s.halt_pump_calls, s.halt_pump_iters,
                    s.pump_idle_us, s.pump_idle_calls,
                    s.render_us, s.present_us, s.audio_us, s.pump_us,
                    s.pump_setup_us, s.pump_events_us, s.pump_input_us,
                    s.pump_apply_us, s.pump_finalize_us, s.pump_event_count,
                    s.pump_poll_us, s.pump_sdl_pump_us, s.pump_sdl_peep_us,
                    s.pump_dispatch_us, s.pump_event_max_us,
                    s.pump_event_max_type, s.pump_event_max_subtype,
                    s.pacer_us, s.compile_us);
                std::fprintf(f, ",%llu",
                             static_cast<unsigned long long>(s.guest_cycles));
                for (int j = 0; j < kBkCount; ++j)
                    std::fprintf(f, ",%u", s.bk[j]);
                std::fputc('\n', f);
            }
            std::fclose(f);
            std::fprintf(stderr, "[frame-phase] dumped %llu frames -> %s\n",
                         static_cast<unsigned long long>(n), p);
            std::fflush(stderr);
        }
    };
    FramePhaseRing frame_phase;
    // Fixed-view vocabulary used by the in-game F1 Visual selector. Games
    // provide their own via the launcher_aspect_* options; this fallback keeps
    // the runtime useful for small test runners that only populate max_view_*.
    static const HostWindow::FixedViewMode kDefaultFixedViewModes[] = {
        {"Native 240x160", 240, 160},
        {"Widescreen 288x160", 288, 160},
        {"Expanded Widescreen 360x240", 360, 240},
    };
    static const char* const kFallbackModeLabels[] = {
        "Native 240x160", "Widescreen 288x160",
        "Expanded Widescreen 360x240", "Expanded View",
    };
    std::vector<HostWindow::FixedViewMode> fixed_view_modes;
    if (opts.launcher_num_aspects > 0 &&
        opts.launcher_aspect_view_widths) {
        const int count = std::clamp(opts.launcher_num_aspects, 0, 16);
        fixed_view_modes.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            const std::uint16_t w = opts.launcher_aspect_view_widths[i];
            const std::uint16_t h = opts.launcher_aspect_view_heights
                ? opts.launcher_aspect_view_heights[i] : 160;
            if (w < 240 || h < 160 || w > opts.max_view_width ||
                h > opts.max_view_height ||
                w > gba::GbaPpu::kMaxRenderWidth ||
                h > gba::GbaPpu::kMaxRenderHeight) continue;
            HostWindow::FixedViewMode mode{};
            mode.label = opts.launcher_aspect_labels &&
                opts.launcher_aspect_labels[i]
                ? opts.launcher_aspect_labels[i]
                : kFallbackModeLabels[std::min(
                    i, static_cast<int>(sizeof(kFallbackModeLabels) /
                                         sizeof(kFallbackModeLabels[0])) - 1)];
            mode.width = w;
            mode.height = h;
            fixed_view_modes.push_back(mode);
        }
    }
    if (fixed_view_modes.empty() && opts.aspect_view) {
        for (int i = 0; i < kViewModeCount; ++i) {
            if (kViewModeWidths[i] <= opts.max_view_width &&
                kViewModeHeights[i] <= opts.max_view_height &&
                static_cast<std::uint32_t>(kViewModeWidths[i]) <= gba::GbaPpu::kMaxRenderWidth &&
                static_cast<std::uint32_t>(kViewModeHeights[i]) <= gba::GbaPpu::kMaxRenderHeight) {
                fixed_view_modes.push_back({kViewModeLabels[i],
                    static_cast<std::uint16_t>(kViewModeWidths[i]),
                    static_cast<std::uint16_t>(kViewModeHeights[i])});
            }
        }
    }
    if (fixed_view_modes.empty()) {
        const bool has_expanded = opts.max_view_width >= 288 &&
                                  opts.max_view_height >= 160;
        const bool has_vertical = opts.max_view_width >= 360 &&
                                  opts.max_view_height >= 240;
        if (has_expanded) fixed_view_modes.push_back(kDefaultFixedViewModes[0]);
        if (has_expanded) fixed_view_modes.push_back(kDefaultFixedViewModes[1]);
        if (has_vertical) fixed_view_modes.push_back(kDefaultFixedViewModes[2]);
    }
    auto fixed_mode_for_dimensions = [&](std::uint32_t width,
                                         std::uint32_t height) -> int {
        for (std::size_t i = 0; i < fixed_view_modes.size(); ++i) {
            if (fixed_view_modes[i].width == width &&
                fixed_view_modes[i].height == height)
                return static_cast<int>(i);
        }
        return 0;
    };
    bool view_redraw_pending = false;
    auto apply_view_geometry = [&](const ViewGeometry& geometry) -> bool {
        if (geometry.width == ppu.render_width() &&
            geometry.height == ppu.render_height()) return false;
        if (!win.set_surface_size(static_cast<int>(geometry.width),
                                  static_cast<int>(geometry.height))) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] view resize failed; keeping %ux%u\n",
                         ppu.render_width(), ppu.render_height());
            return false;
        }
        ppu.set_view_margins(geometry.extra_left, geometry.extra_right,
                             geometry.extra_top, geometry.extra_bottom);
        args.view_width = static_cast<int>(ppu.render_width());
        args.view_height = static_cast<int>(ppu.render_height());
        g_ws_extra_left = static_cast<unsigned>(ppu.view_extra_left());
        g_ws_extra_right = static_cast<unsigned>(ppu.view_extra_right());
        g_ws_extra_top = static_cast<unsigned>(ppu.view_extra_top());
        g_ws_extra_bottom = static_cast<unsigned>(ppu.view_extra_bottom());
        g_ws_extra = std::max(g_ws_extra_left, g_ws_extra_right);
        g_ws_view_width = ppu.render_width();
        g_ws_view_height = ppu.render_height();
        g_ws_active = ppu.view_expanded() ? 1u : 0u;
        if (opts.extended_view_init) {
            opts.extended_view_init(ppu.view_extra_left(),
                                    ppu.view_extra_right(),
                                    ppu.view_extra_top(),
                                    ppu.view_extra_bottom());
        }
        live_fb.assign(ppu.render_bytes(), 0);
        frame_interpolation.reset();
        view_redraw_pending = true;
        return true;
    };
    auto sync_fixed_view_mode = [&](int mode, bool resize_window = true) -> bool {
        if (!fixed_widescreen_allowed || !win.is_open() ||
            fixed_view_modes.empty()) return false;
        mode = std::clamp(mode, 0,
                          static_cast<int>(fixed_view_modes.size()) - 1);
        const HostWindow::FixedViewMode& spec = fixed_view_modes[mode];
        ViewGeometry geometry = resolve_view_geometry(
            static_cast<int>(spec.width), static_cast<int>(spec.height),
            opts.max_view_width, opts.max_view_height, false,
            gba::GbaPpu::kMaxRenderWidth, gba::GbaPpu::kMaxRenderHeight);
        if (opts.aspect_view) {
            int drawable_w = 0;
            int drawable_h = 0;
            const bool drawable_valid = win.drawable_size(&drawable_w, &drawable_h);
            if (!drawable_valid && mode != 0 && view_aspect_dynamic(win.view_aspect()))
                return false;
            geometry = resolve_aspect_view_geometry(
                geometry.width, geometry.height, win.view_aspect(),
                drawable_w, drawable_h);
        }
        const bool changed = apply_view_geometry(geometry);
        if (opts.aspect_view && resize_window &&
            !view_aspect_dynamic(win.view_aspect())) {
            win.resize_view_window();
        }
        if (changed && !args.quiet) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] view %s: logical=%ux%u margins=%u/%u/%u/%u\n",
                spec.label ? spec.label : "view",
                ppu.render_width(), ppu.render_height(),
                static_cast<unsigned>(ppu.view_extra_left()),
                static_cast<unsigned>(ppu.view_extra_right()),
                static_cast<unsigned>(ppu.view_extra_top()),
                static_cast<unsigned>(ppu.view_extra_bottom()));
        }
        return changed;
    };
    auto sync_resize_driven_view = [&]() -> bool {
        if (opts.aspect_view && fixed_widescreen_allowed && win.is_open()) {
            return sync_fixed_view_mode(win.fixed_view_mode(), false);
        }
        if (!resize_view_enabled || !win.is_open()) return false;
        int drawable_w = 0;
        int drawable_h = 0;
        if (!win.drawable_size(&drawable_w, &drawable_h)) return false;
        const std::uint32_t target = resize_driven_view_width(
            drawable_w, drawable_h, opts.max_resize_view_width,
            gba::GbaPpu::kMaxRenderWidth);
        const ViewGeometry geometry = resolve_view_geometry(
            static_cast<int>(target), static_cast<int>(ppu.render_height()),
            opts.max_resize_view_width, opts.max_resize_view_height, false,
            gba::GbaPpu::kMaxRenderWidth, gba::GbaPpu::kMaxRenderHeight);
        const bool changed = apply_view_geometry(geometry);
        if (changed && !args.quiet) {
            std::fprintf(stderr,
                "[gbarecomp:runtime] resize-driven view: drawable=%dx%d "
                "logical=%ux%u margins=%u/%u/%u/%u\n",
                drawable_w, drawable_h, ppu.render_width(), ppu.render_height(),
                static_cast<unsigned>(ppu.view_extra_left()),
                static_cast<unsigned>(ppu.view_extra_right()),
                static_cast<unsigned>(ppu.view_extra_top()),
                static_cast<unsigned>(ppu.view_extra_bottom()));
        }
        return changed;
    };
    // Wall-clock frame limiter: constructed only for windowed runs so
    // the Windows timer-resolution bump doesn't apply to headless/TCP
    // batch runs (which intentionally run uncapped).
    std::optional<FramePacer> pacer;
    std::optional<FramePacer> interpolation_pacer;
    bool frame_pacing_deferred = false;
    bool deferred_two_x = false;
    if (args.window) {
        if (!HostWindow::is_available()) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] --window requested but SDL2 "
                         "is not available in this build\n");
            gbarecomp::overlay_loader_shutdown();
            runtime_shutdown();
            return 1;
        }
        if (!win.open(args.scale, ppu.render_width(), ppu.render_height(),
                      GBARECOMP_WINDOW_TITLE,
                      args.screen.empty() ? nullptr : args.screen.c_str(),
                      args.linear_filter, resize_view_enabled,
                      bus.audio().stereo_audio_requested())) {
            gbarecomp::overlay_loader_shutdown();
            runtime_shutdown();
            return 1;
        }
        // Rebindable input: keybinds.ini (player buttons, recomp-ui generic
        // format) + config.ini [KeyMap] (system hotkeys), both next to the
        // exe. Missing files leave the built-in defaults.
        {
            std::string exe_dir = ".";
            if (argc > 0 && argv[0] && argv[0][0]) {
                std::filesystem::path p(argv[0]);
                if (p.has_parent_path()) exe_dir = p.parent_path().string();
            }
            win.load_input_config(args.user_directory.empty() ? exe_dir.c_str() : args.user_directory.c_str());
        }
        win.set_aspect_view_available(opts.aspect_view && fixed_widescreen_allowed);
        const int active_view_mode = fixed_mode_for_dimensions(
            ppu.render_width(), ppu.render_height());
        win.set_fixed_view_modes(
            fixed_widescreen_allowed, fixed_view_modes.data(),
            static_cast<int>(fixed_view_modes.size()), active_view_mode);
        sync_fixed_view_mode(win.fixed_view_mode());
        enhanced_timing_requested = enhanced_timing_initial_requested(
            enhanced_timing_allowed, enhanced_timing_env_present,
            enhanced_timing_env_requested, win.saved_enhanced_timing());
        if (args.fullscreen) win.set_fullscreen(true);
        if (args.volume_given) win.set_volume(args.volume);
        win.set_frame_interpolation_available(frame_interpolation_allowed);
        win.set_frame_interpolation_enabled(frame_interpolation_requested);
        win.set_enhanced_timing_available(enhanced_timing_allowed);
        win.set_enhanced_timing_enabled(enhanced_timing_requested);
        const FrameTimingRates timing =
            frame_timing_rates(enhanced_timing_requested);
        if (enhanced_timing_requested) {
            std::fprintf(stderr,
                "[enhanced-timing] ON via %s: guest=60.000Hz "
                "present-2x=120.000Hz; per-frame guest hardware timing "
                "unchanged; audio resampling active (scale=%.9fx)\n",
                enhanced_timing_env_present ? "environment" : "saved setting",
                kEnhancedAudioRateScale);
        }
        if (frame_interpolation_requested) {
            std::fprintf(stderr,
                "[frame-interpolation] 2x ON via environment "
                "(guest=%.4fHz present=%.4fHz)\n",
                timing.guest_hz, timing.interpolation_hz);
        }
        sync_resize_driven_view();
        if (live_fb.empty()) live_fb.assign(ppu.render_bytes(), 0);
        pacer.emplace(timing.guest_hz);
        interpolation_pacer.emplace(timing.interpolation_hz);
    }

    // Host-window save-state slots: <base>.stateN (N = 1..9), where base is
    // GBARECOMP_STATE_BASE if set, else <user directory>/game, else the ROM
    // path. Shift+F(N+1) writes slot N, F(N+1) restores it.
    {
        const char* collection_state_base = std::getenv("GBARECOMP_STATE_BASE");
        const std::filesystem::path base = collection_state_base && *collection_state_base
            ? std::filesystem::path(collection_state_base)
            : (args.user_directory.empty() ? std::filesystem::path(args.rom)
                                          : std::filesystem::path(args.user_directory) / "game");
        gbarecomp::savestates::set_base(base.string());
    }
    // The menu's Save States page and the companion screen read the same names.
    auto slot_path = [&](int slot) -> std::string {
        return gbarecomp::savestates::slot_path(slot);
    };

    uint64_t last_presented_frame = ppu.frame_count();

    // Optional frame-indexed KEYINPUT trace. Interactive discovery records
    // every observed key-state change and flushes it immediately; strict
    // acceptance can replay the frame-indexed trace from the same initial
    // SRAM. The trace is input evidence only and never reads or steers guest
    // state.
    struct InputTraceEvent {
        uint64_t frame = 0;
        uint16_t keyinput = 0x03FFu;
        unsigned cheats = 0;
    };
    const char* input_record_env = std::getenv("GBARECOMP_INPUT_RECORD");
    const char* input_replay_env = std::getenv("GBARECOMP_INPUT_REPLAY");
    const bool input_record_requested = input_record_env && input_record_env[0];
    const bool input_replay_requested = input_replay_env && input_replay_env[0];
    if (input_record_requested && input_replay_requested) {
        std::fprintf(stderr,
                     "[gbarecomp:runtime] GBARECOMP_INPUT_RECORD and "
                     "GBARECOMP_INPUT_REPLAY are mutually exclusive\n");
        runtime_shutdown();
        return 1;
    }

    // Recording is only meaningful with a defined starting point: the
    // header names a savestate saved next to the trace (same base name,
    // ".state" extension) below, once any --load-state the caller passed
    // has already been applied, so the pair is self-contained. Header write
    // is deferred to just after that point (see input_record_state_path
    // use further down); only open/validate the file here.
    std::ofstream input_record_stream;
    bool input_record_have_value = false;
    uint16_t input_record_last_value = 0x03FFu;
    std::string input_record_state_path;
    if (input_record_requested) {
        input_record_stream.open(input_record_env,
                                 std::ios::out | std::ios::trunc);
        if (!input_record_stream) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] could not create input trace %s\n",
                         input_record_env);
            runtime_shutdown();
            return 1;
        }
        input_record_state_path =
            std::filesystem::path(input_record_env)
                .replace_extension(".state")
                .string();
    }

    std::vector<InputTraceEvent> input_replay_events;
    std::size_t input_replay_index = 0;
    // Populated from the trace's "# state=<path>" header line, if present,
    // and consumed after the --load-state block below (only when the
    // caller did not already pass an explicit --load-state): the recorded
    // frame indices are only meaningful relative to the same starting
    // savestate the recording began from.
    std::string input_replay_state_path;
    bool cycle_input_replay = false;
    unsigned long long replay_start_dispatch = 0;
    unsigned long long replay_end_dispatch = 0;
    bool replay_event_applied = false;
    unsigned report_replay_late_events = 0;
    if (input_replay_requested) {
        std::ifstream replay(input_replay_env);
        if (!replay) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] could not open input trace %s\n",
                         input_replay_env);
            runtime_shutdown();
            return 1;
        }
        std::string line;
        uint64_t previous_frame = 0;
        bool have_previous = false;
        while (std::getline(replay, line)) {
            if (line.empty()) continue;
            if (line[0] == '#') {
                if (line == "# gbarecomp-cycle-keyinput-v2" && !have_previous)
                    cycle_input_replay = true;
                constexpr const char kStateTag[] = "# state=";
                constexpr std::size_t kStateTagLen = sizeof(kStateTag) - 1;
                if (line.rfind(kStateTag, 0) == 0)
                    input_replay_state_path = line.substr(kStateTagLen);
                if (cycle_input_replay && line.rfind("# start_dispatch=", 0) == 0)
                    std::sscanf(line.c_str(), "# start_dispatch=%llu", &replay_start_dispatch);
                if (cycle_input_replay && line.rfind("# end_dispatch=", 0) == 0)
                    std::sscanf(line.c_str(), "# end_dispatch=%llu", &replay_end_dispatch);
                continue;
            }
            unsigned long long frame = 0;
            unsigned keyinput = 0;
            unsigned cheats = 0;
            const int fields = std::sscanf(line.c_str(), "%llu,0x%x,%u", &frame, &keyinput, &cheats);
            if (fields < 2 || (cycle_input_replay && (fields != 3 || cheats > 3)) ||
                keyinput > 0x03FFu ||
                (have_previous && frame < previous_frame)) {
                std::fprintf(stderr,
                             "[gbarecomp:runtime] invalid input trace line: %s\n",
                             line.c_str());
                runtime_shutdown();
                return 1;
            }
            input_replay_events.push_back(
                {static_cast<uint64_t>(frame), static_cast<uint16_t>(keyinput), cheats});
            previous_frame = static_cast<uint64_t>(frame);
            have_previous = true;
        }
        if (cycle_input_replay && !input_replay_state_path.empty()) {
            input_replay_state_path = (std::filesystem::path(input_replay_env).parent_path() /
                                       input_replay_state_path).string();
        }
        if (input_replay_events.empty() ||
            (cycle_input_replay && (input_replay_state_path.empty() ||
                replay_end_dispatch < replay_start_dispatch ||
                input_replay_events.front().frame != 0))) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] input trace is empty or incomplete: %s\n",
                         input_replay_env);
            runtime_shutdown();
            return 1;
        }
        if (cycle_input_replay && !args.window) {
            std::fprintf(stderr, "[gbarecomp:runtime] report replay requires a game window\n");
            runtime_shutdown();
            return 1;
        }
        if (!args.quiet)
            std::printf("input_replay=ENABLED path=\"%s\" events=%zu\n",
                        input_replay_env, input_replay_events.size());
    } else if (!args.quiet) {
        std::printf("input_replay=DISABLED\n");
    }

    auto apply_input_replay = [&]() {
        if (!input_replay_requested) return;
        const uint64_t frame = cycle_input_replay ? g_runtime_cycles : ppu.frame_count();
        const auto previous_index = input_replay_index;
        while (input_replay_index + 1 < input_replay_events.size() &&
               input_replay_events[input_replay_index + 1].frame <= frame) {
            ++input_replay_index;
        }
        if (input_replay_events[input_replay_index].frame <= frame) {
            const auto& event = input_replay_events[input_replay_index];
            if (cycle_input_replay) {
                if (replay_event_applied && previous_index == input_replay_index) return;
                const auto first = previous_index + (replay_event_applied ? 1 : 0);
                for (auto index = first; index <= input_replay_index; ++index)
                    if (input_replay_events[index].frame < frame) ++report_replay_late_events;
                runtime_set_infinite_hp(event.cheats & 1u);
                runtime_set_infinite_pp(event.cheats & 2u);
                replay_event_applied = true;
            }
            bus.io().set_keyinput(event.keyinput);
        }
    };

    auto discard_canonical_audio = [&]() {
        int16_t discard[2048];
        while (bus.audio().drain_samples(discard, 2048) != 0) {}
    };
    auto discard_canonical_stereo_audio = [&]() {
        int16_t discard[4096];
        while (bus.audio().drain_stereo_fallback_samples(discard, 2048) != 0) {}
    };
    bool turbo_audio_mute_active = false;
    bool audio_service_pending = false;
    HostWindow::Events last_host_events{};
    bool host_pump_valid = false;

    auto pump_host_input = [&]() {
        if (!args.window) return;
        gbarecomp::HostProfPhaseScope _hp_pump(gbarecomp::kHpPump);
        auto ev = win.pump();
        // Game-owned menu (RunOptions): the hotkey first, so this pump's
        // keys already see the menu's new state, then the key filter, so
        // everything below -- the guest, recording -- gets the filtered keys.
        if (ev.game_menu && opts.game_menu_toggle) opts.game_menu_toggle();
        if (opts.keyinput_filter) ev.keyinput = opts.keyinput_filter(ev.keyinput);
        last_host_events = ev;
        host_pump_valid = true;
        if (!input_replay_requested) bus.io().set_keyinput(ev.keyinput);
        if (cycle_input_replay) apply_input_replay();
        if (detailed_reports) {
            const auto pressed = static_cast<uint16_t>(report_host_keys & ~ev.host_keyinput);
            report_host_keys = ev.host_keyinput;
            record_report_input(false, pressed);
        }
        if (ev.view_mode_changed || ev.widescreen_changed) {
            const int requested_view_mode = ev.view_mode_changed
                ? ev.view_mode : (ev.widescreen ? 1 : 0);
            sync_fixed_view_mode(requested_view_mode);
        }
        if (input_record_requested &&
            (!input_record_have_value || ev.keyinput != input_record_last_value)) {
            char row[64];
            std::snprintf(row, sizeof(row), "%llu,0x%04X\n",
                          static_cast<unsigned long long>(ppu.frame_count()),
                          static_cast<unsigned>(ev.keyinput));
            input_record_stream << row;
            input_record_stream.flush();
            input_record_have_value = true;
            input_record_last_value = ev.keyinput;
        }
        if (ev.quit) host_quit = true;
        const bool was_paused = host_paused || quit_confirmation_pending;
        quit_confirmation_pending = ev.quit_confirmation_pending;
        if (fast_forward_active != ev.fast_forward) {
            // Never interpolate across omitted Turbo frames. On release the
            // next callback presents the current canonical endpoint.
            frame_interpolation.reset();
        }
        fast_forward_active = ev.fast_forward;
        turbo_uncapped_active = ev.turbo_uncapped;
        turbo_multiplier_active = ev.turbo_multiplier;
        turbo_audio_mute_active = ev.turbo_mute_audio;
        const bool enhanced_timing_next =
            enhanced_timing_allowed && ev.enhanced_timing;
        if (enhanced_timing_next != enhanced_timing_requested) {
            enhanced_timing_requested = enhanced_timing_next;
            win.set_enhanced_timing_enabled(enhanced_timing_requested);
            const FrameTimingRates timing =
                frame_timing_rates(enhanced_timing_requested);
            if (pacer) pacer->set_target_hz(timing.guest_hz);
            if (interpolation_pacer)
                interpolation_pacer->set_target_hz(timing.interpolation_hz);
            if (enhanced_timing_requested) {
                std::fprintf(stderr,
                    "[enhanced-timing] ON: guest=60.000Hz "
                    "present-2x=120.000Hz; per-frame guest hardware timing "
                    "unchanged; audio resampling active (scale=%.9fx)\n",
                    kEnhancedAudioRateScale);
            } else {
                std::fprintf(stderr,
                    "[enhanced-timing] OFF: faithful guest=59.7275Hz "
                    "present-2x=119.455Hz; audio resampling=faithful\n");
            }
        }
        const bool interpolation_next =
            frame_interpolation_allowed && ev.frame_interpolation_2x;
        if (interpolation_next != frame_interpolation_requested) {
            frame_interpolation_requested = interpolation_next;
            frame_interpolation.reset();
            if (interpolation_pacer) interpolation_pacer->reset();
            std::fprintf(stderr, "[frame-interpolation] %s\n",
                         interpolation_next
                             ? (enhanced_timing_requested
                                    ? "2x ON (guest=60.000Hz present=120.000Hz)"
                                    : "2x ON (guest=59.7275Hz present=119.455Hz)")
                             : "OFF (1x presentation)");
        }
        // Turbo: either a bounded multiple of real time (audio survives) or
        // no cap at all, per the config menu's Speed tab. Releasing the key
        // restores 1x: the pacer, not vsync, is always the game clock.
        if (pacer) {
            const bool no_cap = ev.fast_forward && ev.turbo_uncapped;
            pacer->set_uncapped(no_cap);
            pacer->set_speed((ev.fast_forward && !no_cap)
                                 ? static_cast<double>(ev.turbo_multiplier)
                                 : 1.0);
        }
        // Only the user's explicit MuteDuringTurbo setting mutes host output.
        win.set_turbo_audio_muted(
            turbo_audio_should_mute(ev.fast_forward, ev.turbo_mute_audio));
        // System hotkeys (config.ini [KeyMap], rebindable in the launcher).
        if (ev.soft_reset) {
            request_exit(soft_reset::kExitCode);
            host_quit = true;
            host_paused = false;
        }
        win.apply_preference_hotkeys(ev);
        if (ev.toggle_pause) host_paused = !host_paused;
        // Game-owned pause request (see RunOptions::pause_request_poll):
        // same host_paused gate as the hotkey, driven by game tooling.
        bool requested_paused = host_paused;
        if (opts.pause_request_poll &&
            opts.pause_request_poll(&requested_paused)) {
            host_paused = requested_paused;
        }
        const bool paused = host_paused || quit_confirmation_pending;
        if (paused != was_paused) {
            win.set_local_music_paused(paused);
            if (paused) {
                discard_canonical_audio();
                win.reset_audio();
            } else {
                // Realign the pacers after the time spent paused.
                if (pacer) pacer->reset();
                if (interpolation_pacer) interpolation_pacer->reset();
            }
        }
        if (ev.save_slot) {
            std::string path = slot_path(ev.save_slot);
            std::string e;
            if (do_savestate_save(path, e)) {
                std::printf("savestate_saved slot=%d path=\"%s\"\n",
                            ev.save_slot, path.c_str());
                std::fflush(stdout);
                // A picture of the screen beside it, for the bottom screen.
                // Phones show the frame straight from the graphics card
                // (host_window.cpp, gpu_present.h) and leave live_fb blank,
                // and a frame the card refused is one flat colour (magenta
                // with "only the graphics card", runner_main.cpp); then the
                // console picture is drawn from the guest's video memory
                // instead (the same scene, without the overlays).
                const std::size_t shot_bytes = ppu.render_bytes();
                bool live_ok = false;
                if (live_fb.size() >= shot_bytes && shot_bytes >= 3) {
                    for (std::size_t i = 3; i < shot_bytes && !live_ok; ++i)
                        live_ok = live_fb[i] != live_fb[i % 3];
                }
                std::vector<uint8_t> shot;
                if (!live_ok) {
                    shot.assign(shot_bytes, 0);
                    ppu.render(shot.data(), bus.io().read16(0x000), bus.io().raw(),
                               bus.vram_ptr(), bus.oam_ptr(), bus.pal_ptr());
                }
                gbarecomp::savestates::write_thumb(ev.save_slot,
                    live_ok ? live_fb.data() : shot.data(),
                    static_cast<int>(ppu.render_width()),
                    static_cast<int>(ppu.render_height()));
                gbarecomp::savestates::generation().fetch_add(1);
                gbarecomp::toast::show("State saved: slot " + std::to_string(ev.save_slot));
            } else {
                gbarecomp::toast::show("Could not save the state (slot " +
                                       std::to_string(ev.save_slot) + ")");
                std::fprintf(stderr,
                             "[gbarecomp:runtime] savestate save (slot %d) "
                             "failed: %s\n", ev.save_slot, e.c_str());
            }
        }
        if (ev.load_slot) {
            std::string path = slot_path(ev.load_slot);
            std::string e;
            if (do_savestate_load(path, e)) {
                discard_canonical_audio();
                win.reset_audio();
                std::printf("savestate_loaded slot=%d path=\"%s\" pc=0x%08x "
                            "frame=%llu\n", ev.load_slot, path.c_str(),
                            g_cpu.R[15],
                            static_cast<unsigned long long>(ppu.frame_count()));
                std::fflush(stdout);
                // Force the next iteration to re-present the restored
                // frame instead of waiting for frame_count to advance.
                last_presented_frame = ppu.frame_count() - 1;
                // The load jumped guest time; realign the pacer so it
                // doesn't burn the accumulated lag catching up.
                if (pacer) pacer->reset();
                if (interpolation_pacer) interpolation_pacer->reset();
                frame_interpolation.reset();
                gbarecomp::savestates::generation().fetch_add(1);
                gbarecomp::toast::show("State loaded: slot " + std::to_string(ev.load_slot));
            } else {
                gbarecomp::toast::show(gbarecomp::savestates::slot_time(ev.load_slot) > 0
                    ? "Could not load slot " + std::to_string(ev.load_slot)
                    : "Slot " + std::to_string(ev.load_slot) + " is empty");
                std::fprintf(stderr,
                             "[gbarecomp:runtime] savestate load (slot %d) "
                             "failed: %s\n", ev.load_slot, e.c_str());
            }
        }
        // Publish one bounded snapshot for the optional overlay. This reads
        // cached runtime/config state at the emulation boundary, never from
        // the ImGui draw path and never from guest memory.
        win.set_debug_overlay_audio_state(turbo_audio_mute_active,
                                          turbo_uncapped_active);
    };

    // Pace the visible boundary, not the work after it. A caller that owes
    // this frame's 1x waits stores them here; present_first() pays them
    // immediately before its single present, after the latched copy, the
    // game's composition hook and any fresh render, so none of that variable
    // cost moves the frame on screen. The interpolation branch leaves them
    // unpaid for the caller to drop: its two-present scheduler replaces them.
    // present_pace_waited_us is the last payment, for the frame-phase record.
    unsigned present_pace_owed = 0;
    uint32_t present_pace_waited_us = 0;
    auto pay_present_pace = [&]() {
        const unsigned frames = present_pace_owed;
        present_pace_owed = 0;
        present_pace_waited_us = 0;
        if (frames == 0 || !pacer) return;
        const uint64_t t0 = FramePhaseRing::now_ns();
        // Sleeping on purpose: keep it out of the host profile.
        gbarecomp::host_prof_begin_idle();
        for (unsigned i = 0; i < frames; ++i) pacer->wait_for_next_frame();
        gbarecomp::host_prof_end_idle();
        present_pace_waited_us = FramePhaseRing::us(t0, FramePhaseRing::now_ns());
    };

    auto present_first = [&](uint64_t frame, bool view_changed) -> bool {
        view_changed = view_changed || view_redraw_pending;
        view_redraw_pending = false;
        if (ppu.native_raster_enabled()) {
            if (ppu.has_latched_framebuffer() && !view_changed) {
                std::memcpy(live_fb.data(), ppu.latched_framebuffer(),
                            ppu.render_bytes());
            } else {
                ppu.render(live_fb.data(), bus.io().read16(0x000),
                           bus.io().raw(), bus.vram_ptr(), bus.oam_ptr(),
                           bus.pal_ptr());
            }
        }
        // A host renderer disables native_raster_enabled(). Interpolation
        // requires the console compositor's captured frames, so it stays off
        // when that compositor is disabled.
        // Game menus and whole-frame renderers must remain visible when
        // interpolation is requested. A painted override uses its canonical
        // frame; otherwise interpolation proceeds on the untouched image.
        const bool overridden = gbarecomp::invoke_frame_present_override_hook(
            live_fb.data(), ppu.render_width(), ppu.render_height());
        if (!ppu.native_raster_enabled() && !overridden) {
            ppu.render(live_fb.data(), bus.io().read16(0x000),
                       bus.io().raw(), bus.vram_ptr(), bus.oam_ptr(),
                       bus.pal_ptr());
        }
        const bool active = frame_interpolation_requested && !overridden &&
                            !fast_forward_active && !view_changed &&
                            !ppu.view_expanded() &&
                            ppu.native_raster_enabled();
        if (!active) {
            if (view_changed || fast_forward_active) frame_interpolation.reset();
            pay_present_pace();
            {
                gbarecomp::HostProfPhaseScope _hp_present(gbarecomp::kHpPresent);
                win.present(live_fb.data());
            }
            return false;
        }

        bool midpoint_ok = false;
        const char* fallback_reason = "history not ready";
        if (const auto* current = frame_interpolation.current()) {
            const bool raster_ready =
                current->line_io.size() == ppu.kScreenHeight *
                    ppu.kLineIoBytes &&
                current->affine_line_refs.size() == ppu.kScreenHeight * 4u;
            endpoint_fb.assign(ppu.render_bytes(), 0);
            if (raster_ready) {
                ppu.render_captured_scene(
                    endpoint_fb.data(), current->line_io.data(),
                    current->affine_line_refs.data(), current->vram.data(),
                    current->oam.data(), current->pal.data());
            }
            const bool endpoint_ok = raster_ready &&
                endpoint_fb.size() == live_fb.size() &&
                std::memcmp(endpoint_fb.data(), live_fb.data(),
                            ppu.render_bytes()) == 0;
            frame_interpolation.set_current_endpoint_verified(endpoint_ok);
            if (!endpoint_ok) {
                fallback_reason = "canonical endpoint mismatch";
            } else if (frame_interpolation.build_midpoint(
                           interpolation_midpoint, &fallback_reason)) {
                interpolation_fb.resize(ppu.render_bytes());
                ppu.render_captured_scene(
                    interpolation_fb.data(), interpolation_midpoint.line_io.data(),
                    interpolation_midpoint.affine_line_refs.data(),
                    current->vram.data(), interpolation_midpoint.oam.data(),
                    current->pal.data());
                midpoint_ok = true;
                ++interpolation_midpoint_frames;
            }
        }
        if (!midpoint_ok) {
            interpolation_fb.assign(live_fb.begin(), live_fb.end());
            const std::string reason = fallback_reason ? fallback_reason
                                                       : "unsupported frame";
            ++interpolation_degraded_frames;
            unsigned long long reason_count = 0;
            for (auto& stat : interpolation_fallback_stats) {
                if (reason == stat.reason) {
                    reason_count = ++stat.count;
                    break;
                }
            }
            // The launcher durably flushes every stderr line. Golden Sun can
            // alternate fallback reasons nearly every frame, so logging each
            // transition turned a safe presentation fallback into thousands
            // of synchronous disk writes. Keep the first occurrence and
            // exponentially spaced progress samples; exact reason totals are
            // printed at shutdown below.
            if (reason_count == 1 ||
                (reason_count != 0 && (reason_count & (reason_count - 1)) == 0)) {
                std::fprintf(stderr,
                    "[frame-interpolation] DEGRADED: %s; duplicating canonical "
                    "frames (reason_count=%llu total=%llu)\n",
                    reason.c_str(), reason_count, interpolation_degraded_frames);
            }
        }
        {
            gbarecomp::HostProfPhaseScope _hp_present(gbarecomp::kHpPresent);
            win.present(interpolation_fb.data());
        }
        return true;
    };

    // Guest frames since the last present, used for pacing. The pacer waits
    // once per guest frame, not once per present.
    //
    // Why: if a VBlank's yield is missed (the guest was in an exception mode
    // at that moment), two guest frames and two frames of audio end up behind
    // one present. Waiting one period for both ran the game at double speed
    // and crackled the sound. This was seen in The Lost Age on the Continue
    // screen while loading a save: guest frames advanced by 2 per 16 ms
    // present for 46 presents.
    //
    // The count is capped, so a long stall resyncs in the pacer rather than
    // being waited out.
    auto frames_to_pace = [&](uint64_t frame) -> unsigned {
        const uint64_t n = frame - last_presented_frame;
        return n < 1u ? 1u : n > 4u ? 4u : static_cast<unsigned>(n);
    };
    unsigned deferred_pace_frames = 1;
    // One guest frame's present with its 1x pacing obligation paid exactly
    // once: inside present_first() just before the visible present, or here
    // when Turbo skips the frame. Interpolation's two-present scheduler
    // (finish_presentation_pacing) replaces those waits, so they are dropped
    // only when two presents actually happened. Returns that two_x result.
    auto present_paced = [&](uint64_t frame, bool view_changed, bool show,
                             unsigned pace_frames) -> bool {
        present_pace_waited_us = 0;
        present_pace_owed = pace_frames;
        const bool two_x = show ? present_first(frame, view_changed) : false;
        if (two_x) present_pace_owed = 0;
        else pay_present_pace();
        return two_x;
    };
    auto finish_presentation_pacing = [&](bool two_x, bool pace = true,
                                          unsigned frames = 1) {
        if (two_x) {
            if (!pace) return;
            if (pace && interpolation_pacer) {
                gbarecomp::host_prof_begin_idle();
                interpolation_pacer->wait_for_next_frame();
                gbarecomp::host_prof_end_idle();
            }
            {
                gbarecomp::HostProfPhaseScope _hp_present(gbarecomp::kHpPresent);
                win.present(live_fb.data());
            }
            if (pace && interpolation_pacer) {
                gbarecomp::host_prof_begin_idle();
                interpolation_pacer->wait_for_next_frame();
                gbarecomp::host_prof_end_idle();
            }
        } else if (pace && pacer) {
            gbarecomp::host_prof_begin_idle();
            for (unsigned i = 0; i < frames; ++i) pacer->wait_for_next_frame();
            gbarecomp::host_prof_end_idle();
        }
    };

    // GBARECOMP_AUDIO_WAV=<path>: the game's stereo output as handed to the
    // host (GBARECOMP_AUDIO_STEREO path), raw 16-bit stereo PCM, written
    // headless too. Bench diagnostic for audio faults.
    std::FILE* audio_tap = nullptr;
    if (const char* p = std::getenv("GBARECOMP_AUDIO_WAV"); p && *p) {
        audio_tap = std::fopen(p, "wb");
        std::fprintf(stderr, "[audio-tap] %s at %u Hz\n", p,
                     static_cast<unsigned>(bus.audio().sample_rate()));
    }

    // Audio is serviced on the emulation thread.
    auto service_audio = [&]() {
        gbarecomp::HostProfPhaseScope _hp_audio(gbarecomp::kHpAudio);
        const bool explicit_turbo_mute = fast_forward_active &&
            turbo_audio_mute_active;
        if (explicit_turbo_mute) {
            discard_canonical_audio();
            // Explicit MuteDuringTurbo is the only muted fallback.
            discard_canonical_stereo_audio();
            return;
        }
        if (bus.audio().stereo_audio_requested()) {
            int16_t audio_buf[4096];
            const std::size_t n = bus.audio().drain_stereo_fallback_samples(
                audio_buf, 2048);
            if (audio_tap && n > 0)
                std::fwrite(audio_buf, 2 * sizeof(int16_t), n, audio_tap);
            if (n > 0) win.push_audio_samples_stereo(audio_buf, n);
        } else {
            int16_t audio_buf[2048];
            const std::size_t n = bus.audio().drain_samples(
                audio_buf, 2048);
            if (n > 0) win.push_audio_samples(audio_buf, n);
        }
    };

    // Present-in-place: the structural fix for dispatch misses when the guest
    // resumes at a frame boundary.
    //
    // When windowed, we register a hook. The per-VBlank frame-present yield
    // then presents the frame from INSIDE runtime_should_yield and resumes the
    // guest in place. The guest never unwinds to the runner, so its
    // interrupted interior PC is never re-dispatched. (Re-dispatching it would
    // self-heal through the interpreter every frame.) The hook returns true to
    // request quit.
    //
    // Headless and TCP runs leave the hook unset and keep the original
    // unwind-and-redispatch path.
    //
    // Present-in-place is the default for windowed play. It was validated on
    // busy-spin games and on the HALT-based Minish Cap. Escape hatch:
    // GBARECOMP_PRESENT_IN_PLACE=0.
    const bool present_in_place = gbarecomp::env_flag("GBARECOMP_PRESENT_IN_PLACE", true);
    // Render-skip must not depend on which path performs presentation. When
    // present-in-place is stepped aside, the ordinary per-frame runner loop
    // below still needs a discarded Turbo/fast-forward frame's scanline
    // rendering skipped. The ordinary block below consumes this cached
    // decision instead of calling the stateful decimator a second time.
    if (args.window && !present_in_place) {
        gbarecomp::runtime_set_frame_render_gate_hook(
            [&](unsigned long long frame) -> bool {
                gbarecomp::frame_trace_set_turbo(fast_forward_active);
                turbo_frame_should_present = framedump_dir ||
                    turbo_present_decimator.should_present(
                        fast_forward_active, turbo_uncapped_active,
                        turbo_multiplier_active, frame,
                        FramePhaseRing::now_ns());
                return turbo_frame_should_present;
            });
    }
    if (args.window && present_in_place) {
        std::fprintf(stderr, "[gbarecomp:runtime] present-in-place ON "
                     "(including IRQ-safe host presents; frame-boundary "
                     "resume misses eliminated structurally; "
                     "GBARECOMP_PRESENT_IN_PLACE=0 to disable)\n");
        // Fires at the start of each guest frame (scanline wrap), strictly
        // before that frame's own scanline rendering, so the PPU tick loop
        // can skip a discarded turbo frame's pixel work. should_present() is
        // stateful, so this is the ONLY call for a given frame; the present
        // hook below reuses the cached result instead of calling it again.
        gbarecomp::runtime_set_frame_render_gate_hook(
            [&](unsigned long long frame) -> bool {
                gbarecomp::frame_trace_set_turbo(fast_forward_active);
                turbo_frame_should_present =
                    turbo_present_decimator.should_present(
                        fast_forward_active, turbo_uncapped_active,
                        turbo_multiplier_active, frame,
                        FramePhaseRing::now_ns());
                return turbo_frame_should_present;
            });
        runtime_set_frame_present_hook([&]() -> bool {
            const bool in_irq = g_runtime_frame_present_in_irq != 0u;
            uint64_t frame = ppu.frame_count();
            if (frame != last_presented_frame) {
                // Residual present-block work (view sync, latched copy, fresh
                // render); the calls below mark their own phases.
                gbarecomp::HostProfPhaseScope _hp_render(gbarecomp::kHpRender);
                gbarecomp::overlay_note_frame(frame);
                // Report every emulated guest frame, even when Turbo's
                // presentation decimator skips its visible frame.
                win.set_guest_frame(frame);
                const uint64_t fp_t0 = FramePhaseRing::now_ns();
                // Decided already (before this frame rendered a single
                // scanline) by the frame-render-gate hook above: do NOT
                // call the stateful decimator a second time here.
                const bool turbo_do_present = turbo_frame_should_present;
                // SDL/event/config work can mutate host and savestate state;
                // defer it until the IRQ has returned to the mainline.
                const bool view_changed = !in_irq && sync_resize_driven_view();
                // A mainline frame's 1x waits are paid inside present_first(),
                // just before the visible present (see pay_present_pace). An
                // IRQ must not sleep, so it still presents first and paces
                // after iret.
                const unsigned pace_frames = frames_to_pace(frame);
                const bool two_x = present_paced(frame, view_changed,
                                                 turbo_do_present,
                                                 in_irq ? 0u : pace_frames);
                const uint32_t pre_pacer_us = present_pace_waited_us;
                if (fast_forward_active) {
                    if (turbo_do_present) ++turbo_presented_frames;
                    else ++turbo_skipped_frames;
                }
                const uint64_t fp_t1 = FramePhaseRing::now_ns();
                const uint64_t fp_t2 = FramePhaseRing::now_ns();
                if (!in_irq) {
                    service_audio();
                } else {
                    // Audio cannot be serviced from an IRQ; consume this
                    // pending bit at the first post-IRQ seam.
                    audio_service_pending = true;
                }
                const uint64_t fp_t3 = FramePhaseRing::now_ns();
                if (!in_irq) pump_host_input();
                const uint64_t fp_t4 = FramePhaseRing::now_ns();
                last_presented_frame = frame;
                ++frames_presented;
                if (!in_irq && args.frames >= 0 && frames_presented >= args.frames)
                    host_quit = true;
                if (in_irq) {
                    // The present itself is IRQ-safe, but sleeping here would
                    // hold the guest IRQ stack. Ask runtime_should_yield() to
                    // call this hook once more after iret and pace there.
                    frame_pacing_deferred = true;
                    deferred_two_x = two_x;
                    deferred_pace_frames = pace_frames;
                    g_runtime_frame_pace_pending = 1;
                } else {
                    // 1x was paced before the visible present above; the 2x
                    // path still owes its midpoint/endpoint waits here.
                    finish_presentation_pacing(two_x, two_x);
                }
                frame_phase.record(frame, fp_t0, fp_t1, fp_t2, fp_t3, fp_t4,
                                   FramePhaseRing::now_ns(),
                                   dispatch_frame_attribution, cost_probe_on,
                                   pre_pacer_us,
                                   host_pump_valid ? &last_host_events : nullptr);
                host_pump_valid = false;
            } else if (!in_irq && frame_pacing_deferred) {
                frame_pacing_deferred = false;
                const bool two_x_deferred = deferred_two_x;
                deferred_two_x = false;
                if (audio_service_pending) {
                    service_audio();
                    audio_service_pending = false;
                }
                // Input/config work was deliberately skipped in the IRQ
                // callback; service it now at the same safe boundary.
                pump_host_input();
                if (!host_quit)
                    finish_presentation_pacing(two_x_deferred, true,
                                               deferred_pace_frames);
                if (args.frames >= 0 && frames_presented >= args.frames)
                    host_quit = true;
            }
            // An IRQ callback must never unwind the handler. A close/--frames
            // request is observed by the next mainline callback.
            return !in_irq && host_quit;
        });
    }

    const bool open_ended = args.window || args.frames >= 0 || cycle_input_replay;
    const int step_budget = open_ended
        ? (args.steps > 16 ? args.steps : std::numeric_limits<int>::max() / 2)
        : args.steps;

    // Headless savestate load (--load-state <path>): boot fresh from the BIOS
    // reset, then restore a saved gameplay state before stepping. Lets a
    // non-windowed run jump straight to gameplay (e.g. to exercise a mid-run
    // self-heal at a deep-gameplay finder gap) without driving blind input
    // through the intro. do_savestate_load realigns the frame counter and
    // re-origins the fingerprint clock at the load point.
    if (!args.load_state.empty()) {
        std::string e;
        if (do_savestate_load(args.load_state, e)) {
            win.reset_audio();
            std::printf("savestate_loaded path=\"%s\" pc=0x%08x frame=%llu\n",
                        args.load_state.c_str(), g_cpu.R[15],
                        static_cast<unsigned long long>(ppu.frame_count()));
            std::fflush(stdout);
        } else {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] --load-state \"%s\" failed: %s\n",
                         args.load_state.c_str(), e.c_str());
            gbarecomp::overlay_loader_shutdown();
            runtime_shutdown();
            return 1;
        }
    }

    // Input replay's paired starting state (see the "# state=" header
    // written by GBARECOMP_INPUT_RECORD below): load it now, after any
    // explicit --load-state above, so an explicit --load-state always wins
    // and a bare replay still gets the exact state the recording began
    // from. Recorded frame indices are only valid relative to this point.
    if (input_replay_requested && args.load_state.empty() &&
        !input_replay_state_path.empty()) {
        std::string e;
        if (do_savestate_load(input_replay_state_path, e)) {
            win.reset_audio();
            std::printf(
                "input_replay_state_loaded path=\"%s\" pc=0x%08x frame=%llu\n",
                input_replay_state_path.c_str(), g_cpu.R[15],
                static_cast<unsigned long long>(ppu.frame_count()));
            std::fflush(stdout);
        } else {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] input replay paired state "
                         "\"%s\" failed to load: %s\n",
                         input_replay_state_path.c_str(), e.c_str());
            gbarecomp::overlay_loader_shutdown();
            runtime_shutdown();
            return 1;
        }
    }

    // Input recording's starting point: save a savestate next to the trace
    // (same base name, see input_record_state_path above) now that any
    // --load-state above has already been applied, so replay's mirror load
    // just above restores the exact same starting point. Header is written
    // only after the save succeeds.
    if (input_record_requested) {
        std::string e;
        if (!do_savestate_save(input_record_state_path, e)) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] could not save paired starting "
                         "state \"%s\" for input recording: %s\n",
                         input_record_state_path.c_str(), e.c_str());
            runtime_shutdown();
            return 1;
        }
        input_record_stream << "# gbarecomp-keyinput-v1\n";
        input_record_stream << "# state=" << input_record_state_path << "\n";
        input_record_stream << "# frame,keyinput_active_low\n";
        input_record_stream.flush();
        if (!args.quiet) {
            std::printf("input_record=ENABLED path=\"%s\" state=\"%s\"\n",
                        input_record_env, input_record_state_path.c_str());
        }
    }

    // A deterministic demo-input driver for headless runs. It is opt-in via
    // GBARECOMP_DEMO_INPUT.
    //
    // Why: a headless run with no input idles on the title or file-select
    // screen. It never reaches the gameplay code that is heavy in indirect
    // dispatch (for example the genuine finder gaps that self-heal surfaces).
    //
    // What it does: it synthesizes a reproducible, frame-indexed button track.
    //   - Each button is held 6 frames, then released for 6 (edge-triggered
    //     menus need the release).
    //   - Start and A cycle to clear menus and select the loaded save.
    //   - Directions and B move and interact in the world.
    // It is ported from tools/bios_smoke (Stage 0.2), so the input is
    // identical in the interpreter profiler and in this recompiled runtime.
    // It has no effect on --window (the host keyboard wins) or on
    // verify/oracle runs.
    //
    // GBARECOMP_DEMO_INPUT modes:
    //   - unset: off.
    //   - "walk": a sustained-direction walker from reset.
    //   - "campaign": the menu/cutscene track until gameplay, then the walker.
    //   - any other value: the menu/masher track.
    const char* demo_env = std::getenv("GBARECOMP_DEMO_INPUT");
    const bool demo_input = !args.window && demo_env != nullptr;
    const bool demo_walk = demo_env && std::strcmp(demo_env, "walk") == 0;
    const bool demo_campaign =
        demo_env && std::strcmp(demo_env, "campaign") == 0;
    auto demo_keyinput_for_frame = [](uint64_t frame) -> uint16_t {
        enum : uint16_t {
            KEY_A = 1u << 0, KEY_B = 1u << 1, KEY_START = 1u << 3,
            KEY_RIGHT = 1u << 4, KEY_LEFT = 1u << 5,
            KEY_UP = 1u << 6, KEY_DOWN = 1u << 7,
        };
        static const uint16_t kButtons[] = {
            KEY_START, KEY_A, KEY_A, KEY_DOWN, KEY_A, KEY_RIGHT,
            KEY_B, KEY_A, KEY_LEFT, KEY_A, KEY_UP, KEY_B,
        };
        if (((frame / 6) & 1u) != 0u) return 0x03FFu;  // release phase
        const uint16_t btn = kButtons[(frame / 12) %
            (sizeof(kButtons) / sizeof(kButtons[0]))];
        return static_cast<uint16_t>(0x03FFu & ~btn);  // KEYINPUT active-low
    };
    // Walk track: HOLD one direction long enough to cross a screen (~180
    // frames at ~1px/frame over a 240px screen), cycling R/D/L/U so the
    // player wanders through screen transitions in every direction. A brief
    // A tap every 60 frames dismisses incidental text / transition prompts.
    auto walk_keyinput_for_frame = [](uint64_t frame) -> uint16_t {
        enum : uint16_t {
            KEY_A = 1u << 0, KEY_RIGHT = 1u << 4, KEY_LEFT = 1u << 5,
            KEY_UP = 1u << 6, KEY_DOWN = 1u << 7,
        };
        static const uint16_t kDirs[] = { KEY_RIGHT, KEY_DOWN, KEY_LEFT, KEY_UP };
        constexpr uint64_t kHold = 180;
        uint16_t btn = kDirs[(frame / kHold) % 4];
        if ((frame % 60) < 2) btn |= KEY_A;
        return static_cast<uint16_t>(0x03FFu & ~btn);  // KEYINPUT active-low
    };
    uint64_t demo_last_frame = ~uint64_t{0};

    // Headless --frames is a count of frames to run from where we start, not
    // an absolute PPU frame index, so a --load-state run executes args.frames
    // more frames past the restored frame counter instead of breaking on the
    // first step when the loaded index already exceeds the cap.
    const uint64_t headless_base_frame = ppu.frame_count();

    int dispatches_since_pump = 0;
    // Battery-save auto-flush debounce (see the loop body). ~1 s at 59.7 Hz.
    constexpr uint64_t kSaveFlushIntervalFrames = 60;
    uint64_t save_last_flush_frame = ppu.frame_count();
    if (cycle_input_replay && taken != replay_start_dispatch) {
        std::fprintf(stderr, "[gbarecomp:runtime] report replay checkpoint does not match input history\n");
        gbarecomp::overlay_loader_shutdown();
        runtime_shutdown();
        return 1;
    }
    if (input_replay_requested) apply_input_replay();
    if (args.window) pump_host_input();

    for (int i = 0; i < step_budget && !host_quit; ++i) {
        // Paused: hold the guest still, keep the window alive (input pump,
        // re-present, ~100 Hz idle). Applies to windowed play only.
        while ((host_paused || quit_confirmation_pending) && !host_quit && args.window &&
               g_requested_exit_code.load() < 0) {
            const auto pause_loop_start = std::chrono::steady_clock::now();
            pump_host_input();
            sync_resize_driven_view();
            if (view_redraw_pending) {
                // Repaint the frozen guest state at its new stride. Do not
                // advance the guest or capture another rewind snapshot.
                ppu.render(live_fb.data(), bus.io().read16(0x000),
                           bus.io().raw(), bus.vram_ptr(), bus.oam_ptr(),
                           bus.pal_ptr());
                gbarecomp::invoke_frame_present_override_hook(
                    live_fb.data(), ppu.render_width(), ppu.render_height());
                finish_report_savestates(win);
                view_redraw_pending = false;
            }
            if (opts.paused_overlay && live_fb.size() >= ppu.render_bytes()) {
                // A game-owned menu paints over a copy, so the frozen frame
                // itself stays clean for the next repaint and for unpause.
                paused_fb.assign(live_fb.begin(), live_fb.end());
                opts.paused_overlay(paused_fb.data(), ppu.render_width(),
                                    ppu.render_height());
                win.present(paused_fb.data());
            } else {
                win.present(live_fb.data());
            }
            // Idle at most 10 ms per loop, counting the present: with vsync
            // the present already waits for the display, and a further fixed
            // 10 ms made each loop miss a refresh whenever the menu took
            // over 6.7 ms to draw (Galaxy Tab A9+: about 45 fps with the
            // phone menu open, 27 Nov 2026).
            const auto pause_loop_used =
                std::chrono::steady_clock::now() - pause_loop_start;
            if (pause_loop_used < std::chrono::milliseconds(10))
                std::this_thread::sleep_for(std::chrono::milliseconds(10) -
                                            pause_loop_used);
        }
        if (g_requested_exit_code.load() >= 0) host_quit = true;
        if (host_quit) break;
        if (cycle_input_replay && taken >= replay_end_dispatch) {
            std::printf("report_replay_finished dispatch=%llu late_input_rows=%u unused_input_rows=%zu\n",
                        replay_end_dispatch, report_replay_late_events,
                        input_replay_events.size() - input_replay_index - (replay_event_applied ? 1 : 0));
            break;
        }
        if (detailed_reports) maintain_report_checkpoints(win);
        if (!step_once()) break;
        finish_report_savestates(win);
        audio_service_pending = false;
        service_audio();
        // GBARECOMP_MEM_DUMP=<frame>:<path>: once the guest reaches that
        // frame, EWRAM, IWRAM, IO (0x400), palette, VRAM and OAM back to
        // back. Bench diagnostic for finding where a game keeps things.
        {
            static const char* mem_dump = std::getenv("GBARECOMP_MEM_DUMP");
            static unsigned long long mem_dump_at =
                mem_dump ? std::strtoull(mem_dump, nullptr, 0) : ~0ull;
            if (mem_dump && ppu.frame_count() >= mem_dump_at) {
                mem_dump_at = ~0ull;
                const char* colon = std::strchr(mem_dump, ':');
                if (FILE* f = colon ? std::fopen(colon + 1, "wb") : nullptr) {
                    std::fwrite(bus.ewram_ptr(), 1, 0x40000, f);
                    std::fwrite(bus.iwram_ptr(), 1, 0x8000, f);
                    for (uint32_t a = 0; a < 0x400u; a += 2) {
                        const uint16_t v = bus.read16(0x04000000u + a);
                        std::fwrite(&v, 2, 1, f);
                    }
                    std::fwrite(bus.pal_ptr(), 1, 0x400, f);
                    std::fwrite(bus.vram_ptr(), 1, 0x18000, f);
                    std::fwrite(bus.oam_ptr(), 1, 0x400, f);
                    std::fclose(f);
                }
            }
        }
        if (input_replay_requested) {
            apply_input_replay();
        } else if (demo_input) {
            const uint64_t fc = ppu.frame_count();
            if (fc != demo_last_frame) {
                demo_last_frame = fc;
                // The opening cutscene reaches controllable gameplay near
                // frame 9000 under the deterministic menu/dialogue track.
                // "campaign" switches there to sustained movement so static
                // discovery covers actual rooms instead of repeatedly opening
                // the status menu. This is input-only test orchestration: no
                // guest state or timing is injected.
                constexpr uint64_t kCampaignWalkStart = 9000;
                const uint16_t keys = demo_walk
                    ? walk_keyinput_for_frame(fc)
                    : (demo_campaign && fc >= kCampaignWalkStart)
                        ? walk_keyinput_for_frame(fc - kCampaignWalkStart)
                        : demo_keyinput_for_frame(fc);
                bus.io().set_keyinput(keys);
            }
        }
        if (args.window) {
            ++dispatches_since_pump;
            if (dispatches_since_pump >= 512) {
                pump_host_input();
                dispatches_since_pump = 0;
            }
            uint64_t frame = ppu.frame_count();
            if (frame != last_presented_frame) {
                gbarecomp::HostProfPhaseScope _hp_render(gbarecomp::kHpRender);
                gbarecomp::overlay_note_frame(frame);
                // Report every emulated guest frame, even when Turbo's
                // presentation decimator skips its visible frame.
                win.set_guest_frame(frame);
                const uint64_t fp_t0 = FramePhaseRing::now_ns();
                // Decided already (before this frame rendered a single
                // scanline) by the frame-render-gate hook installed above;
                // do NOT call the stateful decimator a second time here.
                const bool turbo_do_present = turbo_frame_should_present;
                const bool view_changed = sync_resize_driven_view();
                // Pace the visible boundary, not the work after it. Waiting
                // after SDL_RenderPresent kept the callback exits regular but
                // allowed variable guest/render cost to move each actual
                // present by 1-3 ms, producing alternating long/short gaps.
                // present_first() pays the 1x waits just before its present
                // (see pay_present_pace). Owed whether or not interpolation
                // is requested: a frame that cannot interpolate presents once
                // and must still be paced.
                const bool two_x = present_paced(frame, view_changed,
                                                 turbo_do_present,
                                                 frames_to_pace(frame));
                finish_report_savestates(win);
                const uint32_t pre_pacer_us = present_pace_waited_us;
                if (fast_forward_active) {
                    if (turbo_do_present) ++turbo_presented_frames;
                    else ++turbo_skipped_frames;
                }
                const uint64_t fp_t1 = FramePhaseRing::now_ns();
                // Framedump (capture runs only) is attributed to present_us.
                if (framedump_dir && frame >= framedump_start &&
                    framedump_written < framedump_max) {
                    char p[512];
                    std::snprintf(p, sizeof(p), "%s/f_%06llu.png", framedump_dir,
                                  static_cast<unsigned long long>(frame));
                    write_png(p, live_fb.data(), ppu.render_width(),
                              ppu.render_height());
                    if (++framedump_written >= framedump_max) host_quit = true;
                }
                const uint64_t fp_t2 = FramePhaseRing::now_ns();
                const uint64_t fp_t3 = FramePhaseRing::now_ns();
                pump_host_input();
                const uint64_t fp_t4 = FramePhaseRing::now_ns();
                dispatches_since_pump = 0;
                last_presented_frame = frame;
                ++frames_presented;
                if (args.frames >= 0 && frames_presented >= args.frames) {
                    host_quit = true;
                }
                // Pace to real GBA time. Decoupled from monitor vsync;
                // hold Tab to uncap (fast-forward).
                // 1x was paced immediately before the visible present above.
                // The 2x path still owes its midpoint/endpoint waits here.
                finish_presentation_pacing(two_x, two_x);
                frame_phase.record(frame, fp_t0, fp_t1, fp_t2, fp_t3, fp_t4,
                                   FramePhaseRing::now_ns(),
                                   dispatch_frame_attribution, cost_probe_on,
                                   pre_pacer_us,
                                   host_pump_valid ? &last_host_events : nullptr);
                host_pump_valid = false;
            }
        }
        // Differential-oracle WRAM trace fires on frame advance in BOTH windowed
        // and headless modes (the present block above only runs windowed).
        if (wram_trace_log) {
            uint64_t fc_now = ppu.frame_count();
            if (fc_now != wram_last_traced) {
                wram_last_traced = fc_now;
                wram_trace_tick();
            }
        }
        // Save resilience: flush the battery save to disk shortly AFTER the
        // game writes it, not only on a clean exit. Without this, a crash or a
        // forced kill loses the whole session's progress (hours, for an RPG).
        // With it, at most about 1 s of save activity is at risk.
        //   - It is dirty-gated, so idle play never writes.
        //   - It is debounced by frame count, so a completed in-game save
        //     reaches disk within about 1 s, and a multi-sector flash write
        //     is not hammered every frame.
        // flush_save() writes atomically and clears the dirty flag. This runs
        // on the game/step thread in both windowed and headless loops. The
        // separate TCP debug path keeps its exit-only flush.
        if (bus.save().dirty() || bus.save().extension_dirty()) {
            uint64_t fc_now = ppu.frame_count();
            if (fc_now - save_last_flush_frame >= kSaveFlushIntervalFrames) {
                flush_save();
                save_last_flush_frame = fc_now;
            }
        }
        if (!args.window && args.frames >= 0 &&
            ppu.frame_count() - headless_base_frame >=
                static_cast<uint64_t>(args.frames)) {
            break;
        }
    }
    // Drop the present-in-place hook before the captured runner locals (win,
    // pacer, live_fb, …) go out of scope at function return.
    runtime_set_guest_step_boundary_hook(nullptr);
    if (audio_tap) std::fclose(audio_tap);
    runtime_set_frame_present_hook(nullptr);
    gbarecomp::runtime_set_frame_render_gate_hook(nullptr);
    frame_phase.print_summary(FramePhaseRing::now_ns());
    frame_phase.dump();  // HP-002: flush the phase ring (env-gated CSV)
    // HP-002: flush the always-on MMIO write ring (gba_io.cpp) to CSV.
    // GBARECOMP_MMIO_DUMP=<path>. Offline analysis derives the scanline of
    // each write as (cycle % 280896) / 1232: e.g. histogramming BG scroll
    // writes by VCOUNT to find mid-frame updates that shear the display.
    if (const char* mmio_dump = std::getenv("GBARECOMP_MMIO_DUMP")) {
        if (*mmio_dump) {
            std::FILE* f = std::fopen(mmio_dump, "w");
            if (f) {
                std::fprintf(f, "idx,cycle,pc,addr,value,size\n");
                const uint64_t oldest = gba::gba_mmio_cap_oldest();
                const uint64_t total = gba::gba_mmio_cap_total();
                gba::MmioCapEntry buf[1024];
                for (uint64_t at = oldest; at < total;) {
                    uint64_t first = 0;
                    const std::size_t got = gba::gba_mmio_cap_query(
                        at, 1024, buf, first);
                    if (!got) break;
                    for (std::size_t i = 0; i < got; ++i) {
                        std::fprintf(f, "%llu,%llu,0x%08x,0x%08x,0x%x,%u\n",
                            static_cast<unsigned long long>(first + i),
                            static_cast<unsigned long long>(buf[i].cycle),
                            buf[i].pc, buf[i].addr, buf[i].value,
                            buf[i].size);
                    }
                    at = first + got;
                }
                std::fclose(f);
                std::fprintf(stderr,
                    "[mmio-dump] wrote %llu..%llu -> %s\n",
                    static_cast<unsigned long long>(oldest),
                    static_cast<unsigned long long>(total), mmio_dump);
            }
        }
    }
    if (args.window) win.close();

    if (turbo_presented_frames || turbo_skipped_frames) {
        std::fprintf(stderr,
                     "[turbo-present] presented=%llu skipped=%llu\n",
                     turbo_presented_frames, turbo_skipped_frames);
    }

    bool save_ok = flush_save();

    if (!args.dump_bmp.empty() || !args.dump_png.empty()) {
        std::vector<uint8_t> fb(ppu.render_bytes(), 0);
        if (ppu.has_latched_framebuffer()) {
            std::memcpy(fb.data(), ppu.latched_framebuffer(), fb.size());
        } else {
            ppu.render(fb.data(), bus.io().read16(0x000), bus.io().raw(),
                       bus.vram_ptr(), bus.oam_ptr(), bus.pal_ptr());
        }
        // Bench captures include the same game menus as the displayed frame.
        gbarecomp::invoke_frame_present_override_hook(
            fb.data(), ppu.render_width(), ppu.render_height());
        if (!args.dump_bmp.empty() &&
            !write_bmp(args.dump_bmp, fb.data(), ppu.render_width(),
                       ppu.render_height())) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] failed to write %s\n",
                         args.dump_bmp.c_str());
        }
        if (!args.dump_png.empty() &&
            !write_png(args.dump_png, fb.data(), ppu.render_width(),
                       ppu.render_height())) {
            std::fprintf(stderr,
                         "[gbarecomp:runtime] failed to write %s\n",
                         args.dump_png.c_str());
        }
    }

    std::printf("\nfinal_pc=0x%08x unmapped=%zu io_unhandled=%zu "
                "steps=%llu cycles=%llu ppu_vcount=%u ppu_frames=%llu "
                "frames_presented=%d\n",
                g_cpu.R[15], bus.unmapped_count(),
                bus.io().unmapped_count(),
                static_cast<unsigned long long>(taken),
                static_cast<unsigned long long>(cycles_elapsed),
                static_cast<unsigned>(ppu.vcount()),
                static_cast<unsigned long long>(ppu.frame_count()),
                frames_presented);
    std::printf("pal_nonzero=%zu/1024 vram_nonzero=%zu/98304 "
                "oam_nonzero=%zu/1024\n",
                count_nonzero(bus.pal_ptr(), 1024),
                count_nonzero(bus.vram_ptr(), 96 * 1024),
                count_nonzero(bus.oam_ptr(), 1024));
    if (interpolation_midpoint_frames || interpolation_degraded_frames) {
        std::printf("frame_interpolation_midpoints=%llu "
                    "frame_interpolation_fallbacks=%llu\n",
                    interpolation_midpoint_frames,
                    interpolation_degraded_frames);
        for (const auto& stat : interpolation_fallback_stats) {
            if (stat.count != 0) {
                std::printf("frame_interpolation_fallback_reason=%s count=%llu\n",
                            stat.reason, stat.count);
            }
        }
    }
    // Rasteriser share of wall time. Frame interpolation re-runs render() for
    // each intermediate frame WITHOUT re-running guest logic, so this number,
    // not total throughput, is what decides whether interpolation is
    // affordable. Works headless, unlike the windowed frame-phase ring.
    {
        const std::uint64_t rns = gba::gba_ppu_render_ns();
        const std::uint64_t rfr = gba::gba_ppu_render_frames();
        if (rfr) {
            std::printf("ppu_render_total_ms=%.1f scanlines=%llu "
                        "per_frame_us=%.1f\n",
                        rns / 1e6,
                        static_cast<unsigned long long>(rfr),
                        (rns / 1000.0) / (static_cast<double>(rfr) / 160.0));
        }
    }


    gbarecomp::overlay_loader_shutdown();  // join worker + drain before banner
    emit_exit_diagnostics();
    runtime_shutdown();
    if (!save_ok) return 1;
    const int requested = g_requested_exit_code.load();
    return requested >= 0 ? requested : 0;
}

}  // namespace gbarecomp
