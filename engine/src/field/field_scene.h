// field_scene.h -- what the game asked to be drawn this frame.
//
// The draw state is captured once per frame, so the renderer can draw without
// reading live emulated memory.
//
// Why this exists before any GPU code. The existing renderer decides each
// pixel while the frame is still being emulated, reading live registers as it
// goes. A renderer that draws the whole frame at the end needs the frame
// handed to it as data instead. Capturing that data first, and proving the
// old renderer can be driven from it alone, shows the description is
// complete before a single triangle depends on it.
//
// Two things are deliberately NOT copied here:
//
//   * Video memory (96 KB) and its tile art. Copying it every frame would cost
//     more than it saves. The renderer keeps it on the graphics card and
//     refreshes it when the game writes, which is a renderer concern.
//   * The room's map. The renderer uploads the game's own room tables
//     (upload_room) and rebuilds it on room entry. The scene only says WHICH
//     room, so the renderer knows whether what it already uploaded is still
//     current.
//
// What IS copied is small and changes every frame, about 3 KB in total:
//
//   - the display and layer registers,
//   - each row's own copy of them, where the game moved one mid-frame,
//   - the object table, and
//   - both palettes.
//
// The per-row tables are not new work. The PPU already latches every visible
// row's IO and affine reference. This just takes a copy that outlives the
// frame.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace gsr {

// One background layer, as the game set it up for this frame.
struct SceneLayer {
    bool     enabled = false;
    int      priority = 0;         // 0 = front, 3 = back
    unsigned char_base = 0;        // byte offset into video memory
    unsigned screen_base = 0;      // byte offset into video memory
    bool     eight_bit_colour = false;
    bool     mosaic = false;
    bool     wraps = false;        // affine layers only
    unsigned size_code = 0;        // 0-3, meaning depends on regular/affine
    int      scroll_x = 0;         // UNMASKED, as the game wrote it
    int      scroll_y = 0;
    bool     affine = false;
    // Set only when `affine` is true: BG2PA/PB/PC/PD or BG3PA/PB/PC/PD,
    // signed 16-bit Q8.8, exactly as the hardware stores them
    // (gba_ppu.cpp, read_s16). Zero for a regular layer.
    int      affine_pa = 0, affine_pb = 0, affine_pc = 0, affine_pd = 0;
    // The reference point BG2X/Y or BG3X/Y, signed 28-bit Q19.8, exactly as
    // written (gba_ppu.cpp, read_s28_ref) -- the frame's own value; the
    // console's internal accumulator walks this by pb/pd every scanline,
    // which the renderer reproduces per pixel rather than per row. Zero for
    // a regular layer.
    std::int32_t affine_ref_x = 0, affine_ref_y = 0;
};

// Optional game-supplied data for the margins of one layer. A game that has
// this data hands it to the renderer with set_scene_margins().
//
// It is deliberately NOT part of FieldScene. That struct is copied byte for
// byte into the saved frame capture's SCENE section and replayed by sizeof.
// So it cannot hold a vector or grow without orphaning every saved capture.
struct SceneMarginLayer {
    // Scroll rows for the margins; native pixels always use their
    // captured registers. Entries are HOFS, VOFS. Row 0 sits at
    // `scroll_first_y` (negative: above the console's top row).
    int scroll_first_y = 0;
    std::vector<std::array<std::uint16_t, 2>> scroll;
    // Also use supplied rows beside the native view; native pixels keep
    // their captured registers. Needed for diagonally repeating effects.
    bool scroll_sides = false;
    // Regular effects may expose their live tilemap in the margins. Positive
    // gives one unwrapped tilemap height; negative fills the screen by wrapping
    // the effect map. Zero disables it.
    int vram_height = 0;
    // With a positive height, extend the map's boundary pixels instead of
    // discarding outside its rectangle. Margin pixels only.
    bool vram_clamp = false;
    // A measured repeating patch within that map, for margin pixels only.
    // Zero keeps the full hardware map. Dimensions are powers of two.
    // For room-backed scenery (vram_height == 0, repeat_height == 0),
    // width (any size there) repeats this patch horizontally throughout
    // the margins.
    int repeat_width = 0, repeat_height = 0;
    // A room layer's repeat measured on the console's rows (scene_repeat.h):
    // pixels down and the pixels each copy moves right, and pixels across.
    // Only above or left of the layer's art (source y or x < 0), where the
    // room has nothing to give.
    int art_repeat_y = 0, art_repeat_shift = 0, art_repeat_x = 0;
    // A distant backdrop (sky, far scenery) that also fills the margins past
    // the room's edge, where the room's own layers stay black. Margin pixels
    // only; the game's keep-out rectangles still apply.
    bool past_room_edge = false;
    // Clip a moving room layer against its stationary silhouette, sampled
    // this many rows below its current source. Margin pixels only.
    int rest_clip_y = 0;
    // Optional game-measured full-precision affine gradients above/below
    // the native rows: reference X/Y and PA/PC per screen row. Never used
    // inside the console window. Without them the captured-row trend stays.
    bool affine_step_valid = false;
    std::array<std::array<float, 4>, 2> affine_step{};
};
// The iris wipe's ellipse in console pixels, drawn outside the console's
// screen (field_scene_renderer.cpp, fit_iris_window).
struct IrisWindow {
    bool found = false;
    float cx = 0.0f, cy = 0.0f;   // console pixels
    float a2 = 0.0f, b2 = 0.0f;   // squared half-width and half-height
    // The console's own rows still decide inside its 240x160 picture.
    bool margins_only = false;
};

