// Android Party controls for the stock battle Psynergy and Item selectors.
#pragma once

#include "android_display.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include <array>
#include <cstdint>
#include <limits>

namespace gsr::companion_battle_list {

namespace radial = radial_psynergy;

struct List {
    bool items = false;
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

// At the input wait each picker branches back to redraw the row and page.
// The teardown waits in the same routines fall through instead.
inline std::uint32_t loop_start(std::uint32_t lr) {
    const auto branch = bus_read_u16(lr);
    if ((branch & 0xfc00u) != 0xe400u) return 0; // unconditional backward Thumb B
    return lr + 4 - 2 * (0x800u - (branch & 0x7ffu));
}

enum class Kind { Closed, Psynergy, Item };

inline Kind open_list(std::uint32_t lr, std::uint32_t sp, std::uint32_t spell_draw,
                      std::uint32_t command_check) {
    // Item immediately precedes Psynergy. The mapped spell lookup and battle
    // command check locate these menus across cartridge revisions.
    if (lr < spell_draw - 0x800 || lr >= spell_draw + 0x800) return Kind::Closed;
    const auto loop = loop_start(lr);
    if (!loop) return Kind::Closed;
    if (lr > spell_draw) {
        const auto caller = bus_read_u32(sp + 0x148) & ~1u;
        if (loop < spell_draw && caller < command_check && command_check - caller <= 0x40)
            return Kind::Psynergy;
    } else {
        const auto caller = bus_read_u32(sp + 0x14c) & ~1u;
        // The Item arm comes later in the same command handler. Its list
        // redraw compares the previous page at sp+40 with the live page in r9.
        if (caller > command_check && caller - command_check < 0x900 &&
            bus_read_u16(loop) == 0x9a10 && bus_read_u16(loop + 2) == 0x4591)
            return Kind::Item;
    }
    return Kind::Closed;
}

inline void frame(Layout layout, std::uint32_t spell_draw, std::uint32_t command_check) {
    const auto sp = g_cpu.R[13];
    const auto kind = open_list(g_cpu.R[14] & ~1u, sp, spell_draw, command_check);
    if (kind == Kind::Closed || !radial::game) {
        current = {};
        return;
    }
    const bool items = kind == Kind::Item;
    const auto ids = bus_read_u32(sp + (items ? 0x4c : 0x48));
    const auto count = bus_read_u32(sp + (items ? 0x48 : 0x44));
    const auto record = bus_read_u32(sp + (items ? 0x150 + 0x48 : 0x30));
    const auto record_offset = record - radial::game->records;
    const bool age = layout == Layout::Age;
    auto& row = g_cpu.R[items || age ? 8 : 10];
    const bool page_in_register = items || age;
    auto& page_register = g_cpu.R[items ? 9 : 11];
    const auto page = page_in_register ? page_register : bus_read_u32(sp + 0x3c);
    constexpr unsigned kPageSize = 5;
    if (count > (items ? random_weapons::kItemSlots : radial::kAbilitySlots) ||
        ids < 0x02000000u || ids > 0x02040000u - 2 * count || (ids & 1u) ||
        record_offset >= radial::kCasters * radial::kRecordSize || record_offset % radial::kRecordSize ||
        page >= count || page % kPageSize || row >= kPageSize || page + row >= count) {
        current = {};
        return;
    }
    List list;
    list.actor = static_cast<int>(record_offset / radial::kRecordSize);
    list.items = items;
    // Item receives the acting character ID and a reordered copy of the bag.
    // Its caller keeps the same character record for resolving A to a slot.
    if (items && bus_read_u32(sp + 0x50) != static_cast<unsigned>(list.actor)) {
        current = {};
        return;
    }
    list.count = count;
    for (unsigned i = 0; i < count; ++i) list.ids[i] = bus_read_u16(ids + 2 * i);

    // Unit target keys are positive. Give every opening of either list its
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
    if (page_in_register) page_register = new_page;
    else bus_write_u32(sp + 0x3c, new_page);
    bus_write_u32(sp + (items ? 0x2c : 0x24), row); // preferred row on the next horizontal page change
    const unsigned tile_row_offset = !age ? 0x14 : items ? 0x10 : 0x08;
    bus_write_u32(sp + tile_row_offset, 2 * row);
    current.cursor = static_cast<int>(index);
}

} // namespace gsr::companion_battle_list
