// The second screen's The Broken Seal places (shared_game/companion_screen.h).
//
// Hero pictures: the battle sprites, field sprite records 300 + hero id
// (64x64, codec 0). Felix (4) has none in this game.
//
// Heals and items (shared_game/field_use.h), measured in the USA ROM: the
// effect routine 0x080A9F10, the Items menu's use 0x080A9E48, PP change
// 0x08077120, stat refresh 0x08077010, effect sound 0x080AA460, sound
// 0x080F9010; the menu workspace word 0x03001F2C (party +0x208, count
// +0x219, message +0x25A); the heap 0x08004938 / 0x08002DF0.
#pragma once
#include "../../shared_game/companion_screen.h"
#include "random_weapons_tbs.h"
#include "rom_version.h"

namespace gsr::companion_screen::tbs {

// After save_editor, run_sheet and radial_psynergy.
inline void install() {
    static constexpr int kSprites[] = {300, 301, 302, 303, -1, 305};
    // USA-only addresses begin (installed for the USA ROM alone, below)
    static constexpr field_use::Signature kSignatures[] = {
        {0x080A9F10u, {0x465FB5E0u, 0x464D4656u}},
        {0x080A9F20u, {0x46929103u, 0x90049302u}},
        {0x080A9F28u, {0xF8AAF7CDu, 0x681B4BD8u}},
        {0x080A9E48u, {0x465FB5E0u, 0x464D4656u}},
        {0x080A9E58u, {0x1C384683u, 0x4691B081u}},
        {0x080A9E60u, {0xF8D2F7CDu, 0x681B4B26u}},
        {0x08077120u, {0x47204C00u, 0x080783DDu}},
        {0x08077010u, {0x47204C00u, 0x08077429u}},
        {0x080AA460u, {0xF7CCB500u, 0x7843FE0Du}},
        {0x080F9010u, {0x47204C00u, 0x080F9081u}},
        {0x08004938u, {0x490BB500u, 0x089B1CC3u}},
        {0x08002DF0u, {0x21044C02u, 0x400A0D82u}},
    };
    static const field_use::Game kUse{
        0x03001F2Cu, 0x208u, 0x219u, 0x25Au, 0x08004938u, 0x08002DF0u,
        0x080A9F10u, 0x080A9E48u, 0x08077120u, 0x08077010u, 0x080AA460u, 0x080F9010u,
        &random_weapons::tbs::game(), kSignatures,
    };
    // USA-only addresses end
    // Other languages move this code and other games' patches change it.
    if (gs::rom_version() == gs::RomVersion::Usa && !gs::romhack()) field_use::install(kUse);
    companion_screen::install(kSprites);
}

}  // namespace gsr::companion_screen::tbs
