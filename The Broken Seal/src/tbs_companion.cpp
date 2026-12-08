// Android: The Broken Seal's companion hooks (tbs_companion.h): its addresses,
// its art source and the calls into the shared companion.
#include "tbs_companion.h"
#include "companion_map_tbs.h"
#include "rom_version.h"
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
constexpr std::uint32_t kGoldenSunMapNumber = 0x02000408u; // as runner_main.cpp

// The Party actions' places, installed once from the first companion hook.
void install_party() {
    static const bool installed = [] {
        static const gsr::companion_party::Profile party{
            {GS_ROM(0x080A9F10u), GS_ROM(0x08077120u),
             gs::ram(0x03001F2Cu), 0x208u, 0x219u, GS_ROM(0x0808A490u), 0x180u, 0x19Au},
            // Give's refusals: 0x080A2FA6 (an exchange failed), 0x080A2D3C (the add failed).
            {GS_ROM(0x08078708u), GS_ROM(0x08078BF0u), false, gs::usa_europe_rom() ? 0xB84u : 0u},
            {GS_ROM(0x080771B0u), GS_ROM(0x080771D0u), 0x02000354u},
            true, // Djinn gifts keep the picks' totals within one
        };
        gsr::companion_party::install(party);
        return true;
    }();
    (void)installed;
}
}

void tbs_companion_sample(gba::GbaBus& bus) {
    install_party();
    gsr::companion_map::tbs::update(bus);
    // Icon tables, the item check and these message lines are measured in the USA ROM only.
    static const gsr::companion_battle_art::Source art = [] {
        const bool usa = gs::usa_europe_rom();
        return gsr::companion_battle_art::Source{GS_ROM(0x08320000u), GS_ROM(0x0800779Cu), 0xF0u, 0xF1u,
            usa ? 0x08029EE4u : 0u, 255u, usa ? 0x080308A0u : 0u, usa ? 0x08025180u : 0u,
            gs::text(0x741u), usa ? 0x899u : 0u, usa ? 0x8EFu : 0u, usa ? 0x8EEu : 0u,
            usa ? 0x0807987Cu : 0u, usa ? 0x8B0u : 0u, false, true};
    }();
    gsr::companion_party::sample(bus, kGoldenSunMapNumber, art);
    gsr::companion_battle_panel::sample(bus, gs::ram(0x03001E74u), gs::ram(0x03001F28u), art);
}

void tbs_companion_frame() {
    install_party();
    gsr::companion_battle::frame(gsr::companion_battle_list::Layout::Seal,
        GS_ROM(0x08025B2Au), GS_ROM(0x0802773Au), gs::ram(0x03001AE8u), [] {
            gsr::companion_town_panel::frame(false, GS_ROM(0x080B27B0u));
        });
}

void tbs_companion_departing(gba::GbaBus& bus, std::uint32_t entrance) {
    gsr::companion_map::door_history.departing(bus, gsr::companion_map::tbs::profile(), entrance);
}

void tbs_companion_install_text() {
    using gsr::companion_text::Language;
    using gsr::companion_text::install;
    if (gs::rom_version() == gs::RomVersion::Spain)
        install(Language::Spanish, gsr::spanish_menu::kTable, std::size(gsr::spanish_menu::kTable));
    else if (gs::rom_version() == gs::RomVersion::Italy)
        install(Language::Italian, gsr::italian_menu::kTable, std::size(gsr::italian_menu::kTable));
    else if (gs::rom_version() == gs::RomVersion::France)
        install(Language::French, gsr::french_menu::kTable, std::size(gsr::french_menu::kTable));
    else if (gs::rom_version() == gs::RomVersion::Germany)
        install(Language::German, gsr::german_menu::kTable, std::size(gsr::german_menu::kTable));
    else if (gs::portuguese())
        install(Language::Portuguese, gsr::portuguese_menu::kTable, std::size(gsr::portuguese_menu::kTable));
}
