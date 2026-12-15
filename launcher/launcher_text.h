#pragma once

// The launcher's interface language (see lang_text.h). English stays the
// source language; lt() is the short form used across the launcher.
#include "lang_text.h"

namespace gsr_launcher {

inline const char* lt(const char* english) { return tr(english); }

}  // namespace gsr_launcher
