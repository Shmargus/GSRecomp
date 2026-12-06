// Android battle openings: the stock picker or message wait that is open now,
// and the touches made on it. Each opening has its own id, so a touch on one
// that has closed does nothing. Shop waits (companion_town_panel.h) press their keys
// through the same opening, inside the battle frame hook's begin/end bracket.
#pragma once

#include "android_display.h"
#include "gba_bus.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include <cstdint>

namespace gsr::companion_battle_opening {

// The list kinds are also the battle panel's list kind (CompanionBattlePanel.State).
// Town is a shop wait other than a message (companion_town_panel.h); battle never sees it.
enum class Kind { Closed, Psynergy, Item, Djinn, Summon, Command, Status, SwitchReserve, Target, Message, Town };
inline constexpr int kNoAim = -1, kWholeGroup = 0x100; // other aims are unit IDs
inline constexpr std::uint16_t kA = 1, kB = 2;         // KEYINPUT bits
inline constexpr std::uint32_t kKeyInput = 0x04000130;
// VBlanks a battle was open, counted by the battle panel's sample. The Map tells a battle's return to the field,
// which rewrites the spawn record where the party stood, from an arrival (companion_map.h).
inline unsigned long long battle_frames = 0;

struct Opening {
    int id = 0; // zero when nothing is open
    Kind kind = Kind::Closed;
    bool waiting = false; // at its own wait, rather than one nested inside it
    bool back = false;    // B leaves it
    int cursor = -1;      // Target: the unit under the game's cursor
    int aimed = kNoAim;   // Target: the unit a touch has aimed, until the cursor moves
    // A picker's saved return address on its stack tells a nested wait from a
    // return. A message has no slot, and keeps the wait's own address.
    std::uint32_t sp = 0, slot = 0, caller = 0;
    unsigned long long epoch = 0;
    // The surface whose requests answer it, and the id they name: the opening's own in
    // battle, the Town snapshot for a shop wait.
    CompanionRequest::Surface surface = CompanionRequest::Battle;
    int answers = 0;
};
inline Opening current;
// The game's VBlank handler turns KEYINPUT into held keys in this word, and its
// new presses are the held keys that were not in it before.
inline std::uint32_t held_word = 0;
inline bool released = false; // this hook let go of a key
inline int held_for = 0;       // the opening a companion key was pressed for

// Lets go of the companion key, leaving a key the player is holding down.
inline void release() {
    const auto held = android_hold_battle_key(0);
    gbarecomp::active_bus()->io().set_keyinput(bus_read_u16(kKeyInput) | (held & android_player_keys()));
    released = true;
}

// Start of the frame hook. The wait that took the key has ended.
inline void begin(std::uint32_t game_held_word) {
    held_word = game_held_word;
    released = false;
    const auto held = android_held_battle_key();
    // At 2x and 4x several hooks run per VBlank: keep the key until VBlank has read it.
    // A key held past its time is let go here or by the next key build, whichever comes first.
    if (held && ((bus_read_u32(held_word) & held) || android_battle_key_expired())) release();
    current.waiting = false;
    if (current.epoch != g_runtime_state_epoch) current = {};
}

// Called by the one recogniser that finds its own wait at this hook.
inline void wait(Kind kind, std::uint32_t slot, std::uint32_t caller, bool back, bool same = true,
                 CompanionRequest::Surface surface = CompanionRequest::Battle) {
    const auto sp = g_cpu.R[13];
    if (!same || current.kind != kind || current.sp != sp || current.slot != slot || current.caller != caller ||
        current.surface != surface) {
        static int next = 0;
        next = next % 0x7fffffff + 1;
        current = {};
        current.id = current.answers = next;
        current.kind = kind;
        current.sp = sp;
        current.slot = slot;
        current.caller = caller;
        current.epoch = g_runtime_state_epoch;
        current.surface = surface;
    }
    current.waiting = true;
    current.back = back;
}

// The touch on this opening, left in place until it is answered.
inline CompanionRequest pending() {
    const auto request = android_peek_request(current.surface);
    if (request.opening && request.opening != current.answers) {
        android_take_request(current.surface);
        return {};
    }
    return request;
}

// A new press needs the key up in the game's held word as well as now. Nothing
// is pressed while a key is held or in the hook that let one go. Until then the
// caller leaves the request pending.
inline bool press(std::uint16_t key) {
    const auto keys = bus_read_u16(kKeyInput); // a pressed key reads zero
    if (!current.waiting || released || android_held_battle_key() || !(keys & key) ||
        (bus_read_u32(held_word) & key))
        return false;
    android_hold_battle_key(key);
    held_for = current.id;
    gbarecomp::active_bus()->io().set_keyinput(keys & ~key);
    return true;
}

// Battle texts wait in three routines, found by their code around the call.
inline void message_frame() {
    const auto lr = g_cpu.R[14] & ~1u;
    if (lr < 0x08000020u || lr >= 0x0a000000u - 0x20u || bus_read_u16(lr - 6) != 0x2001) return;
    const auto sp = g_cpu.R[13];
    if (bus_read_u16(lr - 0x14) == 0x9b00 && bus_read_u16(lr - 0x12) == 0x2b0f &&
        bus_read_u16(lr - 0x10) >> 8 == 0xdd) {
        // Between rounds, victory, level up. The wait counts its frames at sp.
        static std::uint32_t last = 0;
        const auto frames = bus_read_u32(sp);
        wait(Kind::Message, 0, lr, false, frames > last);
        last = frames;
    } else if (bus_read_u16(lr) == 0x682b && bus_read_u16(lr + 2) == 0x2b04 &&
               bus_read_u16(lr + 4) >> 8 == 0xd1) {
        // During a round. Other states print or run an effect, where A would skip the next wait.
        constexpr unsigned kWaitingForKey = 5;
        const auto state = g_cpu.R[5];
        if ((state & 3u) == 0 && ((state >= 0x02000000u && state < 0x02040000u) ||
                                  (state >= 0x03000000u && state < 0x03008000u)) &&
            bus_read_u32(state) == kWaitingForKey)
            wait(Kind::Message, 0, lr, false);
    } else if (bus_read_u16(lr + 2) == 0x4033 && bus_read_u16(lr + 8) == 0x682b &&
               bus_read_u16(lr + 10) == 0x6cdb) {
        wait(Kind::Message, 0, lr, false); // a battle that cannot be fled
    }
}

// End of the frame hook.
inline void end() {
    // A wait nested in the picker runs below its frame and leaves the saved return alone.
    if (!current.waiting && !(current.slot && g_cpu.R[13] < current.sp &&
                              bus_read_u32(current.slot) == current.caller))
        current = {};
    // An opening that closed before VBlank read its key must not pass it to the next.
    if (android_held_battle_key() && held_for != current.id) release();
    const auto request = pending();
    if (current.waiting) {
        if (request.action == CompanionRequest::Back && (!current.back || press(kB)))
            android_take_request(current.surface);
        if (request.action == CompanionRequest::Continue && (current.kind != Kind::Message || press(kA)))
            android_take_request(current.surface);
    }
    // Back answers a picker only from the companion. Android Back steps out of battle openings only.
    android_set_battle_back(current.back && current.surface == CompanionRequest::Battle && android_companion_view() ?
                            current.id : 0);
}

} // namespace gsr::companion_battle_opening
