// Android Party controls for the stock battle action lists.
#pragma once

#include "android_display.h"
#include "companion_battle_opening.h"
#include "radial_psynergy.h"
#include "random_weapons.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

namespace gsr::companion_battle_list {

namespace radial = radial_psynergy;

namespace opening = companion_battle_opening;
using opening::Kind;
inline constexpr unsigned kPageSize = 5;
inline constexpr unsigned kSummonPageSize = 4;
inline constexpr unsigned kSummonEnd = 0x20; // terminates the stock list of summon indices
inline constexpr unsigned kSummonRecordSize = 8;
inline constexpr unsigned kDjinnPerElement = 20; // bits scanned by the stock picker
inline constexpr unsigned kDjinnSlots = 4 * kDjinnPerElement;

struct List {
    Kind kind = Kind::Closed;
    int actor = -1;
    unsigned count = 0;
    std::array<std::uint16_t, kDjinnSlots> ids{};
    std::uint32_t summon_table = 0; // ids index these cartridge records for Summon
    std::array<std::uint8_t, 6> commands{}; // the icons of a Command list, whose ids are text lines
    bool operator==(const List&) const = default;
};

struct Picker {
    List list;
    int opening = 0, cursor = -1; // the cursor stays -1 in an empty list
    bool operator==(const Picker&) const = default;
};
inline Picker current;

// The game's frame routine reads the open menus again after an attachment.
// A view's first snapshot waits for that, or briefly if the game is not running it.
inline unsigned read_view = 0;
inline unsigned long long read_epoch = 0; // the loaded state `current` was read in
inline bool status_labels = false; // the companion can label this revision's Status page
inline bool menus_read(unsigned view) {
    if (read_view == view) return true;
    using Clock = std::chrono::steady_clock;
    static unsigned waiting = 0;
    static Clock::time_point since{};
    if (waiting != view) {
        waiting = view;
        since = Clock::now();
    }
    return Clock::now() - since >= std::chrono::milliseconds(200);
}

enum class Layout { Seal, Age };

// Where each picker's frame keeps its saved return address.
inline constexpr std::uint32_t caller_offset(Layout layout, Kind kind) {
    switch (kind) {
    case Kind::Psynergy: return 0x148;
    case Kind::Item: return 0x14c;
    case Kind::Djinn: return 0xfc;
    case Kind::Summon: return 0x190;
    case Kind::Status: return layout == Layout::Age ? 0x300 : 0x17c;
    case Kind::SwitchReserve: return 0x4c;
    default: return 0x58; // Command
    }
}

// At the input wait each picker branches back to redraw the row and page.
// The teardown waits in the same routines fall through instead.
inline std::uint32_t loop_start(std::uint32_t lr) {
    const auto branch = bus_read_u16(lr);
    if (branch == 0xf7ffu) { // Djinn needs a long backward branch (Thumb BL within 4 KiB)
        const auto low = bus_read_u16(lr + 2);
        if ((low & 0xf800u) == 0xf800u) return lr + 4 - 2 * (0x800u - (low & 0x7ffu));
    }
    if ((branch & 0xfc00u) != 0xe400u) return 0; // unconditional backward Thumb B
    return lr + 4 - 2 * (0x800u - (branch & 0x7ffu));
}

// L/R ends by storing the new unit and requesting a Status redraw before
// the frame wait.
inline bool status_wait(Layout layout, std::uint32_t lr) {
    const bool age = layout == Layout::Age;
    return bus_read_u16(lr - 0xc) == (age ? 0x9324 : 0x4692) && bus_read_u16(lr - 0xe) == (age ? 0x206f : 0x9315);
}

inline Kind open_list(Layout layout, std::uint32_t lr, std::uint32_t sp, std::uint32_t spell_draw,
                      std::uint32_t command_check) {
    const auto saved_return = [&](Kind kind) { return bus_read_u32(sp + caller_offset(layout, kind)) & ~1u; };
    // Switch starts in the ordinary ally target picker. Its reserve preview
    // resumes by indexing the waiting list, then checks B before A or Left/Right.
    if (layout == Layout::Age && lr < command_check && command_check - lr < 0xc00 &&
        bus_read_u16(lr) == 0x9906 && bus_read_u16(lr + 2) == 0x9a00 && bus_read_u16(lr + 6) == 0x5a8b) {
        const auto caller = saved_return(Kind::SwitchReserve);
        if (caller > lr && caller < command_check && bus_read_u16(caller) == 0x1c06 &&
            bus_read_u16(caller + 2) == 0x42ae) return Kind::SwitchReserve;
    }
    // Item immediately precedes Psynergy. The mapped spell lookup and battle
    // command check locate these menus across cartridge revisions.
    if (lr < spell_draw - 0x5000 || lr >= spell_draw + 0x800) return Kind::Closed;
    // The opening-menu caller of the Status wait frees its temporary roster.
    const bool age = layout == Layout::Age;
    if (status_wait(layout, lr)) {
        const auto caller = saved_return(Kind::Status);
        if (caller > command_check - 0x600 && caller < command_check &&
            bus_read_u16(caller - 6) == 0x1c29 && bus_read_u16(caller) == (age ? 0x1c38 : 0x1c30))
            return Kind::Status;
    }
    const auto loop = loop_start(lr);
    if (!loop) return Kind::Closed;
    if (lr < spell_draw - 0x1800) {
        // Both battle callers use the icon menu's count and cursor pointers.
        const auto caller = saved_return(Kind::Command);
        if (bus_read_u16(loop - 4) != 0x9704 || bus_read_u16(loop - 2) != 0x9106 ||
            caller <= command_check - 0x600 || caller >= command_check)
            return Kind::Closed;
        const auto mode = bus_read_u32(sp + 0x34);
        if (mode == 1 && bus_read_u16(caller - 6) == 0x2001) return Kind::Command;
        // The opening caller takes the result in r6 and skips its automatic Fight fallback.
        if (mode == 0 && bus_read_u16(caller) == 0x1c06 && bus_read_u16(caller + 2) == 0xe000 &&
            bus_read_u16(caller + 4) == 0x260e)
            return Kind::Command;
        return Kind::Closed;
    }
    if (lr < spell_draw - 0x800) {
        // Summon's redraw compares the live page (r11) with the last page
        // drawn (r9). Only the battle command's call supplies an acting hero.
        if (bus_read_u16(loop) == 0x45cb) {
            const auto caller = saved_return(Kind::Summon);
            if (caller > command_check && caller - command_check < 0x900 &&
                bus_read_u16(caller) == 0x1c06) return Kind::Summon;
        }
        // The Djinn arm passes (actor, 1). The redraw compares its previous
        // row at sp+0x40 with the live row in r10.
        const auto caller = saved_return(Kind::Djinn);
        if (caller > command_check && caller - command_check < 0x900 &&
            bus_read_u16(caller - 8) == 0x2101 && bus_read_u16(caller - 6) == 0x9810 &&
            bus_read_u16(loop + 6) == 0x9910 && bus_read_u16(loop + 8) == 0x458a)
            return Kind::Djinn;
    } else if (lr > spell_draw) {
        const auto caller = saved_return(Kind::Psynergy);
        if (loop < spell_draw && caller < command_check && command_check - caller <= 0x40)
            return Kind::Psynergy;
    } else {
        const auto caller = saved_return(Kind::Item);
        // The Item arm comes later in the same command handler. Its list
        // redraw compares the previous page at sp+40 with the live page in r9.
        if (caller > command_check && caller - command_check < 0x900 &&
            bus_read_u16(loop) == 0x9a10 && bus_read_u16(loop + 2) == 0x4591)
            return Kind::Item;
    }
    return Kind::Closed;
}

inline bool valid_cursor(unsigned count, unsigned page, unsigned row, unsigned page_size = kPageSize) {
    return page < count && page % page_size == 0 && row < page_size && page + row < count;
}

// Publish the game cursor and return a different row only for a tap on this opening.
// The row is redrawn before the game reads an A pressed here.
inline int select_row(Layout layout, const List& list, unsigned page, unsigned row) {
    const auto slot = g_cpu.R[13] + caller_offset(layout, list.kind);
    // B on the opening menu is read by The Lost Age only.
    const bool back = list.kind != Kind::Command || list.actor >= 0 || layout == Layout::Age;
    opening::wait(list.kind, slot, bus_read_u32(slot), back, list == current.list);
    current.list = list;
    current.opening = opening::current.id;
    current.cursor = list.count ? static_cast<int>(page + row) : -1;
    const auto request = opening::pending();
    if (request.action != CompanionBattleRequest::Aim && request.action != CompanionBattleRequest::Accept) return -1;
    const bool listed = static_cast<unsigned>(request.value) < list.count;
    // A picker can ignore A in the frame it redraws a moved row (The Lost Age's reserve and
    // Djinn): every list moves first and presses at the next hook.
    if (listed && request.action == CompanionBattleRequest::Accept && list.kind != Kind::Status &&
        request.value != current.cursor)
        return current.cursor = request.value;
    // Status only shows its units.
    if (listed && request.action == CompanionBattleRequest::Accept && list.kind != Kind::Status &&
        !opening::press(opening::kA)) return -1;
    android_take_battle_request();
    if (!listed || request.value == current.cursor) return -1;
    return current.cursor = request.value;
}

// Both caption painters load a cartridge-specific text base, add it to the
// command ID and draw the result in the icon menu's window.
inline unsigned command_text_base(std::uint32_t lr) {
    for (auto pc = loop_start(lr); pc + 8 < lr; pc += 2) {
        const auto literal = bus_read_u16(pc + 2); // ldr r3, [pc, #imm]
        if (bus_read_u16(pc) == 0x58c8 && (literal & 0xff00) == 0x4b00 &&
            bus_read_u16(pc + 4) == 0x6829 && bus_read_u16(pc + 6) == 0x18c0)
            return bus_read_u32(((pc + 6) & ~3u) + 4 * (literal & 0xff));
    }
    return 0;
}

// A battle that plays itself replaces the keys in Command, Djinn, Summon and
// Target while word 0xd8 of its control block is set. Each picker reads the
// block from the same slot; the target picker's read before its frame wait
// gives it: `ldr r3, =slot` (Seal) or `r3 = 0x03000000 + imm` (Age), then
// `ldr r2, [r3]; adds r3, r2, #0; adds r3, #0xd8; ldr r3, [r3]`.
inline std::uint32_t scripted_slot = 0; // zero when the code does not match: then always scripted
inline void find_scripted_slot(std::uint32_t target_return) {
    for (auto pc = target_return - 2; target_return && pc > target_return - 0x400; pc -= 2) {
        if (bus_read_u16(pc) != 0x681a || bus_read_u16(pc + 2) != 0x1c13 || bus_read_u16(pc + 4) != 0x33d8 ||
            bus_read_u16(pc + 6) != 0x681b) continue;
        const auto load = bus_read_u16(pc - 2);
        if ((load & 0xff00) == 0x4b00)
            scripted_slot = bus_read_u32(((pc + 2) & ~3u) + 4 * (load & 0xff));
        else if ((load & 0xff00) == 0x3300 && bus_read_u16(pc - 6) == 0x23c0 && bus_read_u16(pc - 4) == 0x049b)
            scripted_slot = 0x03000000u + (load & 0xff);
        return;
    }
}
inline bool scripted() {
    const auto block = scripted_slot ? bus_read_u32(scripted_slot) : 0;
    const bool ram = (block >= 0x02000000u && block < 0x02040000u - 0xdc) ||
                     (block >= 0x03000000u && block < 0x03008000u - 0xdc);
    return !ram || (block & 3u) || bus_read_u32(block + 0xd8);
}
// A picker left to the stock game, in the attachment and loaded state it was seen in.
struct Stock {
    unsigned view = 0;
    unsigned long long epoch = 0;
};
inline Stock stock;
// A picker the companion does not serve keeps the stock top screen and Back
// until a recognised one opens.
inline void leave_to_stock() { stock = {android_companion_view(), g_runtime_state_epoch}; }
inline bool refuse_scripted() {
    if (!scripted()) return false;
    leave_to_stock();
    return true;
}

inline void command_frame(Layout layout, std::uint32_t sp, std::uint32_t lr) {
    const auto menu = g_cpu.R[9];
    if (menu < 0x02000000u || menu > 0x02040000u - 0x1e0 || (menu & 3u) ||
        bus_read_u32(sp + 0x10) != menu + 0x1b0 || bus_read_u32(sp + 0x18) != menu + 0x1c0) {
        current = {};
        return;
    }
    if (refuse_scripted()) {
        current = {};
        return;
    }
    const auto count = bus_read_u32(menu + 0x1b0);
    const auto cursor = bus_read_u32(menu + 0x1c0);
    static const auto text_base = command_text_base(lr);
    if (count > 6 || cursor >= count || !text_base || text_base > 0xff00) {
        current = {};
        return;
    }
    List list;
    list.kind = Kind::Command;
    if (bus_read_u32(sp + 0x34) == 1) {
        const auto actor = bus_read_u32(sp + 0x5c + 0x40);
        if (actor >= radial::kCasters) {
            current = {};
            return;
        }
        list.actor = static_cast<int>(actor);
    }
    list.count = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto command = bus_read_u32(menu + 0x1c8 + 4 * i);
        if (command > 0xff) {
            current = {};
            return;
        }
        list.ids[i] = text_base + command;
        list.commands[i] = command;
    }
    const int index = select_row(layout, list, 0, cursor);
    if (index >= 0) bus_write_u32(menu + 0x1c0, index);
}

