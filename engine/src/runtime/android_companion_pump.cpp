// Android only: the game pump's side of the companion bridge (host_window.cpp calls it). Apart from
// android_companion.cpp, which the collection's libmain also links for Java's entries: these use the game's
// runtime (the settings menu, its text, the loaded state), which libmain does not have.
#include "android_companion.h"
#include "host_config_ui.h"
#include "view_config.h"

#include <utility>

namespace {
// What the companion was last sent of the host's settings, per view.
CompanionSent<std::pair<int, bool>> companion_audio; // volume, mute
CompanionSent<CompanionDisplayState> companion_display;
}

void android_forget_companion_display() { companion_display.forget(); }

void android_publish_companion_audio(int volume, bool mute) {
    if (const std::pair audio{volume, mute}; android_companion_view() && companion_audio.due(audio) &&
        android_set_companion_audio(volume, mute, gbarecomp::ConfigUiState::max_volume))
        companion_audio.sent(audio);
}

void android_publish_companion_display(const CompanionDisplayState& display, const char* const* mode_labels) {
    if (!companion_display.due(display)) return;
    std::vector<std::string> modes, aspects;
    for (int i = 0; i < display.mode_count; ++i) modes.emplace_back(gbarecomp::ui_text(mode_labels[i]));
    for (int i = 0; i < display.aspect_count; ++i) aspects.emplace_back(gbarecomp::ui_text(gbarecomp::kViewAspectLabels[i]));
    if (android_set_companion_display(display, modes, aspects)) companion_display.sent(display);
}

int android_read_companion_event(const SDL_Event& event, bool quit_modal) {
    if (android_read_request_event(event) || android_read_map_event(event))
        // Open as dequeued, so the events after it find the menu open.
        return !quit_modal && android_take_menu_request() ? kCompanionOpenMenu : kCompanionEventRead;
    return android_read_view_event(event) ? kCompanionEventRead : 0;
}

std::uint16_t android_pump_input(std::uint16_t keys, bool owned, bool load_slot, gbarecomp::ConfigUiState& settings) {
    if (owned) android_drop_companion_input();
    android_set_host_input(owned);
    if (load_slot) android_drop_companion_input(); // made in the game being replaced
    if (const auto taken = android_take_settings(settings); taken != CompanionSetting::None) {
        if (taken == CompanionSetting::Menu) gbarecomp::config_ui_set_visible(true); // a request outlives no quit prompt
        companion_display.forget(); // sent again even when refused or unchanged
        companion_audio.forget();
    }
    return android_battle_keys(keys);
}
