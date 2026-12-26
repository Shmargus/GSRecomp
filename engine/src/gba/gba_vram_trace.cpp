#include "gba_vram_trace.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "gba_io.h"
#include "env_flag.h"
#include "game_exit.h"
#include "game_ram_layout.h"
#include "bus.h"

extern "C" unsigned long long g_runtime_cycles;
extern "C" unsigned long long runtime_current_frame();

namespace gba::vram_trace {
namespace {

DmaDescriptorObserver g_dma_descriptor_observer = nullptr;
OamShadowWriteObserver g_oam_shadow_write_observer = nullptr;
OamShadowWriteRangePredicate g_oam_shadow_write_range_predicate = nullptr;

std::uint16_t load16(const std::uint8_t* io, std::uint32_t off) {
    return static_cast<std::uint16_t>(io[off] |
                                      (std::uint16_t(io[off + 1u]) << 8));
}

bool dma_trace_bounds(std::uint32_t destination, std::uint32_t step,
                      std::uint32_t units, std::uint32_t dest_control,
                      std::uint32_t& first, std::uint32_t& last) {
    if (step == 0u || units == 0u) return false;
    const std::uint64_t span = static_cast<std::uint64_t>(step) * units;
    std::uint64_t lo = destination;
    std::uint64_t hi = destination;
    if (dest_control == 1u) {
        lo = destination >= span - step
            ? static_cast<std::uint64_t>(destination) - (span - step)
            : 0u;
        hi = static_cast<std::uint64_t>(destination) + step;
    } else if (dest_control == 2u) {
        hi = static_cast<std::uint64_t>(destination) + step;
    } else {
        hi = static_cast<std::uint64_t>(destination) + span;
    }
    if (lo > 0xFFFFFFFFull || hi > 0xFFFFFFFFull) return false;
    first = static_cast<std::uint32_t>(lo);
    last = static_cast<std::uint32_t>(hi);
    return true;
}

std::uint16_t bgcnt(const std::uint8_t* io, unsigned bg) {
    return load16(io, IoReg::BG0CNT + bg * 2u);
}

// ---- spell-effect canvas trace (GSR_EFFECT_TRACE) -------------------------
//
// Golden Sun does not store its spell effects as tile art. It paints each
// frame's effect in software into an affine background's character block,
// using that block as a 128x128 8-bit canvas.
//   - BG2's map holds 256 distinct tile ids, 0..255, one each.
//   - The 16 KB behind it differs on every one of the six captured effect
//     frames.
// The hardware then stretches that canvas 2x horizontally across the console's
// 240-pixel screen. That is why a widened view shows the effect stopping in a
// straight line: the canvas is only as wide as the old screen, and the artwork
// runs to its edge.
//
// This trace exists to answer whether a wider canvas is worth building. It
// reports two things per frame:
//
//   * WHO paints. The writer PCs are guest ROM addresses, so each one can be
//     looked up in the symbol corpus and the routine's coordinate arithmetic
//     read directly -- that is what says whether the 128 is a constant that
//     can be widened or a shape baked through the whole routine.
//   * WHERE inside the canvas each writer lands, as a per-frame column
//     histogram. A painter that CLAMPS what it cannot fit shows up as a spike
//     on column 0 or the last column; one that drops it shows a normal
//     profile under artwork that is solid at the edge.
//
// Payload-free, like every other stream in this file: writer PC, byte counts
// and canvas coordinates only, never guest bytes.
//
// Rows are aggregated per frame per writer rather than one per store. The
// painter issues thousands of stores a frame and the question is which
// routines paint and how far they reach, not the order of the stores -- an
// unaggregated row per store would be both unreadable and slow enough to
// change what is being measured.
bool g_effect_env_read = false;
bool g_effect_enabled = false;
bool g_effect_open_failed = false;
bool g_effect_atexit_registered = false;
std::FILE* g_effect_writers_file = nullptr;
std::FILE* g_effect_columns_file = nullptr;
std::string g_effect_writers_buffer;
std::string g_effect_columns_buffer;
std::uint64_t g_effect_writer_rows = 0;
std::uint64_t g_effect_column_rows = 0;

// Budgets. They are sized as "how much answer is enough", not tuned to a
// measurement: a few minutes of battles at 60 Hz, with room for every writer
// in each frame.
constexpr std::uint64_t kEffectMaxWriterRows = 200000ull;
constexpr std::uint64_t kEffectMaxColumnRows = 40000ull;
constexpr unsigned kEffectMaxWriters = 48u;
constexpr unsigned kEffectMaxColumns = 256u;

struct EffectWriter {
    std::uint32_t pc = 0;
    std::uint8_t kind = 0;   // 0 CPU store, 1 DMA descriptor
    std::uint8_t layer = 0;
    std::uint32_t writes = 0;
    std::uint32_t bytes = 0;
    std::uint32_t min_col = 0xFFFFFFFFu;
    std::uint32_t max_col = 0;
    std::uint32_t min_row = 0xFFFFFFFFu;
    std::uint32_t max_row = 0;
};

EffectWriter g_effect_writers[kEffectMaxWriters];
unsigned g_effect_writer_used = 0;
std::uint32_t g_effect_columns[kEffectMaxColumns] = {};
bool g_effect_frame_open = false;
unsigned long long g_effect_frame = 0;
std::uint32_t g_effect_base = 0;
std::uint32_t g_effect_px = 0;
unsigned g_effect_layer = 0;
std::uint16_t g_effect_dispcnt = 0;
std::uint16_t g_effect_bgcnt = 0;
int g_effect_pa = 0;
int g_effect_ref_x = 0;

bool effect_trace_enabled() {
    // Called on every VRAM write, so the environment is read once, not per
    // call. A getenv per write was measured at 11.5% of host samples in an
    // Earthquake profile.
    if (!g_effect_env_read) {
        g_effect_env_read = true;
        g_effect_enabled = gbarecomp::env_flag("GSR_EFFECT_TRACE");
    }
    return g_effect_enabled;
}

void flush_effect_files() {
    if (g_effect_writers_file && !g_effect_writers_buffer.empty()) {
        std::fwrite(g_effect_writers_buffer.data(), 1,
                    g_effect_writers_buffer.size(), g_effect_writers_file);
        g_effect_writers_buffer.clear();
        std::fflush(g_effect_writers_file);
    }
    if (g_effect_columns_file && !g_effect_columns_buffer.empty()) {
        std::fwrite(g_effect_columns_buffer.data(), 1,
                    g_effect_columns_buffer.size(), g_effect_columns_file);
        g_effect_columns_buffer.clear();
        std::fflush(g_effect_columns_file);
    }
}

void effect_emit_frame();

void flush_effect_at_exit() {
    effect_emit_frame();
    flush_effect_files();
}

// Numbered like the frame dumps so a second capture session cannot
// silently overwrite the first one that was captured.
bool ensure_effect_files() {
    if (g_effect_open_failed) return false;
    if (g_effect_writers_file && g_effect_columns_file) return true;
    for (unsigned n = 1; n <= 999u; ++n) {
        char writers[128];
        char columns[128];
        std::snprintf(writers, sizeof writers,
                      "logs/effect_canvas_writers_%03u.csv", n);
        std::snprintf(columns, sizeof columns,
                      "logs/effect_canvas_columns_%03u.csv", n);
        std::FILE* probe = std::fopen(writers, "rb");
        if (probe) { std::fclose(probe); continue; }
        g_effect_writers_file = std::fopen(writers, "wb");
        g_effect_columns_file = std::fopen(columns, "wb");
        if (!g_effect_writers_file || !g_effect_columns_file) break;
        std::fputs("frame,layer,canvas_base,canvas_px,kind,pc,writes,bytes,"
                   "min_col,max_col,min_row,max_row,dispcnt,bgcnt,pa,ref_x\n",
                   g_effect_writers_file);
        std::fputs("frame,canvas_px,counts_by_column\n", g_effect_columns_file);
        std::fprintf(stderr, "[effect-trace] writing %s and %s\n", writers,
                     columns);
        if (!g_effect_atexit_registered) {
            g_effect_atexit_registered = true;
            gbarecomp::at_game_exit(&flush_effect_at_exit);
        }
        return true;
    }
    if (g_effect_writers_file) std::fclose(g_effect_writers_file);
    if (g_effect_columns_file) std::fclose(g_effect_columns_file);
    g_effect_writers_file = nullptr;
    g_effect_columns_file = nullptr;
    g_effect_open_failed = true;
    std::fprintf(stderr,
                 "[effect-trace] could not open logs/effect_canvas_*.csv; is "
                 "there a logs directory beside the game?\n");
    return false;
}

void effect_reset_frame() {
    g_effect_writer_used = 0;
    for (unsigned i = 0; i < kEffectMaxColumns; ++i) g_effect_columns[i] = 0u;
    g_effect_frame_open = false;
}

void effect_emit_frame() {
    if (!g_effect_frame_open) return;
    if (!ensure_effect_files()) { effect_reset_frame(); return; }
    char line[384];
    for (unsigned i = 0; i < g_effect_writer_used; ++i) {
        if (g_effect_writer_rows >= kEffectMaxWriterRows) break;
        const EffectWriter& w = g_effect_writers[i];
        const int written = std::snprintf(
            line, sizeof line,
            "%llu,%u,0x%08X,%u,%s,0x%08X,%u,%u,%u,%u,%u,%u,0x%04X,0x%04X,"
            "%d,%d\n",
            static_cast<unsigned long long>(g_effect_frame),
            static_cast<unsigned>(w.layer), g_effect_base, g_effect_px,
            w.kind ? "dma" : "cpu", w.pc, w.writes, w.bytes, w.min_col,
            w.max_col, w.min_row, w.max_row,
            static_cast<unsigned>(g_effect_dispcnt),
            static_cast<unsigned>(g_effect_bgcnt), g_effect_pa,
            g_effect_ref_x);
        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof line)
            continue;
        g_effect_writers_buffer.append(line, static_cast<std::size_t>(written));
        ++g_effect_writer_rows;
    }
    if (g_effect_column_rows < kEffectMaxColumnRows) {
        const unsigned span =
            g_effect_px < kEffectMaxColumns ? g_effect_px : kEffectMaxColumns;
        char head[64];
        const int n = std::snprintf(
            head, sizeof head, "%llu,%u",
            static_cast<unsigned long long>(g_effect_frame), g_effect_px);
        if (n > 0) {
            g_effect_columns_buffer.append(head, static_cast<std::size_t>(n));
            for (unsigned c = 0; c < span; ++c) {
                char cell[16];
                const int m =
                    std::snprintf(cell, sizeof cell, ",%u", g_effect_columns[c]);
                if (m > 0)
                    g_effect_columns_buffer.append(cell,
                                                   static_cast<std::size_t>(m));
            }
            g_effect_columns_buffer.append("\n", 1);
            ++g_effect_column_rows;
        }
    }
    effect_reset_frame();
    // One frame's worth of rows is small, and a capture session ends with the
    // player closing the game, which is not always a clean exit. Flush per
    // frame so a hard close still leaves everything they played for on disk.
    flush_effect_files();
}

// The canvas is the affine layer's CHARACTER block, and both its base and its
// size come from BGCNT live -- never a remembered address, because the game
// moves both between spells. An affine map is (128 << size_code) pixels
// square at one byte per pixel, so the block spans px*px bytes.
bool effect_canvas_hit(const std::uint8_t* io, std::uint32_t address,
                       std::uint64_t size, unsigned* layer_out,
                       std::uint32_t* base_out, std::uint32_t* px_out) {
    const std::uint16_t dispcnt = load16(io, IoReg::DISPCNT);
    const unsigned mode = dispcnt & 7u;
    if (mode != 1u && mode != 2u) return false;
    const unsigned last_bg = (mode == 1u) ? 2u : 3u;
    for (unsigned bg = 2u; bg <= last_bg; ++bg) {
        if ((dispcnt & (0x100u << bg)) == 0u) continue;
        const std::uint16_t cnt = bgcnt(io, bg);
        const std::uint32_t base = static_cast<std::uint32_t>(
            0x06000000u + ((cnt >> 2) & 3u) * 0x4000u);
        const std::uint32_t px = 128u << ((cnt >> 14) & 3u);
        const std::uint64_t first = address;
        const std::uint64_t last = first + size;
        const std::uint64_t block_first = base;
        const std::uint64_t block_last =
            block_first + static_cast<std::uint64_t>(px) * px;
        if (first < block_last && last > block_first) {
            *layer_out = bg;
            *base_out = base;
            *px_out = px;
            return true;
        }
    }
    return false;
}

void effect_note(const std::uint8_t* io, std::uint8_t kind, std::uint32_t pc,
                 std::uint32_t address, std::uint64_t size) {
    if (!effect_trace_enabled() || size == 0u) return;
    unsigned layer = 0u;
    std::uint32_t base = 0u;
    std::uint32_t px = 0u;
    if (!effect_canvas_hit(io, address, size, &layer, &base, &px)) return;

    const unsigned long long frame = runtime_current_frame();
    if (g_effect_frame_open && frame != g_effect_frame) effect_emit_frame();
    if (!g_effect_frame_open) {
        g_effect_frame_open = true;
        g_effect_frame = frame;
    }

    // Frame-level context. Re-read per write so the frame records the state
    // the painter actually ran under rather than a stale first value.
    g_effect_layer = layer;
    g_effect_base = base;
    g_effect_px = px;
    g_effect_dispcnt = load16(io, IoReg::DISPCNT);
    g_effect_bgcnt = bgcnt(io, layer);
    const std::uint32_t param = 0x20u + (layer - 2u) * 0x10u;  // BG2PA/BG3PA
    const std::uint16_t pa_raw = load16(io, param);
    g_effect_pa = pa_raw >= 0x8000u ? static_cast<int>(pa_raw) - 0x10000
                                    : static_cast<int>(pa_raw);
    const std::uint32_t ref = 0x28u + (layer - 2u) * 0x10u;    // BG2X/BG3X
    std::uint32_t ref_raw =
        static_cast<std::uint32_t>(load16(io, ref)) |
        (static_cast<std::uint32_t>(load16(io, ref + 2u)) << 16);
    ref_raw &= 0x0FFFFFFFu;  // the reference is 28 bits
    g_effect_ref_x = (ref_raw & 0x08000000u)
                         ? static_cast<int>(ref_raw) - 0x10000000
                         : static_cast<int>(ref_raw);

    // Canvas coordinates. The block is a run of 8x8 tiles in map order, which
    // is what makes it a canvas rather than a tile set: tile k sits at cell k.
    const std::uint64_t clipped_first = address > base ? address : base;
    const std::uint64_t block_last =
        static_cast<std::uint64_t>(base) + static_cast<std::uint64_t>(px) * px;
    std::uint64_t clipped_last = static_cast<std::uint64_t>(address) + size;
    if (clipped_last > block_last) clipped_last = block_last;
    if (clipped_last <= clipped_first) return;

    const std::uint32_t tiles_across = px >> 3;
    auto column_of = [&](std::uint64_t at) {
        const std::uint32_t off = static_cast<std::uint32_t>(at - base);
        const std::uint32_t tile = off >> 6;
        return (tile % tiles_across) * 8u + (off & 7u);
    };
    auto row_of = [&](std::uint64_t at) {
        const std::uint32_t off = static_cast<std::uint32_t>(at - base);
        const std::uint32_t tile = off >> 6;
        return (tile / tiles_across) * 8u + ((off >> 3) & 7u);
    };
    const std::uint32_t first_col = column_of(clipped_first);
    const std::uint32_t last_col = column_of(clipped_last - 1u);
    const std::uint32_t first_row = row_of(clipped_first);
    const std::uint32_t last_row = row_of(clipped_last - 1u);
    const std::uint32_t lo_col = first_col < last_col ? first_col : last_col;
    const std::uint32_t hi_col = first_col < last_col ? last_col : first_col;
    const std::uint32_t lo_row = first_row < last_row ? first_row : last_row;
    const std::uint32_t hi_row = first_row < last_row ? last_row : first_row;

    // A CPU store spans at most four bytes, so counting its columns exactly
    // is cheap. A DMA can cover the whole canvas, and counting every column
    // of it would drown the histogram in one descriptor, so a bulk transfer
    // is recorded as one touch at each end of its reach. The writer row's
    // min/max columns still carry the whole span.
    if (kind == 0u) {
        for (std::uint64_t at = clipped_first; at < clipped_last; ++at) {
            const std::uint32_t c = column_of(at);
            if (c < kEffectMaxColumns) ++g_effect_columns[c];
        }
    } else {
        if (lo_col < kEffectMaxColumns) ++g_effect_columns[lo_col];
        if (hi_col != lo_col && hi_col < kEffectMaxColumns)
            ++g_effect_columns[hi_col];
    }

    EffectWriter* slot = nullptr;
    for (unsigned i = 0; i < g_effect_writer_used; ++i) {
        if (g_effect_writers[i].pc == pc && g_effect_writers[i].kind == kind) {
            slot = &g_effect_writers[i];
            break;
        }
    }
    if (!slot) {
        if (g_effect_writer_used >= kEffectMaxWriters) return;
        slot = &g_effect_writers[g_effect_writer_used++];
        *slot = EffectWriter{};
        slot->pc = pc;
        slot->kind = kind;
        slot->layer = static_cast<std::uint8_t>(layer);
    }
    ++slot->writes;
    slot->bytes += static_cast<std::uint32_t>(clipped_last - clipped_first);
    if (lo_col < slot->min_col) slot->min_col = lo_col;
    if (hi_col > slot->max_col) slot->max_col = hi_col;
    if (lo_row < slot->min_row) slot->min_row = lo_row;
    if (hi_row > slot->max_row) slot->max_row = hi_row;
}

// ---- effect staging-buffer trace (rides on GSR_EFFECT_TRACE) --------------
//
// The canvas trace above watches the VRAM side. It found that the effect is
// not drawn there at all: it is composed in a 16 KB buffer on the game's own
// IWRAM heap and blitted whole into VRAM each frame.
// The routine that stamps particles into that buffer is relocated into IWRAM
// at runtime. It never appears as a ROM literal and has no symbol, so it
// cannot be read out of the ROM. It has to be watched.
//
// No new bus hook is needed. Every IWRAM write already passes through
// trace_oam_shadow_write() (gba_bus.cpp, all three widths), and nothing
// outside the OAM shadow range consumed it. This is that consumer.
//
// The watched range is the game's own IWRAM heap
// (g_game_ram_layout.iwram_heap_first..iwram_heap_last), whose bounds are
// literals in its allocator. Watching the whole heap, rather than a
// remembered buffer address, is deliberate. The canvas is an allocation, so
// its address moves between effects and between runs, and the pointer lives
// in a global this hook cannot read.
//
// Two outputs, because two different questions:
//
//   * effect_stage_writers_NNN.csv -- per frame per writer, how much and over
//     what span. The stamp routine is whichever PC covers a 16 KB span; the
//     buffer base is the low end of that span.
//   * effect_stage_walk_NNN.csv -- a bounded raw sample, every write in order
//     for a handful of frames. This is the one that gives the STRIDE: a run of
//     8 bytes then a jump of 56 is tile-ordered 8x8, a run of 128 is linear.
//     Aggregates cannot show that; only the order of the addresses can.
//
// Payload-free like every other stream here: PC, address, size. Never a value.
// The game's IWRAM allocation heap comes from g_game_ram_layout. An unset
// (zero) range is empty: first = 0, last = 0 would still match address 0, so
// the helpers below reject it explicitly.
inline bool stage_heap_contains(std::uint32_t a) {
    const auto& l = g_game_ram_layout;
    return l.iwram_heap_last != 0u && a >= l.iwram_heap_first &&
           a <= l.iwram_heap_last;
}

bool g_stage_open_failed = false;
bool g_stage_atexit_registered = false;
std::FILE* g_stage_writers_file = nullptr;
std::FILE* g_stage_walk_file = nullptr;
std::string g_stage_writers_buffer;
std::string g_stage_walk_buffer;
std::uint64_t g_stage_writer_rows = 0;
std::uint64_t g_stage_walk_rows = 0;

constexpr std::uint64_t kStageMaxWriterRows = 200000ull;
// Enough consecutive writes to read a stride off, from enough separate frames
// that one odd frame cannot mislead. Not a threshold; a sample size. The total
// is generous because the byte-width filter below already keeps the budget
// from being spent on anything but the stamping.
constexpr std::uint64_t kStageMaxWalkRows = 16384ull;
constexpr unsigned kStageWalkRowsPerFrame = 512u;
// Frames between sampled frames. 16384/512 = 32 samples, so this spreads them
// over about two thousand frames -- a session, not its opening seconds.
constexpr unsigned long long kStageWalkFrameGap = 64ull;
constexpr unsigned kStageMaxWriters = 48u;

struct StageWriter {
    std::uint32_t pc = 0;
    std::uint32_t writes = 0;
    std::uint32_t bytes = 0;
    std::uint32_t low = 0xFFFFFFFFu;
    std::uint32_t high = 0;
};

StageWriter g_stage_writers[kStageMaxWriters];
unsigned g_stage_writer_used = 0;
bool g_stage_frame_open = false;
unsigned long long g_stage_frame = 0;
unsigned g_stage_walk_this_frame = 0;
// Whether THIS frame is one of the spaced-out sampled ones, and the last frame
// that was. Decided once when the frame opens, so a frame is sampled whole.
bool g_stage_walk_frame_taken = false;
unsigned long long g_stage_walk_last_frame = 0;
bool g_stage_walk_any = false;

void stage_emit_frame();

void flush_stage_files() {
    if (g_stage_writers_file && !g_stage_writers_buffer.empty()) {
        std::fwrite(g_stage_writers_buffer.data(), 1,
                    g_stage_writers_buffer.size(), g_stage_writers_file);
        g_stage_writers_buffer.clear();
        std::fflush(g_stage_writers_file);
    }
    if (g_stage_walk_file && !g_stage_walk_buffer.empty()) {
        std::fwrite(g_stage_walk_buffer.data(), 1, g_stage_walk_buffer.size(),
                    g_stage_walk_file);
        g_stage_walk_buffer.clear();
        std::fflush(g_stage_walk_file);
    }
}

void flush_stage_at_exit() {
    stage_emit_frame();
    flush_stage_files();
}

bool ensure_stage_files() {
    if (g_stage_open_failed) return false;
    if (g_stage_writers_file && g_stage_walk_file) return true;
    for (unsigned n = 1; n <= 999u; ++n) {
        char writers[128];
        char walk[128];
        std::snprintf(writers, sizeof writers,
                      "logs/effect_stage_writers_%03u.csv", n);
        std::snprintf(walk, sizeof walk, "logs/effect_stage_walk_%03u.csv", n);
        std::FILE* probe = std::fopen(writers, "rb");
        if (probe) { std::fclose(probe); continue; }
        g_stage_writers_file = std::fopen(writers, "wb");
        g_stage_walk_file = std::fopen(walk, "wb");
        if (!g_stage_writers_file || !g_stage_walk_file) break;
        std::fputs("frame,pc,writes,bytes,low,high,span\n",
                   g_stage_writers_file);
        std::fputs("frame,seq,pc,address,size\n", g_stage_walk_file);
        std::fprintf(stderr, "[effect-trace] writing %s and %s\n", writers,
                     walk);
        if (!g_stage_atexit_registered) {
            g_stage_atexit_registered = true;
            gbarecomp::at_game_exit(&flush_stage_at_exit);
        }
        return true;
    }
    if (g_stage_writers_file) std::fclose(g_stage_writers_file);
    if (g_stage_walk_file) std::fclose(g_stage_walk_file);
    g_stage_writers_file = nullptr;
    g_stage_walk_file = nullptr;
    g_stage_open_failed = true;
    return false;
}

void stage_emit_frame() {
    if (!g_stage_frame_open) return;
    if (!ensure_stage_files()) {
        g_stage_writer_used = 0;
        g_stage_frame_open = false;
        return;
    }
    char line[256];
    for (unsigned i = 0; i < g_stage_writer_used; ++i) {
        if (g_stage_writer_rows >= kStageMaxWriterRows) break;
        const StageWriter& w = g_stage_writers[i];
        const int written = std::snprintf(
            line, sizeof line, "%llu,0x%08X,%u,%u,0x%08X,0x%08X,%u\n",
            static_cast<unsigned long long>(g_stage_frame), w.pc, w.writes,
            w.bytes, w.low, w.high, w.high - w.low);
        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof line)
            continue;
        g_stage_writers_buffer.append(line, static_cast<std::size_t>(written));
        ++g_stage_writer_rows;
    }
    g_stage_writer_used = 0;
    g_stage_frame_open = false;
    g_stage_walk_this_frame = 0;
    flush_stage_files();
}

