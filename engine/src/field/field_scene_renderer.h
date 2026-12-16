// field_scene_renderer.h -- draws a described frame with the graphics card.
//
// Step 4 of the native scene renderer, Golden Sun's half. It takes a
// FieldScene (what the game asked for) plus the frame's video memory, and
// draws it through gbarecomp's generic GpuSurface.
//
// How the tiles reach the card. Video memory and the palettes are uploaded as
// they are, as raw bytes and raw 15-bit colours. The shader does the whole
// lookup itself: map entry, tile, pixel, palette, colour. Nothing is decoded
// on the processor.
//
// That is the difference from the offline preview tool, which rebuilt a whole
// room into one picture and took 173-399 ms to do it. Here an upload is 96 KB
// when video memory changes and nothing at all when it does not.
//
// What this draws today, faithfully and at the native viewport:
//
//   - the background layers of modes 0-2, regular and affine, and objects,
//   - fades, alpha blending and semi-transparent objects,
//   - windows (WIN0, WIN1 and the object window).
//
// Window and background scroll registers are read per scanline, exactly as
// the console does. So a frame that rewrites one mid-frame draws correctly
// too. For example, the room-transition iris rewrites WIN0H every scanline to
// carve its shrinking circle.
//
// The room buffer only ever sources a regular field layer (BG1-3 outside
// battle and the overworld). An affine layer always draws from video memory.
//
// Still missing are the bitmap modes (3-5) and mosaic. The renderer reports
// what it cannot yet draw rather than drawing it wrongly, and the caller then
// falls back to the emulated hardware path for the whole frame.
#pragma once

#include <bitset>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <vector>

#include "effect_burst.h"
#include "effect_particles.h"
#include "field_scene.h"
#include "gpu_surface.h"
#include "sprite_flicker.h"

namespace gsr {

enum class WorldComposeMode {
    None,
    ShutterRows,  // mixed Mode 2 + non-Mode-2 rows: extend uniform non-Mode-2 rows across margins
    ZoomNative,   // GS1 R-button map: nearest-neighbour zoom of centred 240x160 to fill output
    FlatMap,      // TLA Select flat map: 512x384 8bpp map in margins with per-row BLDCNT/BLDY
    HoldMargins,  // world-map Mode 0 menu/dialogue/Psynergy/fade/glow/quake margins
};

struct WorldCompose {
    WorldComposeMode mode = WorldComposeMode::None;
    bool has_margin = false;
    bool mixed_modes = false;
    bool glow = false;
    int evb = 0;
    int shake_x = 0, shake_y = 0;
    bool flat_map_trusted = false;
};

class FieldSceneRenderer {
public:
    FieldSceneRenderer() = default;
    ~FieldSceneRenderer();
    FieldSceneRenderer(const FieldSceneRenderer&) = delete;
    FieldSceneRenderer& operator=(const FieldSceneRenderer&) = delete;

    // Compiles the shaders and creates the textures. `surface` must already be
    // initialised and outlive this renderer. False means this host cannot run
    // the path; `failure()` says why and the caller keeps its old renderer.
    bool init(gbarecomp::GpuSurface* surface);
    bool ready() const { return ready_; }
    const char* failure() const { return failure_; }

    // Chooses the output size. The native viewport is 240x160; anything wider
    // shows more of the world through the same camera, which is the point of
    // the whole exercise.
    bool set_output_size(int width, int height);

