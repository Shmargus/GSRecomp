// Companion cursors for the stock shop. The merchant owns sales, purchases, quantities and equipment prompts.
// This owner names the stock wait the shop is in and moves its cursor; the Town panel
// (companion_town_panel.h) publishes it and presses A or B.
#pragma once
#include "companion_battle_list.h"
#include "companion_town.h"
#include "save_editor.h"

namespace gsr::companion_shop {
namespace radial = radial_psynergy;

// The Town panel's pages and waits, shared with the inn and Sanctum (companion_town.h).
using companion_town::Page;
using companion_town::Wait;
// The shop's Yes/No questions, told apart by the code after the call to the shop's Yes/No routine
// (Seal b0634, Age 08108630): "Still want it?", "Equip it now?", a sale quote, a repair quote.
enum Question { Other, StillWant, EquipNow, Sale, Repair };

// Shop struct fields (stock_shop.md "Common facts"), The Broken Seal then The Lost Age.
inline unsigned roster_count(bool age, std::uint32_t shop) { return bus_read_u8(shop + (age ? 0x504 : 0x3a7)); }
inline unsigned roster(bool age, std::uint32_t shop, unsigned i) {
    return bus_read_u16(shop + (age ? 0x4ca : 0x36e) + 2 * i);
}
inline unsigned stock_count(bool age, std::uint32_t shop) {
    return age ? bus_read_u16(shop + 0x502) : bus_read_u8(shop + 0x3a6);
}
inline unsigned stock(bool age, std::uint32_t shop, unsigned i) {
    return bus_read_u16(shop + (age ? 0x270 : 0x26c) + 2 * i);
}
inline unsigned chosen(bool age, std::uint32_t shop) { return bus_read_u16(shop + (age ? 0x4fc : 0x39e)); }
inline int kind(bool age, std::uint32_t shop) { return std::int8_t(bus_read_u8(shop + (age ? 0x506 : 0x3a9))); }
// 0 Buy, 1 Sell, 2 Artifacts, 3 Repair (Age 4 is the forge); 0 also before the first service.
inline int mode(bool age, std::uint32_t shop) { return bus_read_u8(shop + (age ? 0x507 : 0x3aa)); }
inline unsigned roster_index(bool age, std::uint32_t shop, unsigned hero) {
    const unsigned count = roster_count(age, shop);
    unsigned index = 0;
    while (index < count && roster(age, shop, index) != hero) ++index;
    return index;
}

inline int question(std::uint32_t caller) {
    const auto at = [&](unsigned k) { return bus_read_u16(caller + 2 * k); };
    if (at(0) == 0x2800 && at(1) == 0xd001 && at(2) == 0x2000) return EquipNow;
    if (at(0) == 0x2800 && at(1) == 0xd00c) return Sale;
    if (at(0) == 0x2800 && at(1) == 0xd004 && at(2) == 0x4658) return Repair;
    if ((at(0) & 0xfe00) == 0x2200 && at(2) == 0x2800) return StillWant;
    return Other;
}

// The wait at this frame hook during a shop visit (`shop` is the shop struct). Waits are matched
// by their code (C0040, stock_shop.md): the shop part of the service module precedes `anchor`.
inline Wait read(bool age, std::uint32_t anchor, std::uint32_t shop) {
    Wait wait;
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    wait.lr = lr;
    const unsigned heroes = roster_count(age, shop);
    if (!heroes || heroes > radial::kCasters) return wait;
    const auto in_shop = [&](std::uint32_t at) { return at < anchor && anchor - at < 0x2900; };
    if (const auto icons = companion_town::icon_picker(age, lr)) {
        // The common picker: the four services return to the shop's main routine; a Yes/No goes
        // through the shop's Yes/No routine, whose caller's return address is at sp + 0x40.
        const unsigned count = bus_read_u16(icons + 0x8e), index = bus_read_u16(icons + 0x8c);
        const auto caller = bus_read_u32(sp + (count == 4 ? 0x24 : 0x40)) & ~1u;
        if (index >= count || !in_shop(caller)) return wait;
        if (count == 4) wait.page = Page::Services;
        else if (count == 2 && bus_read_u16(icons + 0x84) == 0x0605) {
            wait.page = Page::Confirm;
            wait.question = question(caller);
            if (wait.question == Sale) {
                // The sale quote (Seal b1f4c, Age 0810A108) holds the hero's record in r6 and the
                // count in r7 (-1, the old piece, already made 1), which the Yes/No routine pushed
                // at sp + 0x38 and sp + 0x3c; its own frame at sp + 0x44 keeps the bag slot.
                const auto record = bus_read_u32(sp + 0x38);
                const unsigned slot = bus_read_u32(sp + 0x44 + (age ? 0x10 : 0xc)), amount = bus_read_u32(sp + 0x3c);
                for (unsigned hero = 0; hero < radial::kCasters; ++hero)
                    if (radial::record(hero) == record) wait.hero = int(hero);
                if (wait.hero >= 0 && slot < random_weapons::kItemSlots && amount && amount < 100) {
                    wait.slot = int(slot);
                    wait.amount = int(amount);
                } else wait.hero = -1;
            }
        } else return wait;
        wait.icons = icons;
        wait.cursor = int(index);
        wait.count = int(count);
        return wait;
    }
    if (!in_shop(lr)) return wait;
    const auto at = [&](int k) { return bus_read_u16(lr + 2 * k); };
    if (at(-3) == 0x2001 && (at(0) & 0xf800) == 0xf000 && at(2) == 0x2800 && at(3) == 0xd0f8) {
        // The shop's say routines (Seal b04dc and b0574, Age 081084F4 and 0810857C) wait for the window to close.
        wait.page = Page::Message;
        wait.back = false;
        return wait;
    }
    // The repair's hammer (Seal b2434, Age 0810A3EC): five fixed frame waits in a row (10, three of 110, 20
    // frames) between its sounds. Named by the first, so the five are one wait (C0042).
    for (int k = 0; k < 5; ++k) {
        const auto head = lr - 6 - 0xc * k;
        const auto op = [&](unsigned at) { return bus_read_u16(head + at); };
        if (op(0) == 0x200a && op(6) == 0x2064 && op(0xc) == 0x206e && op(0x18) == 0x206e && op(0x24) == 0x206e &&
            op(0x2a) == 0x2070 && op(0x30) == 0x2014) {
            wait.page = Page::Message;
            wait.back = false;
            wait.busy = true;
            wait.lr = head;
            return wait;
        }
    }
    if (at(-3) == 0x2001 && (at(0) & 0xff00) == 0x4a00 && at(1) == (age ? 0x6853 : 0x6813) && at(2) == 0x2201 &&
        at(3) == 0x4013) {
        // The quantity spinner (Seal b1614, Age 081096F8): index r7, count r9, unit price at sp + 0xc.
        const unsigned index = g_cpu.R[7], most = g_cpu.R[9];
        if (!most || most > 99 || index >= most) return wait;
        wait.page = Page::Quantity;
        wait.cursor = int(index) + 1;
        wait.count = int(most);
        wait.unit = int(bus_read_u32(sp + 0xc));
        return wait;
    }
    auto loop = anchor - lr < 0x2000 ? companion_battle_list::loop_start(lr) : 0;
    // Age's Game Ticket picker redraws its portrait page with a wait inside the loop (`cmp r7,#2`), 0x58
    // bytes after its head (C0042).
    // Age's recipient picker redraws a new page of four portraits the same way (`mov r2,r9; cmp r2,#2`),
    // 0x70 bytes after its head (08108E30): unnamed, that hook would close the opening and its aim.
    // Sell and Repair's hero picker has the Game Ticket picker's loop shape and redraw, 0x52 bytes after its
    // head (08109B5E; seen on the Thor in T20): the head names which (companion_town::page_redraw).
    std::uint32_t redrawn = 0;
    if (age && !loop && anchor - lr < 0x2000)
        for (const std::uint32_t head : {0x58u, 0x52u}) {
            const auto start = companion_town::page_redraw(lr, 0x2f02, head);
            if (!redrawn && start && bus_read_u16(start) == 0x2f00) redrawn = start;
        }
    const bool redraw = redrawn != 0;
    const auto paged_at = age && !loop && anchor - lr < 0x2000 && at(-14) == 0x464a ?
        companion_town::page_redraw(lr, 0x2a02, 0x70) : 0;
    const bool paged = paged_at != 0;
    if (redraw) loop = redrawn;
    if (paged) loop = paged_at;
    if (!loop) return wait;
    const auto first = bus_read_u16(loop);
    const int service = mode(age, shop);
    // The Game Ticket a purchase earns (Seal b24e4, Age 0810A490): "So who gets this?" in a picker of its
    // own, the ticket (0xE4) as the shop's item until it is given or declined. Cursor Seal r7 (wrapped as
    // Recipient's), Age [sp + 4]; redraw Seal r11, Age r7 (stock_shop.md Buy step 8).
    const bool gift = (service == 0 || service == 2) && chosen(age, shop) == 0xe4 &&
        (age ? first == 0x2f00 && bus_read_u16(loop + 4) == 0x9c01 && bus_read_u16(loop + 0x3e) == 0x2f02 :
               first == 0x465b && bus_read_u16(loop + 2) == 0x2b00 && bus_read_u16(loop + 0x18) == 0x23db);
    if (redraw && !gift && service != 1 && service != 3) return wait;
    // Buy and Artifacts use the same shelf and recipient redraw loops. Artifacts
    // rebuilds the shop's stock from available copies before entering the shelf.
    const bool shelf = age ? first == 0x23a0 && bus_read_u16(loop + 4) == 0x3302 :
        (first & 0xff00) == 0x4b00 && bus_read_u16(loop + 2) == 0x4453 && bus_read_u16(loop + 0x12) == 0x229b;
    const bool choosing = first == (age ? 0x4659 : 0x9801) &&
        bus_read_u16(loop + 2) == (age ? 0x2900 : 0x2800) && bus_read_u16(loop + 4) == 0xd006 &&
        bus_read_u16(loop + 0x14) == (age ? 0x4649 : 0x465b);
    if (paged && !choosing) return wait;
    // Sell shares the hero picker, and Age also shares the inventory grid.
    const bool picker = first == (age ? 0x2f00 : 0x464b) &&
        bus_read_u16(loop + (age ? 4 : 2)) == (age ? 0x9c01 : 0x2b00) &&
        (!age || redraw || bus_read_u16(lr + 2) == 0x2000); // exclude the separate service picker
    const bool bag = first == (age ? 0x4649 : 0x4652) &&
        bus_read_u16(loop + 8) == (age ? 0x9806 : 0x9805) && bus_read_u16(lr + 4) == 0x2102;
    if (shelf || choosing || gift) {
        const unsigned slot = age ? bus_read_u32(sp + (gift ? 4 : 0x24)) : g_cpu.R[7];
        if (shelf) {
            const unsigned count = stock_count(age, shop);
            if (slot >= count || count > (age ? 300u : 128u)) return wait;
            wait.page = Page::Shelf;
            wait.cursor = int(slot);
            wait.count = int(count);
            return wait;
        }
        // Seal wraps the D-pad index at the beginning of the next redraw.
        if (slot >= heroes && (age || (slot != heroes && slot != UINT32_MAX))) return wait;
        wait.page = Page::Recipient;
        wait.cursor = int(slot == UINT32_MAX ? heroes - 1 : slot % heroes);
        if (gift || age) {
            // Both of Age's waits are the one picker: the loop names it, so a cursor move keeps the opening.
            wait.gift = gift;
            wait.redraw = redraw || paged;
            wait.lr = loop;
        }
        return wait;
    }
    if ((!picker && !bag) || (service != 1 && service != 3)) return wait;
    if (picker) {
        const unsigned index = age ? bus_read_u32(sp + 4) : g_cpu.R[7];
        if (index >= heroes) return wait;
        wait.page = Page::Heroes;
        wait.cursor = int(index);
        if (age) {
            // One picker at both of its waits, as Recipient's (a26bc50): the loop names it.
            wait.redraw = redraw;
            wait.lr = loop;
        }
        return wait;
    }
    const unsigned member = bus_read_u32(sp + (age ? 0x18 : 0x14)), slot = g_cpu.R[age ? 10 : 7];
    if (member >= radial::kCasters || slot >= random_weapons::kItemSlots) return wait;
    wait.page = Page::Bag;
    wait.hero = int(member);
    wait.cursor = int(slot);
    return wait;
}

// Moves the wait's cursor to `to` (its Wait::cursor value) and asks the loop to redraw it.
inline void aim(bool age, const Wait& wait, int to) {
    const auto sp = g_cpu.R[13];
    switch (wait.page) {
    case Page::Services:
    case Page::Confirm:
        companion_town::move_icon(wait.lr, wait.icons, unsigned(to));
        break;
    case Page::Shelf:
        if (age) bus_write_u32(sp + 0x24, to);
        else g_cpu.R[7] = to;
        g_cpu.R[age ? 9 : 11] = 1;
        break;
    case Page::Recipient:
        if (age) {
            bus_write_u32(sp + (wait.gift ? 4 : 0x24), to);
            // A reserve on a different page also needs the four portraits redrawn.
            auto& redraw = g_cpu.R[wait.gift ? 7 : 9];
            redraw = redraw == 2 || to / 4 != wait.cursor / 4 ? 2 : 1;
        } else {
            g_cpu.R[7] = to;
            g_cpu.R[11] = 1;
        }
        break;
    case Page::Quantity:
        g_cpu.R[7] = to - 1;
        bus_write_u32(sp + 8, 1);
        break;
    case Page::Heroes:
        if (age) {
            bus_write_u32(sp + 4, to);
            g_cpu.R[7] = g_cpu.R[7] == 2 || wait.cursor / 4 != to / 4 ? 2 : 1;
        } else {
            g_cpu.R[7] = to;
            g_cpu.R[9] = 1;
        }
        break;
    case Page::Bag:
        g_cpu.R[age ? 10 : 7] = to;
        g_cpu.R[age ? 9 : 10] = 1;
        break;
    default:
        break;
    }
}
} // namespace gsr::companion_shop
