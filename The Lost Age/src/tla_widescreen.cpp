// Golden Sun: The Lost Age -- the game side of the expanded view. It keeps the
// wider camera inside the room and draws characters and objects in the
// margins. It follows the design of the Broken Seal port, re-found on this ROM.
// Everything here is inert in the native 240x160 view.
//
// Camera
//   The field camera is stored at S+0xE4/+0xE8 (S = [0x03000020]) by two
//   routines:
//     - the per-frame follow (stores at 0x0802AE9C/0x0802AE9E), and
//     - the room-entry clamp (stores at 0x0802B006/0x0802B010).
//   Both keep the console's 240x160 inside [S+0xEC, S+0xF4 - 240] x
//   [S+0xF0, S+0xF8 - 160]. Here each stored value is pulled in from the
//   room's edges by up to the margin, so the margins show room instead of the
//   black past its edge. A room narrower than the view gets half the spare
//   width per side, which centres it.
//   The title screen also runs the field camera, as in the Broken Seal, and is
//   left alone. Its room loads as map number 1, but the number then follows
//   the highlighted save (it read 2 with a World Map save highlighted, and the
//   inset moved the logo 60 left and 40 up). So the number is taken when the
//   room loads, at the room clamp's store, and kept until the next room. A
//   loaded savestate gives it too (tla_widescreen_on_savestate_load).
//
// Characters
//   0x08023940..0x08023958 skips a character whose screen position is outside
//   x -32..272, y -32..224 (four literals, 16.16). Then the builders 0x080220F0
//   and 0x08022318 hide a body past x 239 or y 159 and a shadow past y 159
//   (`cmp #0xEF/#0x9F; bgt`). All of these are widened to the view plus kSlack
//   around it, so characters are already drawn when they scroll in.
//
// Rotated objects (the world map's towns, caves and lighthouses)
//   The affine builder 0x0802254C projects the object to [sp+0x1C] (x) and
//   [sp+0x20] (y). It skips the object unless x + 0x20 <= 0x130 (`bls`
//   0x08022592) and y + 0x20 <= 0xF0 (`bls` 0x0802259C), that is x -32..272,
//   y -32..208. Both tests are widened like the characters' (measured walking
//   left on the world map: the object went at x 255).
//   Its record gets attr0/attr1 at +4, like the characters' builders. The
//   placement is recorded at 0x080226B4: x = [sl] - sb + r0,
//   y = [sl+4] - fp + [sp].
//
//   Before that, the projection 0x08015778 hides anything beyond the far depth
//   [0x030011E8] (1020; the near depth [0x030011E4] is 255). On the console
//   that is about the top row, so objects in the top margin would go early
//   (seen at the top right). On the world map (maps 2 and 3, tla_world_map.h)
//   in the expanded view, the far test (`bgt` 0x080157A2) never hides; the
//   widened y test above decides what fits the view instead.
//
// Real positions
//   The console's object Y is 8 bits and X is 9 bits, so 180 and -76 are the
//   same Y. Once objects are placed outside its screen, any raw value can mean
//   either. Each builder pass therefore records the object's real X and Y by
//   its record. The scene capture asks for them
//   (gba::g_ws_obj_attr_x_provider and _y_provider). It gets them back from
//   the record that holds that raw position, or placed it there in the last
//   few frames.

#include "tla_rom_version.h"
#include <algorithm>
#include <array>
#include <cstdint>

#include "gba_bus.h"
#include "gba_ppu.h"
#include "obj_placements.h"
#include "runtime.h"
#include "view_config.h"
#include "runtime_arm.h"
#include "runtime_bus_bridge.h"
#include "tile_ring_redraw.h"
#include "tla.h"
#include "tla_world_map.h"

