#pragma once

#include <string>
#include <vector>

// Each game's identity, in one table for the selector and the game sessions.
// A game session runs in its own process (collection_main.cpp,
// --session-game) and sets session_game_index once at its start.
namespace gsr_launcher {

// Revisions a game may list: six languages, the Brazilian Portuguese, Polish
// Arabic and (The Lost Age, three) Chinese translations and the supported
// romhacks (Reloaded; The Broken Seal also Dawn of Djinn Casual and Veteran
// and Jenna Edition; The Lost Age Maheo Hack and Balance Age).
inline constexpr int kMaxRevisions = 15;

struct GameIdentity {
    const char* stem;            // the game's folder in the collection
    const char* title;
    const wchar_t* title_w;
    const char* rom_prompt;
    const wchar_t* rom_prompt_w;
    const char* executable;
    const wchar_t* executable_w;
    const char* library;
    // The engine: on Windows a plug-in the program runs (one window for
    // both games); on Linux the program itself.
    const char* engine;
    const char* build_stamp;
    const wchar_t* build_stamp_w;
    const char* release_stamp;
    // The first three letters of the cartridge's game code (ROM header 0xAC).
    // Measured on every supported ROM, hacks and translations included:
    // The Broken Seal AGSx, The Lost Age AGFx. Checked even with "Skip the
    // ROM check" on, so the other game's ROM is refused.
    const char* header_code;
    // One build per supported ROM revision (see each game's rom_revisions.inc).
    // The order is USA/Europe, other languages, then supported patches. The
    // cartridge's flag or its Romhack button selects the expected revision.
    // The builder identifies the ROM by SHA-1.
    const char* rom_sha1s[kMaxRevisions];
    const char* rom_names[kMaxRevisions];
    const char* rom_codes[kMaxRevisions];      // config/<code>, local/<code>, language files
    const char* rom_languages[kMaxRevisions];  // the language row's code each plays as
    bool rom_romhacks[kMaxRevisions];
};

inline bool accepts_rom(const GameIdentity& game, const std::string& sha1) {
    for (const char* accepted : game.rom_sha1s)
        if (accepted && sha1 == accepted) return true;
    return false;
}

// Every revision the game lists (one launcher button each).
inline int rom_revision_count(const GameIdentity& game) {
    int count = 0;
    while (count < kMaxRevisions && game.rom_sha1s[count]) ++count;
    return count;
}

// The revision with this SHA-1, or -1.
inline int rom_revision_of(const GameIdentity& game, const std::string& sha1) {
    for (int i = 0; i < rom_revision_count(game); ++i)
        if (sha1 == game.rom_sha1s[i]) return i;
    return -1;
}

// Base language for this revision. Reloaded uses USA/Europe.
inline int rom_language_row(const GameIdentity& game, int revision) {
    for (int i = 0; i < rom_revision_count(game); ++i)
        if (std::string(game.rom_codes[i]) == game.rom_languages[revision]) return i;
    return 0;
}

inline bool rom_is_language(const GameIdentity& game, int revision) {
    return rom_language_row(game, revision) == revision;
}

// A gameplay romhack: chosen with the Romhack button under the cartridge,
// not a flag of its own (every other revision is a flag).
inline bool rom_is_romhack(const GameIdentity& game, int revision) {
    return revision >= 0 && revision < rom_revision_count(game) && game.rom_romhacks[revision];
}

// A revision the launcher draws as its own flag: every one that is not a
// gameplay romhack. The Chinese ROMs of The Lost Age share one flag, the
// first one's ("cn"; "dcd" is the perfect edition, "dcs" its small font).
inline bool rom_has_flag(const GameIdentity& game, int revision) {
    return revision >= 0 && revision < rom_revision_count(game) &&
           std::string(game.rom_codes[revision]) != "dcd" &&
           std::string(game.rom_codes[revision]) != "dcs" && !game.rom_romhacks[revision];
}

// The flags in the order the launcher shows them: the original games'
// languages, then the translation patches. (The revision lists' own order
// cannot give this: it is the number the languages are stored under.)
inline std::vector<int> flag_revisions(const GameIdentity& game) {
    std::vector<int> list;
    for (const bool language : {true, false})
        for (int f = 0; f < rom_revision_count(game); ++f)
            if (rom_has_flag(game, f) && rom_is_language(game, f) == language) list.push_back(f);
    return list;
}

// Revisions the launcher draws as one flag: the Chinese patch, its perfect
// edition and its small-font perfect edition share the Chinese flag, so any
// of the ROMs fits it.
inline bool rom_same_flag(const GameIdentity& game, int a, int b) {
    if (a == b) return true;
    if (a < 0 || b < 0 || a >= rom_revision_count(game) || b >= rom_revision_count(game)) return false;
    const auto is_cn = [&](int i) {
        const std::string code = game.rom_codes[i];
        return code == "cn" || code == "dcd" || code == "dcs";
    };
    return is_cn(a) && is_cn(b);
}


// A revision listed under the Romhack button: a romhack that has no flag.
inline bool rom_in_romhack_menu(const GameIdentity& game, int revision) {
    return rom_is_romhack(game, revision) && !rom_has_flag(game, revision);
}

#ifdef _WIN32
#define GSR_GAME_BINARIES(exe, lib, engine, android) exe ".exe", L"" exe ".exe", lib ".dll", engine ".dll"
#elif defined(__ANDROID__)
// On Android this path is a link to the engine in the app's library folder.
#define GSR_GAME_BINARIES(exe, lib, engine, android) "lib" android ".so", L"lib" android ".so", "lib" lib ".so", "lib" android ".so"
#else
#define GSR_GAME_BINARIES(exe, lib, engine, android) exe, L"" exe, "lib" lib ".so", exe
#endif
inline constexpr GameIdentity kGames[2] = {
    {"The Broken Seal", "Golden Sun Recompiled", L"Golden Sun Recompiled",
     "Select the Golden Sun ROM (USA/Europe, Spain, Italy, France, Germany, Japan, Reloaded 1.83a, Portuguese Beta 1.01, Polish v1, Dawn of Djinn 2.0.5, Jenna Edition 1.0.0 Modern, Chinese v1.0 or Arabic v2)",
     L"Select the Golden Sun ROM (USA/Europe, Spain, Italy, France, Germany, Japan, Reloaded 1.83a, Portuguese Beta 1.01, Polish v1, Dawn of Djinn 2.0.5, Jenna Edition 1.0.0 Modern, Chinese v1.0 or Arabic v2)",
     GSR_GAME_BINARIES("GoldenSunRecomp", "GoldenSunGame", "GoldenSunEngine", "gs_engine"),
     "GoldenSunGame.build.txt", L"GoldenSunGame.build.txt",
     "GoldenSunGame.release.txt", "AGS",
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) sha1,
     {
#include "../The Broken Seal/src/rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) name,
     {
#include "../The Broken Seal/src/rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) code,
     {
#include "../The Broken Seal/src/rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) language,
     {
#include "../The Broken Seal/src/rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) romhack,
     {
#include "../The Broken Seal/src/rom_revisions.inc"
     }},
#undef GSR_ROM_REVISION
    {"The Lost Age", "Golden Sun: The Lost Age Recompiled",
     L"Golden Sun: The Lost Age Recompiled",
     "Select the Golden Sun: The Lost Age ROM (USA/Europe, Spain, Italy, France, Germany, Japan, Reloaded 1.83, Portuguese Beta 1, Polish 1.1c, Maheo Hack 2.0, Balance Age 1.34hf, Chinese v1.0, Chinese Perfect Edition, Chinese Perfect Edition small font or Arabic)",
     L"Select the Golden Sun: The Lost Age ROM (USA/Europe, Spain, Italy, France, Germany, Japan, Reloaded 1.83, Portuguese Beta 1, Polish 1.1c, Maheo Hack 2.0, Balance Age 1.34hf, Chinese v1.0, Chinese Perfect Edition, Chinese Perfect Edition small font or Arabic)",
     GSR_GAME_BINARIES("TLARecomp", "TLAGame", "TLAEngine", "tla_engine"),
     "TLAGame.build.txt", L"TLAGame.build.txt",
     "TLAGame.release.txt", "AGF",
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) sha1,
     {
#include "../The Lost Age/src/tla_rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) name,
     {
#include "../The Lost Age/src/tla_rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) code,
     {
#include "../The Lost Age/src/tla_rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) language,
     {
#include "../The Lost Age/src/tla_rom_revisions.inc"
     },
#undef GSR_ROM_REVISION
#define GSR_ROM_REVISION(code, name, sha1, stamp_builder, stamp_allocator, language, romhack) romhack,
     {
#include "../The Lost Age/src/tla_rom_revisions.inc"
     }},
#undef GSR_ROM_REVISION
};
#undef GSR_GAME_BINARIES

// 0 The Broken Seal, 1 The Lost Age.
inline int session_game_index = 0;
inline const GameIdentity& session_game() { return kGames[session_game_index]; }

}  // namespace gsr_launcher
