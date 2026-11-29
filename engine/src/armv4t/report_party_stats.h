#pragma once

#include <cstdio>

// Game-thread report evidence from native stores, cheats and periodic samples.
void report_party_stats_set_slots(unsigned slots);
void report_party_stats_reset(bool enabled);
void report_party_stats_sample();
bool report_party_stats_write(std::FILE* file, unsigned long long first_frame);
