// Field-ship exits connect world sailing legs. A chart keeps the action and
// approach to each reachable exit, in field coordinates.
#pragma once
#include "companion_chamber_preview.h"

namespace gsr::companion_map {
struct SeaExit {
    int to, cost;
    const char* cue;
    std::vector<Point> path;
    Point helm;
};
struct SeaPassage {
    bool (*contains)(unsigned room);
    bool (*load)(gba::GbaBus&, ChamberReader&, int key, SeaFloor&);
    std::vector<SeaExit> (*routes)(gba::GbaBus&, const SeaFloor&, Point from, bool live);
};
}
