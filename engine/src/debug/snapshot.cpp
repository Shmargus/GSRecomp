// snapshot.cpp: save-state container orchestrator. See snapshot.h.
//
// Container layout (all little-endian):
//
//   magic   "GBAS"              4 bytes
//   version u32                 == kSnapshotVersion
//   rom_sha1 40 bytes           ASCII hex; the load-time gate
//   section_count u32
//   sections[]                  each: tag u32 | payload_len u32 | payload
//
// Each subsystem owns its payload via serialize()/deserialize(). This file
// only frames the payloads and enforces the header gate. Sections are keyed
// by a FourCC tag and looked up by tag on load, so reordering or an unknown
// trailing section degrades gracefully. The version gate is the hard
// guarantee that layouts match.

#include "snapshot.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <cstring>
#include <fstream>
#include <unordered_map>
#include <vector>

#include "file_replace.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "runtime_arm.h"

namespace gbarecomp::debug {

namespace {

constexpr char kMagic[4] = {'G', 'B', 'A', 'S'};

// FourCC section tags.
constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}
constexpr uint32_t TAG_CPU   = fourcc('C', 'P', 'U', '0');
constexpr uint32_t TAG_BUS   = fourcc('B', 'U', 'S', '0');
constexpr uint32_t TAG_IO    = fourcc('I', 'O', '_', '0');
constexpr uint32_t TAG_AUDIO = fourcc('A', 'U', 'D', '0');
constexpr uint32_t TAG_SAVE  = fourcc('S', 'A', 'V', '0');
constexpr uint32_t TAG_PPU   = fourcc('P', 'P', 'U', '0');
constexpr uint32_t TAG_AFFINE = fourcc('A', 'F', 'R', 'F');
constexpr uint32_t TAG_META  = fourcc('M', 'E', 'T', 'A');
constexpr uint32_t TAG_OBJX  = fourcc('O', 'B', 'J', 'X');
constexpr uint32_t TAG_SAVX  = fourcc('S', 'A', 'V', 'X');
constexpr uint32_t TAG_SAVT  = fourcc('S', 'A', 'V', 'T');

constexpr std::size_t kRomSha1Len = 40;

// Copy up to 40 hex chars of `sha1` into `buf[40]`, zero-padding the
// remainder. Shared by the write path and the load-time gate compare.
void fill_rom_sha1(char* buf, const char* sha1) {
    std::size_t n = 0;
    if (sha1) {
        for (; n < kRomSha1Len && sha1[n]; ++n) buf[n] = sha1[n];
    }
    for (std::size_t i = n; i < kRomSha1Len; ++i) buf[i] = 0;
}

// Append a tagged, length-prefixed section to `out`. `fill` writes the
// payload into a scratch writer; we copy its bytes in framed.
template <typename Fill>
void add_section(SnapshotWriter& out, uint32_t tag, Fill&& fill) {
    SnapshotWriter payload;
    fill(payload);
    out.u32(tag);
    out.u32(static_cast<uint32_t>(payload.size()));
    out.bytes(payload.buffer().data(), payload.size());
}

void serialize_cpu(SnapshotWriter& w) {
    w.bytes(&g_cpu, sizeof(g_cpu));
    uint32_t depth = runtime_call_stack_depth();
    const uint32_t* data = runtime_call_stack_data();
    w.u32(depth);
    for (uint32_t i = 0; i < depth; ++i) w.u32(data[i]);
}

void deserialize_cpu(SnapshotReader& r) {
    r.bytes(&g_cpu, sizeof(g_cpu));
    uint32_t depth = r.u32();
    if (!r.has(depth, sizeof(uint32_t))) return;
    std::vector<uint32_t> entries(depth, 0);
    for (uint32_t i = 0; i < depth; ++i) entries[i] = r.u32();
    runtime_call_stack_restore(entries.data(), depth);
}

void serialize_meta(SnapshotWriter& w, const SnapshotContext& ctx) {
    w.u64(ctx.taken          ? *ctx.taken          : 0);
    w.u64(ctx.cycles_elapsed ? *ctx.cycles_elapsed : 0);
    w.u64(ctx.vblank_count   ? *ctx.vblank_count   : 0);
}

void deserialize_meta(SnapshotReader& r, const SnapshotContext& ctx) {
    uint64_t taken  = r.u64();
    uint64_t cycles = r.u64();
    uint64_t vblank = r.u64();
    if (ctx.taken)          *ctx.taken          = taken;
    if (ctx.cycles_elapsed) *ctx.cycles_elapsed = cycles;
    if (ctx.vblank_count)   *ctx.vblank_count   = vblank;
}

// The whole machine as a savestate blob.
void build_state(const SnapshotContext& ctx, SnapshotWriter& w) {
    char sha1[kRomSha1Len];
    fill_rom_sha1(sha1, ctx.rom_sha1);

    w.bytes(kMagic, 4);
    w.u32(kSnapshotVersion);
    w.bytes(sha1, kRomSha1Len);
    const bool has_save_ext = ctx.bus->save().extension_size() > 0;
    const std::vector<uint8_t>& trail = ctx.bus->save().trail().bytes();
    w.u32((has_save_ext ? 10 : 9) + (trail.empty() ? 0 : 1));  // section_count

    add_section(w, TAG_CPU,   [&](SnapshotWriter& s) { serialize_cpu(s); });
    add_section(w, TAG_BUS,   [&](SnapshotWriter& s) { ctx.bus->serialize(s); });
    add_section(w, TAG_IO,    [&](SnapshotWriter& s) { ctx.bus->io().serialize(s); });
    add_section(w, TAG_AUDIO, [&](SnapshotWriter& s) { ctx.bus->audio().serialize(s); });
    add_section(w, TAG_SAVE,  [&](SnapshotWriter& s) { ctx.bus->save().serialize(s); });
    add_section(w, TAG_PPU,   [&](SnapshotWriter& s) { ctx.ppu->serialize(s); });
    add_section(w, TAG_AFFINE,
                [&](SnapshotWriter& s) { ctx.ppu->serialize_affine_state(s); });
    add_section(w, TAG_META,  [&](SnapshotWriter& s) { serialize_meta(s, ctx); });
    // The second sprite page (gba_bus.h set_obj_extra), always written so a
    // state taken with it on keeps its sprites.
    add_section(w, TAG_OBJX, [&](SnapshotWriter& s) {
        s.bytes(ctx.bus->vram_ptr() + gba::GbaBus::kNativeVram,
                gba::GbaBus::kObjExtraVram);
    });
    // The game's battery extension (gba_save.h), only when it has one.
    if (has_save_ext) {
        add_section(w, TAG_SAVX, [&](SnapshotWriter& s) {
            const gba::GbaSave& sv = ctx.bus->save();
            s.u32(static_cast<uint32_t>(sv.extension_size()));
            s.bytes(sv.extension_data(), sv.extension_size());
        });
    }
    // The save trail (save_trail.h), only when it has records.
    if (!trail.empty())
        add_section(w, TAG_SAVT, [&](SnapshotWriter& s) { s.bytes(trail.data(), trail.size()); });
}

struct Span { std::size_t off; std::size_t len; };
using SectionMap = std::unordered_map<uint32_t, Span>;

// Check a blob's header and framing and index its sections by tag. Touches
// no live state.
bool parse_state(const std::vector<uint8_t>& blob, const SnapshotContext& ctx,
                 SectionMap* sections, std::string* err) {
    SnapshotReader head(blob.data(), blob.size());
    char magic[4];
    head.bytes(magic, 4);
    if (std::memcmp(magic, kMagic, 4) != 0) {
        if (err) *err = "snapshot: bad magic (not a GBAS file)";
        return false;
    }
    uint32_t version = head.u32();
    if (version != kSnapshotVersion) {
        if (err) {
            *err = "snapshot: version mismatch (file v" +
                   std::to_string(version) + ", runtime v" +
                   std::to_string(kSnapshotVersion) + ")";
        }
        return false;
    }
    char file_sha1[kRomSha1Len];
    head.bytes(file_sha1, kRomSha1Len);
    if (ctx.rom_sha1 && *ctx.rom_sha1) {
        char want[kRomSha1Len];
        fill_rom_sha1(want, ctx.rom_sha1);
        if (std::memcmp(file_sha1, want, kRomSha1Len) != 0) {
            if (err) *err = "snapshot: ROM SHA-1 mismatch (state was saved "
                            "against a different ROM)";
            return false;
        }
    }
    uint32_t section_count = head.u32();
    if (!head.ok()) {
        if (err) *err = "snapshot: truncated header";
        return false;
    }

    std::size_t cursor = blob.size() - head.remaining();
    for (uint32_t i = 0; i < section_count; ++i) {
        SnapshotReader sr(blob.data() + cursor, blob.size() - cursor);
        uint32_t tag = sr.u32();
        uint32_t len = sr.u32();
        if (!sr.ok()) {
            if (err) *err = "snapshot: truncated section header";
            return false;
        }
        std::size_t payload_off = cursor + 8;
        if (payload_off + len > blob.size()) {
            if (err) *err = "snapshot: section overruns file";
            return false;
        }
        (*sections)[tag] = Span{payload_off, len};
        cursor = payload_off + len;
    }

    // All gameplay-relevant sections must be present. META is advisory.
    const uint32_t required[] = {TAG_CPU, TAG_BUS, TAG_IO,
                                 TAG_AUDIO, TAG_SAVE, TAG_PPU};
    for (uint32_t tag : required) {
        if (sections->find(tag) == sections->end()) {
            if (err) *err = "snapshot: missing required section";
            return false;
        }
    }
    return true;
}

// Write every section into the live machine. False if any section ran
// short or held values its subsystem rejects; the machine is then partly
// overwritten and the caller restores it.
bool apply_state(const std::vector<uint8_t>& blob, const SectionMap& sections,
                 const SnapshotContext& ctx) {
    bool ok = true;
    auto apply = [&](uint32_t tag, auto&& read) {
        const auto it = sections.find(tag);
        if (it == sections.end()) return;
        SnapshotReader r(blob.data() + it->second.off, it->second.len);
        read(r);
        ok = ok && r.ok();
    };

    apply(TAG_CPU,   [&](SnapshotReader& r) { deserialize_cpu(r); });
    apply(TAG_BUS,   [&](SnapshotReader& r) { ctx.bus->deserialize(r); });
    apply(TAG_IO,    [&](SnapshotReader& r) { ctx.bus->io().deserialize(r); });
    apply(TAG_AUDIO, [&](SnapshotReader& r) {
        ctx.bus->audio().deserialize(r, ctx.bus->io().raw(), gba::GbaIo::kIoSize);
    });
    apply(TAG_SAVE,  [&](SnapshotReader& r) { ctx.bus->save().deserialize(r); });
    apply(TAG_PPU,   [&](SnapshotReader& r) { ctx.ppu->deserialize(r); });
    // Optional trailing subsystem section. v1 states written before affine
    // hidden-state tracking remain loadable and reconstruct from BGxX/Y on the
    // first rendered line. New states restore the exact mid-frame
    // accumulators.
    apply(TAG_AFFINE, [&](SnapshotReader& r) { ctx.ppu->deserialize_affine_state(r); });
    apply(TAG_META,  [&](SnapshotReader& r) { deserialize_meta(r, ctx); });
    // Optional: states from before the second sprite page leave it clear.
    std::uint8_t* extra = ctx.bus->vram_ptr() + gba::GbaBus::kNativeVram;
    std::memset(extra, 0, gba::GbaBus::kObjExtraVram);
    apply(TAG_OBJX,  [&](SnapshotReader& r) { r.bytes(extra, gba::GbaBus::kObjExtraVram); });
    // Optional. A state rolls the battery extension back like the chip. A
    // state from before the extension (or of another size) leaves it
    // untouched.
    apply(TAG_SAVX, [&](SnapshotReader& r) {
        gba::GbaSave& sv = ctx.bus->save();
        uint32_t len = r.u32();
        if (!r.ok()) return;
        // Early dual-screen states kept the trail at the end of this section.
        const std::size_t fixed = sv.extension_size();
        if (ok && len > fixed && r.has(len, 1) &&
            sv.trail().merge_after(fixed, blob.data() + sections.at(TAG_SAVX).off + 4, len))
            len = static_cast<uint32_t>(fixed);
        if (len != sv.extension_size()) {
            std::fprintf(stderr, "[snapshot] SAVX length %u != extension size "
                                 "%zu, skipped\n", len, sv.extension_size());
            return;
        }
        if (len > 0) r.bytes(sv.extension_data(), len);
        if (r.ok()) sv.mark_extension_dirty();
    });
    // Optional. A state only adds its records: the running trail and other
    // saves still need theirs.
    const auto trail = sections.find(TAG_SAVT);
    if (ok && trail != sections.end())
        ctx.bus->save().trail().merge(blob.data() + trail->second.off, trail->second.len);
    return ok;
}

}  // namespace