namespace {

constexpr uint32_t kFieldStatePointer = 0x03000020u;
constexpr uint32_t kMapNumber = 0x02000428u;

const uint32_t kFollowStoreX = TLA_ROM(0x0802AE9Cu), kFollowStoreY = TLA_ROM(0x0802AE9Eu);
const uint32_t kClampStoreX = TLA_ROM(0x0802B006u), kClampStoreY = TLA_ROM(0x0802B010u);
const uint32_t kCameraYLimit = TLA_ROM(0x0802AE80u);

const uint32_t kPreCullOffsetX = TLA_ROM(0x08023940u);  // 0x001FFFFF: 32 << 16, - 1
const uint32_t kPreCullRangeX = TLA_ROM(0x08023944u);   // 0x012FFFFE
const uint32_t kPreCullMinY = TLA_ROM(0x0802394Cu);     // 0xFFE00000: -32 << 16
const uint32_t kPreCullMaxY = TLA_ROM(0x08023954u);     // 0x00DFFFFF: 224 << 16, - 1

// The Lash rope's segments (routine 0x080D9B80; 8x8 OBJs, tile 0x18C;
// measured walking right). It uses the same four cull literals, loaded at the
// four `ldr`s below, with x in r0 and y in r2 (16.16). A segment is placed
// when the last test, `bgt` 0x080D9C80, is not taken. Its record is at
// r5 + 0x14, with the attrs at +4.
const uint32_t kRopeOffsetX = TLA_ROM(0x080D9C68u), kRopeRangeX = TLA_ROM(0x080D9C70u);
const uint32_t kRopeMinY = TLA_ROM(0x080D9C76u), kRopeMaxY = TLA_ROM(0x080D9C7Cu);
const uint32_t kRopePlaced = TLA_ROM(0x080D9C80u);
// The Lash rope's coil (10 rotated 8x8 OBJs, tile 0x1B6; a write watch on a
// piece's attrs caught 0x080D8B2C). It has the same literals and tests in its
// own loop, with x in r0, y in r2 and the record at r5 + 0x14.
// Nothing recorded its placement, so in the bottom margin its raw Y read as
// above the screen and the coil vanished.
const uint32_t kCoilOffsetX = TLA_ROM(0x080D8AE0u), kCoilRangeX = TLA_ROM(0x080D8AEAu);
const uint32_t kCoilMinY = TLA_ROM(0x080D8AF0u), kCoilMaxY = TLA_ROM(0x080D8AF6u);
const uint32_t kCoilPlaced = TLA_ROM(0x080D8AFAu);

// Climbing vines use the same four cull literals in their own segment loop.
// The routine 0x080DAAB0 rejects the head at y=-40 before its -8 anchor
// adjustment, which leaves the five lower pieces. Its record is also at
// r5+0x14.
const uint32_t kVineOffsetX = TLA_ROM(0x080DABA4u), kVineRangeX = TLA_ROM(0x080DABACu);
const uint32_t kVineMinY = TLA_ROM(0x080DABB4u), kVineMaxY = TLA_ROM(0x080DABBAu);
const uint32_t kVinePlaced = TLA_ROM(0x080DABBEu);

// Field effect sprites (routine 0x080EB01C, with 27 callers in
// 0x080D1E0E..0x080EBB3A; for example the summon tablet's letters).
//   - The record is r7: attrs at +4, screen x/y (16.16) at +0xC/+0x10, box
//     width/height at +0x20/+0x22.
//   - r5/r6 hold the box's left/top.
//   - The sprite is dropped when r5 + w < 0 (`blt`), r5 > 239 (`bgt`),
//     r6 + h <= 0 (`ble`) or r6 > 159 (`bgt`). That is the console's screen
//     exactly (measured: left 239 drawn, 240 dropped; top -7 drawn, -8
//     dropped).
// The letters' loop ran to x 270 and was cut at the screen's right edge.
const uint32_t kEffectLeft = TLA_ROM(0x080EB22Au), kEffectRight = TLA_ROM(0x080EB22Eu);
const uint32_t kEffectTop = TLA_ROM(0x080EB236u), kEffectBottom = TLA_ROM(0x080EB23Au);

// The ROM routine at 0x0801401C computes one four-halfword OBJ transform.
// At 0x0801403E it rejects allocation 32 and returns slot 31, even if that
// slot belongs to a different rotation (the bottom vine tips). So we reuse
// byte-identical completed transforms, which keeps margin pieces from using up
// the hardware slots.
const uint32_t kMatrixCapacity = TLA_ROM(0x0801403Eu);
const uint32_t kVineMatrixReturn = TLA_ROM(0x080DAC3Cu);
constexpr uint32_t kMatrixCount = 0x030011FCu, kMatrixData = 0x020054D0u;
struct MatrixPending {
    uint32_t return_pc = 0, depth = 0, index = 0;
} g_matrix_pending;
RuntimeCallReturnHook g_next_call_return = nullptr;

// Builder tests: body x (r6), body y (r4), shadow y (r4).
const uint32_t kBodyX1 = TLA_ROM(0x080222B2u), kBodyY1 = TLA_ROM(0x080222B6u), kShadowY1 = TLA_ROM(0x080221C8u);
const uint32_t kBodyX2 = TLA_ROM(0x080224ECu), kBodyY2 = TLA_ROM(0x080224F0u), kShadowY2 = TLA_ROM(0x08022402u);

// Affine builder tests (r3 = x + 0x20, y + 0x20) and its record store.
const uint32_t kAffineX = TLA_ROM(0x08022592u), kAffineY = TLA_ROM(0x0802259Cu);
const uint32_t kAffinePlaced = TLA_ROM(0x080226B4u);
// Its ground shadow (record r7+0x1C, present when bit 0 of [r7+0x1A] is set)
// is projected again at 0x080226FC and stored by 0x0802272C. The `bne` at
// 0x08022760 follows.
const uint32_t kAffineShadowPlaced = TLA_ROM(0x08022760u);
const uint32_t kNearClip = TLA_ROM(0x0801579Cu);
const uint32_t kFarClip = TLA_ROM(0x080157A2u);

// Draw order. Every object record goes into one of 256 depth lists (heads at
// 0x02003010, occupancy bits at 0x03001190). The OAM flush walks the lists
// from 255 down, so a deeper key is drawn in front. Two routines clamp the key:
//   - 0x080140D8 (characters; the builders give key = ground y + 0x3E) clamps
//     it to 0..239 (`bls` 0x080140DE after `cmp r1,#0xEF`).
//   - 0x08014128 clamps it to 0..255 (`ble` 0x0801412E).
// Below the console's screen every key is 239, so the objects there stack in
// the order they were filed. Example: Air's Rock's pillars in the bottom
// margin drew the upper pillar over the lower (measured: all six statues and
// pillars in list 239; the same room 151 rows lower had keys 31 and 47 and
// drew right).
// In the expanded view both routines instead spread the view's own key range,
// -top .. 239 + bottom, over the 256 lists, keeping their order (keys closer
// than about 1.6 can share a list).
const uint32_t kDepthClampCharacters = TLA_ROM(0x080140DEu);
const uint32_t kDepthClampAll = TLA_ROM(0x0801412Eu);

// How far past the view's edge characters are still drawn.
constexpr int kSlack = 32;

struct View { int left = 0, right = 0, top = 0, bottom = 0; };

gba::GbaBus* bus() { return gbarecomp::active_bus(); }

View view() {
    View v;
    if (const gba::GbaPpu* ppu = gbarecomp::active_ppu()) {
        v.left = static_cast<int>(ppu->view_extra_left());
        v.right = static_cast<int>(ppu->view_extra_right());
        v.top = static_cast<int>(ppu->view_extra_top());
        v.bottom = static_cast<int>(ppu->view_extra_bottom());
    }
    return v;
}

bool expanded(const View& v) { return v.left | v.right | v.top | v.bottom; }

// The field, not the title screen (map number 1) or a battle.
bool field_running(gba::GbaBus* b) {
    return b->read16(kMapNumber) > 1u && b->read32(kTlaBattleSlot) == 0u;
}

// A battle draws its objects with the same character builders (veneers
// 0x08020010 / 0x08020018). Eclipse's dragon is 32 such objects, one per 32x32
// cell of a 256x160 picture. A cell past x 239 is skipped at 0x080222B2 /
// 0x080224EC, and its record keeps the last x it was drawn at (239), so the
// wing ended at the console's right edge.
// In a battle only the sideways tests are widened. Its rows are a band, and an
// 8-bit Y past row 159 would read as the top.
bool battle_running(gba::GbaBus* b) {
    return b->read32(kTlaBattleSlot) != 0u;
}

// ---- Camera -------------------------------------------------------------

// The rule for room bounds lo..edge (16.16).
int32_t camera_value_in(bool x, int32_t value, const View& v, int32_t lo, int32_t edge) {
    const int32_t size = x ? 240 : 160;
    const int64_t spare = (static_cast<int64_t>(edge) - lo) - int64_t(size) * 65536;
    if (spare <= 0) return value;
    const int64_t before = int64_t(x ? v.left : v.top) * 65536;
    const int64_t after = int64_t(x ? v.right : v.bottom) * 65536;
    // Fit asymmetric margins exactly; when the room is smaller than the
    // visible view, center its available travel without leaving native bounds.
    const auto inset = gbarecomp::resolve_view_camera_insets(spare, before, after);
    const int32_t min = static_cast<int32_t>(int64_t(lo) + inset.before);
    const int32_t max = static_cast<int32_t>(int64_t(edge) - int64_t(size) * 65536 -
        inset.after);
    return std::min(std::max(value, min), max);
}

int32_t camera_value(gba::GbaBus* b, bool x, int32_t value, const View& v) {
    const uint32_t s = b->read32(kFieldStatePointer);
    if ((s >> 24) != 0x02u) return value;
    return camera_value_in(x, value, v,
        static_cast<int32_t>(b->read32(s + (x ? 0xECu : 0xF0u))),
        static_cast<int32_t>(b->read32(s + (x ? 0xF4u : 0xF8u))));
}

RuntimeMemWriteOverrideHook g_next_write = nullptr;
// The last y store the camera rule saw: what the game asked for and what was
// written (16.16). tla_camera_hold_y compares it with the live camera.
int32_t g_camera_y_requested = 0, g_camera_y_written = 0;
bool g_camera_y_seen = false;
// The map number when the current room was loaded (room clamp store).
uint16_t g_room_map = 0;

// Hold. A scene can widen the room's bounds around the old ones in the middle
// of a room. Then the expanded view keeps its current offset from the camera
// position the game asks for, instead of applying the margin rule to the new
// bounds.
// Example: the Tremor scene. The X bounds went from 32..608 to 0..1024. The
// rule's limit of 248 lifted, so the camera jumped 120 pixels to the game's
// 368 in a single frame, past what the game redraws of its maps, and then
// shook around 368..373. In such cases the offset is held.
// Bounds that move or shrink in the same map (other parts of the room), and
// any new map, use the rule again, so the view holds steady, shake included.
//
// The hold releases gradually as the game's camera travels. Each pixel that
// the request moves past the farthest point it has reached since the hold
// began removes one pixel from the offset. Walking therefore eases the view
// back to the game's camera, while a shake (inside the range already
// travelled) does not.
// Example: the Jupiter Lighthouse (map 257) begins a hold in ordinary play.
// Its bounds 16..800 never change back, so without the easing Felix would stay
// 120 px off centre. With it, the view catches up while he walks, with no
// jump.
//
// Kept bounds. Sometimes the bounds shrink to a range inside the old ones
// while the game's own camera does not jump. Then the expanded view keeps
// using the old bounds (`kept`).
// Example: stepping off Lemuria's dock stairs (map 201) narrows y from
// 352..928 to 750..928. Applying the rule there would move the camera 71 rows
// in one frame and black out the scenery above 750, so the camera stays still
// instead.
// Bounds changes in other parts of that room do not narrow inside the old
// bounds. One does, but as a new room behind a fade (see below).
// The kept bounds end in any of three cases:
//   - the game's own camera jumps past its new clamp by more than it moves in
//     a frame (16 px, r5 at 0x0802AE7E);
//   - the bounds grow past the kept ones;
//   - the bounds return to the kept ones.
struct CameraHold {
    bool valid = false, holding = false;
    uint16_t map = 0;
    int32_t lo = 0, edge = 0;            // bounds at the last store
    int32_t held_lo = 0, held_edge = 0;  // bounds when the hold began
    bool widened = false;                // held_* valid, hold over or not
    int32_t travel_lo = 0, travel_hi = 0;  // requests seen since then
    int32_t offset = 0;                  // written - requested
    bool kept = false;
    int32_t kept_lo = 0, kept_edge = 0;  // the wider bounds still in force
    bool have_requested = false;
    int32_t requested = 0;               // the game's last request

