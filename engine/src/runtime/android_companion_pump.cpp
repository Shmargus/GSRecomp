// Android only: the game pump's side of the companion bridge (host_window.cpp calls it). Apart from
// android_companion.cpp, which the collection's libmain also links for Java's entries: these use the game's
// runtime (the settings menu, its text, the loaded state), which libmain does not have.
#include "android_companion.h"
#include "host_config_ui.h"
#include "view_config.h"

#include <array>
#include <cstring>
#include <mutex>
#include <utility>

namespace {
// What the companion was last sent of the host's settings, per view.
CompanionSent<std::pair<int, bool>> companion_audio; // volume, mute
CompanionSent<CompanionDisplayState> companion_display;
CompanionSent<> companion_skin; // the view that has this font and these labels
// The title's menu art and translation, copied on its thread; `fresh` until the pump next looks.
struct CompanionSkinArt {
    std::array<std::uint8_t, 256 * 32> tiles{};
    std::array<std::uint8_t, 224> widths{};
    std::array<std::uint16_t, 16> palette{};
    const char* (*translate)(const char*) = nullptr;
    bool fresh = false;
};
std::mutex skin_mutex;
CompanionSkinArt skin_art; // under skin_mutex
}

void android_set_companion_skin_art(const std::uint8_t* tiles, const std::uint8_t* widths,
                                    const std::uint16_t* palette, const char* (*translate)(const char*)) {
    std::lock_guard<std::mutex> lock(skin_mutex);
    std::memcpy(skin_art.tiles.data(), tiles, skin_art.tiles.size());
    std::memcpy(skin_art.widths.data(), widths, skin_art.widths.size());
    std::memcpy(skin_art.palette.data(), palette, sizeof(skin_art.palette));
    skin_art.translate = translate;
    skin_art.fresh = true;
}

void android_publish_companion_skin() {
    const unsigned view = android_companion_view();
    CompanionSkinArt art;
    {
        std::lock_guard<std::mutex> lock(skin_mutex);
        if (skin_art.fresh) companion_skin.forget();
        skin_art.fresh = false;
        if (!skin_art.translate || !view || companion_skin.served(view)) return;
        art = skin_art;
    }
    if (android_set_companion_skin(art.tiles.data(), art.widths.data(), art.palette.data(), art.translate))
        companion_skin.sent({}, view);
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
