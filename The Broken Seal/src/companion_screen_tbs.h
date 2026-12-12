// The companion screen's The Broken Seal table (shared_game/companion_screen.h):
// the save editor's places (save_editor_tbs.h) and the class names, text
// 0x741 + class (Func_20198's literal, treasure_randomizer_tbs.h).
//
// Hero pictures: the battle sprites, field sprite records 0x08185024 (as the
// Djinn tracker reads them) 300 + hero id, 64x64, codec 0; Felix (304) and
// the later heroes have none in this game.
//
// Heals and items (shared_game/field_use.h), measured in the USA ROM: the
// effect routine 0x080A9F10, the Items menu's use 0x080A9E48, PP change
// 0x08077120, stat refresh 0x08077010, effect sound 0x080AA460, sound
// 0x080F9010; the menu workspace word 0x03001F2C (party +0x208, count
// +0x219, message +0x25A); the heap 0x08004938 / 0x08002DF0; ability
// records 0x0807EE58 (16 bytes), item records 0x0807B6A8 (0x2C bytes).
#pragma once
#include <iterator>

#include "../../shared_game/companion_screen.h"
#include "../../shared_game/field_use.h"
#include "rom_version.h"
#include "save_editor_tbs.h"

namespace gsr::companion_screen::tbs {

inline const field_use::Game& field_use_game() {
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
    static const field_use::Game g{
        0x03001F2Cu, 0x208u, 0x219u, 0x25Au,
        0x08004938u, 0x08002DF0u,
        0x080A9F10u, 0x080A9E48u, 0x08077120u, 0x08077010u, 0x080AA460u, 0x080F9010u,
        0x0807EE58u, 16u, 0x0807B6A8u, 0x2Cu,
        kSignatures, static_cast<unsigned>(std::size(kSignatures)),
    };
    return g;
}

inline void install() {
    static constexpr const char* kNames[] = {"Isaac", "Garet", "Ivan", "Mia"};
    static constexpr int kSprites[] = {300, 301, 302, 303, -1, 305, -1, -1};
    // Other revisions move the game's code; its routines are only used where
    // they match the USA ROM byte for byte (field_use::ready).
    const bool same_layout = gs::rom_version() == gs::RomVersion::Usa && !gs::romhack();
    static const Game g{&save_editor::tbs::game(), gs::text(0x741u), kNames, 4u,
                        gs::rom(0x08185024u), gs::rom(0x0800779Cu), kSprites, 8u,
                        nullptr};
    static const Game with_use{&save_editor::tbs::game(), gs::text(0x741u), kNames, 4u,
                               gs::rom(0x08185024u), gs::rom(0x0800779Cu), kSprites, 8u,
                               &field_use_game()};
    if (same_layout) field_use::install(field_use_game());
    companion_screen::install(same_layout ? with_use : g);
}

}  // namespace gsr::companion_screen::tbs