    // New bounds that end the hold: they do not surround the held ones,
    // or they equal the held ones.
    bool hold_ends(int32_t new_lo, int32_t new_edge) const {
        return new_lo > held_lo || new_edge < held_edge ||
               (new_lo == held_lo && new_edge == held_edge);
    }
    // New bounds that end the kept ones: grown past them, or them again.
    bool kept_ends(int32_t new_lo, int32_t new_edge) const {
        return new_lo < kept_lo || new_edge > kept_edge ||
               (new_lo == kept_lo && new_edge == kept_edge);
    }
};
CameraHold g_hold[2];  // x, y

int camera_y_limit(uint32_t original, uint32_t* out_decision) {
    gba::GbaBus* b = bus();
    const CameraHold& h = g_hold[1];
    if (!b || !expanded(view()) || !field_running(b) || g_room_map <= 1u ||
        !h.valid || !(h.holding || h.kept) || b->read16(kMapNumber) != h.map)
        return 0;
    const uint32_t s = b->read32(kFieldStatePointer);
    if ((s >> 24) != 0x02u) return 0;
    const int32_t lo = static_cast<int32_t>(b->read32(s + 0xF0u));
    const int32_t edge = static_cast<int32_t>(b->read32(s + 0xF8u));
    if (h.kept ? h.kept_ends(lo, edge) : h.hold_ends(lo, edge))
        return 0;  // the store will release the hold
    // The game's limiter reads the previous *written* camera into r2, then
    // compares r2-r7 with r5 (16 pixels). Undo our held offset for that read,
    // so the store applies it once, rather than feeding it back every frame.
    // Keep the game's own limiter, including its two branch paths.
    g_cpu.R[2] -= static_cast<uint32_t>(h.offset);
    g_cpu.R[3] = g_cpu.R[2] - g_cpu.R[7];
    *out_decision = static_cast<int32_t>(g_cpu.R[3]) <=
                    static_cast<int32_t>(g_cpu.R[5]);
    return *out_decision != original;
}

int32_t held_camera(gba::GbaBus* b, bool x, int32_t requested, int32_t ruled,
                    const View& v) {
    const uint32_t s = b->read32(kFieldStatePointer);
    CameraHold& h = g_hold[x ? 0 : 1];
    if ((s >> 24) != 0x02u) { h.valid = false; return ruled; }
    const int32_t lo = static_cast<int32_t>(b->read32(s + (x ? 0xECu : 0xF0u)));
    const int32_t edge = static_cast<int32_t>(b->read32(s + (x ? 0xF4u : 0xF8u)));
    const uint16_t map = b->read16(kMapNumber);
    if (!h.valid || map != h.map) {
        h = CameraHold{true, false, map, lo, edge};
    } else {
        const int32_t size = (x ? 240 : 160) << 16;
        constexpr int32_t kGameStep = 16 << 16;
        // Where the game's last request lands inside the new bounds: its own
        // clamp moving it is not a jump.
        const int32_t settled = std::min(std::max(h.requested, lo),
                                         std::max(lo, edge - size));
        const bool jumped = !h.have_requested ||
            std::abs(int64_t(requested) - settled) > kGameStep;
        // Back to the kept bounds: the rule there is where the kept camera
        // already is, so neither hold starts.
        const bool returned = h.kept && lo == h.kept_lo && edge == h.kept_edge;
        if (h.kept && (h.kept_ends(lo, edge) || jumped))
            h.kept = false;
        // The held bounds again: the room is back as it was before the hold,
        // so the rule for it applies, not the wider bounds kept (map 287:
        // casting Grind set 32..416 to 0..1024 and
        // back, and the kept 0..1024 left the camera on Felix, off the room).
        // The same applies once the hold has let go: a hold with no offset
        // ends on its first store. Example: map 292, Tremor on nothing
        // sets y 48..496, then 0..1024, then 48..496 again. Keeping 0..1024
        // there would leave the view outside the room.
        bool restored = false;
        if (h.widened && h.hold_ends(lo, edge)) {
            restored = lo == h.held_lo && edge == h.held_edge;
            h.widened = false;
            h.holding = false;
        }
        const bool changed = lo != h.lo || edge != h.edge;
        // Only in plain view: one measured case sets a new room's bounds inside the
        // old 0..512 with the field layers off (DISPCNT 0x0140, faded out);
        // another has them on (0x1F40).
        const bool field_shown = (b->read16(0x04000000u) & 0x0C00u) == 0x0C00u;
        if (!h.kept && !h.holding && !returned && !restored && !jumped && changed &&
            field_shown &&
            lo >= h.lo && edge <= h.edge) {
            h.kept = true;
            h.kept_lo = h.lo;
            h.kept_edge = h.edge;
        }
        if (!h.holding && !h.kept && !returned && changed &&
            lo <= h.lo && edge >= h.edge) {
            h.holding = true;
            if (!h.widened) {
                h.widened = true;
                h.held_lo = h.lo;
                h.held_edge = h.edge;
            }
            h.travel_lo = h.travel_hi = requested;
        }
        h.lo = lo;
        h.edge = edge;
    }
    h.have_requested = true;
    h.requested = requested;
    if (h.kept) {
        const int32_t kept = camera_value_in(x, requested, v, h.kept_lo, h.kept_edge);
        h.offset = kept - requested;
        return kept;
    }
    if (h.holding) {
        int64_t travelled = 0;
        if (requested > h.travel_hi) {
            travelled = int64_t(requested) - h.travel_hi;
            h.travel_hi = requested;
        } else if (requested < h.travel_lo) {
            travelled = int64_t(h.travel_lo) - requested;
            h.travel_lo = requested;
        }
        const int64_t left = std::max<int64_t>(0, std::abs(int64_t(h.offset)) - travelled);
        h.offset = static_cast<int32_t>(h.offset < 0 ? -left : left);
        if (h.offset == 0) h.holding = false;
    }
    if (!h.holding) {
        h.offset = ruled - requested;
        return ruled;
    }
    // Preserve the cutscene offset within the expanded view's existing room
    // limits. Native-only limits let a hold with zero offset bypass the
    // margin rule entirely (measured: right edge 1075 beyond room edge 1024).
    return camera_value(b, x, requested + h.offset, v);
}

int camera_store(uint32_t pc, uint32_t addr, uint32_t requested, uint32_t width,
                 uint32_t* out_value) {
    const bool x = pc == kFollowStoreX || pc == kClampStoreX;
    const bool y = pc == kFollowStoreY || pc == kClampStoreY;
    if ((x || y) && width == 4u && out_value) {
        gba::GbaBus* b = bus();
        if (b && pc == kClampStoreX) g_room_map = b->read16(kMapNumber);
        const View v = view();
        int32_t written = static_cast<int32_t>(requested);
        if (b && expanded(v) && field_running(b) && g_room_map > 1u)
            written = held_camera(b, x, static_cast<int32_t>(requested),
                camera_value(b, x, static_cast<int32_t>(requested), v), v);
        if (y) {
            g_camera_y_requested = static_cast<int32_t>(requested);
            g_camera_y_written = written;
            g_camera_y_seen = true;
        }
        *out_value = static_cast<uint32_t>(written);
        return *out_value != requested ? 1 : 0;
    }
    return g_next_write ? g_next_write(pc, addr, requested, width, out_value) : 0;
}


// ---- Characters ---------------------------------------------------------

int (*g_next_literal)(uint32_t, uint32_t, uint32_t*) = nullptr;

int precull_literal(uint32_t pc, uint32_t original, uint32_t* out_value) {
    if (pc == kRopeOffsetX || pc == kCoilOffsetX || pc == kVineOffsetX) pc = kPreCullOffsetX;
    else if (pc == kRopeRangeX || pc == kCoilRangeX || pc == kVineRangeX) pc = kPreCullRangeX;
    else if (pc == kRopeMinY || pc == kCoilMinY || pc == kVineMinY) pc = kPreCullMinY;
    else if (pc == kRopeMaxY || pc == kCoilMaxY || pc == kVineMaxY) pc = kPreCullMaxY;
    const bool ours = (pc == kPreCullOffsetX && original == 0x001FFFFFu) ||
                      (pc == kPreCullRangeX && original == 0x012FFFFEu) ||
                      (pc == kPreCullMinY && original == 0xFFE00000u) ||
                      (pc == kPreCullMaxY && original == 0x00DFFFFFu);
    if (!ours) return g_next_literal ? g_next_literal(pc, original, out_value) : 0;
    const View v = view();
    gba::GbaBus* b = bus();
    if (!expanded(v) || !b) return 0;
    if (!field_running(b) &&
        !(battle_running(b) && (pc == kPreCullOffsetX || pc == kPreCullRangeX)))
        return 0;
    const uint32_t left = static_cast<uint32_t>(32 + v.left + kSlack);
    const uint32_t right = static_cast<uint32_t>(272 + v.right + kSlack);
    const uint32_t offset = (left << 16) - 1u;
    if (pc == kPreCullOffsetX) *out_value = offset;
    else if (pc == kPreCullRangeX) *out_value = offset + (right << 16) - 1u;
    else if (pc == kPreCullMinY) {
        *out_value = static_cast<uint32_t>(-(32 + v.top + kSlack)) << 16;
    } else {
        *out_value = (static_cast<uint32_t>(224 + v.bottom + kSlack) << 16) - 1u;
    }
    return 1;
}

// Where each object record was last placed (engine field/obj_placements.h).
using Placement = gbarecomp::ObjPlacements::Placement;
gbarecomp::ObjPlacements g_placements;

void sync_placement_scene(gba::GbaBus* b) {
    g_placements.sync(runtime_current_frame(), b->read32(kFieldStatePointer),
                      b->read32(kTlaBattleSlot), b->read16(kMapNumber));
}

void note_placed(uint32_t record, int x, int y, int placed_attr0 = -1,
                 bool uses_tile_grant = false) {
    gba::GbaBus* b = bus();
    if (!b) return;
    sync_placement_scene(b);
    // The record's full tile, read while its sprite-memory grant is current.
    const uint16_t attr2 = b->read16(record + 8u);
    const int tile = uses_tile_grant ? tla_sprite_memory_tile(record, attr2) : -1;
    g_placements.note(*b, runtime_current_frame(), record, x, y,
                      tile >= 0 ? tile : attr2 & 0x3FF, placed_attr0,
                      uses_tile_grant);
}

// A game window is open this frame (set by tla_widescreen_frame).
bool g_window_open = false;

// The menus build their own sprites (priority 0) with the field's character
// builder, which sees them 256 rows up. For example, the Psynergy menu's icons
// at raw Y 50..98 were recorded at -206..-158 and vanished (the console shows
// them at the raw rows).
// With a window open, those sprites take the console's own reading, given
// here. The scene's fallback would keep a sprite near last frame's place. The
// icons park at raw Y 168 (-88) before sliding in at 50..98, so the fallback
// chose -206..-158 again (seen over several frames).
bool menu_sprite(uint16_t attr2) {
    return g_window_open && ((attr2 >> 10) & 3u) == 0u;
}

int (*g_next_branch)(uint32_t, uint32_t, uint32_t*) = nullptr;

void matrix_return(uint32_t pc, uint32_t depth) {
    if (g_next_call_return) g_next_call_return(pc, depth);
    if (!g_matrix_pending.return_pc ||
        (pc & ~1u) != g_matrix_pending.return_pc ||
        depth + 1u != g_matrix_pending.depth)
        return;
    const auto pending = g_matrix_pending;
    g_matrix_pending = {};
    gba::GbaBus* b = bus();
    if (!b || !expanded(view()) || !field_running(b) ||
        g_cpu.R[0] != pending.index || pending.index >= 32u ||
        b->read8(kMatrixCount) != pending.index + 1u)
        return;
    const uint32_t at = kMatrixData + pending.index * 8u;
    const uint32_t first = b->read32(at), second = b->read32(at + 4u);
    for (uint32_t i = 0; i < pending.index; ++i) {
        const uint32_t previous = kMatrixData + i * 8u;
        if (b->read32(previous) != first || b->read32(previous + 4u) != second)
            continue;
        // The caller has not filed its OBJ yet. Return the identical earlier
        // transform and release only this last, still-unreferenced slot.
        g_cpu.R[0] = i;
        b->write8(kMatrixCount, static_cast<uint8_t>(pending.index));
        return;
    }
}

// The world-map descriptor loader at 0x0200B6A8 unloads the cave when its
// focus-relative X crosses -240 world units, although its projected sprite is
// still in the left margin. Its two camera modes use X +/-160 or +/-240 and
// Z -300..200 or -450..300.
// We grow each existing world-space span in proportion to the added screen
// pixels. The projected builder still decides which sprites are visible.
// Harvested copies configure these four branches at their packed origins; the
// code generator restores the image base before calling the hook.
int world_range_branch(uint32_t pc, uint32_t original, uint32_t* out) {
    if (pc < 0x02000000u || pc >= 0x02040000u) return -1;
    const uint32_t live_pc = g_runtime_image_base + (pc - 0x02000000u);
    uint32_t signature = 0;
    int coordinate = 0, bound = 0, margin = 0;
    const View v = view();
    switch (live_pc) {
    case 0x0200B768u:
        signature = 0xDC00428Du; coordinate = 5; bound = 1; margin = -v.left;
        break;
    case 0x0200B770u:
        signature = 0xDB004295u; coordinate = 5; bound = 2; margin = v.right;
        break;
    case 0x0200B778u:
        signature = 0xDC00429Fu; coordinate = 7; bound = 3; margin = -v.top;
        break;
    case 0x0200B780u:
        signature = 0xDB004287u; coordinate = 7; bound = 0; margin = v.bottom;
        break;
    default: return -1;
    }
    gba::GbaBus* b = bus();
    if (!b || !expanded(v) || !field_running(b) ||
        !tla_world_map(b->read16(kMapNumber)) ||
        b->read32(live_pc - 2u) != signature ||
        b->read32(0x0200B8C8u) != 0xFF600000u ||
        b->read32(0x0200B8CCu) != 0xFED40000u) return 0;
    const uint32_t sp = g_cpu.R[13];
    const bool x = coordinate == 5;
    const int64_t span = x
        ? int64_t(static_cast<int32_t>(b->read32(sp + 8u))) -
            static_cast<int32_t>(b->read32(sp + 12u))
        : int64_t(static_cast<int32_t>(b->read32(sp))) -
            static_cast<int32_t>(b->read32(sp + 4u));
    if (span <= 0) return 0;
    const int64_t edge = int64_t(static_cast<int32_t>(g_cpu.R[bound])) +
                         span * margin / (x ? 240 : 160);
    const int64_t at = static_cast<int32_t>(g_cpu.R[coordinate]);
    const bool minimum = live_pc == 0x0200B768u || live_pc == 0x0200B778u;
    *out = (minimum ? at > edge : at < edge) ? 1u : 0u;
    return *out != original;
}

// The affine builder: `bls` taken keeps the object; the record's placement.
int affine_branch(uint32_t pc, uint32_t original, uint32_t* out_decision) {
    const View v = view();
    gba::GbaBus* b = bus();
    if (!b || !field_running(b)) return 0;
    // Back at the console's size, as in builder_branch: a second-page grant
    // stays until the game grants again, so placements are still recorded
    // for the tile lookup. The culls below stay the console's own.
    // Example: after the view size was changed in the Quality of Life menu on
    // the world map, the hero (owner 0, page 0x8000) drew console tile 0, the
    // Pause menu's help letters.
    const bool wide = expanded(v);
    if (!wide && !b->obj_extra()) return 0;
    if (pc == kAffinePlaced) {
        const uint32_t sl = g_cpu.R[10];
        const int x = static_cast<int32_t>(b->read32(sl)) -
                      static_cast<int32_t>(g_cpu.R[9]) +
                      static_cast<int32_t>(g_cpu.R[0]);
        const int y = static_cast<int32_t>(b->read32(sl + 4u)) -
                      static_cast<int32_t>(g_cpu.R[11]) +
                      static_cast<int32_t>(b->read32(g_cpu.R[13]));
        // This builder uses the same tile-owner records as character bodies.
        // World-map landmarks occupy the second sprite page.
        note_placed(g_cpu.R[7], x, y, -1, true);
        return 0;
    }
    if (pc == kAffineShadowPlaced) {
        // The shadow's ground point is at [sl] (x) / [sl+4] (y), with size r4
        // (8, or 16 for the double-size kind). Its attr1 x = [sl] - r4 and
        // attr0 y = [sl+4] - r4/2 + 2 (0x0802270A..0x0802272C). Its record r0
        // is r7+0x1C.
        // Unrecorded, it fell back to the console's 8-bit Y. In the Venus
        // quake the party is placed ~110 rows below the console's screen
        // (bodies recorded at y 268, raw 12), so the bodies left the view and
        // their shadows stayed on the river at the wrapped rows 30/53.
        const uint32_t sl = g_cpu.R[10];
        const int size = static_cast<int32_t>(g_cpu.R[4]);
        const int x = static_cast<int32_t>(b->read32(sl)) - size;
        const int y = static_cast<int32_t>(b->read32(sl + 4u)) - size / 2 + 2;
        note_placed(g_cpu.R[0], x, y);
        return 0;
    }
    if (!wide) return 0;
    const int at = static_cast<int32_t>(g_cpu.R[3]) - 0x20;
    const bool keep = pc == kAffineX
        ? at >= -(32 + v.left + kSlack) && at <= 272 + v.right + kSlack
        : at >= -(32 + v.top + kSlack) && at <= 208 + v.bottom + kSlack;
    *out_decision = keep ? 1u : 0u;
    return *out_decision != original ? 1 : 0;
}

// The depth key's clamp (see kDepthClampCharacters): r1 becomes the key's
// list in the expanded range and the clamp is skipped.
int depth_branch(uint32_t original, uint32_t* out_decision) {
    const View v = view();
    gba::GbaBus* b = bus();
    if (!expanded(v) || !b || !field_running(b)) return 0;
    const int64_t low = -v.top, span = 240 + v.top + v.bottom;
    const int64_t key = static_cast<int32_t>(g_cpu.R[1]);
    g_cpu.R[1] = static_cast<uint32_t>(
        std::clamp<int64_t>((key - low) * 256 / span, 0, 255));
    *out_decision = 1u;  // taken: past the clamp
    return *out_decision != original;
}

// Apojii's Rainbow Water emitter masks X/Y before queueing its
// sprite. At the existing depth hook its descriptor is still record-0x14
// and r8/r9 retain the emitter's quantized camera. Keep the full placement,
// including real negative rows, rather than guessing from its wrapped byte.
void note_rainbow_placement() {
    if (g_cpu.R[14] != 0x02009759u) return;
    gba::GbaBus* b = bus();
    if (!b || !expanded(view()) || !field_running(b) ||
        b->read16(kMapNumber) != 154u ||
        b->read32(0x020096F0u) != 0x14232000u ||
        b->read32(0x02009700u) != 0x3C080040u ||
        b->read32(0x02009718u) != 0x33FF005Bu ||
        b->read32(0x02009744u) != 0x19834658u ||
        b->read32(0x02009C40u) != TLA_ROM(0x080001E9u))
        return;
    const uint32_t record = g_cpu.R[0];
    if (record < 0x02000014u || record > 0x0203FFF4u) return;
    const uint32_t descriptor = record - 0x14u;
    const int x = (static_cast<int32_t>(b->read32(descriptor) - g_cpu.R[9]) >> 16) - 8;
    const int y = (static_cast<int32_t>(b->read32(descriptor + 8u) - g_cpu.R[8] -
                                        b->read32(descriptor + 4u)) >> 16) - 8;
    // Refuse a stale/reused record, even with a matching caller image.
    if ((b->read16(record + 4u) & 0xFFu) != (static_cast<unsigned>(y) & 0xFFu) ||
        (b->read16(record + 6u) & 0x1FFu) != (static_cast<unsigned>(x) & 0x1FFu))
        return;
    note_placed(record, x, y);
}

bool jump_pad_image(gba::GbaBus* b) {
    return b && field_running(b) &&
        b->read32(0x0200B1CCu) == 0x401E33FFu &&
        b->read32(0x0200B1F0u) == 0x30181C28u &&
        b->read32(0x0200B1FAu) == 0x1A7C4641u &&
        b->read32(0x0200B21Cu) == 0x3024401Cu &&
        b->read32(0x0200B244u) == 0x990262ECu &&
        b->read32(0x0200B26Cu) == 0xFFFF0000u &&
        b->read32(0x0200BC98u) == TLA_ROM(0x080001E9u);
}

// Different rooms carry the same pad and sparkle emitters
// and sparkle emitters. Identify the drawing code, not the room number.
bool sparkle_image(gba::GbaBus* b) {
    return jump_pad_image(b) &&
        b->read32(0x0200B56Au) == 0x46901B57u &&
        b->read32(0x0200B5B4u) == 0x2380D821u &&
        b->read32(0x0200B5C4u) == 0x2300401Fu &&
        b->read32(0x0200B5F4u) == 0xF0004641u;
}

struct SparkleMarginRandom {
    uint32_t record = 0, seed = 0;
};
SparkleMarginRandom g_sparkle_margin_random;
// ROM 0x08014878..0x08014898: the sparkle's third random call chooses
// its artwork. An extra margin sprite must not advance the game's RNG.
constexpr uint32_t kSparkleRandomState = 0x030011BCu;

// The pad emitter still rejects X outside -15..255,
// and each section's Y outside -47..191. Extend those measured intervals
// by the actual view margins, preserving the original unsigned tests.
int jump_pad_range_branch(uint32_t pc, uint32_t original, uint32_t* out) {
    if (pc < 0x02000000u || pc >= 0x02040000u) return -1;
    const uint32_t live_pc = g_runtime_image_base + (pc - 0x02000000u);
    uint32_t signature = 0;
    switch (live_pc) {
    case 0x0200B1BEu: signature = 0xD845429Au; break;
    case 0x0200B1C6u: signature = 0xD8182BEEu; break;
    case 0x0200B208u: signature = 0xD8202BEEu; break;
    case 0x0200B5ACu: signature = 0xD82542A6u; break;
    case 0x0200B5B4u: signature = 0xD8212BEEu; break;
    default: return -1;
    }
    gba::GbaBus* b = bus();
    const View v = view();
    if (!expanded(v) || !jump_pad_image(b) ||
        b->read32(live_pc - 2u) != signature) return 0;
    const bool sparkle = live_pc == 0x0200B5ACu || live_pc == 0x0200B5B4u;
    if (sparkle && !sparkle_image(b)) return 0;
    if (live_pc == 0x0200B5ACu) g_sparkle_margin_random = {};
    if (live_pc == 0x0200B1BEu || live_pc == 0x0200B5ACu) {
        *out = g_cpu.R[sparkle ? 6 : 2] + static_cast<uint32_t>(v.left) >
               g_cpu.R[sparkle ? 4 : 3] + static_cast<uint32_t>(v.left + v.right);
    } else {
        *out = g_cpu.R[3] + static_cast<uint32_t>(v.top) >
               238u + static_cast<uint32_t>(v.top + v.bottom);
    }
    if (sparkle && original && !*out)
        g_sparkle_margin_random = {g_cpu.R[9] + 0x10u,
                                   b->read32(kSparkleRandomState)};
    return *out != original;
}

// The sparkle queue retains full X in sl, but has already masked Y.
// Its original instructions add random*10 >> 16, then subtract 10.
// Recover that measured 0..9 jitter relative to the descriptor's full Y;
// this distinguishes bottom rows from their identical wrapped top bytes.
void note_sparkle_placement() {
    if (g_cpu.R[14] != 0x0200B5FBu) return;
    gba::GbaBus* b = bus();
    if (!expanded(view()) || !sparkle_image(b)) return;
    const uint32_t record = g_cpu.R[0];
    if (record < 0x02000010u || record > 0x0203FFF4u) return;
    const uint32_t descriptor = record - 0x10u;
    if (descriptor != g_cpu.R[9]) return;
    if (g_sparkle_margin_random.record == record) {
        b->write32(kSparkleRandomState, g_sparkle_margin_random.seed);
        g_sparkle_margin_random = {};
    }
    const uint32_t field = b->read32(kFieldStatePointer);
    if (field < 0x02000000u || field > 0x0203FF18u) return;
    const uint32_t camera_y = b->read32(field + 0xE8u) & 0xFFFF0000u;
    const int base_y = (static_cast<int32_t>(b->read32(descriptor + 8u) -
        camera_y - b->read32(descriptor + 4u)) >> 16) - 10;
    const uint32_t jitter = (b->read16(record + 4u) -
                             static_cast<uint32_t>(base_y)) & 0xFFu;
    const int x = static_cast<int32_t>(g_cpu.R[10]);
    if (jitter >= 10u || (b->read16(record + 6u) & 0x1FFu) !=
                         (static_cast<unsigned>(x) & 0x1FFu)) return;
    note_placed(record, x, base_y + static_cast<int>(jitter));
}

// Map 164's jumping pads queue the cap and stem separately,
// after masking their coordinates. r7/r8 still retain the full projection.
void note_jump_pad_placement() {
    const uint32_t caller = g_cpu.R[14];
    if (caller != 0x0200B1FBu && caller != 0x0200B24Du) return;
    gba::GbaBus* b = bus();
    if (!expanded(view()) || !jump_pad_image(b)) return;
    const bool cap = caller == 0x0200B1FBu;
    const uint32_t record = g_cpu.R[0], offset = cap ? 0x18u : 0x24u;
    if (record < 0x02000000u + offset || record > 0x0203FFF0u) return;
    // The queue's prologue has already replaced r5 with this record.
    const uint32_t descriptor = record - offset;
    const uint32_t field = b->read32(kFieldStatePointer);
    if (field < 0x02000000u || field > 0x0203FF18u) return;
    const uint32_t linked = b->read32(descriptor + 0x14u);
    if (linked && (linked < 0x02000000u || linked > 0x0203FFF4u)) return;
    const uint32_t camera_x = b->read32(field + 0xE4u) & 0xFFFF0000u;
    const int x = (static_cast<int32_t>(b->read32(linked ? linked : descriptor) -
                                        camera_x) >> 16) - 8;
    const int y = (static_cast<int32_t>(g_cpu.R[7] - g_cpu.R[8]) >> 16) +
                  (cap ? -8 : 8);
    if ((b->read16(record + 4u) & 0xFFu) != (static_cast<unsigned>(y) & 0xFFu) ||
        (b->read16(record + 6u) & 0x1FFu) != (static_cast<unsigned>(x) & 0x1FFu))
        return;
    // Use the normal position provider: caps are also wrapped
    // above the view after they move back inside the original screen.
    note_placed(record, x, y);
}

// Map 255 (Jupiter Lighthouse). The room's own Thumb routine (at 0x0200925C
// there) draws a top piece over each pillar in its list (0x0200ABDC, count at
// 0x0200ABDA). The piece is 16x16, or 32x64 while its mode word (0x0200ACDC)
// is nonzero. The routine skips a piece in these cases (the console's
// screen; the values in parentheses are for the 32x64 piece):
//   - x + 7 (+ 0x17) is above 334 (350) unsigned;
//   - its row is <= -16 (-64);
//   - its row is > 239 (175).
// A pillar at the top edge (base row 0, top row -16) kept its base and lost
// its top. We extend those tests by the view's margins and record the
// placement, since a wrapped row cannot tell -16 from 240.
// Map 264 loads the same code at 0x02009A78. Only its two BLs and its pool's
// data addresses differ. So the code is found from the branch, by its own
// words relative to its start, not by room or address.
struct PillarTopSite {
    uint32_t offset;    // from the routine's start
    uint16_t opcode;
    bool x_test, low, tall;
};
constexpr PillarTopSite kPillarTopSites[] = {
    {0xB6u, 0xD85Eu, true, false, false},   // x + 7 against 334
    {0xBEu, 0xDD5Au, false, true, false},   // row <= -16
    {0xC2u, 0xDC58u, false, false, false},  // row > 239
    {0xF4u, 0xD83Fu, true, false, true},    // x + 0x17 against 350
    {0xFCu, 0xDD3Bu, false, true, true},    // row <= -64
    {0x100u, 0xDC39u, false, false, true},  // row > 175
};

bool pillar_top_image(gba::GbaBus* b, uint32_t start) {
    return b->read32(start) == 0x465FB5E0u &&
        b->read32(start + 0xB4u) == 0xD85E428Bu &&
        b->read32(start + 0xBCu) == 0xDD5A4294u &&
        b->read32(start + 0xC0u) == 0xDC582CEFu &&
        b->read32(start + 0xF2u) == 0xD83F428Bu &&
        b->read32(start + 0xFAu) == 0xDD3B4294u &&
        b->read32(start + 0xFEu) == 0xDC392CAFu &&
        b->read32(start + 0x194u) == 0xFFFF0000u &&
        b->read32(start + 0x19Cu) == 0x020036E0u &&
        b->read32(start + 0x1B0u) == 0x40002000u &&
        b->read32(start + 0x1B4u) == 0xC000A000u;
}

int pillar_top_branch(uint32_t pc, uint32_t original, uint32_t* out) {
    if (pc < 0x02000000u || pc >= 0x02040000u) return -1;
    const uint32_t live_pc = g_runtime_image_base + (pc - 0x02000000u);
    gba::GbaBus* b = bus();
    if (!b || live_pc < 0x02000100u || live_pc >= 0x0203FE00u) return -1;
    const PillarTopSite* site = nullptr;
    const uint16_t opcode = b->read16(live_pc);
    for (const PillarTopSite& s : kPillarTopSites)
        if (s.opcode == opcode && pillar_top_image(b, live_pc - s.offset)) {
            site = &s;
            break;
        }
    if (!site) return -1;
    const bool x_test = site->x_test, low = site->low, tall = site->tall;
    const View v = view();
    if (!expanded(v) || !field_running(b)) return 0;
    const int row = static_cast<int32_t>(g_cpu.R[4]);
    if (x_test) {
        *out = g_cpu.R[3] + static_cast<uint32_t>(v.left) >
               (tall ? 350u : 334u) + static_cast<uint32_t>(v.left + v.right);
    } else if (low) {
        *out = row <= -(tall ? 64 : 16) - v.top;
    } else {
        *out = row > (tall ? 175 : 239) + v.bottom;
        // Kept: r0 is the piece's x (r1 - 8), r6 its record; the routine
        // writes 0x2000 | row (0xA000 | row when tall) next.
        if (!*out)
            note_placed(g_cpu.R[6], static_cast<int32_t>(g_cpu.R[0]), row,
                        (tall ? 0xA000 : 0x2000) | (row & 0xFF));
    }
    return *out != original;
}

// Map 292 (Mars Lighthouse). The room's own Thumb routine (at 0x0200A42C
// there) times up to four emitters, such as the dragon head sliding along the
// top bar. It fires an emitter's action every 8 frames, but only while the
// emitter is near the console's screen: x + 7 not above 334 unsigned, and row
// above -48 and not above 239.
// Extra Wide holds the camera 80 rows lower in that room, so the head sat
// beyond -48 and never spat fire. We extend those tests by the view's margins.
// The same code also loads at 0x0200A0EC. Its test section (+0xB0..+0xE6) is
// byte-identical there (the code is compiled at run time), so it is found from
// the branch by those words, not by room or address.
struct EmitterSite {
    uint32_t offset;    // from the routine's start
    uint16_t opcode;
};
constexpr EmitterSite kEmitterSites[] = {
    {0xD8u, 0xD840u},   // x + 7 against 334
    {0xE0u, 0xDD3Cu},   // row <= -48
    {0xE4u, 0xDC3Au},   // row > 239
};

bool emitter_image(gba::GbaBus* b, uint32_t start) {
    return b->read32(start + 0xB0u) == 0x464968AAu &&
        b->read32(start + 0xCCu) == 0xD10A2C00u &&
        b->read32(start + 0xD0u) == 0x22A71DD3u &&
        b->read32(start + 0xD4u) == 0x42930052u &&
        b->read32(start + 0xD8u) == 0x2330D840u &&
        b->read32(start + 0xDCu) == 0x4299425Bu &&
        b->read32(start + 0xE0u) == 0x29EFDD3Cu &&
        b->read16(start + 0xE4u) == 0xDC3Au;
}

int emitter_range_branch(uint32_t pc, uint32_t original, uint32_t* out) {
    if (pc < 0x02000000u || pc >= 0x02040000u) return -1;
    const uint32_t live_pc = g_runtime_image_base + (pc - 0x02000000u);
    gba::GbaBus* b = bus();
    if (!b || live_pc < 0x02000100u || live_pc >= 0x0203FE00u) return -1;
    const EmitterSite* site = nullptr;
    const uint16_t opcode = b->read16(live_pc);
    for (const EmitterSite& s : kEmitterSites)
        if (s.opcode == opcode && emitter_image(b, live_pc - s.offset)) {
            site = &s;
            break;
        }
    if (!site) return -1;
    const View v = view();
    if (!expanded(v) || !field_running(b)) return 0;
    const int row = static_cast<int32_t>(g_cpu.R[1]);
    if (site->offset == 0xD8u)
        *out = g_cpu.R[3] + static_cast<uint32_t>(v.left) >
               334u + static_cast<uint32_t>(v.left + v.right);
    else if (site->offset == 0xE0u)
        *out = row <= -48 - v.top;
    else
        *out = row > 239 + v.bottom;
    return *out != original;
}

// Field effect sprites (kEffectLeft..kEffectBottom): taken drops the sprite.
// The view's margins widen each test; a sprite kept past the last one is
// placed, so its real position is recorded.
int effect_branch(uint32_t pc, uint32_t original, uint32_t* out_decision) {
    const View v = view();
    gba::GbaBus* b = bus();
    if (!expanded(v) || !b || !field_running(b)) return 0;
    const int r3 = static_cast<int32_t>(g_cpu.R[3]);
    const int left = static_cast<int32_t>(g_cpu.R[5]);
    const int top = static_cast<int32_t>(g_cpu.R[6]);
    bool drop = false;
    if (pc == kEffectLeft) drop = r3 < -(v.left + kSlack);
    else if (pc == kEffectRight) drop = left > 239 + v.right + kSlack;
    else if (pc == kEffectTop) drop = r3 <= -(v.top + kSlack);
    else drop = top > 159 + v.bottom + kSlack;
    if (pc == kEffectBottom && !drop) note_placed(g_cpu.R[7], left, top);
    *out_decision = drop ? 1u : 0u;
    return *out_decision != original ? 1 : 0;
}

int builder_branch(uint32_t pc, uint32_t original, uint32_t* out_decision) {
    if (pc == kEffectLeft || pc == kEffectRight || pc == kEffectTop ||
        pc == kEffectBottom)
        return effect_branch(pc, original, out_decision);
    if (pc == kMatrixCapacity) {
        g_matrix_pending = {};
        gba::GbaBus* b = bus();
        if (original == 0u && b && expanded(view()) && field_running(b) &&
            (b->read32(g_cpu.R[13] + 24u) & ~1u) == kVineMatrixReturn) {
            // Seven saved words; LR is the last (ROM 0x0801401C..24).
            g_matrix_pending = {b->read32(g_cpu.R[13] + 24u) & ~1u,
                                runtime_call_stack_depth(), g_cpu.R[2]};
        }
        return 0;
    }
    if (pc == kCameraYLimit) return camera_y_limit(original, out_decision);
    if (const int result = jump_pad_range_branch(pc, original, out_decision);
        result >= 0) return result;
    if (const int result = world_range_branch(pc, original, out_decision);
        result >= 0) return result;
    if (const int result = pillar_top_branch(pc, original, out_decision);
        result >= 0) return result;
    if (const int result = emitter_range_branch(pc, original, out_decision);
        result >= 0) return result;
    if (const int result = tla_sprite_memory_branch(pc, original, out_decision);
        result >= 0) return result;
    if (pc == kDepthClampCharacters) {
        note_rainbow_placement();
        note_jump_pad_placement();
        note_sparkle_placement();
    }
    if (pc == kDepthClampCharacters || pc == kDepthClampAll)
        return depth_branch(original, out_decision);
    if (pc == kAffineX || pc == kAffineY || pc == kAffinePlaced ||
        pc == kAffineShadowPlaced)
        return affine_branch(pc, original, out_decision);
    if (pc == kRopePlaced || pc == kCoilPlaced || pc == kVinePlaced) {
        gba::GbaBus* b = bus();
        if (original == 0u && b && expanded(view()) && field_running(b)) {
            const int anchor = pc == kVinePlaced ? 8 : 4;
            const int x = (static_cast<int32_t>(g_cpu.R[0]) >> 16) - anchor;
            const int y = (static_cast<int32_t>(g_cpu.R[2]) >> 16) - anchor;
            // The vine builder writes 0x2000 | Y, then sets affine only
            // when r7 (rotation) is nonzero (ROM 0x080DABC0..0x080DAC34).
            // Snapshot that outgoing kind, not the previous rotation's:
            // a measured case loses the lagging non-affine section at Y261 once
            // its live record becomes affine again, falling back to Y5.
            const int attr0 = pc == kVinePlaced
                ? 0x2000 | (y & 0xFF) | (g_cpu.R[7] ? 0x100 : 0)
                : -1;
            note_placed(g_cpu.R[5] + 0x14u,
                        x, y, attr0);
        }
        return 0;
    }
    if (pc == kNearClip || pc == kFarClip) {
        gba::GbaBus* b = bus();
        if (!expanded(view()) || !b || !tla_world_map(b->read16(kMapNumber)) ||
            !field_running(b))
            return 0;
        // The old depth planes fit the console view. The widened builder
        // tests the projected position instead. Keep points behind the camera
        // and zero reciprocal denominators hidden (projection shifts depth 11).
        const int32_t depth = static_cast<int32_t>(g_cpu.R[1]);
        *out_decision = pc == kNearClip &&
            (depth <= 0 || (static_cast<uint32_t>(depth) >> 11) == 0) ? 1u : 0u;
        return *out_decision != original;
    }
    const bool body_x = pc == kBodyX1 || pc == kBodyX2;
    const bool body_y = pc == kBodyY1 || pc == kBodyY2;
    const bool shadow_y = pc == kShadowY1 || pc == kShadowY2;
    if (!body_x && !body_y && !shadow_y)
        return g_next_branch ? g_next_branch(pc, original, out_decision) : 0;
    const View v = view();
    gba::GbaBus* b = bus();
    // Back at the console's size, people granted from the second sprite page
    // keep it until the game grants them again, so their placements are still
    // recorded for the tile lookup; the console's own tests decide (two people
    // were striped after switching to Original).
    const bool wide = expanded(v);
    if (body_x && wide && b && battle_running(b)) {
        *out_decision = static_cast<int32_t>(g_cpu.R[6]) > 239 + v.right + kSlack;
        return *out_decision != original ? 1 : 0;
    }
    if (!b || !field_running(b) || (!wide && !b->obj_extra())) return 0;
    const int x = static_cast<int32_t>(g_cpu.R[6]);
    const int y = static_cast<int32_t>(g_cpu.R[4]);
    // `bgt` skips the object: taken when past the widened edge. A menu
    // sprite's shadow (its record follows the body's, r7 + 0x1C) keeps the
    // console's own test: setting a Djinn put three Djinn shadows at row 210,
    // which the console drops and the widened test drew in the bottom margin
    // (the bodies are priority 0 at -86/-83).
    const bool menu_shadow = shadow_y && menu_sprite(b->read16(g_cpu.R[7] + 8u));
    const bool cull = !wide ? original != 0
                    : body_x ? x > 239 + v.right + kSlack
                             : y > 159 + (menu_shadow ? 0 : v.bottom + kSlack);
    if (!cull && (body_y || shadow_y)) {
        // Every placement is recorded, so a record that moves back above
        // row 160 stops answering with its old Y. The body's X is r6; the
        // shadow's is worked out from the builder's stack as the game does
        // next (0x080221D8 / 0x08022412).
        const uint32_t sp = g_cpu.R[13];
        uint32_t record = g_cpu.R[7];
        int ox = x;
        int placed_attr0 = -1;
        if (body_y) {
            // This hook runs before the builder writes attr0. It sets the
            // affine/double-size bits from this stack word at 0x080222D6
            // or 0x08022510. Remember the outgoing pose, not the previous
            // pose still in the record: OAM can show it a frame later.
            const uint32_t mode = b->read32(sp + (pc == kBodyY1 ? 0x10u : 0xCu));
            placed_attr0 = (b->read16(record + 4u) & 0xFC00u) |
                           ((mode & 0xFFu) << 8) | (static_cast<unsigned>(y) & 0xFFu);
        }
        if (shadow_y) {
            record += 0x1Cu;
            ox = pc == kShadowY1
                     ? (static_cast<int32_t>(b->read32(sp + 0xCu)) >> 16) - 8
                     : (static_cast<int32_t>(b->read32(sp + 8u)) >> 16) -
                           static_cast<int32_t>(b->read32(sp + 0x10u));
        }
        note_placed(record, ox, y, placed_attr0, body_y);
    }
    if (!wide) return 0;
    *out_decision = cull ? 1u : 0u;
    return *out_decision != original ? 1 : 0;
}

// The placement an OAM entry came from, or null. Every raw value is
// ambiguous once characters are placed outside the console's screen: the
// widened pre-cull admits NPCs whose sprite sits as far as ~112 rows above
// the view, and raw Y 144 then reads as row 144, in the bottom margin
// (an NPC above the view was drawn at the bottom left).
const Placement* placement_for(uint16_t attr0, uint16_t attr1, uint16_t attr2) {
    gba::GbaBus* b = bus();
    if (!b || !field_running(b)) return nullptr;
    sync_placement_scene(b);
    return g_placements.find(*b, runtime_current_frame(), attr0, attr1, attr2);
}

extern "C" int tla_obj_y_provider(int /*oam_index*/, uint16_t attr0,
                                  uint16_t attr1, uint16_t attr2, int* out_y) {
    if (menu_sprite(attr2)) {
        const int raw = attr0 & 0xFF;
        *out_y = raw >= 160 ? raw - 256 : raw;
        return 1;
    }
    const Placement* p = placement_for(attr0, attr1, attr2);
    if (!p) return 0;
    *out_y = p->y;
    return 1;
}

extern "C" int tla_obj_x_provider(int /*oam_index*/, uint16_t attr0,
                                  uint16_t attr1, uint16_t attr2, int* out_x) {
    if (menu_sprite(attr2)) {
        const int raw = attr1 & 0x1FF;
        *out_x = (raw & 0x100) ? raw - 0x200 : raw;
        return 1;
    }
    const Placement* p = placement_for(attr0, attr1, attr2);
    if (!p) return 0;
    *out_x = p->x;
    return 1;
}

// A field person's full tile number, from the record that placed it: its
// owner's current grant when the tile is in it, else the tile it had when
// placed if OAM still shows that one. The grant comes first: sand puffs are
// noted while their grant is being renewed and read as console tiles (seen
// with owners 0x0A and 0x13). The noted tile covers a
// grant released since: opening a menu frees every person's tiles a frame
// before OAM drops them.
extern "C" int tla_obj_tile_provider(int /*oam_index*/, uint16_t attr0,
                                     uint16_t attr1, uint16_t attr2) {
    // Battles place nothing; their page sprites carry a marker.
    if (const int battle = tla_sprite_memory_battle_tile(attr0, attr2); battle >= 0)
        return battle;
    const Placement* p = placement_for(attr0, attr1, attr2);
    if (!p || !p->uses_tile_grant) return -1;
    if (const int now = tla_sprite_memory_tile(p->record, attr2); now >= 0)
        return now;
    if (p->tile >= 0 && ((p->tile ^ attr2) & 0x3FF) == 0 && (p->tile & 0x400))
        return p->tile;
    return -1;
}

}  // namespace