inline void djinn_frame(Layout layout, std::uint32_t sp) {
    const auto actor = bus_read_u32(sp + 0x4c);
    const auto count = bus_read_u32(sp + 0x34);
    const auto entries = bus_read_u32(sp + 0x38);
    auto& row = g_cpu.R[10];
    auto& page = g_cpu.R[11];
    if (refuse_scripted() || actor >= radial::kCasters || count > kDjinnSlots || (count && !valid_cursor(count, page, row)) ||
        entries < 0x02000000u || entries > 0x02040000u - 4 * count || (entries & 3u)) {
        current = {};
        return;
    }

    List list;
    list.kind = Kind::Djinn;
    list.actor = static_cast<int>(actor);
    list.count = count;
    for (unsigned i = 0; i < count; ++i) {
        // The game packs element and index below its standby and recovery flags.
        const auto id = bus_read_u16(entries + 4 * i);
        const unsigned element = id >> 8, number = id & 0xff;
        if (element >= 4 || number >= kDjinnPerElement) {
            current = {};
            return;
        }
        // Both games draw Djinni names from ability-name line 300 onward.
        list.ids[i] = 300 + element * kDjinnPerElement + number;
    }
    const int index = select_row(layout, list, page, row);
    if (index < 0) return;
    row = index % kPageSize;
    page = index - row;
    bus_write_u32(sp + 0x24, row); // preferred row when paging with left/right
}