void effect_stage_note(std::uint32_t pc, std::uint32_t address,
                       std::uint32_t size) {
    if (size == 0u) return;
    if (!stage_heap_contains(address)) return;

    const unsigned long long frame = runtime_current_frame();
    if (g_stage_frame_open && frame != g_stage_frame) stage_emit_frame();
    if (!g_stage_frame_open) {
        g_stage_frame_open = true;
        g_stage_frame = frame;
        g_stage_walk_this_frame = 0;
        g_stage_walk_frame_taken =
            !g_stage_walk_any ||
            frame >= g_stage_walk_last_frame + kStageWalkFrameGap;
    }

    // The ordered sample: single-byte writes issued by code running in the
    // heap, and only every so many frames.
    //
    // Two earlier attempts at this filter failed, both because the budget went
    // on the BIOS at boot instead of the stamping:
    //
    //   * Sampling every write caught frames 0..27, all of it one BIOS word
    //     fill stepping +4 (logs/effect_stage_walk_001.csv).
    //   * Narrowing to 1-byte writes caught frames 0..48, because the BIOS
    //     writes single bytes too. 0x000020A0 and 0x000020B0 alone made
    //     124,096 of them (logs/effect_stage_walk_002.csv).
    //
    // What separates them is where the writer is executing. The stamp routine
    // is relocated into the heap, immediately behind the canvas it draws into,
    // so its PC is inside the heap as well. Of the pure 1-byte writers
    // measured, the 136 inside this range are the stampers, and all 60 outside
    // it are BIOS or ROM. The BIOS cannot match, because no game code has been
    // copied here yet while it runs.
    //
    // The frame spacing is the other half. A budget spent on the first frames
    // that qualify would document one menu effect rather than a battle. So a
    // frame is taken only once every kStageWalkFrameGap frames, which spreads
    // 32 sampled frames across two thousand. That covers a whole session, not
    // its first few seconds.
    const bool walk_candidate =
        size == 1u && stage_heap_contains(pc);
    if (walk_candidate && g_stage_walk_frame_taken &&
        g_stage_walk_rows < kStageMaxWalkRows &&
        g_stage_walk_this_frame < kStageWalkRowsPerFrame) {
        char row[96];
        const int written = std::snprintf(
            row, sizeof row, "%llu,%u,0x%08X,0x%08X,%u\n",
            static_cast<unsigned long long>(g_stage_frame),
            g_stage_walk_this_frame, pc, address, size);
        if (written > 0 && static_cast<std::size_t>(written) < sizeof row) {
            g_stage_walk_buffer.append(row, static_cast<std::size_t>(written));
            ++g_stage_walk_rows;
            ++g_stage_walk_this_frame;
            // Only a frame that actually produced a row counts as sampled, so
            // the spacing is measured between USEFUL frames rather than
            // between frames that merely qualified and had nothing to give.
            g_stage_walk_last_frame = g_stage_frame;
            g_stage_walk_any = true;
        }
    }

    StageWriter* slot = nullptr;
    for (unsigned i = 0; i < g_stage_writer_used; ++i) {
        if (g_stage_writers[i].pc == pc) { slot = &g_stage_writers[i]; break; }
    }
    if (!slot) {
        if (g_stage_writer_used >= kStageMaxWriters) return;
        slot = &g_stage_writers[g_stage_writer_used++];
        *slot = StageWriter{};
        slot->pc = pc;
    }
    ++slot->writes;
    slot->bytes += size;
    if (address < slot->low) slot->low = address;
    const std::uint32_t last = address + size - 1u;
    if (last > slot->high) slot->high = last;
}