struct SceneObject;

struct SceneMargins {
    std::array<SceneMarginLayer, 4> layers;
    // Game-identified screen effects repeat their sprite layout into margins.
    // Kept outside FieldScene so stored raw SCENE captures retain their ABI.
    // Period {x, y} per slot; 0 on one axis repeats along the other only.
    std::array<std::array<int, 2>, 128> object_repeat{};
    // Sprites drawn in the margins only, never in the console's 240x160
    // window, repeated at `margin_object_period` as object_repeat does: a
    // game's stand-in for a screen effect the game itself holds still (The
    // Lost Age's weather behind a menu). They sort behind the scene's own
    // sprites of the same priority.
    std::vector<SceneObject> margin_objects;
    std::array<int, 2> margin_object_period{};
    // Leave out a copy that would reach into the console's 240x160 window
    // whole, instead of clipping it at the window's edge.
    bool object_repeat_whole = false;
    // The game's own iris, when it knows it; otherwise the renderer fits one
    // to the console's rows.
    IrisWindow iris;
};

// One object (sprite) slot, decoded from the object table.
struct SceneObject {
    bool     present = false;      // false = this slot draws nothing
    int      x = 0, y = 0;         // screen position, sign-resolved
    int      width = 0, height = 0;
    unsigned tile = 0;
    int      palette = 0;          // -1 when the object is 8-bit colour
    int      priority = 0;
    bool     hflip = false, vflip = false;
    bool     blended = false;      // object mode 1
    bool     window = false;       // object mode 2: shapes the object window
    bool     mosaic = false;
    bool     affine = false;
    int      affine_index = -1;    // parameter group, or -1
    bool     double_size = false;
    // True only when BOTH x and y came from the widescreen provenance
    // providers (g_ws_obj_attr_x_provider / g_ws_obj_attr_y_provider in
    // gba_ppu.h). This is the same test gba_ppu.cpp's expanded object path
    // uses (`sprite_trusted = sx_trusted && sy_trusted`). An untrusted
    // object's position is only the hardware sign-wrap fallback.
    // Diagnostic only: the renderer's clip test is `parked` below.
    bool     trusted = false;

    // True only for a slot sitting on Golden Sun's parked-sprite sentinel
    // (src/widescreen_policy.h). Such a slot is invisible on hardware and
    // must stay invisible when the view is widened. Every other object,
    // authenticated or not, is drawn where it really is.
    //
    // This is the clip test rather than `trusted`, because the providers only
    // authenticate FIELD sprites. Clipping on `trusted` cut every battle
    // monster and effect sprite off at the console's old screen edge.
    bool     parked = false;
};

// The windows and colour effects, which decide what is visible and how two
// layers combine.
struct SceneEffects {
    bool     win0 = false, win1 = false, obj_window = false;
    unsigned win0h = 0, win0v = 0, win1h = 0, win1v = 0;
    unsigned winin = 0, winout = 0;
    unsigned blend_control = 0;    // BLDCNT
    unsigned blend_alpha = 0;      // BLDALPHA
    unsigned blend_brightness = 0; // BLDY
    unsigned mosaic = 0;           // MOSAIC
};

// Everything the game asked for, for one frame.
struct FieldScene {
    static constexpr int kRows = 160;
    static constexpr int kObjects = 128;
    static constexpr std::size_t kLineIoBytes = 0x58;

    bool     valid = false;
    std::uint64_t frame = 0;

    unsigned dispcnt = 0;
    int      video_mode = 0;
    bool     forced_blank = false;
    bool     one_dimensional_objects = false;

    std::array<SceneLayer, 4>  layers{};
    std::array<SceneObject, kObjects> objects{};
    SceneEffects effects{};

    // The 32 object transform groups, as PA, PB, PC, PD already scaled from
    // the hardware's 8.8 fixed point. A rotated or scaled object names one of
    // these; they are stored in the spare bytes of the object table, four
    // entries apart, which is why they are a separate array rather than part
    // of SceneObject.
    static constexpr int kTransforms = 32;
    std::array<std::array<float, 4>, kTransforms> object_transforms{};