inline void summon_frame(Layout layout, std::uint32_t sp) {
    const auto actor = bus_read_u32(sp + 0x194 + 0x40); // battle command's actor
    const auto count = bus_read_u32(sp + 0x50);
    const auto entries = bus_read_u32(sp + 0x20); // sorted indices in the picker's stack frame
    auto& row = g_cpu.R[10];
    auto& page = g_cpu.R[11];
    const auto drawn_page = g_cpu.R[9];
    if (refuse_scripted() || actor >= radial::kCasters || count > kSummonEnd ||
        entries != sp + 0xf0 || bus_read_u8(entries + count) != kSummonEnd ||
        !valid_cursor(count, page, row, kSummonPageSize) ||
        !valid_cursor(count, drawn_page, 0, kSummonPageSize)) {
        current = {};
        return;
    }
    List list;
    list.kind = Kind::Summon;
    list.actor = static_cast<int>(actor);
    list.count = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u8(entries + i);
        if (id >= kSummonEnd) {
            current = {};
            return;
        }
        list.ids[i] = id;
    }
    // The page painter retains the record of its last visible summon. Use
    // that entry to locate the running cartridge's name IDs and Djinn costs.
    const auto last = std::min(drawn_page + kSummonPageSize, count) - 1;
    list.summon_table = bus_read_u32(sp + 0x24) - kSummonRecordSize * list.ids[last];
    if ((list.summon_table & 3u) || list.summon_table < 0x08000000u ||
        list.summon_table > 0x0a000000u - kSummonEnd * kSummonRecordSize) {
        current = {};
        return;
    }
    const int index = select_row(layout, list, page, row);
    if (index < 0) return;
    row = index % kSummonPageSize;
    page = index - row;
    bus_write_u32(sp + 0x30, row); // preferred row for the next page
    bus_write_u32(sp + 0x10, 2 * row); // hand and tile highlight
}