unsigned& dma_depth() {
    static unsigned n = 0;
    return n;
}

// The OAM shadow buffer comes from g_game_ram_layout; an empty range matches
// nothing.
inline std::uint32_t oam_shadow_start() {
    return g_game_ram_layout.oam_shadow_start;
}
inline std::uint32_t oam_shadow_end() {
    return g_game_ram_layout.oam_shadow_end;
}
constexpr std::uint32_t kOamStart = 0x07000000u;
constexpr std::uint32_t kOamEnd = 0x07000400u;
constexpr std::size_t kOamSlotBytes = 8u;
constexpr std::size_t kOamSlotCount = 128u;

std::array<OamAttr0Provenance, kOamSlotCount> g_oam_attr0_provenance{};
std::uint64_t g_oam_attr0_generation = 0;
std::array<bool, kOamSlotCount> g_oam_shadow_slot_seen{};
unsigned g_oam_shadow_records = 0;
unsigned g_oam_dma_records = 0;

bool oam_shadow_trace_enabled() {
    static const bool enabled = gbarecomp::env_flag("GSR_OAM_SHADOW_TRACE");
    return enabled;
}

std::uint32_t normalize_oam_shadow_address(std::uint32_t address) {
    return (address >> 24) == 0x03u
        ? 0x03000000u + (address & 0x00007FFFu) : address;
}