    // Uploads video memory and palettes. Call when they have changed; the
    // renderer does not guess. `vram_bytes` is normally 96 KB.
    void upload_vram(const std::uint8_t* vram, std::size_t vram_bytes);
    // The room rule's tile entry for a screen pixel (false: no answer).
    bool room_entry(int screen_x, int screen_y, int scroll_x, int scroll_y,
                    std::uint16_t* entry) const;
    // Percentage of tiles inside the 240x160 window where the room rule
    // gives the console's own entry for layer `bg`, each tile row read with
    // that scanline's own registers; -1 if too few compared.
    // With from_record false, the layer's own scroll selects the grid region.
    // With true, the region comes from the game's record of the layer's
    // position, plus the row's offset from that position (Lamakan Desert,
    // see room_reference_for).
    int room_layer_agreement(const FieldScene& scene, int bg, int* compared,
                             bool from_record = false) const;
    // How a layer's room rule reads the grid: false if neither the layer's
    // own scroll nor its recorded position reaches kRoomCheckMinAgreement.
    bool room_reference_for(const FieldScene& scene, int bg,
                            bool* from_record) const;
    // Rows of layer `bg` that jump vertically away from the layer's recorded
    // position while other rows of the same frame sit on it: the game showing
    // another copy of the area on some rows (Kolima's flood, see the .cpp).
    bool row_split_vertical(const FieldScene& scene, int bg) const;
    bool row_jumps_vertically(const FieldScene& scene, int bg, int y) const;
    // For a split layer: the grid offset from the layer's recorded position
    // at which the room holds what the jumping rows show (the other state of
    // Kolima's pond, whole room). Multiples of 512 px; false when no offset
    // reaches kRoomCheckMinAgreement on those rows.
    bool split_row_offset(const FieldScene& scene, int bg, int* off_x,
                          int* off_y) const;
    // A row within this many pixels of the record sits on it (measured).
    static constexpr int kRowNearRecord = 9;
    // Percentage of sampled world-map pixels inside the 240x160 window
    // (mode 2 rows, BG2 and BG3) whose tile in the uploaded whole world map
    // equals the console's own affine map entry; -1 if too few compared.
    int world_map_agreement(const FieldScene& scene, int* compared = nullptr) const {
        return world_map_agreement(scene, world_tiles_, compared);
    }
    // The same for a map that is not uploaded (WorldMapSource::match_screen).
    int world_map_agreement(const FieldScene& scene, const std::vector<std::uint8_t>& tiles,
                            int* compared = nullptr) const;
    // Whether the last draw() drew the margins from the whole world map.
    bool world_map_used() const { return world_map_used_; }
    static constexpr int kRoomCheckMinTiles = 40;
    static constexpr int kRoomCheckMinAgreement = 80;  // measured
    // Video memory for room tiles drawn OUTSIDE the console's 240x160:
    // the same bytes, except that a character block a game window has
    // borrowed keeps what it held before the window opened. Optional;
    // upload_vram() also fills it, so without this call both agree.
    void upload_room_vram(const std::uint8_t* vram, std::size_t vram_bytes);
    void upload_palette(const std::uint16_t* palette, std::size_t entries);
    // Palette for room tiles in the margins while a menu is open (row 1 of
    // the palette texture). Call after upload_palette, which resets row 1 to
    // the live palette.
    void upload_room_palette(const std::uint16_t* palette,
                             std::size_t entries);

    // Selects the field's background source. There are two choices:
    //   - Video memory only (the default). This is what the pixel-identity
    //     gate compares against. BG0, the lighting layer, always uses it,
    //     because the room buffer's method cannot reconstruct that layer.
    //   - The room's own tables for BG1-3. Wherever the room buffer does not
    //     know the answer for a pixel, that pixel falls back to video memory.
    void set_room_source_enabled(bool enabled);

    // Supplement the game's canvas with captured sparks beyond its edges.
    // Off by default; disabling this preserves the original picture.
    void set_effect_renderer_enabled(bool enabled);

    // Stretch the effect's canvas across the whole view.
    //   - Off: the effect keeps the size the game drew it at, and the view is
    //     simply wider than the artwork that exists.
    //   - On: the same artwork covers the full width, magnified to do so.
    // There is no third option. Past canvas column 117 of 127 there is
    // nothing drawn, so 124 pixels of a 360-wide view have no artwork in
    // existence to show.
    void set_effect_span_enabled(bool enabled);