inline void switch_reserve_frame(Layout layout, std::uint32_t sp) {
    const auto count = g_cpu.R[11];
    const auto cursor = bus_read_u32(sp + 0x14);
    const auto entries = sp + 0x24;
    const auto outgoing = g_cpu.R[10];
    if (outgoing >= radial::kCasters || count > 4 || cursor >= count || bus_read_u32(sp + 0x18) != entries ||
        bus_read_u32(sp) != 2 * cursor || bus_read_u16(entries + 2 * count) != 0xff) {
        current = {};
        return;
    }
    List list;
    list.kind = Kind::SwitchReserve;
    list.actor = static_cast<int>(outgoing);
    list.count = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(entries + 2 * i);
        if (id >= radial::kCasters) {
            current = {};
            return;
        }
        list.ids[i] = id;
    }
    const int index = select_row(layout, list, 0, cursor);
    if (index < 0) return;
    // Match Left/Right. The game previews this member in the outgoing slot,
    // restores it on B and updates party order only when the player presses A.
    bus_write_u32(sp + 0x14, index);
    bus_write_u32(sp, 2 * index);
    bus_write_u32(sp + 0x10, 1);
}

inline void status_frame(Layout layout, std::uint32_t sp) {
    const bool age = layout == Layout::Age;
    const auto cursor_slot = sp + (age ? 0x7c : 0x44);
    const auto unit_slot = sp + (age ? 0x90 : 0x54);
    const auto cursor = bus_read_u32(cursor_slot);
    const auto count = bus_read_u32(unit_slot + 4);
    const auto entries = bus_read_u32(unit_slot + 8);
    // The temporary roster allocator uses IWRAM first and falls back to EWRAM.
    const auto bytes = 2 * (count + 1);
    const bool in_iwram = entries >= 0x03000000u && entries <= 0x03008000u - bytes;
    const bool in_ewram = entries >= 0x02000000u && entries <= 0x02040000u - bytes;
    if (count > radial::kCasters || cursor >= count || (entries & 1u) || (!in_iwram && !in_ewram) ||
        bus_read_u16(entries + 2 * count) != 0xff) {
        current = {};
        return;
    }
    List list;
    list.kind = Kind::Status;
    list.count = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = bus_read_u16(entries + 2 * i);
        if (id >= radial::kCasters) { // Status can also be opened on enemy units
            current = {};
            return;
        }
        list.ids[i] = id;
    }
    if (list.ids[cursor] != bus_read_u32(unit_slot)) {
        current = {};
        return;
    }
    const int index = select_row(layout, list, 0, cursor);
    if (index < 0) return;
    bus_write_u32(cursor_slot, index);
    bus_write_u32(unit_slot, list.ids[index]);
    if (age) bus_write_u32(sp + 0x84, 1);
    else g_cpu.R[10] = 1; // Seal keeps the redraw flag in r10 across the frame wait
}

