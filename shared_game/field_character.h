#pragma once

#include <cstdint>
#include <iterator>
#include <span>

#include "game_options.h"
#include "gba_bus.h"
#include "host_config_ui.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"

#ifdef GBARECOMP_HAVE_IMGUI
#include "imgui.h"
#endif

namespace gsr::field_character {

struct Hero {
    unsigned id;
    const char* name;
};

inline constexpr Hero kHeroes[] = {
    {0, "Isaac"}, {1, "Garet"}, {2, "Ivan"}, {3, "Mia"},
    {4, "Felix"}, {5, "Jenna"}, {6, "Sheba"}, {7, "Piers"},
};
// Display names for the Chinese patches: their save records keep names in
// the patch's own encoding, so the port shows these instead.
inline const char* hero_chinese_name(unsigned id) {
    static const char* kNames[] = {"罗宾", "杰拉德", "伊万", "米雅莉",
                                   "加西亚", "加斯敏", "西芭", "皮卡德"};
    return id < std::size(kNames) ? kNames[id] : "";
}

inline constexpr Hero kBrokenSealHeroes[] = {
    kHeroes[0], kHeroes[1], kHeroes[2], kHeroes[3], kHeroes[5],
};

struct Game {
    std::uint32_t animate, sprite_records, actor_context, party_order;
    unsigned pose_offset, dirty_offset;
    unsigned rope_action;  // diagonal rope; kNoAction where the game has none
    std::span<const Hero> heroes;
    std::span<const unsigned> alternate_bodies;
};

inline const Game* game = nullptr;
// Action IDs are below 0x40 (dispatcher: The Broken Seal 0x0800CB40, The Lost
// Age 0x08024016; TBS and TLA below abbreviate the two games).
inline constexpr unsigned kNoAction = 0x40;
inline constexpr char kOption[] = "WalkingCharacter";
constexpr int kPartyLeader = 0, kOriginal = 1, kFirstHero = 2;

inline void install(const Game& config) { game = &config; }

inline int selection() {
    const int saved = gbarecomp::game_option_get(kOption, kPartyLeader);
    if (saved == kOriginal) return saved;
    for (const Hero& hero : game->heroes)
        if (saved == kFirstHero + static_cast<int>(hero.id)) return saved;
    return kPartyLeader;
}

inline void draw() {
#ifdef GBARECOMP_HAVE_IMGUI
    if (!game) return;
    const int current = selection();
    const char* preview = current == kOriginal ? "Original character" : "Party leader";
    for (const Hero& hero : game->heroes)
        if (current == kFirstHero + static_cast<int>(hero.id)) preview = hero.name;
    ImGui::TextUnformatted(gbarecomp::ui_text("Walking character"));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##WalkingCharacter", gbarecomp::ui_text(preview))) {
        const auto choice = [current](const char* label, int value) {
            if (ImGui::Selectable(gbarecomp::ui_text(label), value == current))
                gbarecomp::game_option_set(kOption, value);
            if (value == current) ImGui::SetItemDefaultFocus();
        };
        choice("Party leader", kPartyLeader);
        choice("Original character", kOriginal);
        for (const Hero& hero : game->heroes)
            choice(hero.name, kFirstHero + static_cast<int>(hero.id));
        ImGui::EndCombo();
    }
#endif
}

inline bool ram(std::uint32_t addr, unsigned size) {
    return (addr & 3u) == 0 &&
        ((addr >= 0x02000000u && addr <= 0x02040000u - size) ||
         (addr >= 0x03000000u && addr <= 0x03008000u - size));
}

inline bool rom(const gba::GbaBus& bus, std::uint32_t addr, unsigned size) {
    return addr >= 0x08000000u &&
        static_cast<std::uint64_t>(addr - 0x08000000u) + size <= bus.rom_size();
}

inline std::uint32_t record(unsigned id) { return game->sprite_records + 20u * id; }

inline bool known_body(unsigned body) {
    for (const auto& hero : game->heroes)
        if (hero.id == body) return true;
    for (unsigned alt : game->alternate_bodies)
        if (alt == body) return true;
    return false;
}

inline std::uint32_t actor_for(gba::GbaBus& bus, std::uint32_t context, unsigned id) {
    const auto actor = bus.read32(context + 0x14u + id * 4u);
    return ram(actor, 0x54u) ? actor : 0;
}

inline std::uint32_t pose_script(gba::GbaBus& bus, std::uint32_t rec, unsigned pose) {
    if (pose >= bus.read8(rec + 5u)) return 0;
    const auto entry = bus.read32(rec + 0x10u) + 4u * pose;
    if (!rom(bus, entry, 4u)) return 0;
    const auto script = bus.read32(entry);
    return rom(bus, script, 2u) ? script : 0;
}

