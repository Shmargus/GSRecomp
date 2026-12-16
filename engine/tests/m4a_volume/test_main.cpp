// F1 > Audio's music, effects and speech volumes (local_music_m4a.h) on the
// shared track layout, in the codegen tests' flat memory.
#include "local_music_m4a.h"
#include "stubs.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

namespace {
std::map<std::string, int> g_options;
float g_recording_gain = -1.0f;

void expect(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
}  // namespace

namespace gbarecomp {
int game_option_get(const char* key, int fallback) {
    const auto it = g_options.find(key);
    return it == g_options.end() ? fallback : it->second;
}
bool local_music_select(unsigned track) { return track != 0; }
void local_music_playback(bool, bool, float gain, bool) { g_recording_gain = gain; }
}  // namespace gbarecomp

int main() {
    using namespace gbarecomp;
    using namespace gbarecomp::m4a_music;
    constexpr std::uint32_t kInfo = 0x02004290u, kTracks = 0x020044E0u;
    constexpr std::uint32_t kFirst = kTracks - 4u * 0x50u, kHeader = 0x02001000u;
    codegen_test::bus_reset(0x02000000u, 0x8000u);
    const Player player{kInfo, kTracks, 10u, 0x50u, 0x100u, 0x200u,
                        {0x300u, 0u, 0x302u}, {0x314u, 0u, 0x316u}};
    const Recording songs[] = {{0x02002000u, 1u, "song"}};
    Replacement music(player, songs, 1);

    // The gain the driver would store for a voice of track `index`.
    const auto gain = [&](unsigned index, std::uint32_t computed, bool left = true) {
        const GainSite& site = left ? player.left : player.right;
        const std::uint32_t track = kFirst + index * 0x50u;
        std::uint32_t decision = computed > 255u ? 0u : 1u, value = 255u;
        g_cpu.R[0] = computed;
        music.branch(site.branch_pc, track, &decision);
        if (decision != site.decision) return computed;
        music.immediate(site.movs_pc, track, &value);
        return value;
    };
    const auto set_speaker = [&](std::uint8_t priority) {
        bus_write_u32(kInfo + 0x80u, kHeader);
        bus_write_u8(kHeader + 2u, priority);
    };

    set_speaker(100);
    music.update();
    for (unsigned i = 0; i < 26; ++i)
        expect(gain(i, 200) == 200 && gain(i, 300, false) == 255,
               "full volume changed the game's own gain");

    g_options = {{"MusicVolume", 50}, {"EffectsVolume", 20}, {"SpeechVolume", 0}};
    bus_write_u8(kFirst, 0x80);                  // a sounding jingle voice
    bus_write_u8(kFirst + 25u * 0x50u, 0x80);    // a sounding effect
    music.update();
    expect(bus_read_u8(kFirst) == 0x83 && bus_read_u8(kFirst + 25u * 0x50u) == 0x83,
           "a changed volume did not reach sounding voices");
    expect(bus_read_u8(kFirst + 0x50u) == 0, "an idle track was touched");
    bus_write_u8(kFirst, 0x80);
    music.update();
    expect(bus_read_u8(kFirst) == 0x80, "an unchanged volume refreshed the voices again");

    for (unsigned i = 0; i < 26; ++i) {
        const std::uint32_t want = i < 14 ? 100 : (i == 18 || i == 19) ? 0 : 40;
        expect(gain(i, 200) == want && gain(i, 200, false) == want, "wrong volume group");
    }
    expect(gain(0, 400) == 127, "a saturated voice was not limited before scaling");
    set_speaker(90);
    expect(gain(18, 200) == 40, "the menu cursor followed the speech volume");
    expect(gain(26, 200) == 200, "memory after the tracks was taken for a voice");

    g_options["MusicMod"] = 1;
    bus_write_u32(kInfo, songs[0].header);
    bus_write_u8(kTracks, 0x80);
    bus_write_u8(kTracks + 0x13u, 64);  // unity
    music.update();
    expect(g_recording_gain == 0.5f, "a recording ignored the music volume");
    expect(gain(4, 200) == 0, "a replaced song was still heard");
    expect(gain(0, 200) == 100 && gain(25, 200) == 40, "a recording muted other players");

    std::puts("m4a volume tests passed");
    return 0;
}