    // Name the spell-effect layer for this frame, so it can be sampled
    // through the widened view instead of the console window. -1 for none.
    void set_effect_layer(int layer);

    // Stamp the captured artwork at canvas coordinates. The GPU samples it
    // with the original layer transform. Returns false if no ink was stamped.
    bool upload_effect_sparks(const EffectSpark* sparks, int count,
                              const std::uint8_t* art, std::size_t art_bytes,
                              int effect_layer);

    // Call this after upload_effect_sparks. It does two things:
    //   1. Finds where the effect layer's map shows the game's 128x128
    //      canvas. That is either a wrapping 256x256 affine layer with the
    //      canvas at the map origin, or a 256x256 8-bit regular layer with it
    //      anywhere.
    //   2. Reads the canvas's fill, the tint under everything the console
    //      shows of it.
    // The margins then draw the fill plus our sparks instead of the wrapped
    // map, so the spell neither repeats nor stops at its canvas edge. `vram`
    // is the frame's video memory; `bg` is the layer set_effect_layer named.
    //
    // find_effect_canvas_layer picks the layer for set_effect_layer: BG2 or
    // BG1, whichever shows the canvas that way, else -1.
    void analyse_effect_canvas(const std::uint8_t* vram, std::size_t vram_bytes,
                               const FieldScene& scene, int bg);
    static int find_effect_canvas_layer(const std::uint8_t* vram,
                                        std::size_t vram_bytes,
                                        const FieldScene& scene);

    // Converts a point in the effect canvas's coordinates (the coordinates of
    // EffectSpark.x/y handed to upload_effect_sparks) to output pixels (the
    // space of the resolve quad, output_w_ x output_h_). Only valid after
    // analyse_effect_canvas on the same frame, and only for a TEXT layer
    // showing the canvas (an attack slash on BG1). False for anything else
    // (affine layer, canvas not found); *view_x/*view_y are then untouched.
    // The mapping is derived in field_scene_renderer.cpp.
    bool effect_canvas_to_view(int canvas_x, int canvas_y, float* view_x,
                               float* view_y) const;

    // Hides the game's own effect: while on, the effect layer's 128x128
    // canvas block draws transparent and our host stamp overlay is skipped;
    // the rest of that layer draws normally. Works for the text-layer canvas
    // and for a wrapping affine layer with the canvas at the map origin (as
    // located by analyse_effect_canvas). It does nothing for the non-wrapping
    // stretched-canvas BG2 (the layer is then the arena as well). Call from
    // the thread that calls draw().
    void set_effect_hidden(bool hidden);
    // Whether a game window (menu, shop, dialogue) is open this frame;
    // its priority-0 sprites then stay inside the console's 240x160.
    void set_menu_open(bool open) { menu_open_ = open; }
    // Part of a game window shown see-through: where BG0 is the front layer,
    // inside the console's tile columns set in `columns` (bit n = pixels
    // 8n..8n+7) and tile rows row0..row1, the picture is mixed with what lies
    // beneath at `opacity` (0 = gone, 1 = as drawn). columns 0 = off.
    void set_window_fade(std::uint32_t columns, int row0, int row1, float opacity) {
        fade_columns_ = columns; fade_row0_ = row0; fade_row1_ = row1;
        fade_opacity_ = opacity;
    }
    // Red save-file rows (shared_game/save_files_picker.h RedRows): inside
    // the console's x0..x1, y0..y1 (end excluded), in the 16-pixel rows whose
    // bit is set in `rows`, blue window pixels turn red (save_files::redden,
    // on the shown 8-bit colour). rows 0 = off.
    void set_window_red(int x0, int x1, int y0, int y1, unsigned rows) {
        red_x0_ = x0; red_x1_ = x1; red_y0_ = y0; red_y1_ = y1; red_rows_ = rows;
    }
    // Better Field Psy (settings page two): Reveal's circle opens to the
    // whole view instead of blacking out everything around it.
    void set_reveal_full(bool full) { reveal_full_ = full; }
    // The scene's sprites that belong to a character (the game's actor
    // table). FieldGameProfile::hide_objects_off_room hides only these; an
    // effect sprite off the room still draws. Call before draw().
    void set_character_objects(const std::bitset<FieldScene::kObjects>& slots) {
        character_objects_ = slots;
    }
    // Flicker reduction for sprites a game shows on every other frame
    // (sprite_flicker.h): the frame is drawn once more with the other
    // phase's sprites and mixed in at `weight` (the previous frame's share,
    // as the F1 Flicker reduction setting's weights; 0.5 is the LCD's even
    // mix). 0 turns it off. Call before draw().
    void set_flicker_smoothing(float weight);