    // Palettes, copied whole: 256 background entries then 256 object entries,
    // as 15-bit colours.
    std::array<std::uint16_t, 512> palette{};

    // Each row's own registers, for the rows where the game moved one
    // mid-frame. `row_io_valid[y]` says whether row y was captured. A row
    // that was NOT captured (the display was off, or the game never wrote a
    // per-row copy) falls back to `io_bytes` below -- the same end-of-frame
    // register file the frame-level fields (`layers`, `effects`, `dispcnt`)
    // were decoded from, so the fallback reproduces exactly what those
    // fields already say.
    std::array<std::array<std::uint8_t, kLineIoBytes>, kRows> row_io{};
    std::array<bool, kRows> row_io_valid{};
    std::array<std::uint8_t, kLineIoBytes> io_bytes{};
    // Four int32 per row: BG2 x/y then BG3 x/y, as latched for that row.
    std::array<std::array<std::int32_t, 4>, kRows> row_affine{};
    std::array<bool, kRows> row_affine_valid{};

    const std::uint8_t* registers_for_row(int y) const {
        return row_io_valid[y] ? row_io[y].data() : io_bytes.data();
    }

    std::array<std::int32_t, 2> affine_reference_for_row(int y, int bg) const {
        if (row_affine_valid[y]) {
            const int slot = (bg - 2) * 2;
            return {row_affine[y][slot], row_affine[y][slot + 1]};
        }
        const SceneLayer& layer = layers[bg];
        return {layer.affine_ref_x + y * layer.affine_pb,
                layer.affine_ref_y + y * layer.affine_pd};
    }

    // True if every row has the same draw state as row 0. Used for diagnostics
    // only. The renderer always reads window and scroll registers per row.
    // Golden Sun's battle frames measure uniform.
    bool rows_uniform = true;

    // Which room this frame belongs to, so a renderer can tell whether the
    // room it already uploaded is still the right one. Zero means the room is
    // not known, which is not an error -- it means fall back.
    std::uint32_t room_key = 0;
    int      room_width = 0, room_height = 0;
    int      camera_x = 0, camera_y = 0;   // room pixels, integer part

    // False whenever this frame uses something the scene model does not yet
    // describe. The caller must then use the emulated hardware path for the
    // WHOLE frame; there is no correct way to draw part of it.
    bool supported = false;
    // Why not, for diagnostics. Never shown to the player.
    const char* unsupported_reason = nullptr;
};

// Captures the frame that has just finished rendering. `io`, `oam` and `pal`
// are the emulated register file, object table and palette memory; the per-row
// tables come from the PPU's own latched copies.
//
// `view_extra_top` / `_bottom` are the rows the shown view adds above and
// below the console's 160 (0 at the original size); -1 when not known.
// Returns false, with `out->supported` false and a reason set, when the frame
// is not one the scene model describes.
bool field_scene_capture(FieldScene* out,
                         std::uint64_t frame,
                         const std::uint8_t* io,
                         const std::uint8_t* oam,
                         const std::uint8_t* pal,
                         const std::uint8_t* row_io_table,
                         const bool* row_io_valid,
                         const std::int32_t* row_affine_table,
                         const bool* row_affine_valid,
                         int view_extra_top = -1,
                         int view_extra_bottom = -1);

// The registers a frame was really drawn with.
//
// The end-of-frame register file `io` can already hold the next frame's.
// Golden Sun's battle flash on the world map alternates a mode 2 frame, a
// white band drawn in mode 0, and a plain mode 2 frame. On the plain ones
// DISPCNT already says mode 0 at VBlank.
//
// When every latched row agrees on a display mode that `io` does not, this
// returns the first latched row (kLineIoBytes long) for the caller to copy
// over `io`. Otherwise it returns nullptr.
const std::uint8_t* field_scene_rows_drawn_mode(const std::uint8_t* io,
                                                const std::uint8_t* row_io_table,
                                                const bool* row_io_valid);

// True when the scene model can draw this frame. Kept separate so the runner
// can ask before paying for a capture.
bool field_scene_frame_supported(unsigned dispcnt, const char** why);

// Writes the description back out as hardware state: register file, object
// table and palette memory.
//
// This rebuilds the captured state for renderer tests. Any draw state the
// capture is missing changes the rendered pixels. Pass the original video
// memory separately, because the capture omits tile art.
//
// `io` must already hold the frame's register file; only the fields the
// description owns are overwritten, so unrelated hardware registers (timers,
// DMA, sound) keep their values.
void field_scene_write_back(const FieldScene& scene,
                            std::uint8_t* io,
                            std::uint8_t* oam,
                            std::uint8_t* pal);

}  // namespace gsr
