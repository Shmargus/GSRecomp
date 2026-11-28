// The Party roster and field Djinn preview read the same rebuilt character status.
#pragma once
#include "party_window_fade.h"
#include "radial_psynergy.h"
#include "run_sheet.h"
#include "tracker_text.h"
#include <unordered_map>

namespace gsr::companion_party {
struct Status {
    std::array<int, 4> stats{}; // current HP, maximum HP, current PP, maximum PP
    std::array<int, 4> combat_stats{}; // attack, defense, agility, luck
    unsigned character_class = 0;
    std::array<std::uint16_t, radial_psynergy::kAbilitySlots> psynergy{};
    bool operator==(const Status&) const = default;
};

inline void read_psynergy(gba::GbaBus& bus, std::uint32_t record, Status& member) {
    // Stock Status puts field-usable spells (including heals) first, in learned-slot order
    // within each group. Both games test the field effect byte and bit 6 of ability byte 1.
    const auto* profile = radial_psynergy::game;
    decltype(member.psynergy) battle{};
    unsigned field_count = 0, battle_count = 0;
    for (unsigned slot = 0; slot < member.psynergy.size(); ++slot) {
        const auto id = radial_psynergy::learned_id(bus, record, slot);
        if (!id) continue;
        if (profile && id < profile->ability_count) {
            const auto row = radial_psynergy::ability(id);
            if (bus.read8(row + profile->kind_offset) || (bus.read8(row + 1) & 0x40)) {
                member.psynergy[field_count++] = id;
                continue;
            }
        }
        battle[battle_count++] = id;
    }
    std::copy_n(battle.begin(), battle_count, member.psynergy.begin() + field_count);
}

inline const std::string& ability_name(gba::GbaBus& bus, unsigned id) {
    // One cartridge per game process. HP/PP changes can reuse previously decoded names.
    static std::unordered_map<unsigned, std::string> names;
    auto [it, added] = names.try_emplace(id);
    if (added) {
        if (radial_psynergy::game && id < radial_psynergy::game->ability_count)
            it->second = tracker_text::utf8(radial_psynergy::name_of(bus, id));
        if (it->second.empty()) it->second = "#" + std::to_string(id);
    }
    return it->second;
}

inline mods::TextEncoder& party_text(gba::GbaBus& bus) {
    const auto& game = *radial_psynergy::game;
    // The cartridge stays loaded for the lifetime of the game process.
    static mods::TextEncoder text({bus.rom_ptr(), bus.rom_size()}, game.text_table, game.tree_table);
    return text;
}

inline std::string command_name(gba::GbaBus& bus, unsigned line) {
    std::string name;
    if (party_text(bus).decode(line, &name, 40)) return tracker_text::utf8(name);
    return "#" + std::to_string(line);
}

inline void read_status(gba::GbaBus& bus, std::uint32_t record, Status& member) {
    member.stats = {bus.read16(record + party_window_fade::game->hp_offset), bus.read16(record + 0x34),
                    static_cast<std::int16_t>(bus.read16(record + radial_psynergy::kPp)), bus.read16(record + 0x36)};
    member.combat_stats = {bus.read16(record + 0x3C), bus.read16(record + 0x3E), bus.read16(record + 0x40), bus.read8(record + 0x42)};
    member.character_class = bus.read8(record + random_psynergy::kClass);
    read_psynergy(bus, record, member);
}
} // namespace gsr::companion_party