unsigned& oam_shadow_records() {
    return g_oam_shadow_records;
}

bool oam_dma_bounds(std::uint32_t destination, std::uint32_t step,
                    std::uint32_t units, std::uint32_t dest_control,
                    std::uint32_t& first, std::uint32_t& last) {
    if (step == 0u || units == 0u) return false;
    const std::uint64_t span = static_cast<std::uint64_t>(step) * units;
    std::uint64_t lo = destination;
    std::uint64_t hi = destination;
    if (dest_control == 1u) {
        lo = destination >= span - step
            ? static_cast<std::uint64_t>(destination) - (span - step)
            : 0u;
        hi = static_cast<std::uint64_t>(destination) + step;
    } else if (dest_control == 2u) {
        hi = static_cast<std::uint64_t>(destination) + step;
    } else {
        hi = static_cast<std::uint64_t>(destination) + span;
    }
    if (lo > 0xFFFFFFFFull || hi > 0xFFFFFFFFull || hi <= lo) return false;
    first = static_cast<std::uint32_t>(lo);
    last = static_cast<std::uint32_t>(hi);
    return first < kOamEnd && last > kOamStart;
}

struct OamSlotCounts {
    std::uint32_t used = 0;
    std::uint32_t visible = 0;
    std::uint32_t nonzero = 0;
    std::uint32_t raw_x_ge_240 = 0;
    std::uint32_t raw_y_ge_160 = 0;
};

