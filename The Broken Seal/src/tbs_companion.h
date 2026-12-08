// Android: The Broken Seal's hooks into the companion (tbs_companion.cpp). Each
// stock hook point makes one call under __ANDROID__.
#pragma once
#include "gba_bus.h"
#include <cstdint>

// VBlank (runner_main.cpp gpu_field_capture_hook): the Map, Party and Battle samplers.
void tbs_companion_sample(gba::GbaBus& bus);
// Func_30f8, the frame routine (runner_ram_code.cpp): the battle and town openings.
void tbs_companion_frame();
// The walk-on dispatcher returned to 0x0808D896 with `entrance` (R0, nonzero): a door is taken.
void tbs_companion_departing(gba::GbaBus& bus, std::uint32_t entrance);
// After the menu's language table (runner_main.cpp main): the companion's rows in the ROM's language.
void tbs_companion_install_text();
