// The field Djinn menu updates the hero's set bits and the shared summon/recovery list.
#pragma once
#include "companion_party_profile.h"
#include "radial_psynergy.h"
#include "save_editor.h"
#include <array>

namespace gsr::companion_party::djinn {
namespace radial = radial_psynergy;
constexpr unsigned kElements = 4, kNameStride = 20;
constexpr std::uint32_t kStandbyList = 0x02000254u;
inline bool moving = false; // A VBlank inside a guest rebuild must not publish a partial Party.

using Masks = std::array<std::uint32_t, kElements>;

inline Masks recovering(gba::GbaBus& bus) {
    Masks masks{};
    const auto end = companion_party::profile->djinn.list_count;
    const auto count = std::min(bus.read32(end), (end - kStandbyList) / 4);
    for (unsigned n = 0; n < count; ++n) {
        const auto entry = kStandbyList + 4 * n;
        const unsigned element = bus.read8(entry), index = bus.read8(entry + 1);
        const auto timer = static_cast<std::int8_t>(bus.read8(entry + 3));
        // Both stock Set routines refuse positive recovery times and the -2 lock.
        if (element < kElements && index < kNameStride && (timer > 0 || timer == -2))
            masks[element] |= 1u << index;
    }
    return masks;
}

struct Element {
    std::uint32_t owned{}, set{}, recovering{};
    bool operator==(const Element&) const = default;
};

inline Element read(gba::GbaBus& bus, std::uint32_t record, unsigned element, const Masks& recovery) {
    const auto& g = *save_editor::state.game;
    const auto at = record + g.djinn_owned + element * 4;
    const auto owned = bus.read32(at) & ((1u << g.djinn_per_element) - 1);
    return {owned, owned & bus.read32(at + 16), owned & recovery[element]};
}

// One Djinni's state, as the stock Djinn screen decides it: recovering first, then set.
// The values are the low bits of the Party Djinni row word.
enum class State : unsigned { Standby = 0, Set = 1, Recovering = 2 };

inline State state(const Element& group, unsigned index) {
    const auto bit = 1u << index;
    return group.recovering & bit ? State::Recovering : group.set & bit ? State::Set : State::Standby;
}

// The Djinn screen's per-element counts on a hero record: owned (+0x118) and set (+0x11c).
inline unsigned owned_count(gba::GbaBus& bus, std::uint32_t record, unsigned element) {
    return bus.read8(record + 0x118 + element);
}
inline unsigned set_count(gba::GbaBus& bus, std::uint32_t record, unsigned element) {
    return bus.read8(record + 0x11c + element);
}

// Owned Djinn summed over the heroes in `joined`; the stock status page draws its Djinn row
// only when this is nonzero (0x08077290(-1) / 0x080AD250).
inline unsigned party_count(gba::GbaBus& bus, unsigned joined) {
    unsigned total = 0;
    for (unsigned id = 0; id < radial::kCasters; ++id)
        for (unsigned e = 0; (joined >> id & 1u) && e < kElements; ++e) total += owned_count(bus, radial::record(id), e);
    return total;
}

// The stock Set or Unset of one Djinni on hero `who`'s live record, then the stat rebuild. `roster`
// also moves it onto or off the standby list, as the field menu does; the battle pickers' comparison
// (trial) toggles only the record. Nothing is put back here.
inline bool toggle(unsigned who, unsigned element, unsigned index, bool set, bool roster) {
    const auto* g = save_editor::state.game;
    std::uint32_t changed = 0;
    return gbarecomp::guest_call((set ? companion_party::profile->djinn.set : g->djinni_unset_pc) | 1u, who, element, index, 0,
                                 &changed) && changed &&
           (!roster || gbarecomp::guest_call((set ? g->djinni_leave_pc : g->djinni_join_pc) | 1u,
                                             who, element, index, 0, nullptr)) &&
           gbarecomp::guest_call(g->items->stats_pc | 1u, who, 0, 0, 0, nullptr);
}

// The stock pickers' comparison (Seal 0x08022B44, Age 0x080464DC): toggle the Djinni on the live
// record, let `read` see the rebuilt record, then put it back byte for byte. False when refused.
template <class Read>
inline bool trial(gba::GbaBus& bus, unsigned who, unsigned element, unsigned index, bool set, Read&& read) {
    const auto record = radial::record(who);
    auto* hero = bus.ewram_ptr() + (record - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> saved;
    std::copy_n(hero, saved.size(), saved.begin());
    moving = true; // no sampler publishes the toggled record
    const bool ok = toggle(who, element, index, set, false);
    if (ok) read(record);
    std::copy(saved.begin(), saved.end(), hero);
    moving = false;
    return ok;
}

inline bool change(gba::GbaBus& bus, unsigned who, unsigned id, bool set) {
    const auto* g = save_editor::state.game;
    const unsigned element = id / kNameStride, index = id % kNameStride;
    if (!g || element >= kElements || index >= g->djinn_per_element) return false;
    const auto record = radial::record(who);
    const auto& profile = companion_party::profile->djinn;
    const auto count = bus.read32(profile.list_count);
    const auto capacity = (profile.list_count - kStandbyList) / 4;
    if (count > capacity || (!set && count == capacity)) return false;
    const auto live = read(bus, record, element, recovering(bus));
    const auto bit = 1u << index;
    if (!(live.owned & bit) || (live.recovering & bit) || bool(live.set & bit) == set) return false;

    auto* hero = bus.ewram_ptr() + (record - 0x02000000u);
    auto* list = bus.ewram_ptr() + (kStandbyList - 0x02000000u);
    std::array<std::uint8_t, radial::kRecordSize> before;
    std::copy_n(hero, before.size(), before.begin());
    // The list routines compact or append in place. Include the count in the rollback.
    const std::vector<std::uint8_t> old_list(list, list + 4 * (capacity + 1));
    if (toggle(who, element, index, set, true)) return true;
    std::copy(before.begin(), before.end(), hero);
    std::copy(old_list.begin(), old_list.end(), list);
    return false;
}
} // namespace gsr::companion_party::djinn