// Both native animators draw the primary layer at +0x28. Keep the layer's
// sprite ID and animation table native, so actor scripts and new poses still
// address the original character. The frame table identifies our previous
// selection even after loading a state, without a separate host cache.
inline void on_entry(std::uint32_t pc) {
    if (!game || pc != game->animate) return;
    auto* bus = gbarecomp::active_bus();
    const auto sprite = g_cpu.R[0];
    if (!bus || !ram(sprite, 0x2Cu)) return;
    const auto layer = bus->read32(sprite + 0x28u);
    if (!ram(layer, 0x18u)) return;

    const unsigned body = bus->read16(layer);
    if (!known_body(body)) return;
    const auto original = record(body);
    if (bus->read32(layer + 0xCu) != bus->read32(original + 0x10u)) return;

    const auto old_frames = bus->read32(layer + 8u);
    const auto original_frames = bus->read32(original + 0xCu);
    bool previously_changed = false;
    if (old_frames != original_frames) {
        for (const auto& hero : game->heroes)
            previously_changed |= old_frames == bus->read32(record(hero.id) + 0xCu);
        for (unsigned alt : game->alternate_bodies)
            previously_changed |= old_frames == bus->read32(record(alt) + 0xCu);
        if (!previously_changed) return;
    }

    // The native field actor identity is the word before the battle order.
    // The first order byte can change independently when the party is moved.
    unsigned chosen = body;
    bool rope = false;
    const unsigned native_lead = bus->read32(game->party_order - 4u);
    const auto context = bus->read32(game->actor_context);
    if (native_lead < std::size(kHeroes) && ram(context, 0x34u)) {
        const auto actor = actor_for(*bus, context, native_lead);
        const auto player_sprite = actor ? bus->read32(actor + 0x50u) : 0;
        const auto scene_actor = body < std::size(kHeroes) && body != native_lead
            ? actor_for(*bus, context, body) : 0;
        if (player_sprite == sprite ||
            (scene_actor && bus->read32(scene_actor + 0x50u) == sprite &&
             ram(player_sprite, 0x2Cu))) {
            const int mode = selection();
            const unsigned first = bus->read8(game->party_order);
            const bool member = first < std::size(kHeroes) &&
                (bus->read8(0x02000040u) & (1u << first));
            const unsigned lead_choice = mode >= kFirstHero
                ? static_cast<unsigned>(mode - kFirstHero)
                : mode == kPartyLeader && member ? first : native_lead;
            if (player_sprite == sprite) {
                const auto program = bus->read32(actor);
                rope = rom(*bus, program, 4u) && bus->read32(program) == game->rope_action;
                if (mode >= kFirstHero || lead_choice != native_lead) chosen = lead_choice;
            } else if (lead_choice == body) {
                // The selected hero also has a native scene actor. Keep the
                // player's selection and give that actor the displaced body.
                const auto player_layer = bus->read32(player_sprite + 0x28u);
                if (ram(player_layer, 0x18u)) chosen = bus->read16(player_layer);
            }
        }
    }
    if (!previously_changed && chosen == body) return;

    const unsigned pose = bus->read8(sprite + game->pose_offset);
    // Poses 0-5 mean the same for every hero. Only the main heroes (TBS
    // Isaac, TLA Isaac/Felix) have 6-8 (jump; the game raises the actor for
    // the bounce) and 9 (a pose-1 idle). The other heroes hold unrelated
    // animations there, so they use their walk and stand instead.
    // Field Psynergy casts 20 then 21 (measured in both games), the ring
    // cast every hero has.
    // Ladder and vine poses 10-13 walk (see below). So do the room-exit stair
    // poses 23-26, which only Isaac draws, sinking into or rising out of the
    // stairs (measured with Ivan in The Broken Seal: 26 climbing out under
    // the facing 0xC000, 24 arriving under 0x4000; The Lost Age Isaac's 23-26
    // are the same ROM drawings).
    // Every other pose (pushing, story gestures) stands, so the original body
    // never shows and a held story pose does not walk in place (seen as
    // pose 22 in The Broken Seal's Sanctum).
    constexpr unsigned kSharedPose[] = {0, 1, 2, 3, 4, 5, 2, 2, 2, 1};
    constexpr unsigned kWalkPose = 2;
    constexpr unsigned kStandPose = 1;
    auto target = original;
    auto script = pose_script(*bus, original, pose);
    if (chosen != body && known_body(chosen)) {
        const auto replacement = record(chosen);
        const auto wanted = pose_script(*bus, replacement,
            pose < std::size(kSharedPose) ? kSharedPose[pose]
            : pose == 20 || pose == 21 ? pose
            : pose <= 13 || (pose >= 23 && pose <= 26) ? kWalkPose
            : kStandPose);
        if (wanted) {
            target = replacement;
            script = wanted;
        }
    }
    if (target == original && !previously_changed) return;
    // R1 is the animator's view angle (direction table TBS 0x080130AC, TLA
    // 0x0802EAF4); the actor's own facing is untouched. Ladder and vine poses
    // 10-13 (getting on 13, climbing 10/12, hopping off 10; measured in The Lost Age) walk
    // with the back turned: 0xC000 is the back view (ROM frames drawn). On a
    // diagonal rope the facing stays fixed and the walk faces backwards
    // compared with the native hang (measured in The Lost Age), so mirror it.
    if (target != original) {
        if (pose >= 10 && pose <= 13) g_cpu.R[1] = 0xC000u;
        else if (rope) g_cpu.R[1] ^= 0x8000u;
    }
    const auto frames = bus->read32(target + 0xCu);
    const auto old_script = bus->read32(layer + 0x10u);
    if (!old_script && !previously_changed) return;
    // A hold-only pose can rely on a frame from the previous animation.
    // When crossing between characters, seed it with the new body's own
    // directional standing animation instead of keeping the old frame index.
    if (script && bus->read8(script) == 0xFEu) script = pose_script(*bus, target, 0);
    if (frames == old_frames && (script == old_script || !old_script)) return;

    bus->write32(layer + 8u, frames);
    bus->write8(layer + 7u, bus->read8(target + 0xAu));
    bus->write32(layer + 0x10u, old_script ? script : 0u);
    bus->write16(layer + 2u, 0);
    bus->write8(layer + 4u, bus->read8(target + 4u));
    bus->write8(layer + 0x14u, 0);
    bus->write8(layer + 0x16u, 0xFFu);
    bus->write8(layer + 0x17u, 0xFFu);
    bus->write8(sprite + game->dirty_offset, 1);
}

}  // namespace gsr::field_character
