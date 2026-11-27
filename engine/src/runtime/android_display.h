#pragma once
#include <cstdint>
#include <string>
#include <vector>
// Android only (android_display.cpp, built into gbarecomp_imgui on phones).

// Tells Android how many pictures a second this window shows (GsrActivity
// setFrameRate, Android 11+), so a 120 Hz screen can drop to that rate
// instead of refreshing at 120. Used by the game (host_window.cpp) and the
// collection launcher (collection_main.cpp).
void android_set_frame_rate(double hz);

// Copies one tracker update to the game activity. False if it could not be delivered.
bool android_set_djinn_tracker(const std::string& title, const std::vector<std::string>& elements,
                              const std::vector<std::string>& names, const std::vector<std::string>& locations);

bool android_set_map(const char* area, int x, int y, int width, int height,
                     const std::uint8_t* tiles, const std::vector<std::uint16_t>& palette);
bool android_set_companion_skin(const std::uint8_t* tiles, const std::uint8_t* widths,
                                const std::uint16_t* palette, const char* map, const char* journal);