void note_oam_attr0_write(std::uint32_t pc, std::uint32_t address,
                          std::uint32_t size, OamAttr0WriterKind kind) {
    address = normalize_oam_shadow_address(address);
    const std::uint64_t first = address;
    const std::uint64_t last = first + size;
    if (size == 0u || first >= oam_shadow_end() || last <= oam_shadow_start())
        return;
    const std::uint64_t clipped_first =
        std::max<std::uint64_t>(first, oam_shadow_start());
    const std::uint64_t clipped_last =
        std::min<std::uint64_t>(last, oam_shadow_end());
    for (std::size_t slot = 0; slot < kOamSlotCount; ++slot) {
        const std::uint32_t attr0 = oam_shadow_start() +
            static_cast<std::uint32_t>(slot * kOamSlotBytes);
        const std::uint64_t attr0_end = static_cast<std::uint64_t>(attr0) + 2u;
        if (clipped_first >= attr0_end || clipped_last <= attr0) continue;
        OamAttr0Provenance& p = g_oam_attr0_provenance[slot];
        p.kind = kind;
        p.writer_pc = pc;
        p.generation = ++g_oam_attr0_generation;
        p.touched_bytes = 0;
        if (clipped_first <= attr0 && clipped_last > attr0)
            p.touched_bytes |= 1u;
        if (clipped_first < attr0 + 2u && clipped_last > attr0 + 1u)
            p.touched_bytes |= 2u;
    }
}

