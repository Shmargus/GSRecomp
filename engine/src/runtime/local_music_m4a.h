// local_music_m4a.h: local recordings (host_local_music) standing in for
// one m4a ("Sappy") music player's songs.
//
// The game supplies:
//   - the player's addresses,
//   - its song-header -> recording table, and
//   - the two places where the driver saturates a voice's left and right gain.
// While a recording plays, those gains become 0. The song still runs (timing,
// fades, channel ownership) but is silent. Songs without a loaded recording
// are untouched.
//
// The same two places apply the F1 > Audio volumes for music, effects and
// speech: every voice of every player passes them.
//
// The Music mod option (game_options.ini MusicMod) is read live, so F1 can
// switch it mid-song. Header only; each game keeps one Replacement.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "game_options.h"
#include "host_window.h"
#include "runtime_arm.h"

namespace gbarecomp::m4a_music {

// One place where the driver clamps a voice's gain to 255. `branch_pc` is a
// conditional branch, `decision` is the branch outcome that leads to
// `MOVS Rd,#255`, and `movs_pc` is that MOVS. The branch is hooked as a
// conditional-branch override and the MOVS as a Thumb ALU immediate override.
struct GainSite {
    std::uint32_t branch_pc;
    std::uint32_t decision;
    std::uint32_t movs_pc;
};

// One game song and the album track that replaces it (host_window.h: plus
// i * kLocalMusicFolderTracks for the i-th music folder).
struct Recording {
    std::uint32_t header;  // the song's m4a header in the ROM
    unsigned track;
    const char* title = nullptr;
};

struct Player {
    std::uint32_t info;          // MusicPlayerInfo
    std::uint32_t tracks;        // its MusicPlayerTrack array
    std::uint32_t track_count;
    std::uint32_t track_bytes;
    std::uint32_t main_entry;    // the player's main routine, entered with R0 = info
    std::uint32_t header_store;  // the start routine's accepted songHeader store
    GainSite left, right;        // in the gain helper; track in R5
};

// Both games (every supported ROM) give their eight players one block of
// tracks: player 0 (jingles, 4), player 1 (music, 10: `Player`), then six
// players of 2. Player 4 speaks; its only other song is the menu cursor, with
// a lower header priority.
inline constexpr std::uint32_t kJingleTracks = 4u, kAllTracks = 26u;
inline constexpr std::uint32_t kSpeechFirstTrack = 18u, kSpeechTracks = 2u;
inline constexpr std::uint32_t kSpeechInfoOffset = 0x80u;  // from the music player's info
inline constexpr std::uint8_t kSpeechPriority = 100u;      // song header +2; the cursor has 90

class Replacement {
public:
    // `songs` is the game's table (count entries), kept for the program's life.
    constexpr Replacement(const Player& player, const Recording* songs, std::size_t count)
        : player_(player), songs_(songs), song_count_(count) {}

    // Music mod on (launcher cog, its first-run question or F1 > Audio).
    static bool enabled() { return game_option_get(kOptionMusicMod, 0) != 0; }

    // An enhancement may keep the requested header (`source`) for the game's
    // "is this song already playing" checks while the game initialises a
    // different song's native tracks (`selected`). Follow the song that is
    // actually playing, including the fallback to those native tracks when no
    // recording exists.
    void set_playback_header(std::uint32_t source, std::uint32_t selected) {
        source_header_ = source;
        selected_header_ = selected;
    }

    // Function-entry observer: the player's main routine runs once a frame.
    void on_entry(std::uint32_t pc) {
        if (pc == player_.main_entry && g_cpu.R[0] == player_.info) update();
    }

    // Write observer. The store is reached only after the start routine
    // accepts the song; other players (effects) never restart or stop the
    // replacement.
    void header_write(std::uint32_t pc, std::uint32_t address,
                      std::uint32_t header, std::uint32_t width) {
        // The game's write hook calls this for every store: test the store
        // before reading the option.
        if (pc != player_.header_store || address != player_.info || width != 4u ||
            !enabled())
            return;
        // MPlayStart has not initialised the new tracks yet.
        player_state(header, 0, 1.0f, true);
    }

    // Conditional-branch override: send a voice owned by a recording down the
    // path that reaches the MOVS #255.
    bool branch(std::uint32_t pc, std::uint32_t track, std::uint32_t* decision) const {
        const bool left = pc == player_.left.branch_pc;
        if (!decision || (!left && pc != player_.right.branch_pc) ||
            (!mute(track) && volume_percent(track) == 100))
            return false;
        *decision = left ? player_.left.decision : player_.right.decision;
        return true;
    }

    // Thumb ALU immediate override: that MOVS then loads 0 for a replaced
    // voice, or the gain the driver computed (still in R0) at the player's
    // volume, instead of 255. The original store, channel ownership and timing
    // are unchanged.
    bool immediate(std::uint32_t pc, std::uint32_t track, std::uint32_t* value) const {
        if (!value || (pc != player_.left.movs_pc && pc != player_.right.movs_pc))
            return false;
        const bool muted = mute(track);
        const int percent = muted ? 0 : volume_percent(track);
        if (percent == 100) return false;
        *value = muted ? 0u
                       : std::min<std::uint32_t>(g_cpu.R[0], 255u) *
                             static_cast<std::uint32_t>(percent) / 100u;
        return true;
    }