    // Starts a particle burst at an output-pixel position, together with the
    // impact screen shake (ScreenShake). The burst is drawn by draw() on top
    // of the finished picture, one simulation step per draw, until it ends;
    // the shake moves the picture and the burst together. Call from the
    // thread that calls draw().
    void spawn_burst(float view_x, float view_y);

    // Drops the white jump trail along a segment (output pixels). Drawn under
    // the burst, standing still and fading. Same thread rule.
    void add_trail(float x0, float y0, float x1, float y1);

    // Debug readback: distinguish disabled drawing from a lost GPU upload.
    void log_effect_state() const;

    bool room_source_enabled() const { return room_source_enabled_; }

    // The world map's whole tile layout (WorldMapSource::tiles(): 512 wide,
    // BG3 rows 0..511 then BG2 rows 512..1023), used for world-map pixels
    // OUTSIDE the console's 240x160, where the game's own map ring may hold
    // leftovers. Null turns it off. Re-uploads only when `generation` moves.
    void upload_world_map(const std::uint8_t* tiles, std::uint32_t generation);

    // Other artwork for cells of that world map, outside the 240x160 only:
    // a game that loads one terrain set for the whole screen (The Lost Age's
    // climates) can draw each margin cell with its own. `art` is `sets`
    // copies of character blocks 2-3 (VRAM 0x8000-0xFFFF, 32 KB each),
    // re-uploaded only when `art_generation` moves; `palettes`, 256
    // background colours per set, every call. `cells` is one byte per
    // 16-pixel cell (WorldMapSource::cell_attributes()' layout): a set
    // number, or 255 to keep video memory; it re-uploads only when
    // `cells_generation` moves. Null `cells` turns it off for this frame.
    static constexpr int kWorldArtSets = 4;
    void upload_world_cell_art(const std::uint8_t* cells, std::uint32_t cells_generation,
                               const std::uint8_t* art, const std::uint16_t* palettes,
                               int sets, std::uint32_t art_generation);

    // Load the room rect, camera, cell grid and atlas for this frame. The
    // buffer starts at guest address 0x02000000, whether live or captured.
    // See The Broken Seal's room_buffer.h for the addresses.
    // Call every frame. If the rect is invalid, return false and draw from
    // video memory.
    bool upload_room(const std::uint8_t* ewram, std::size_t ewram_bytes);
    bool room_known() const { return room_valid_; }

    // Optional game-supplied margin data for the frames that follow (see
    // SceneMargins); the renderer keeps the pointer, not a copy. Null: none.
    void set_scene_margins(const SceneMargins* margins) { margins_ = margins; }

    // False until the game has loaded its first room, that is while the map
    // number (FieldGameProfile::map_id_addr) is still 0. Nothing on screen
    // then belongs to a world, so no layer may be widened into the margins.
    // Set by upload_room(), which reads that address whether or not the room
    // rect itself is usable.
    bool world_loaded() const { return world_loaded_; }

