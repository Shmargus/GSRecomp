// Android: The Lost Age's hooks into the companion (tla_companion.cpp). Each
// stock hook point makes one call under __ANDROID__.
#pragma once
#include "gba_bus.h"
#include <cstdint>

// VBlank (tla_trackers.cpp tla_trackers_sample): the Map, Party and Battle samplers.
void tla_companion_sample(gba::GbaBus& bus);
// 0x08013560, the frame routine (tla_new_game.cpp): the battle and town openings.
void tla_companion_frame();
// The walk-on dispatcher returned to 0x080CD61C with `entrance` (R0, nonzero): a door is taken.
void tla_companion_departing(gba::GbaBus& bus, std::uint32_t entrance);
// After the menu's language table (tla_runner.cpp main): the companion's rows in the ROM's language.
void tla_companion_install_text();
