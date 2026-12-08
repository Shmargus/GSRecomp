// Android: The Lost Age's companion hooks (tla_companion.h): its addresses,
// its art source and the calls into the shared companion.
#include "tla_companion.h"
#include "tla.h"
#include "tla_companion_map.h"
#include "tla_rom_version.h"
#include "../../shared_game/companion_battle.h"
#include "../../shared_game/companion_battle_panel.h"
#include "../../shared_game/companion_party.h"
#include "../../shared_game/companion_party_profile.h"
#include "../../shared_game/companion_text.h"
#include "../../shared_game/companion_town_panel.h"
#include "../../shared_game/french_menu.h"
#include "../../shared_game/german_menu.h"
#include "../../shared_game/italian_menu.h"
#include "../../shared_game/portuguese_menu.h"
#include "../../shared_game/spanish_menu.h"

namespace {
// The Party actions' places, installed once from the first companion hook.
void install_party() {
    static const bool installed = [] {
        static const gsr::companion_party::Profile party{
            {TLA_ROM(0x081007F8u), TLA_ROM(0x080AD0C8u),
             0x030000DCu, 0x204u, 0x215u, TLA_ROM(0x080C8510u), 0x168u, 0x182u},
            // Give's refusals: 0x080F9FC6 (an exchange failed), 0x080F9D6A (the add failed).
            {TLA_ROM(0x080AEF34u), TLA_ROM(0x080B0298u), true,
             tla_rom::version() == tla_rom::Version::English && !tla_rom::romhack() && !tla_rom::portuguese() &&
             !tla_rom::polish() ? 0x10B5u : 0u},
            {TLA_ROM(0x080AD158u), TLA_ROM(0x080AD178u), 0x02000374u},
            false, // left-out heroes give and take freely (tla_new_game.cpp)
        };
        gsr::companion_party::install(party);
        return true;
    }();
    (void)installed;
}
}

void tla_companion_sample(gba::GbaBus& bus) {
    install_party();
    gsr::companion_map::tla::update(bus);
    // Icon tables, the item check and these message lines are measured in the English ROM only.
    static const gsr::companion_battle_art::Source art = [] {
        const bool english = tla_rom::version() == tla_rom::Version::English && !tla_rom::romhack() &&
                             !tla_rom::portuguese() && !tla_rom::polish();
        return gsr::companion_battle_art::Source{TLA_ROM(0x08680000u), TLA_ROM(0x08017B10u), 0x1D6u, 0x1D7u,
            english ? 0x0804EB58u : 0u, 371u, english ? 0x08058FF4u : 0u, english ? 0x080499B4u : 0u,
            tla_rom::text(0xB63u), english ? 0xCF9u : 0u, english ? 0xD50u : 0u, english ? 0xD4Fu : 0u,
            english ? 0x080B0028u : 0u, english ? 0xD10u : 0u, true};
    }();
    gsr::companion_party::sample(bus, kTlaMapIdAddr, art);
    gsr::companion_battle_panel::sample(bus, kTlaBattleSlot, 0x030000D8u, art);
}

void tla_companion_frame() {
    install_party();
    gsr::companion_battle::frame(gsr::companion_battle_list::Layout::Age,
        TLA_ROM(0x0804A32Eu), TLA_ROM(0x0804C354u), 0x03001150u, [] {
            gsr::companion_town_panel::frame(true, TLA_ROM(0x0810A898u));
        });
}

void tla_companion_departing(gba::GbaBus& bus, std::uint32_t entrance) {
    gsr::companion_map::door_history.departing(bus, gsr::companion_map::tla::profile(), entrance);
}

void tla_companion_install_text() {
    using gsr::companion_text::Language;
    using gsr::companion_text::install;
    if (tla_rom::spanish())
        install(Language::Spanish, gsr::spanish_menu::kTable, std::size(gsr::spanish_menu::kTable));
    else if (tla_rom::version() == tla_rom::Version::Italian)
        install(Language::Italian, gsr::italian_menu::kTable, std::size(gsr::italian_menu::kTable));
    else if (tla_rom::version() == tla_rom::Version::French)
        install(Language::French, gsr::french_menu::kTable, std::size(gsr::french_menu::kTable));
    else if (tla_rom::version() == tla_rom::Version::German)
        install(Language::German, gsr::german_menu::kTlaTable.data(), gsr::german_menu::kTlaTable.size());
    else if (tla_rom::portuguese())
        install(Language::Portuguese, gsr::portuguese_menu::kTable, std::size(gsr::portuguese_menu::kTable));
}
