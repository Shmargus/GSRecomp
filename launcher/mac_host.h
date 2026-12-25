#pragma once
// macOS services for the launcher (mac_host.mm).
//
// The app is read-only: macOS may run it from a temporary copy, and changing
// a file inside it breaks its signature. The games are built and played in
// ~/Library/Application Support/Golden Sun Recompiled, which has the folder
// layout of the Windows and Linux packages.
#ifdef __APPLE__
#include <filesystem>
#include <string>
#include <vector>

struct SDL_Window;

namespace gsr_mac {

// The files the app brings (Contents/Resources/collection), or empty when the
// launcher runs outside an app, as from a source tree.
std::filesystem::path packaged_collection();

// The player's collection folder.
std::filesystem::path storage_root();

// Copies the app's files into storage_root() when they are not this app's.
// Everything the player made or built stays. False sets *error.
bool prepare_collection(std::string* error);

// The system's file chooser; empty when cancelled. `extensions` empty: any file.
std::filesystem::path pick_file(const std::string& title, const std::filesystem::path& folder,
                                const std::vector<std::string>& extensions);

// Building needs Apple's Command Line Tools. Without them, asks to install
// them (macOS's own installer does it) and returns false.
bool developer_tools_ready(SDL_Window* window);

// Whether this process has a Dock icon and menu bar. The launcher and the
// session hide theirs with their window, so a game shows only its own.
void show_in_dock(bool shown);

}  // namespace gsr_mac
#endif