    // Diagnostic mirror of the room-buffer branch the background shader
    // runs, in plain C++, using the room data the last upload_room() call
    // accepted. `screen_x`/`screen_y` are console-space pixels (0..239,
    // 0..159 at the native viewport; can run negative or past 240/160 for a
    // widened output), `scroll_x`/`scroll_y` are the layer's own UNMASKED
    // HOFS/VOFS (FieldScene::SceneLayer::scroll_x/scroll_y). Lets a checker
    // count what the shader will draw without a GPU readback. Kept in sync
    // with the shader by hand; a mismatch between the two would show up as
    // a differing pixel in the pixel-identity gate.
    bool query_room_known(int screen_x, int screen_y, int scroll_x,
                          int scroll_y) const;

    // The reconstructed room's own rectangle and the game's camera inside
    // it, both in room pixels, as the last accepted upload_room() read them.
    // Diagnostic only: a checker asking "is this margin pixel black because
    // the room ENDS here, or because the reconstruction is missing a piece
    // of it" needs the rect to tell those two apart.
    int room_min_x() const { return room_min_x_; }
    int room_max_x() const { return room_max_x_; }
    int room_min_y() const { return room_min_y_; }
    int room_max_y() const { return room_max_y_; }
    int room_camera_x() const { return room_camera_x_; }
    int room_camera_y() const { return room_camera_y_; }

    // Draws one described frame. Returns false when the scene contains
    // something this renderer cannot reproduce, having drawn nothing. The
    // caller must then use the emulated hardware path for the WHOLE frame,
    // because there is no correct way to draw part of it.
    bool draw(const FieldScene& scene);

    // GPU world-map margin composition: menus, shutter bars, flat map, zoom
    // and quakes.
    void set_world_compose(const WorldCompose& compose) { world_compose_ = compose; }
    // The world map's margin picture under a menu: an extra draw in the same
    // frame, into its own target, before draw(). Drawn plain and kept out of
    // the flicker history: counted, the difference between its sprites and
    // the frame's own would look like every-other-frame flicker, and the
    // frame's sprites would come out half see-through.
    bool draw_world_margin(const FieldScene& scene);
    void clear_world_margin() { world_margin_valid_ = false; }
    bool has_world_margin(int width, int height) const {
        return world_margin_valid_ && world_margin_tex_ != 0 &&
               world_margin_w_ == width && world_margin_h_ == height;
    }
    void upload_flat_world_map(const std::uint8_t* rows_48x4096,
                               std::uint32_t generation);

    // The finished picture, for presenting or for comparison.
    gbarecomp::GpuTexture output_texture() const;
    int output_width() const { return output_w_; }
    int output_height() const { return output_h_; }

    // Why the last draw() declined. Null when it succeeded.
    const char* declined_reason() const { return declined_; }

private:
    gbarecomp::GpuSurface* surface_ = nullptr;
    bool ready_ = false;
    const char* failure_ = "not initialised";
    const char* declined_ = nullptr;

