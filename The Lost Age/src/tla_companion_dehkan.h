#pragma once
#include "../../shared_game/companion_field_puzzle.h"
#include "../../shared_game/radial_psynergy.h"

namespace gsr::companion_map::tla {
// Cracks in these sheets use consecutive walk-on events. The handler at
// 02009A30 tests flag 0240 + the index before admitting a second step.
// Pillar tops stand 32 units above the spawned actor. The room script can
// stamp them after the entrance is already visible.
inline FieldHint plateau_entrance(const FieldPuzzle& f) {
    if (f.party.x < 512) {
        if (f.entrance == 2 && f.party.x >= 308 && f.height < 96)
            return {"Return to the cave and take the northeast stairs", {328, 265}};
        if (f.party.x >= 310 && f.height == 96) return f.doorway(6, "Follow the high path east");
        if (f.height < 96) return {"Climb the three stairways to the cracked ground", {216, 253}};
        return f.ground_event(2, 0x0d, "Step on the dark crack east of the first hole");
    }
    if (f.height < 88) return {"Climb the ivy to retry the pillar crossing", {552, 235}};
    return f.doorway(5, "Follow the high path north", {
        .first_platform = 8, .platforms = 3, .platform_height = 32, .first_obstacle = 11, .obstacles = 16,
        .first_crack = 0x0b, .cracks = 14, .first_weak_flag = 0x240});
}

inline FieldHint plateau_pillars(const FieldPuzzle& f) {
    if (f.party.x < 512) {
        if (f.height < 24) return {"Climb the eastern steps and re-enter to reset the pillars", {328, 308}};
        return f.doorway(5, "Follow the high path around to the east exit", {11, 11, 32, 22, 16});
    }
    if (f.entrance == 2 && f.party.x < 730) return f.ground_event(2, 0x15, "Follow the Djinni onto the dark crack");
    if (f.entrance == 3 || f.entrance == 4) {
        if (f.height < 24) return {"Climb the ivy on the southeast cliff", {936, 378}};
        return f.doorway(4, "Follow the Djinni east");
    }
    return f.ground_event(2, 0x10, "Step twice on the marked crack to reach the tunnel");
}

inline FieldHint vine(const FieldPuzzle& f, unsigned slot, const char* instruction) {
    auto move = f.interaction(slot, FieldAbility::Move);
    return move ? move->next(instruction) : FieldHint{};
}

inline FieldHint plateau_chase(const FieldPuzzle& f) {
    const auto [x, z] = f.party;
    if (f.entrance == 5 || f.entrance == 6)
        return f.doorway(6, "Descend the southern stairs to the world map");
    if (f.entrance == 4) return f.ground_event(2, 0x11, "Fall through the eastern crack above the Djinni");
    if (f.entrance == 3) return f.doorway(3, "Enter the northwest cave");

    const auto upper = f.object(19).ground;
    if (z < 270 && x < 708 && f.height >= 0 && upper.x == 744)
        return f.doorway(3, "Enter the northwest cave");
    if (x < 635 && f.height >= 0) return {"Climb down the ivy below the Djinni", {616, 307}};
    if (f.object(22).ground.x > 0) {
        if (f.height < -20 && f.object(16).ground.x < 680)
            return vine(f, 16, "Push the first vine pillar right twice");
        if (x < 700) return {"Climb the vine pillar and hop east", {712, 328}};
        return {"Hop east over both pillars, then back onto the first", {808, 328}};
    }
    if (f.object(23).ground.x > 0) {
        if (f.object(17).ground.x > 872)
            return vine(f, 17, "Face the eastern vine pillar from the north and Move it left");
        return {"Climb the vine pillar and hop west to break the remaining pillar", {840, 328}};
    }
    if (upper.x >= 776) {
        if (f.height < -20) return {"Climb the ivy between the rocks", {840, 300}};
        if (upper.y > 216) return vine(f, 19, "Push the upper pillar north");
        return vine(f, 19, "Push the upper pillar off the western edge");
    }
    if (upper.x > 744) return vine(f, 19, "Climb down and Move the fallen pillar left");
    if (f.height < -20) return {"Climb the ivy between the rocks", {840, 300}};
    return {"Climb back up and hop west across the fallen pillar", {744, 216}};
}

inline FieldHint plateau_bridge(const FieldPuzzle& f) {
    const auto [x, z] = f.party;
    if (x < 528) {
        if (x >= 398 && f.height >= 0) return {"Follow the Djinni east", {510, 216}};
        if (f.height < -48) return {"Cross the low ground and climb the eastern ivy", {424, 323}};
        const auto first = f.object(8), second = f.object(10);
        if (first.ground.x < 0 || second.ground.x < 0) return {};
        if (x < f.object(9).ground.x + 10) {
            if (f.height > -28 && z < first.ground.y - 125)
                return {"Climb down the ivy south of the broken bridge", {88, 202}};
            if (z < first.ground.y - 28) return first.hint("Follow the ledge south to the first rope");
            return f.object(9).hint("Cross the first rope east");
        }
        if (x < f.object(11).ground.x - 2 && z > second.ground.y - 30)
            return f.object(11).hint("Cross the second rope east");
        if (f.height >= 0) return {"Return to the vine pillar and climb down", {312, 264}};
        if (f.object(14).ground.x > 200)
            return vine(f, 14, "Push the northwest vine pillar left off the ledge");
        return {"Step onto the fallen vine pillar and climb down", {200, 211}};
    }
    return plateau_chase(f);
}

inline FieldHint plateau_tunnel(const FieldPuzzle& f) {
    const auto [x, z] = f.party;
    if (x < 336 && z < 208) return f.doorway(2, "Take the northeast stairs back to the plateau");
    if (x < 336) return f.doorway(40, "Leave the cavern by the southern passage");
    if (x > 720 && z > 576) return f.doorway(6, "Follow the tunnel west to the northern stairs");
    if (x < 720 && z > 448) return {"Leave by the southeast passage beneath the Djinni", {616, 646}};
    if (x >= 560 && x < 832 && z < 304) return f.doorway(41, "Leave the cavern by the southern passage");
    if (x >= 784 && z >= 320 && z < 480) return f.doorway(4, "Take the northwest stairs to retry the cracked ground");
    return {};
}

inline FieldHint plateau_post(const FieldPuzzle& f) {
    if (f.party.x > 520) return f.doorway(10, "Follow the tunnel to the eastern stairs");
    if (f.party.y < 320) {
        if (f.flag(0x871) && !f.flag(0x878))
            return f.ground_event(3, 0x0c, "Pick up the Pound Cube dropped by the Djinni");
        if (f.flag(0x878) && f.entrance == 37 && f.party.y < 127)
            return f.ground_event(2, 0x16, "Drop through the middle crack to the lower cavern");
        return f.doorway(8, "Skirt the cracks and take the southeast passage", {
            .first_crack = 0x12, .cracks = 16, .first_weak_flag = 0x240});
    }
    return f.crossing(5, "Follow the lower tunnel to the southern exit", 8, FieldAbility::Pound,
        [&](FieldObject post) {
            const bool knows = radial_psynergy::game &&
                radial_psynergy::caster(f.bus, unsigned(FieldAbility::Pound)) >= 0;
            if (!knows && !f.flag(0x878)) return f.doorway(4, "Take the northern stairs to find the Pound Cube");
            return post.hint(knows ? "Cast Pound on the post" : "Equip the Pound Cube and cast Pound on the post");
        });
}

inline FieldHint plateau_cavern(const FieldPuzzle& f) {
    if (f.party.x > 592) return f.doorway(42, "Climb the eastern ivy and take the southern passage");
    if (f.party.y > 360) return f.doorway(3, "Take the western stairs back to the exit tunnel");
    if (f.height < 24) return {"Climb the western ivy and take the western stairs", {88, 282}};
    if (f.entrance == 1 || f.party.x < 128) return f.doorway(1, "Return upstairs and take the southeast passage");
    return f.doorway(40, "Follow the high ledge east to the next cavern");
}

inline constexpr PuzzlePassage dehkan{2 << 16 | 6, 2 << 16 | 7};
inline constexpr PuzzleCrossing puzzles[] = {
    {23, 3}, {25, 5}, {28, 2}, {29, 2}, // Shrine of the Sea God
    {34, 0, &dehkan, plateau_entrance}, {35, 0, &dehkan, plateau_pillars},
    {36, 0, &dehkan, plateau_bridge}, {37, 0, &dehkan, plateau_tunnel},
    {38, 0, &dehkan, plateau_post}, {39, 0, &dehkan, plateau_cavern}
};
}
