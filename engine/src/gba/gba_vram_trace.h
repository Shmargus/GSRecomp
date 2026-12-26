// Write observers the game runners install on the bus, and the opt-in traces
// behind the launcher's Effect trace and Sprite recorder. They record only
// metadata, never guest bytes.

#pragma once

#include <cstddef>
#include <cstdint>

namespace armv4t { struct Bus; }

namespace gba::vram_trace {

// Optional payload-free DMA descriptor observer for game-owned provenance
// policy. It receives metadata before the transfer and never owns or exposes
// guest bytes.
using DmaDescriptorObserver = void (*)(int channel, std::uint32_t pc,
    std::uint32_t source, std::uint32_t destination, std::uint32_t bytes,
    std::uint16_t control, int start_mode);
void set_dma_descriptor_observer(DmaDescriptorObserver observer);

// Optional payload-free callback after an IWRAM OAM-shadow write commits.
// The callback receives only writer PC/address/size; the owning runner may
// inspect its own live context independently of diagnostic print tracing.
using OamShadowWriteObserver = void (*)(std::uint32_t pc,
    std::uint32_t address, std::uint32_t size);
void set_oam_shadow_write_observer(OamShadowWriteObserver observer);

// Optional payload-free range gate for the committed observer. When set, it
// runs before the observer and keeps game-specific callbacks from seeing
// unrelated IWRAM writes. A null gate preserves the observer's prior
// behavior for generic users.
using OamShadowWriteRangePredicate = bool (*)(std::uint32_t address,
                                              std::uint32_t size);
void set_oam_shadow_write_range_predicate(
    OamShadowWriteRangePredicate predicate);

// VRAM writes: trace_cpu_write feeds the effect-canvas trace
// (GSR_EFFECT_TRACE); trace_dma feeds that and the DMA descriptor observer.
void trace_cpu_write(const std::uint8_t* io, std::uint32_t pc,
                     std::uint32_t address, std::uint32_t size);
void trace_dma(const std::uint8_t* io, int channel, std::uint32_t pc,
               std::uint32_t source, std::uint32_t destination,
               std::uint32_t bytes, std::uint16_t control, int start_mode);

enum class OamAttr0WriterKind : std::uint8_t {
    Unseen = 0,
    Cpu = 1,
    Dma = 2,
};

// Latest ATTR0 provenance for each OAM-shadow slot. This is metadata only;
// no attribute/tile words are retained here.
struct OamAttr0Provenance {
    OamAttr0WriterKind kind = OamAttr0WriterKind::Unseen;
    std::uint32_t writer_pc = 0;
    std::uint64_t generation = 0;
    std::uint8_t touched_bytes = 0;
};

void reset_oam_trace_window();
bool get_oam_attr0_provenance(std::size_t slot,
                              OamAttr0Provenance* out);

// Called after a DMA block has committed, so the printed slot counts describe
// the post-DMA OAM image. It is a no-op unless the opt-in OAM trace is enabled
// and the destination intersects 0x07000000..0x070003FF.
void trace_oam_dma(armv4t::Bus* bus, int channel, std::uint32_t pc,
                   std::uint32_t source, std::uint32_t destination,
                   std::uint32_t bytes, std::uint16_t control,
                   int start_mode);

// Equivalent post-transfer summary for the measured IWRAM OAM shadow range.
// Decrement/fixed DMA destination modes are reduced to the touched contiguous
// range before slot accounting; transfer payload is never retained.
void trace_oam_shadow_dma(armv4t::Bus* bus, int channel, std::uint32_t pc,
                          std::uint32_t source, std::uint32_t destination,
                          std::uint32_t bytes, std::uint16_t control,
                          int start_mode);

// DMA writes go through GbaBus too. Bracket them so they are reported once as
// a descriptor rather than once per copied unit as CPU stores.
void begin_dma();

// Bounded probe: identify the writer(s) of the field-object OAM shadow buffer
// (g_game_ram_layout.oam_shadow_*), which the game's DMA later copies into
// real OAM 0x07000000. Off unless GSR_OAM_SHADOW_TRACE is set, which the
// launcher does with its Sprite recorder.
void trace_oam_shadow_write(std::uint32_t pc, std::uint32_t address,
                            std::uint32_t size);
// A registered range predicate is applied before the committed observer, so
// unrelated IWRAM writes never reach a game-owned callback.
void trace_oam_shadow_write_committed(std::uint32_t pc,
                                      std::uint32_t address,
                                      std::uint32_t size);
void end_dma();
bool dma_active();

// True when either debug toggle that consumes the START phase of every fast
// IWRAM store is on (effect staging trace, OAM shadow writer trace). Both are
// read from the environment once and never change afterwards, so a caller may
// cache the answer.
bool iwram_store_trace_enabled();

}  // namespace gba::vram_trace