    // Re-read the player; `restart` after a savestate load. Switching the
    // mod off mid-song stops the recording and brings the game's song back.
    void update(bool restart = false) {
        // A changed volume, or the gains stored in a savestate, reach the
        // voices already sounding.
        if (read_volumes() || restart) refresh_gains(all_tracks(), kAllTracks);
        const bool was_active = active_;
        if (enabled()) {
            player_state(bus_read_u32(player_.info), bus_read_u32(player_.info + 4),
                         volume_gain(), restart);
        } else if (active_) {
            active_ = false;
            local_music_playback(false, false, 0.0f, false);
        }
        if (was_active == active_ && !(restart && active_)) return;
        // Existing voices fall silent when a recording takes over, or come
        // back when it stops.
        refresh_gains(player_.tracks, player_.track_count);
    }

private:
    // The main routine recalculates an active track's voice gains when its
    // dirty bits 0x03 are set.
    void refresh_gains(std::uint32_t first, std::uint32_t count) const {
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t track = first + i * player_.track_bytes;
            const std::uint8_t flags = bus_read_u8(track);
            if (flags & 0x80u) bus_write_u8(track, flags | 3u);
        }
    }

    std::uint32_t all_tracks() const {
        return player_.tracks - kJingleTracks * player_.track_bytes;
    }

    // True when a volume changed.
    bool read_volumes() {
        const auto percent = [](const char* key) {
            return std::clamp(game_option_get(key, 100), 0, 100);
        };
        const int music = percent(kOptionMusicVolume);
        const int effects = percent(kOptionEffectsVolume);
        const int speech = percent(kOptionSpeechVolume);
        if (music == music_percent_ && effects == effects_percent_ &&
            speech == speech_percent_)
            return false;
        music_percent_ = music;
        effects_percent_ = effects;
        speech_percent_ = speech;
        return true;
    }

    int volume_percent(std::uint32_t track) const {
        const std::uint32_t index = (track - all_tracks()) / player_.track_bytes;
        if (track < all_tracks() || index >= kAllTracks) return 100;
        if (index < kJingleTracks + player_.track_count) return music_percent_;
        if (index - kSpeechFirstTrack < kSpeechTracks) {
            const std::uint32_t header = bus_read_u32(player_.info + kSpeechInfoOffset);
            if (bus_read_u8(header + 2u) >= kSpeechPriority) return speech_percent_;
        }
        return effects_percent_;
    }

    bool owns_track(std::uint32_t track) const {
        return track >= player_.tracks &&
               track - player_.tracks < player_.track_count * player_.track_bytes &&
               (track - player_.tracks) % player_.track_bytes == 0;
    }

    bool mute(std::uint32_t track) const { return active_ && owns_track(track); }

    // The album track for a song, 0 (keep the game's music) when none.
    unsigned recording_for(std::uint32_t header) const {
        if (header == source_header_ && selected_header_) header = selected_header_;
        for (std::size_t i = 0; i < song_count_; ++i)
            if (songs_[i].header == header) return songs_[i].track;
        return 0;
    }

    // MPlayVolumeControl and the fade routine both write the track's public
    // volume at +0x13; 64 is unity (MPlayMain's initial value). Follow that
    // final value, rather than multiplying a fade by the same volume twice.
    // A mixed recording has a single gain, so use the first live, initialised
    // track. Skip tracks whose flags have both 0x80 and 0x40 set: their volume
    // still belongs to the old song until MPlayMain clears the initialisation
    // flag (0x40).
    float volume_gain() const {
        for (std::uint32_t i = 0; i < player_.track_count; ++i) {
            const std::uint32_t track = player_.tracks + i * player_.track_bytes;
            if ((bus_read_u8(track) & 0xC0u) == 0x80u)
                return float(bus_read_u8(track + 0x13)) / 64.0f;
        }
        // Before the first track is initialised, use the player's fade level.
        // Once tracks run, their volume also carries the duck and recovery
        // around jingles.
        return bus_read_u16(player_.info + 0x24)
                   ? float(bus_read_u16(player_.info + 0x28) & 0xFFFCu) / 256.0f
                   : 1.0f;
    }

    // status bit 31: paused. Volume follows the running song's driver.
    void player_state(std::uint32_t header, std::uint32_t status,
                      float gain, bool restart) {
        active_ = local_music_select(recording_for(header));
        local_music_playback(active_, (status & 0x80000000u) != 0,
                             gain * static_cast<float>(music_percent_) / 100.0f, restart);
    }

    Player player_;
    const Recording* songs_;
    std::size_t song_count_;
    bool active_ = false;
    int music_percent_ = 100, effects_percent_ = 100, speech_percent_ = 100;
    std::uint32_t source_header_ = 0, selected_header_ = 0;
};

}  // namespace gbarecomp::m4a_music