// Returns with `current` as it was when no list waits here. Its opening decides whether it has closed.
inline void serve(Layout layout, Kind kind, std::uint32_t sp, std::uint32_t lr);
inline unsigned served = 0; // counts the hooks a picker's own wait was served at, with its stack in sp
inline void frame(Layout layout, std::uint32_t spell_draw, std::uint32_t command_check) {
    const unsigned view = android_companion_view();
    read_epoch = g_runtime_state_epoch;
    read_view = view; // the shop and town menus are read just before this
    const auto sp = g_cpu.R[13];
    const auto lr = g_cpu.R[14] & ~1u;
    const auto kind = open_list(layout, lr, sp, spell_draw, command_check);
    // Status from another caller (L/R at a hero's command row) keeps the stock page.
    if (kind == Kind::Closed && lr >= spell_draw - 0x5000 && lr < spell_draw + 0x800 && status_wait(layout, lr))
        leave_to_stock();
    if (kind == Kind::Closed || !radial::game) return;
    if (kind == Kind::Status && !status_labels) {
        current = {};
        leave_to_stock();
        return;
    }
    serve(layout, kind, sp, lr);
    ++served;
    // A picker found by its caller whose state does not validate is left to the stock game.
    if (current.list.kind == Kind::Closed) leave_to_stock();
}

