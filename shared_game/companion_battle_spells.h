// Android Party controls for the stock battle Psynergy selector.
#pragma once

#include "android_display.h"
#include "radial_psynergy.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include <array>
#include <cstdint>
#include <limits>

namespace gsr::companion_battle_spells {

namespace radial = radial_psynergy;

struct List {
    int actor = -1;
    unsigned count = 0;
    std::array<std::uint16_t, radial::kAbilitySlots> ids{};
    bool operator==(const List&) const = default;
};

struct Picker {
    List list;
    int first_key = 0, cursor = -1;
    bool operator==(const Picker&) const = default;
};
inline Picker current;

enum class Layout { Seal, Age };

// Among the list's three frame waits, only the input wait returns to a Thumb
// branch back over the mapped ability lookup. The two teardown waits fall through.
inline bool returns_to_list(std::uint32_t lr, std::uint32_t draw) {
    constexpr unsigned kBranchReach = 0x800; // signed 11-bit halfword displacement
    if (lr <= draw || lr - draw >= kBranchReach) return false;
    const auto branch = bus_read_u16(lr);
    if ((branch & 0xfc00u) != 0xe400u) return false; // unconditional backward B
    const auto distance = 2 * (0x800u - (branch & 0x7ffu));
    return lr + 4 - distance < draw;
}

// At the list's frame wait the controller has updated the cursor, and the
// next iteration redraws the description, hand and page from these locals.
// Seal keeps the row in r10 and the page at sp+3C. Age uses r8 and r11.
inline void frame(Layout layout, std::uint32_t list_draw, std::uint32_t command_check) {
    const auto lr = g_cpu.R[14] & ~1u;
    const auto sp = g_cpu.R[13];
    if (!returns_to_list(lr, list_draw) || !radial::game) {
        current = {};
        return;
    }
    // Exclude other callers of the list. The battle command checks the chosen
    // ability immediately after the list returns. Both sites are revision mapped.
    const auto caller = bus_read_u32(sp + 0x148) & ~1u;
    const auto ids = bus_read_u32(sp + 0x48);
    const auto record_offset = bus_read_u32(sp + 0x30) - radial::game->records;
    const auto count = bus_read_u32(sp + 0x44);
    const bool age = layout == Layout::Age;
    auto& row = g_cpu.R[age ? 8 : 10];
    const auto page = age ? g_cpu.R[11] : bus_read_u32(sp + 0x3c);
    constexpr unsigned kPageSize = 5;
    if (caller >= command_check || command_check - caller > 0x40 ||
        count > current.list.ids.size() ||
        ids < 0x02000000u || ids > 0x02040000u - 2 * count || (ids & 1u) ||
        record_offset >= radial::kCasters * radial::kRecordSize || record_offset % radial::kRecordSize ||
        page >= count || page % kPageSize ||
        row >= kPageSize || page + row >= count) {
        current = {};
        return;
    }
    List list;
    list.actor = static_cast<int>(record_offset / radial::kRecordSize);
    list.count = count;
    for (unsigned i = 0; i < count; ++i) list.ids[i] = bus_read_u16(ids + 2 * i);

    // Unit target keys are positive. Give every opening of a spell list its
    // own negative keys, including when B reopens it from target selection.
    static int next_key = -1;
    if (list != current.list) {
        if (next_key < std::numeric_limits<int>::min() + static_cast<int>(count)) next_key = -1;
        current.first_key = next_key;
        next_key -= static_cast<int>(count);
        current.list = list;
    }
    current.cursor = static_cast<int>(page + row);
    const int request = android_take_battle_target();
    if (request > current.first_key || request <= current.first_key - static_cast<int>(count)) return;
    const auto index = static_cast<unsigned>(current.first_key - request);
    if (index == page + row) return;
    const auto new_page = index - index % kPageSize;
    row = index % kPageSize;
    if (age) g_cpu.R[11] = new_page;
    else bus_write_u32(sp + 0x3c, new_page);
    bus_write_u32(sp + 0x24, row); // preferred row on the next horizontal page change
    bus_write_u32(sp + (age ? 0x08 : 0x14), 2 * row); // text tile row
    current.cursor = static_cast<int>(index);
}

} // namespace gsr::companion_battle_spells