std::vector<uint8_t> capture_state(const SnapshotContext& ctx) {
    SnapshotWriter writer;
    if (ctx.bus && ctx.ppu) build_state(ctx, writer);
    return std::move(writer).take_buffer();
}

bool save_state(const char* path, const SnapshotContext& ctx, std::string* err) {
    if (!ctx.bus || !ctx.ppu) {
        if (err) *err = "snapshot: bus/ppu not wired";
        return false;
    }

    const auto bytes = capture_state(ctx);

    // Replace the slot whole (file_replace.h): a failed save keeps the
    // previous state in the slot.
    std::string why;
    if (!gba::replace_file(path, bytes.data(), bytes.size(), &why)) {
        if (err) *err = "snapshot: " + why;
        return false;
    }
    return true;
}

bool load_state(const char* path, const SnapshotContext& ctx, std::string* err) {
    if (!ctx.bus || !ctx.ppu) {
        if (err) *err = "snapshot: bus/ppu not wired";
        return false;
    }

    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        if (err) *err = std::string("snapshot: cannot open for read: ") + path;
        return false;
    }
    std::streamoff size = f.tellg();
    if (size <= 0) {
        if (err) *err = std::string("snapshot: empty/unreadable: ") + path;
        return false;
    }
    std::vector<uint8_t> blob;
    try {
        blob.resize(static_cast<std::size_t>(size));
    } catch (const std::bad_alloc&) {
        if (err) *err = std::string("snapshot: file too large to load: ") + path;
        return false;
    }
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(blob.data()),
           static_cast<std::streamsize>(blob.size()));
    if (!f) {
        if (err) *err = std::string("snapshot: read failed: ") + path;
        return false;
    }

    SectionMap sections;
    if (!parse_state(blob, ctx, &sections, err)) return false;

    // Keep the running game, so a file that turns out damaged partway
    // through (a section short or holding impossible values) puts it back
    // untouched.
    SnapshotWriter running;
    build_state(ctx, running);
    if (apply_state(blob, sections, ctx)) return true;

    SectionMap running_sections;
    if (!parse_state(running.buffer(), ctx, &running_sections, nullptr) ||
        !apply_state(running.buffer(), running_sections, ctx)) {
        // A blob of the live machine always parses and applies; if it does
        // not, the game is in an unknown state and must not keep running.
        std::fprintf(stderr, "[snapshot] could not restore the running game "
                             "after a damaged state\n");
        std::abort();
    }
    if (err) *err = std::string("snapshot: damaged state (a section is "
                                "short or holds impossible values): ") + path;
    return false;
}

}  // namespace gbarecomp::debug
