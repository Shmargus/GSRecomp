// Android: a game's measured places for the companion's Party actions (The Broken Seal:
// tbs_companion.cpp, The Lost Age: tla_companion.cpp), installed at the title's first companion hook.
#pragma once
#include <cstdint>

namespace gsr::companion_party {

struct Cure {
    std::uint32_t effect, adjust_pp; // same guest calls as the stock target menu
    std::uint32_t menu_slot;
    unsigned roster_offset, count_offset;
    std::uint32_t item_event; // stock Item menu check for a scripted use at the player's position
    unsigned item_request, item_slot; // field halfwords written when Item returns to exploration
};

struct Give {
    std::uint32_t equip, rebuild_abilities;
    bool class_items; // Age rebuilds class before stats and supports additional equipment types.
    // Stock Give's refusal, "Can't trade it!", then "Can't hold more!" on the next line.
    // Zero where the text table is not the measured English one.
    unsigned refused_text;
};

struct Djinn {
    std::uint32_t set, transfer, list_count; // field Djinn routines and standby list length word
};

struct Profile {
    Cure cure{};
    Give give{};
    Djinn djinn{};
    // The Djinn menu's give check keeps the picks' totals within one (TBS; djinn_give_balanced).
    // False: left-out heroes may give or take freely, otherwise the game's own rule (TLA).
    bool balanced_djinn_give = false;
};

inline const Profile* profile = nullptr;
inline void install(const Profile& p) { profile = &p; }

} // namespace gsr::companion_party