// Rows the camera rule holds the camera below (+) or above (-) where the game
// put it, while the camera is still where the rule wrote it; 0 once another
// routine has moved it (Air's Rock's tornado cutscene pans with its own
// stores and goes to the room's top).
int tla_camera_hold_y() {
    gba::GbaBus* b = bus();
    if (!b || !g_camera_y_seen) return 0;
    const uint32_t s = b->read32(kFieldStatePointer);
    if ((s >> 24) != 0x02u) return 0;
    if (static_cast<int32_t>(b->read32(s + 0xE8u)) != g_camera_y_written) return 0;
    return static_cast<int>(
        (int64_t(g_camera_y_written) - int64_t(g_camera_y_requested)) / 65536);
}

// The wider room bounds the camera rule still uses on each axis while a
// narrowing is kept (CameraHold::kept), whole pixels; false when none is.
bool tla_camera_kept_bounds(bool kept[2], int lo[2], int edge[2]) {
    gba::GbaBus* b = bus();
    bool any = false;
    for (int n = 0; n < 2; ++n) {
        const CameraHold& h = g_hold[n];
        kept[n] = b && expanded(view()) && field_running(b) && h.valid && h.kept &&
                  b->read16(kMapNumber) == h.map;
        lo[n] = h.kept_lo >> 16;
        edge[n] = h.kept_edge >> 16;
        any = any || kept[n];
    }
    return any;
}

