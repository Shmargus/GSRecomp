#pragma once
#include "../../shared_game/companion_field_puzzle.h"

namespace gsr::companion_map::tbs {
// The scripts decide where a stump has to land and which side to cast
// from. The field supplies the active spell target and its current position.
inline FieldHint goma_entrance(const FieldPuzzle& f) {
    if (f.height < 24) {
        if (f.party.x < 152) return f.object(11).hint("Hop east across the river log");
        if (!f.flag(0x862)) return f.object(9).hint("Push the stump right to clear the ladder");
        return {"Climb the ladder behind the stump", {264, 282}};
    }
    if (f.height < 60) {
        auto move = f.interaction(10, FieldAbility::Move);
        if (!move) return {};
        return move->next("Face east and use Move to pull the stump left",
                          {"Cross the stump and climb the eastern ladder", {440, 179}});
    }
    auto stump = f.interaction(8, FieldAbility::Move);
    if (!stump) return {};
    if (stump->enabled) {
        if (stump->gate == 0x865 && !f.flag(0x855)) return {"Help Ivan recover the stolen rod in Vault", {}};
        return stump->target.hint(stump->gate == 0x865 ? "Face the tangled stump and cast Move"
                                                       : "Move the freed stump left into the river");
    }
    auto ivy = f.interaction(16, FieldAbility::Whirlwind);
    if (!ivy) return {};
    if (ivy->enabled) return ivy->target.hint("Hop west and cast Whirlwind on the ivy");
    return f.doorway(1, "Enter the cave behind the ivy");
}

inline FieldHint goma_pool(const FieldPuzzle& f) {
    if (f.flag(0x300)) {
        if (f.party.y < 125 && f.party.x < 235) return {"Hop south onto the fallen pillar", {216, 136}};
        if (f.party.x < 245) return {"Hop east from the pillar to the bank", {248, 136}};
        return f.doorway(3, "Climb the eastern stairs");
    }
    if (f.party.y >= 247 || (f.party.y > 145 && f.party.x > 136))
        return {"Circle south and hop north onto the pool stone", {120, 232}};
    return f.doorway(1, "Hop west and follow the bank to the north stairs");
}

inline FieldHint goma_gallery(const FieldPuzzle& f) {
    if (f.entrance == 4) {
        auto lower = f.interaction(9, FieldAbility::Move);
        if (!lower) return {};
        if (!lower->enabled) return f.doorway(2, "Return to the pool by the western stairs");
        if (!f.flag(0x302)) {
            auto upper = f.interaction(8, FieldAbility::Move);
            return upper ? upper->next("Use Move to shift the upper pillar right") : FieldHint{};
        }
        return lower->target.hint("Hop south and Move the second pillar right");
    }
    if (f.entrance == 2 || f.entrance == 3) return f.doorway(5, "Climb to the northeast doorway");
    if (f.party.y < 377) return {"Follow the lower path and jump the southern stream", {352, 376}};
    return f.doorway(3, "Take the stairs east of the stream");
}

inline FieldHint goma_ledge(const FieldPuzzle& f) {
    const auto [x, z] = f.party;
    if (f.entrance == 3 || f.entrance == 4)
        return f.crossing(4, "Take the north passage to the falls", 8, FieldAbility::Move,
            [&](FieldObject stump) {
                if (x > stump.ground.x + 64 || z > stump.ground.y + 20)
                    return stump.hint("Follow the high ledge to the western gap");
                return stump.hint("Face west and Move the stump off the ledge");
            }, "Hop west across the gap");
    auto stump = f.interaction(8, FieldAbility::Move);
    if (!stump) return {};
    if (!stump->enabled && x >= 352 && z < 430)
        return {"Climb the ladder to the north passage", {392, 232}};
    if (x >= 330) return {"Hop west across the stepping stone", {344, 440}};
    return f.doorway(2, "Turn south and climb the western stairs");
}

inline constexpr PuzzlePassage goma{2 << 16 | 4, 2 << 16 | 40};
inline constexpr PuzzleCrossing puzzles[] = {
    {25, 1, &goma, goma_entrance}, {26, 0, &goma, goma_pool}, {27, 0, &goma, goma_gallery},
    {28, 0, &goma, goma_ledge}, {29, 2, &goma, [](const FieldPuzzle& f) {
        return f.doorway(2, "Cross the bridge and take the east exit");
    }}
};
}