OamSlotCounts count_oam_slots(armv4t::Bus* bus) {
    OamSlotCounts counts{};
    if (!bus) return counts;
    for (std::size_t slot = 0; slot < kOamSlotCount; ++slot) {
        const std::uint32_t address = kOamStart +
            static_cast<std::uint32_t>(slot * kOamSlotBytes);
        const std::uint16_t attr0 = bus->read16(address);
        const std::uint16_t attr1 = bus->read16(address + 2u);
        const std::uint16_t attr2 = bus->read16(address + 4u);
        const bool nonzero = attr0 != 0u || attr1 != 0u || attr2 != 0u;
        if (nonzero) ++counts.nonzero;
        const bool affine = (attr0 & 0x0100u) != 0u;
        const bool disabled = !affine && (attr0 & 0x0200u) != 0u;
        const unsigned object_mode = (attr0 >> 10) & 3u;
        const unsigned shape = (attr0 >> 14) & 3u;
        const bool used = nonzero && !disabled && shape < 3u &&
            object_mode != 3u;
        if (!used) continue;
        ++counts.used;
        if (object_mode != 2u) ++counts.visible;
        if ((attr1 & 0x01FFu) >= 240u) ++counts.raw_x_ge_240;
        if ((attr0 & 0x00FFu) >= 160u) ++counts.raw_y_ge_160;
    }
    return counts;
}

}  // namespace

