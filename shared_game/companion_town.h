// Companion cursors for the stock inn and Sanctum, the twin of companion_shop.h. The innkeeper and the
// priest own every rest, treatment and payment: this owner names the stock wait and moves its cursor;
// the Town panel (companion_town_panel.h) publishes it and presses A or B. The common field icon
// picker below serves the shop too.
#pragma once
#include "android_companion.h"
#include "companion_battle_list.h"
#include "party_window_fade.h"
#include <atomic>

namespace gsr::companion_town {
// The Town panel's pages (android_companion.h CompanionTownPanel).
enum class Page { None, Services, Shelf, Recipient, Quantity, Heroes, Bag, Confirm, Message, Patients };
// The Town panel's visit has shown a choice, held through the keeper's messages after it; false
// without a visit or after an unrecognised wait (companion_town_panel.h). The top screen leaves
// the windows below the keeper's message to the panel (battle_clear_top.h).
inline std::atomic<bool> choice{false};
// The inn's and the Sanctum's Yes/No questions, after the shop's (companion_shop::Question).
enum Question { Inn = 5, Donation = 6 };

struct Wait {
    Page page = Page::None;
    // The game's cursor: Services and Confirm the icon (Confirm: 0 Yes, 1 No), Shelf the stock row,
    // Recipient, Heroes and Patients the roster index, Quantity the count, Bag the bag slot.
    int cursor = -1;
    int hero = -1;  // Bag: the bag's hero; a Sale: the seller; a Donation: the patient
    int count = 0;  // Services, Confirm: icons; Shelf: stock rows; Quantity: the largest count; Patients: heroes
    int unit = 0;   // Quantity: the unit price; the inn's and a Donation's Confirm: the price asked
    int question = 0;
    int slot = -1, amount = 0; // a Sale: the bag slot quoted and how many
    int service = -1; // Patients, a Donation: the Sanctum's aid (0 revive, 1 cure poison, 2 evil spirits, 3 curse)
    std::uint32_t lr = 0, icons = 0;
    bool back = true; // B leaves it
    bool gift = false;   // Recipient: the merchant's free Game Ticket picker ("So who gets this?")
    bool redraw = false; // a redraw wait inside the loop, after its registers were read: a cursor moves at a later hook
    bool busy = false;   // Message: the merchant at work (the repair's hammer), nothing to press until it ends
};

inline std::uint32_t call_target(std::uint32_t pc) {
    const auto hi = bus_read_u16(pc), lo = bus_read_u16(pc + 2);
    if ((hi & 0xf800) != 0xf000 || (lo & 0xf800) != 0xf800) return 0;
    const int high = int((hi & 0x7ff) ^ 0x400) - 0x400;
    return (pc + 4 + high * 4096 + (lo & 0x7ff) * 2) | 1u;
}

// Whether `lr` is the common field icon picker's input loop; icon_picker: its icon block (R8), or zero for another wait.
// The four service icons, the inn's Yes/No and the shop's services and Yes/No all use it.
inline bool icon_loop(bool age, std::uint32_t lr) {
    return bus_read_u16(lr) == (age ? 0x6872 : 0x683a) && bus_read_u16(lr + 2) == 0x2301 &&
        bus_read_u16(lr - 6) == 0x2001 && (bus_read_u16(lr - 0x20) & 0xff00) == 0x4b00;
}
inline std::uint32_t icon_picker(bool age, std::uint32_t lr) { return icon_loop(age, lr) ? g_cpu.R[8] : 0; }

// The loop's literal word (its `ldr r3` before the wait): the first text line of the icons' captions.
inline std::uint32_t icon_literal(std::uint32_t lr) {
    return ((lr - 0x20 + 4) & ~3u) + (bus_read_u16(lr - 0x20) & 255) * 4;
}

// The text line of icon `pick`'s caption, as the loop draws it.
inline unsigned icon_line(std::uint32_t lr, std::uint32_t icons, unsigned pick) {
    const auto base = bus_read_u16(icons + 0x92);
    return base ? base + pick : bus_read_u32(icon_literal(lr)) + bus_read_u8(icons + 0x84 + pick);
}

// The text line of the Sanctum's service icon `aid` caption, from the ROM, so a visit that opens past the
// services (an attach or a state load at a donation) names its service too; 0 when not found. The Sanctum
// routine (`anchor`) calls the common picker for its four icons (0x19 + aid) where `neg r1, r1` follows the
// call by 6 bytes (read()), through a veneer (`ldr r4, [pc]; bx r4`). The picker's first calls run the
// input loop (Seal 080284DC, Age 0804D0DC), which draws the captions from its literal: the Sanctum leaves
// the icon block's base 0 (checked on the Thor, both titles).
inline unsigned service_line(bool age, std::uint32_t anchor, unsigned aid) {
    static bool cached_age = false;
    static std::uint32_t cached = 0;
    static unsigned first = 0;
    if (cached != anchor || cached_age != age) {
        cached = anchor;
        cached_age = age;
        first = 0;
        for (auto c = anchor + 4; !first && c < anchor + 0x400; c += 2) {
            auto picker = bus_read_u16(c + 6) == 0x4249 ? call_target(c - 4) & ~1u : 0;
            if (picker && bus_read_u16(picker) == 0x4c00 && bus_read_u16(picker + 2) == 0x4720)
                picker = bus_read_u32(picker + 4) & ~1u;
            for (auto at = picker; picker && !first && at < picker + 0x40; at += 2) {
                const auto input = call_target(at) & ~1u;
                for (auto x = input + 0x20; input && !first && x < input + 0x400; x += 2)
                    if (icon_loop(age, x)) first = bus_read_u32(icon_literal(x)) + 0x19;
            }
        }
    }
    return first && aid < 4 ? first + aid : 0;
}

// The portrait callbacks follow the cursor word. Repaint its caption with
// the same clear and draw calls that follow a D-pad change in this loop.
inline bool move_icon(std::uint32_t lr, std::uint32_t icons, unsigned pick) {
    const auto clear = call_target(lr - 0x50), draw = call_target(lr - 0x14);
    if (!clear || !draw) return false;
    const auto window = bus_read_u32(icons + 0x78);
    bus_write_u16(icons + 0x8c, pick);
    gbarecomp::guest_call(clear, window, 0, 0, 0, nullptr);
    gbarecomp::guest_call(draw, icon_line(lr, icons, pick), window, 0, 0, nullptr);
    return true;
}

// The Sanctum's fee for each hero ID and aid, -1 where the stock eligibility routine (`anchor`) says the
// hero needs none. Both titles' fee routine immediately precedes it. The fee depends on the hero's
// level and eligibility on the record, so a caller reruns this when the page changes, never per frame.
using Fees = std::array<std::array<int, 4>, 8>;
inline Fees fees(bool age, std::uint32_t anchor) {
    Fees fees;
    for (auto& hero : fees) hero.fill(-1);
    const auto fee = anchor - (age ? 0x34u : 0x38u);
    const auto* party = party_window_fade::game;
    if (!party || bus_read_u16(fee) != 0xb520) return fees;
    const unsigned joined = bus_read_u8(party->joined);
    for (unsigned hero = 0; hero < fees.size(); ++hero) {
        if (!(joined & (1u << hero))) continue;
        for (unsigned aid = 0; aid < 4; ++aid) {
            std::uint32_t needed = 0, price = 0;
            if (gbarecomp::guest_call(anchor | 1u, hero, aid, 0, 0, &needed) && needed &&
                gbarecomp::guest_call(fee | 1u, hero, aid, 0, 0, &price))
                fees[hero][aid] = int(price);
        }
    }
    return fees;
}

// Age's portrait pickers (the shop's recipients, Game Ticket and Sell/Repair heroes, the Sanctum's patients)
// redraw a new page of four with a wait of their own inside the input loop, after the loop read its cursor:
// redraw mode 2 (`cmp`: the `cmp rN,#2` 0x1a bytes before the return), then `mov r0,#1`. Returns the loop's
// head, `head` bytes before the return; 0 at any other wait. Such a wait is named by its loop, so a cursor move
// keeps the opening and its aim, and moves at a later hook (Wait::redraw).
inline std::uint32_t page_redraw(std::uint32_t lr, std::uint16_t cmp, std::uint32_t head) {
    return bus_read_u16(lr - 0x1a) == cmp && bus_read_u16(lr - 6) == 0x2001 ? lr - head : 0;
}

// The wait at this frame hook during an inn or Sanctum visit (`record` is the service module's record,
// stock_town.md). `anchor` is the Sanctum's eligibility routine (Seal 080B27B0, Age 0810A898).
inline Wait read(bool age, std::uint32_t anchor, std::uint32_t record) {
    Wait wait;
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    wait.lr = lr;
    const unsigned heroes = bus_read_u8(record + (age ? 0x504 : 0x3a7));
    if (!heroes || heroes > 8) return wait;
    // The Sanctum's patient list (Seal 080B2B10, Age 0810ABF0): service Seal r9 / Age r10, the roster
    // index Seal r6 / Age [sp + 0xc], the highlighted hero Seal r10 / Age r8.
    auto loop = lr > anchor && lr - anchor < 0x800 ? companion_battle_list::loop_start(lr) : 0;
    // Age's portrait page redraw (`cmp r0,#2`, 0810AD50), 0xa8 bytes after the head: the loop already read
    // its patient (r8) for this pass.
    const auto redrawn = !loop && age && lr > anchor && lr - anchor < 0x800 ? page_redraw(lr, 0x2802, 0xa8) : 0;
    const bool redraw = redrawn != 0;
    if (redraw) loop = redrawn;
    if (loop && bus_read_u16(loop) == (age ? 0x9b01 : 0x4643) && bus_read_u16(loop + 2) == 0x2b00 &&
        bus_read_u16(loop + 4) == (age ? 0xd022 : 0xd01c)) {
        const unsigned service = g_cpu.R[age ? 10 : 9];
        unsigned index = age ? bus_read_u32(sp + 0xc) : g_cpu.R[6];
        // Seal wraps the D-pad index at the beginning of the next redraw (as the shop's pickers).
        if (!age && index == UINT32_MAX) index = heroes - 1;
        else if (!age && index == heroes) index = 0;
        if (index >= heroes) {
            // Between a D-pad move and its redraw the index may be out of range: the hero is not.
            const unsigned hero = g_cpu.R[age ? 8 : 10];
            for (index = 0; index < heroes && bus_read_u16(record + (age ? 0x4ca : 0x36e) + 2 * index) != hero;) ++index;
        }
        if (service >= 4 || index >= heroes) return wait;
        // The list waits at more than one call (Age's portrait redraw after a move waits too): the loop
        // names it, so a cursor move keeps the same opening and its aim.
        wait.lr = loop;
        wait.page = Page::Patients;
        wait.cursor = int(index);
        wait.count = int(heroes);
        wait.service = int(service);
        wait.redraw = redraw;
        return wait;
    }
    // The Sanctum's say routine (Seal 080B28C4, Age 0810A9AC) waits for its window to close as the shop's does.
    if (lr > anchor && lr - anchor < 0x400 && bus_read_u16(lr - 6) == 0x2001 && (bus_read_u16(lr) & 0xf800) == 0xf000 &&
        bus_read_u16(lr + 4) == 0x2800 && bus_read_u16(lr + 6) == 0xd0f8) {
        wait.page = Page::Message;
        wait.back = false;
        return wait;
    }
    // The four service icons and the inn's Yes/No use the common field icon picker.
    // Identify its input loop and its caller before inspecting either stack frame.
    const auto icons = icon_picker(age, lr);
    if (!icons) return wait;
    const auto count = bus_read_u16(icons + 0x8e);
    const auto caller = bus_read_u32(sp + (count == 4 ? 0x24 : 0x40)) & ~1u;
    const bool service = count == 4 && bus_read_u32(icons + 0x84) == 0x1c1b1a19 &&
        caller > anchor && caller - anchor < 0x400 && bus_read_u16(caller + 6) == 0x4249;
    const bool question = count == 2 && bus_read_u16(icons + 0x84) == 0x0605 &&
        caller > anchor && caller - anchor < 0xe00 && bus_read_u16(caller) == 0x2800;
    const bool inn = question && bus_read_u16(caller + 4) == 0x4650 && bus_read_u16(caller + 6) == 0x3003;
    const bool donation = question && bus_read_u16(caller + 4) == (age ? 0x1cb0 : 0x4640) &&
        bus_read_u16(caller + 6) == (age ? 0xf7ff : 0x3002);
    const auto index = bus_read_u16(icons + 0x8c);
    if (!(service || inn || donation) || index >= count) return wait;
    if (donation) {
        // The common picker saved the priest's service and patient registers.
        const unsigned aid = bus_read_u32(sp + (age ? 8 : 4)), patient = bus_read_u32(sp + (age ? 0x20 : 8));
        if (aid >= 4 || patient >= 8) return wait;
        wait.service = int(aid);
        wait.hero = int(patient);
    }
    wait.page = service ? Page::Services : Page::Confirm;
    if (!service) {
        wait.question = inn ? Inn : Donation;
        // The price: the inn routine's (Seal r6, Age r5) or the fee (r5), saved by the Yes/No routine.
        wait.unit = int(bus_read_u32(sp + (inn && !age ? 0x38 : 0x34)));
    }
    wait.icons = icons;
    wait.cursor = int(index);
    wait.count = int(count);
    return wait;
}

// Moves the wait's cursor to `to` (its Wait::cursor value) and asks the loop to redraw it.
inline void aim(bool age, const Wait& wait, int to) {
    const auto sp = g_cpu.R[13];
    switch (wait.page) {
    case Page::Services:
    case Page::Confirm:
        move_icon(wait.lr, wait.icons, unsigned(to));
        break;
    case Page::Patients:
        if (age) {
            bus_write_u32(sp + 12, to);
            g_cpu.R[9] = 2; // redraw the portrait page as well as the cursor
        } else {
            g_cpu.R[6] = to;
            bus_write_u32(sp + 4, 1);
        }
        break;
    default:
        break;
    }
}
} // namespace gsr::companion_town