inline void serve(Layout layout, Kind kind, std::uint32_t sp, std::uint32_t lr) {
    if (kind == Kind::Djinn) {
        djinn_frame(layout, sp);
        return;
    }
    if (kind == Kind::Command) {
        command_frame(layout, sp, lr);
        return;
    }
    if (kind == Kind::Status) {
        status_frame(layout, sp);
        return;
    }
    if (kind == Kind::SwitchReserve) {
        switch_reserve_frame(layout, sp);
        return;
    }
    if (kind == Kind::Summon) {
        summon_frame(layout, sp);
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
    if (count > (items ? random_weapons::kItemSlots : radial::kAbilitySlots) ||
        ids < 0x02000000u || ids > 0x02040000u - 2 * count || (ids & 1u) ||
        record_offset >= radial::kCasters * radial::kRecordSize || record_offset % radial::kRecordSize ||
        (count && !valid_cursor(count, page, row))) {
        current = {};
        return;
    }
    List list;
    list.actor = static_cast<int>(record_offset / radial::kRecordSize);
    list.kind = kind;
    // Item receives the acting character ID and a reordered copy of the bag.
    // Its caller keeps the same character record for resolving A to a slot.
    if (items && bus_read_u32(sp + 0x50) != static_cast<unsigned>(list.actor)) {
        current = {};
        return;
    }
    list.count = count;
    for (unsigned i = 0; i < count; ++i) list.ids[i] = bus_read_u16(ids + 2 * i);

    const int index = select_row(layout, list, page, row);
    if (index < 0) return;
    const auto new_page = index - index % kPageSize;
    row = index % kPageSize;
    if (page_in_register) page_register = new_page;
    else bus_write_u32(sp + 0x3c, new_page);
    bus_write_u32(sp + (items ? 0x2c : 0x24), row); // preferred row on the next horizontal page change
    const unsigned tile_row_offset = !age ? 0x14 : items ? 0x10 : 0x08;
    bus_write_u32(sp + tile_row_offset, 2 * row);
}

} // namespace gsr::companion_battle_list
