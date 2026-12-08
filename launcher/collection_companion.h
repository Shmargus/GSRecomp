// The collection's Settings form fitted to a companion pane (Android only): its wrapped captions, title tabs and
// full-width choices, and the size test Java asks before it places the form there (LauncherActivity.settingsFit).
// Off the companion (`fit` false) each control draws as the ImGui widget it stands for.
#pragma once

namespace collection_companion {
bool adventure_checkbox(const char* label, bool* value, bool fit);
// The two title tabs side by side, captions wrapped to half the width and at least `height` tall; returns the
// tab pressed, else -1.
int adventure_tabs(const char* const titles[2], int chosen, float height);
// A choice begun as BeginCombo (rows: adventure_row); fitted, its label above it and full width.
bool adventure_open(const char* label, const char* value, bool fit);
bool adventure_row(const char* label, bool chosen, float height);
bool adventure_combo(const char* label, int* value, const char* const choices[], int count, bool fit, float target);
// Last in the form's scrolling options, every frame: room past the end while a fitted list is open.
void adventure_tail(bool fit);
} // namespace collection_companion