// The camera follow 0x0802AD84 keeps the three field layers at [S + 0x108 +
// 0x38 * n] (x, y; 16.16; S = [0x03000020]; measured: n = 0, 1, 2
// match BG3, BG2, BG1's scroll) and redraws only the strip it scrolls onto:
// column writer 0x0802AC90 (bl 0x0802AF16) on an 8-pixel x tile, row writer
// 0x0802ABBC (bl 0x0802AF38/44, 16 cells, the ring's width) on a 16-pixel y
// row; tiles are `lsr #19` (0x0802AEEC/F8). Each layer lives in a 256x256
// tile ring in video memory: the scrolling map wraps around inside it, so
// only the strip that scrolls into view is rewritten. After a camera jump the
// rest of the ring is stale, and tile_ring_redraw.h repaints it.
namespace {
gsr::TileRingRedraw g_tile_rings({kFieldStatePointer, 0x108u, 0x38u, TLA_ROM(0x0802ABBCu), kMapNumber,
                                  false});
}  // namespace

void tla_widescreen_on_entry(std::uint32_t pc) {
    if (pc == TLA_ROM(0x0802AD84u)) g_tile_rings.on_follow_entry();
}

// Called by the graphics card's capture (src/tla_gpu_field.cpp) each frame:
// run_game resets the engine's object hooks at start-up.
void tla_widescreen_frame(bool window_open) {
    g_window_open = window_open;
    const bool on = expanded(view());
    gba::g_ws_obj_attr_y_provider = on ? tla_obj_y_provider : nullptr;
    gba::g_ws_obj_attr_x_provider = on ? tla_obj_x_provider : nullptr;
    gba::g_ws_obj_tile_provider =
        tla_sprite_memory_frame(on) ? tla_obj_tile_provider : nullptr;
}

// The camera rule needs the map number taken when the room was loaded. A state
// loaded in a newly started game skips that, so the rule stayed off and the
// view showed up to 120 px past the room's edge. Take the loaded game's number.
// On the title it may already be the chosen save's, so there it is 1. The
// title's code tells: the halfwords tla_hard_mode.cpp checks in all revisions.
void tla_widescreen_on_savestate_load() {
    gba::GbaBus* b = bus();
    if (!b) return;
    const uint32_t code = TLA_OVL("title", 0x020085B0u);
    const bool title = b->read16(code - 2u) == 0x2B00u && b->read16(code) == 0xD074u;
    g_room_map = title ? 1u : b->read16(kMapNumber);
}

// Chains in front of the hooks already installed.
void tla_install_widescreen(gbarecomp::RunOptions& options) {
    g_matrix_pending = {};
    g_next_call_return = g_runtime_call_return_hook;
    g_runtime_call_return_hook = matrix_return;
    g_next_write = g_runtime_mem_write_override;
    g_runtime_mem_write_override = camera_store;
    g_next_literal = options.thumb_literal_override;
    options.thumb_literal_override = precull_literal;
    g_next_branch = options.conditional_branch_override;
    options.conditional_branch_override = builder_branch;
}