    gbarecomp::GpuProgram background_ = 0;
    gbarecomp::GpuProgram background_regular_ = 0;
    gbarecomp::GpuProgram object_ = 0;
    gbarecomp::GpuProgram resolve_ = 0;
    // Two more one-purpose passes windows need: one marks where the mode-2
    // "window" objects are opaque, the other turns that plus WIN0/WIN1 into
    // the per-pixel 6-bit control byte the peel and resolve passes read.
    gbarecomp::GpuProgram obj_window_ = 0;
    gbarecomp::GpuProgram window_ = 0;
    gbarecomp::GpuTexture vram_ = 0;
    gbarecomp::GpuTexture room_vram_ = 0;
    gbarecomp::GpuTexture palette_ = 0;
    // Room buffer: 128x128 metatile ids and their 4-entry-per-id atlas, both
    // uploaded whole on upload_room() (see room_buffer.h for the addresses).
    // The host-side copies exist only so query_room_known() can answer
    // without a GPU readback; the shader reads its own copy from the GPU
    // textures below.
    gbarecomp::GpuTexture id_grid_ = 0;
    gbarecomp::GpuTexture atlas_ = 0;
    // Per-row registers (FieldScene::kLineIoBytes/2 uint16_t words x rows) and
    // affine references (8 uint16_t halves x rows). A 3-slot ring lets frame N
    // upload without stalling on frame N-1 still reading the previous slot on
    // mobile GPUs, and unchanged frames skip the upload entirely.
    static constexpr int kRowRing = 3;
    gbarecomp::GpuTexture row_io_[kRowRing] = {};
    gbarecomp::GpuTexture row_affine_[kRowRing] = {};
    int row_io_slot_ = 0;
    int row_affine_slot_ = 0;
    std::vector<std::uint16_t> uploaded_row_io_;
    std::vector<std::uint16_t> uploaded_row_affine_;
    // Shadow copies of uploaded textures so unchanged frames (or unchanged
    // VRAM rows) skip glTexSubImage2D, and upload_vram + upload_room_vram
    // never uploads room_vram_ twice in one frame.
    std::vector<std::uint8_t> uploaded_vram_;
    std::vector<std::uint8_t> uploaded_room_vram_;
    std::vector<std::uint8_t> pending_room_vram_;
    bool room_vram_mirrors_vram_ = true;
    std::uint16_t uploaded_palette_[2][512] = {};
    bool uploaded_palette_valid_[2] = {false, false};
    std::uint16_t pending_room_palette_[512] = {};
    int pending_room_palette_len_ = 0;
    bool room_palette_mirrors_live_ = true;
    std::vector<std::uint16_t> uploaded_room_ids_;
    std::vector<std::uint16_t> uploaded_room_atlas_;
    void sync_deferred_uploads();
    gbarecomp::GpuTexture world_map_ = 0;
    bool world_map_valid_ = false;
    bool world_map_used_ = false;
    std::vector<std::uint8_t> world_tiles_;  // CPU copy of world_map_
    std::uint32_t world_map_generation_ = 0;
    gbarecomp::GpuTexture world_cell_art_ = 0;
    gbarecomp::GpuTexture world_art_ = 0;
    int world_art_sets_ = 0;  // this frame's; 0 is off
    std::uint32_t world_cells_generation_ = 0;
    std::uint32_t world_art_generation_ = 0;
    bool room_source_enabled_ = false;
    bool room_valid_ = false;
    // Our spell-effect canvas: the host-side buffer, its texture, and which
    // layer (if any) the next draw() should take from it.
    gbarecomp::GpuTexture effect_canvas_ = 0;
    EffectCanvas effect_pixels_;
    std::vector<std::uint8_t> uploaded_effect_pixels_;
    // Precomputed per-row off-screen strip shares for battle hold_edge layers
    // (2 x hold_strip_h_ R8UI: column 0 = right share, column 1 = left share).
    // Replaces two 16-iteration VRAM loops per margin pixel in kBackgroundFragment.
    gbarecomp::GpuTexture hold_strip_ = 0;
    int hold_strip_h_ = 0;
    std::vector<std::uint8_t> hold_strip_buf_;
    std::vector<std::uint8_t> uploaded_hold_strip_;
    bool effect_enabled_ = false;
    int effect_layer_ = -1;
    bool effect_span_ = false;
    bool effect_have_sparks_ = false;
    bool effect_wrap_canvas_ = false;
    bool effect_text_canvas_ = false;
    int effect_canvas_map_x_ = 0, effect_canvas_map_y_ = 0;
    // Our canvas's hold columns, one either side of the sparks: column 0 and
    // this one. The margins past them sample them (upload_effect_sparks).
    int effect_hold_right_ = 0;
    // Last upload's sparks' left and right edges, game canvas pixels.
    std::int64_t effect_last_left_ = INT64_MIN, effect_last_right_ = INT64_MIN;
    // The effect layer's scroll and map size, saved by analyse_effect_canvas
    // for effect_canvas_to_view().
    int effect_scroll_x_ = 0, effect_scroll_y_ = 0;
    unsigned effect_size_code_ = 0;
    bool effect_hidden_ = false;
    bool menu_open_ = false;
    std::uint32_t fade_columns_ = 0;
    int fade_row0_ = 0, fade_row1_ = 0;
    float fade_opacity_ = 1.0f;
    int red_x0_ = 0, red_x1_ = 0, red_y0_ = 0, red_y1_ = 0;
    unsigned red_rows_ = 0;
    bool reveal_full_ = false;
    std::bitset<FieldScene::kObjects> character_objects_;
    // Rows in the per-row register texture: FieldScene::kRows, plus the output
    // height for a game whose profile has margin scroll rows (set_output_size).
    int row_io_rows_ = FieldScene::kRows;
    const SceneMargins* margins_ = nullptr;
    int effect_fill_ = 0;
    // analyse_effect_canvas's check that our sparks are this frame's: how
    // many of our pixels fall inside the game's canvas, and how many of
    // those the canvas has lit. Printed by log_effect_state.
    int effect_sparks_inside_ = 0, effect_sparks_lit_ = 0;
    // Optional particle burst (effect_burst.h): drawn after the resolve quad with
    // a plain coloured-quad program, compiled the first time a burst starts.
    EffectBurst burst_;
    ScreenShake shake_;
    WhiteTrail trail_;
    gbarecomp::GpuProgram solid_ = 0;
    bool solid_failed_ = false;
    bool ensure_solid();
    // Shake: the resolve pass draws into shake_target_, which is then drawn
    // to the surface offset and scaled by shake_blit_.
    gbarecomp::GpuProgram shake_blit_ = 0;
    gbarecomp::GpuTexture shake_target_ = 0;
    int shake_target_w_ = 0, shake_target_h_ = 0;
    bool shake_failed_ = false;
    bool ensure_shake_target();
    // Sprite flicker smoothing (set_flicker_smoothing). draw_frame's phase:
    // Plain draws normally; Other resolves the other phase into
    // flicker_other_ and stops; Mix resolves into flicker_this_, mixes the
    // two into the normal destination and carries on.
    enum class FlickerPhase { Plain, Other, Mix, WorldMargin };
    bool draw_frame(const FieldScene& scene, FlickerPhase phase);
    bool ensure_flicker_targets();
    bool ensure_world_compose();
    WorldCompose world_compose_{};
    gbarecomp::GpuProgram flat_rows_prog_ = 0;
    gbarecomp::GpuProgram flat_all_prog_ = 0;
    gbarecomp::GpuProgram world_compose_prog_ = 0;
    bool world_compose_failed_ = false;
    gbarecomp::GpuTexture compose_src_ = 0;
    int compose_src_w_ = 0, compose_src_h_ = 0;
    // The compose pass's own flags: per console row, the uniform bar colour
    // (row 0) and "row is one colour" (row 1); and "whole screen is one
    // colour" (1x1). Their own textures, never the pass targets.
    gbarecomp::GpuTexture compose_rows_ = 0;
    gbarecomp::GpuTexture compose_flat_ = 0;
    gbarecomp::GpuTexture world_margin_tex_ = 0;
    int world_margin_w_ = 0, world_margin_h_ = 0;
    bool world_margin_valid_ = false;
    gbarecomp::GpuTexture flat_world_map_ = 0;
    std::uint32_t flat_world_map_generation_ = 0;
    float flicker_weight_ = 0.0f;
    SpriteFlickerHistory flicker_history_;
    std::unique_ptr<FieldScene> flicker_scene_;
    // The last frame draw() drew (not a side picture). The same frame drawn
    // again (a held picture) reuses its flicker phase (`flicker_scene_`
    // when `last_other_drawn_`) and leaves the flicker history and the
    // burst, trail and shake steps as they are.
    std::uint64_t last_drawn_frame_ = 0;
    bool has_last_drawn_ = false;
    bool last_other_drawn_ = false;
    bool repeat_draw_ = false;
    // Output-pixel scissor rectangle [x0, y0, x1, y1) for FlickerPhase::Other
    // and kFlickerMixFragment (top-down); when flicker_scissor_on_ is true,
    // Other only renders inside this tight box around alternating sprites.
    bool flicker_scissor_on_ = false;
    int flicker_sx0_ = 0, flicker_sy0_ = 0, flicker_sx1_ = 0, flicker_sy1_ = 0;
    bool last_flicker_scissor_on_ = false;
    int last_flicker_sx0_ = 0, last_flicker_sy0_ = 0, last_flicker_sx1_ = 0, last_flicker_sy1_ = 0;
    std::vector<gbarecomp::GpuQuad> repeat_quads_;
    // The sprite batch draw_frame fills: records (kObjectRecordInts ints
    // each, layout in kObjectVertex) and the quads that name them.
    std::vector<int> object_records_;
    std::vector<gbarecomp::GpuQuad> object_quads_;
    gbarecomp::GpuProgram flicker_mix_ = 0;
    gbarecomp::GpuTexture flicker_this_ = 0;
    gbarecomp::GpuTexture flicker_other_ = 0;
    int flicker_target_w_ = 0, flicker_target_h_ = 0;
    bool flicker_failed_ = false;
    // Default true: a caller that never uploads a room (the offline checks)
    // is not held back from drawing.
    bool world_loaded_ = true;
    int room_min_x_ = 0, room_max_x_ = 0, room_min_y_ = 0, room_max_y_ = 0;
    int room_camera_x_ = 0, room_camera_y_ = 0;
    // The game's camera keep-out rectangles (FieldGameProfile::
    // keep_out_list_addr), room pixels, half-open: x0, y0, x1, y1 each. The
    // most any map lists is 2 (every map overlay in The Lost Age's ROM was
    // scanned); a longer list is not read (count 0).
    static constexpr int kKeepOutMax = 2;
    int keep_out_[kKeepOutMax][4] = {};
    int keep_out_count_ = 0;
    bool in_keep_out(int room_x, int room_y) const;
    // From the game's per-layer scroll records (upload_room). wrap_x/y 0 =
    // no wrap inside the region.
    struct LayerWrap {
        int region_x = 0, region_y = 0, wrap_x = 0, wrap_y = 0;
        int pos_x = 0, pos_y = 0;   // integer position (= the layer's scroll)
        bool parallax = false;
        bool have_record = false;
    };
    LayerWrap layer_wrap_[4];
    // Each layer's region_y when the current map loaded
    // (upload_room). Altin's drain sinks BG1's region 1024 -> 1000; the
    // margins keep water only where it was at this rest position.
    int rest_map_ = -1;
    int rest_region_y_[4] = {0, 0, 0, 0};
    // The current map is one of prof().altin_rest_maps.
    bool rest_rule_on_ = false;
    std::vector<std::uint16_t> room_ids_;    // 128*128, low 12 bits
    std::vector<std::uint16_t> room_atlas_;  // 4096*4, id-major
    // The background map blocks as last uploaded (upload_vram).
    std::vector<std::uint8_t> vram_maps_;
    // The object tiles as last uploaded (upload_vram).
    std::vector<std::uint8_t> vram_objects_;
    bool object_is_solid(const SceneObject& O, bool one_dimensional) const;
    // Two-layer depth peel: every quad is drawn twice, once recording the
    // frontmost ("top") candidate at each pixel and once recording the
    // runner-up ("second"), then a resolve pass applies the console's alpha
    // blend / brightness rule exactly as the reference compositor does. See
    // field_scene_renderer.cpp for why painter's order alone cannot do this.
    gbarecomp::GpuTexture top_ = 0;
    gbarecomp::GpuTexture second_ = 0;
    gbarecomp::GpuTexture obj_window_mask_ = 0;
    gbarecomp::GpuTexture window_control_ = 0;
    int output_w_ = 0, output_h_ = 0;
};

}  // namespace gsr