void trace_cpu_write(const std::uint8_t* io, std::uint32_t pc,
                     std::uint32_t address, std::uint32_t size) {
    if (dma_active()) return;
    effect_note(io, 0u, pc, address, size);
}

void trace_dma(const std::uint8_t* io, int channel, std::uint32_t pc,
               std::uint32_t source, std::uint32_t destination,
               std::uint32_t bytes, std::uint16_t control, int start_mode) {
    if (g_dma_descriptor_observer) {
        g_dma_descriptor_observer(channel, pc, source, destination, bytes,
                                  control, start_mode);
    }
    const std::uint32_t step = (control & 0x0400u) ? 4u : 2u;
    const std::uint32_t units = bytes / step;
    const std::uint32_t dest_control = (control >> 5) & 3u;
    std::uint32_t first = 0u;
    std::uint32_t last = 0u;
    if (dma_trace_bounds(destination, step, units, dest_control, first,
                         last) && last > first) {
        effect_note(io, 1u, pc, first,
                    static_cast<std::uint64_t>(last) - first);
    }
}

struct OamShadowRange {
    bool valid = false;
    std::size_t first_slot = 0;
    std::size_t last_slot = 0;
    std::uint64_t slot_overwrites = 0;
};

OamShadowRange account_oam_shadow_range(std::uint32_t address,
                                        std::uint32_t size) {
    OamShadowRange result{};
    if (size == 0u) return result;
    address = normalize_oam_shadow_address(address);
    const std::uint64_t first = address;
    const std::uint64_t last = first + size;
    if (first >= oam_shadow_end() || last <= oam_shadow_start()) return result;
    const std::uint64_t overlap_first =
        std::max<std::uint64_t>(first, oam_shadow_start());
    const std::uint64_t overlap_last =
        std::min<std::uint64_t>(last, oam_shadow_end());
    result.first_slot = static_cast<std::size_t>(
        (overlap_first - oam_shadow_start()) / kOamSlotBytes);
    result.last_slot = static_cast<std::size_t>(
        (overlap_last - 1u - oam_shadow_start()) / kOamSlotBytes);
    for (std::size_t slot = result.first_slot;
         slot <= result.last_slot; ++slot) {
        if (g_oam_shadow_slot_seen[slot]) ++result.slot_overwrites;
        g_oam_shadow_slot_seen[slot] = true;
    }
    result.valid = true;
    return result;
}

void trace_oam_shadow_write(std::uint32_t pc, std::uint32_t address,
                            std::uint32_t size) {
    // The effect staging trace rides on this hook -- every IWRAM write already
    // arrives here -- but it is armed by its own toggle and must not be gated
    // behind the OAM one. Its own range check follows immediately, so an IWRAM
    // write outside the game's heap costs two compares.
    if (effect_trace_enabled() && !dma_active())
        effect_stage_note(pc, address, size);
    if (!oam_shadow_trace_enabled() || dma_active() || size == 0u) return;
    note_oam_attr0_write(pc, address, size, OamAttr0WriterKind::Cpu);
    const OamShadowRange range = account_oam_shadow_range(address, size);
    if (!range.valid) return;
    if (oam_shadow_records() >= 512u) return;
    std::fprintf(stderr,
                 "[oam-shadow] cycle=%llu pc=0x%08X addr=0x%08X size=%u "
                 "slot=%zu..%zu slot_overwrites=%llu\n",
                 static_cast<unsigned long long>(g_runtime_cycles), pc,
                 address, size, range.first_slot, range.last_slot,
                 static_cast<unsigned long long>(range.slot_overwrites));
    ++oam_shadow_records();
}

