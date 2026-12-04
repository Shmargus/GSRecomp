// Lower-screen choices at the priest and innkeeper. Transactions stay in the stock menus.
#pragma once
#include "android_display.h"
#include "companion_battle_list.h"
#include "party_window_fade.h"

namespace gsr::companion_town {
enum class Menu { Closed, Services, Patients, Donation, Inn };
struct Visit {
    Menu menu = Menu::Closed;
    int session = 0, cursor = -1, service = -1, patient = -1, price = 0;
    unsigned service_text = 0;
    std::array<std::array<int, 4>, 8> fees{}; // zero means the priest cannot treat this hero
    bool operator==(const Visit&) const = default;
};
inline Visit current;
inline unsigned service_captions;

inline std::uint32_t call_target(std::uint32_t pc) {
    const auto hi = bus_read_u16(pc), lo = bus_read_u16(pc + 2);
    if ((hi & 0xf800) != 0xf000 || (lo & 0xf800) != 0xf800) return 0;
    const int high = int((hi & 0x7ff) ^ 0x400) - 0x400;
    return (pc + 4 + high * 4096 + (lo & 0x7ff) * 2) | 1u;
}

// The common field icon picker's input loop at `lr`: its icon block (R8), or zero for another wait.
// The four service icons, the inn's Yes/No and the shop's services and Yes/No all use it.
inline std::uint32_t icon_picker(bool age, std::uint32_t lr) {
    return bus_read_u16(lr) == (age ? 0x6872 : 0x683a) && bus_read_u16(lr + 2) == 0x2301 &&
        bus_read_u16(lr - 6) == 0x2001 && (bus_read_u16(lr - 0x20) & 0xff00) == 0x4b00 ? g_cpu.R[8] : 0;
}

// The text line of icon `pick`'s caption, as the loop draws it.
inline unsigned icon_line(std::uint32_t lr, std::uint32_t icons, unsigned pick) {
    const auto literal = ((lr - 0x20 + 4) & ~3u) + (bus_read_u16(lr - 0x20) & 255) * 4;
    const auto base = bus_read_u16(icons + 0x92);
    return base ? base + pick : bus_read_u32(literal) + bus_read_u8(icons + 0x84 + pick);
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

inline void enter(Menu menu, int service, bool age, std::uint32_t anchor) {
    static unsigned long long epoch = 0;
    static int next = 0;
    if (current.menu == menu && current.service == service && epoch == g_runtime_state_epoch) return;
    current = {};
    epoch = g_runtime_state_epoch;
    current.menu = menu;
    current.service_text = service_captions;
    current.service = service;
    current.session = next = next % 0x7fffffff + 1;
    if (menu != Menu::Services && menu != Menu::Patients) return;
    // Both titles call the fee routine immediately before the mapped eligibility routine.
    const auto fee = anchor - (age ? 0x34u : 0x38u);
    const auto* party = party_window_fade::game;
    if (!party || bus_read_u16(fee) != 0xb520) return;
    const unsigned joined = bus_read_u8(party->joined);
    for (unsigned hero = 0; hero < current.fees.size(); ++hero) {
        if (!(joined & (1u << hero))) continue;
        for (unsigned aid = 0; aid < 4; ++aid) {
            std::uint32_t needed = 0, price = 0;
            if (gbarecomp::guest_call(anchor | 1u, hero, aid, 0, 0, &needed) && needed &&
                gbarecomp::guest_call(fee | 1u, hero, aid, 0, 0, &price))
                current.fees[hero][aid] = price;
        }
    }
}

inline int choice() {
    const auto tap = android_take_party_request();
    return tap.field == -current.session && tap.target == CompanionPartyRequest::Town ? tap.member : -1;
}

inline void frame(bool age, std::uint32_t anchor) {
    if (!android_companion_view()) {
        current = {};
        return;
    }
    const auto lr = g_cpu.R[14] & ~1u, sp = g_cpu.R[13];
    const auto loop = lr > anchor && lr - anchor < 0x800 ? companion_battle_list::loop_start(lr) : 0;
    if (loop && bus_read_u16(loop) == (age ? 0x9b01 : 0x4643) && bus_read_u16(loop + 2) == 0x2b00 &&
        bus_read_u16(loop + 4) == (age ? 0xd022 : 0xd01c)) {
        const auto shop = g_cpu.R[7];
        const unsigned service = g_cpu.R[age ? 10 : 9];
        const unsigned count = bus_read_u8(shop + (age ? 0x504 : 0x3a7));
        if (service < 4 && count && count <= 8) {
            enter(Menu::Patients, service, age, anchor);
            const auto roster = shop + (age ? 0x4ca : 0x36e);
            current.cursor = g_cpu.R[age ? 8 : 10];
            const int hero = choice();
            if (unsigned(hero) < 8 && current.fees[hero][service]) {
                for (unsigned i = 0; i < count; ++i) {
                    if (bus_read_u16(roster + 2 * i) != hero) continue;
                    if (age) {
                        bus_write_u32(sp + 12, i);
                        g_cpu.R[9] = 2; // redraw the portrait page as well as the cursor
                    } else {
                        g_cpu.R[6] = i;
                        bus_write_u32(sp + 4, 1);
                    }
                    current.cursor = hero;
                    break;
                }
            }
            return;
        }
    }
    // The four service icons and the inn's Yes/No use the common field icon picker.
    // Identify its input loop and its caller before inspecting either stack frame.
    if (const auto icons = icon_picker(age, lr)) {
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
        if ((service || inn || donation) && index < count) {
            // The common picker saved the priest's service and patient registers.
            const int aid = donation ? int(bus_read_u32(sp + (age ? 8 : 4))) : -1;
            const int patient = donation ? int(bus_read_u32(sp + (age ? 0x20 : 8))) : -1;
            if (donation && (unsigned(aid) >= 4 || unsigned(patient) >= 8)) {
                current = {};
                return;
            }
            enter(service ? Menu::Services : inn ? Menu::Inn : Menu::Donation, aid, age, anchor);
            current.patient = patient;
            const auto literal = ((lr - 0x20 + 4) & ~3u) + (bus_read_u16(lr - 0x20) & 255) * 4;
            current.service_text = service_captions = bus_read_u32(literal) + 25;
            current.cursor = index;
            if (question) current.price = bus_read_u32(sp + (inn && !age ? 0x38 : 0x34));
            const int pick = choice();
            if (unsigned(pick) < count && unsigned(pick) != index && move_icon(lr, icons, pick))
                current.cursor = pick;
            return;
        }
    }
    current = {};
}
} // namespace gsr::companion_town