void trace_oam_shadow_write_committed(std::uint32_t pc,
                                      std::uint32_t address,
                                      std::uint32_t size) {
    // The runner callback is also the production object-placement seam. Keep
    // it independent of the bounded diagnostic print toggle; otherwise an
    // Enhanced run never sees generated fast-IWRAM F0 commits.
    if (dma_active() || size == 0u ||
        (g_oam_shadow_write_range_predicate &&
         !g_oam_shadow_write_range_predicate(address, size))) return;
    if (g_oam_shadow_write_observer)
        g_oam_shadow_write_observer(pc, address, size);
}

void trace_oam_shadow_dma(armv4t::Bus* bus, int channel, std::uint32_t pc,
                          std::uint32_t source, std::uint32_t destination,
                          std::uint32_t bytes, std::uint16_t control,
                          int start_mode) {
    if (!oam_shadow_trace_enabled()) return;
    const std::uint32_t step = (control & 0x0400u) != 0u ? 4u : 2u;
    const std::uint32_t units = step != 0u ? bytes / step : 0u;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    if (bytes == 0u || (bytes % step) != 0u ||
        !dma_trace_bounds(destination, step, units,
                          (control >> 5) & 3u, first, last)) {
        return;
    }
    const std::uint64_t span = static_cast<std::uint64_t>(last) - first;
    const OamShadowRange range = account_oam_shadow_range(
        first, static_cast<std::uint32_t>(span));
    if (!range.valid) return;
    // The measured producer DMA writes 708 bytes into the shadow, covering
    // slots 0..88. Establish DMA provenance for that destination span only;
    // the later shadow->OAM handoff must not replace it with a synthetic
    // writer.
    note_oam_attr0_write(pc, first, static_cast<std::uint32_t>(span),
                         OamAttr0WriterKind::Dma);
    if (oam_shadow_records() >= 512u) return;
    std::fprintf(
        stderr,
        "[oam-shadow-dma] cycle=%llu pc=0x%08X channel=%d start_mode=%d "
        "src=0x%08X dst=0x%08X size=%u slot=%zu..%zu "
        "slot_overwrites=%llu\n",
        static_cast<unsigned long long>(g_runtime_cycles), pc, channel,
        start_mode, source, destination, bytes, range.first_slot,
        range.last_slot, static_cast<unsigned long long>(range.slot_overwrites));
    ++oam_shadow_records();
}

void trace_oam_dma(armv4t::Bus* bus, int channel, std::uint32_t pc,
                   std::uint32_t source, std::uint32_t destination,
                   std::uint32_t bytes, std::uint16_t control,
                   int start_mode) {
    if (!oam_shadow_trace_enabled()) return;
    const std::uint32_t step = (control & 0x0400u) != 0u ? 4u : 2u;
    const std::uint32_t units = step != 0u ? bytes / step : 0u;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    if (bytes == 0u || (bytes % step) != 0u ||
        !oam_dma_bounds(destination, step, units,
                        (control >> 5) & 3u, first, last)) {
        return;
    }
    if (g_oam_dma_records >= 256u) return;
    const OamSlotCounts counts = count_oam_slots(bus);
    std::fprintf(
        stderr,
        "[oam-dma] cycle=%llu pc=0x%08X channel=%d start_mode=%d "
        "src=0x%08X dst=0x%08X size=%u used_slots=%u visible_slots=%u "
        "nonzero_slots=%u raw_x_ge_240=%u raw_y_ge_160=%u\n",
        static_cast<unsigned long long>(g_runtime_cycles), pc, channel,
        start_mode, source, destination, bytes, counts.used, counts.visible,
        counts.nonzero, counts.raw_x_ge_240, counts.raw_y_ge_160);
    ++g_oam_dma_records;
}

void reset_oam_trace_window() {
    g_oam_attr0_provenance.fill({});
    g_oam_attr0_generation = 0;
    g_oam_shadow_slot_seen.fill(false);
    g_oam_shadow_records = 0u;
    g_oam_dma_records = 0u;
}

bool get_oam_attr0_provenance(std::size_t slot, OamAttr0Provenance* out) {
    if (!out || slot >= kOamSlotCount) return false;
    *out = g_oam_attr0_provenance[slot];
    return true;
}

void begin_dma() { ++dma_depth(); }
void end_dma() { if (dma_depth() != 0u) --dma_depth(); }
bool dma_active() { return dma_depth() != 0u; }
bool iwram_store_trace_enabled() {
    return effect_trace_enabled() || oam_shadow_trace_enabled();
}

void set_dma_descriptor_observer(DmaDescriptorObserver observer) {
    g_dma_descriptor_observer = observer;
}

void set_oam_shadow_write_observer(OamShadowWriteObserver observer) {
    g_oam_shadow_write_observer = observer;
}

void set_oam_shadow_write_range_predicate(
    OamShadowWriteRangePredicate predicate) {
    g_oam_shadow_write_range_predicate = predicate;
}

}  // namespace gba::vram_trace
