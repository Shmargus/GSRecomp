// A chart of the local field, on the game thread. The camera clamp describes
// the entered chamber even when several chambers share one metatile grid.
#pragma once
#include "field_game_profile.h"
#include "gba_color.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace gsr::companion_map {
inline bool ram_record(unsigned p, unsigned bytes) {
    return !(p & 3u) && p >= 0x02000000u && p <= 0x02040000u - bytes;
}

struct Point { int x = -1, y = -1; };

struct MapImage {
    int width = 0, height = 0;
    std::vector<std::uint16_t> pixels;
    bool operator==(const MapImage&) const = default;
};

struct Chamber {
    const FieldGameProfile& profile;
    const std::uint8_t *ram, *io, *vram, *palette;
    // The live room's sliding tiles (ice, `sliding_tiles`), set by the Map sample; null elsewhere.
    const std::bitset<128 * 128>* sliding = nullptr;
    // The party's way since the last Map sample, a unit step (zero: still), set with `sliding`.
    Point heading{0, 0};
    // The live room's tiles the party cannot walk into for a standing actor (`standing_tiles`), set with `sliding`.
    const std::bitset<128 * 128>* standing = nullptr;
    struct Rect {
        int left, top, right, bottom;
        bool contains(int x, int y) const {
            return x >= left && x < right && y >= top && y < bottom;
        }
    };
    static int half(const std::uint8_t* p) { return p[0] | (p[1] << 8); }
    static std::uint32_t word(const std::uint8_t* p) {
        return half(p) | (std::uint32_t(half(p + 2)) << 16);
    }
    static int integer(const std::uint8_t* p) { return std::int16_t(half(p + 2)); }
    const std::uint8_t* record(unsigned address) const { return ram + (address - 0x02000000u); }

    struct Layer {
        int bg, control, dx, dy;
        int order() const { return (control & 3) * 4 + bg; }
    };
    // Read the same 16px cell and four 8px atlas entries as the field renderer.
    int entry(int x, int y) const {
        if (x < 0 || y < 0) return -1;
        if (profile.room_grid_wrap) { x &= 2047; y &= 2047; }
        if (x >= 2048 || y >= 2048) return -1;
        const int cell = half(record(profile.id_grid_addr) + 4 * ((y >> 4) * 128 + (x >> 4))) & 4095;
        return half(record(profile.atlas_addr) + 8 * cell + 2 * (((y >> 3) & 1) * 2 + ((x >> 3) & 1)));
    }
    static bool authored(int tile) { return tile >= 0 && tile != 0xFFFF && tile != 0xF200; }

    int streamed(const Layer& layer, int x, int y) const {
        const int width = layer.control & 0x4000 ? 64 : 32;
        const int height = layer.control & 0x8000 ? 64 : 32;
        const int tx = (x >> 3) & (width - 1), ty = (y >> 3) & (height - 1);
        const int block = ((layer.control >> 8) & 31) + tx / 32 + (ty / 32) * (width / 32);
        return half(vram + block * 2048 + 2 * ((ty & 31) * 32 + (tx & 31)));
    }

    Point camera;
    bool use_stream = true;
    // Menus and effects can reuse BG1-3. Keep layers whose terrain agrees
    // with the map already streamed into the console's viewport.
    bool matches(const Layer& layer, Rect rect) const {
        // The ring is indexed by the unwarped field coordinates. A scanline
        // effect can point the LCD scroll registers at weather or reflections.
        const int sx = camera.x + layer.dx, sy = camera.y + layer.dy;
        int same = 0, count = 0;
        for (int y = 4; y < 160; y += 8) {
            for (int x = 4; x < 240; x += 8) {
                if (!rect.contains(camera.x + x, camera.y + y)) continue;
                const int tile = entry(sx + x, sy + y);
                if (!authored(tile)) continue;
                same += streamed(layer, sx + x, sy + y) == tile;
                ++count;
            }
        }
        return count && same * 100 >= 80 * count;
    }
    int pixel(const Layer& layer, int x, int y) const {
        x += layer.dx;
        y += layer.dy;
        int tile = entry(x, y);
        if (!authored(tile)) {
            // Like the field renderer, use a streamed entry only inside
            // the current viewport. Outside it, the ring holds unrelated art.
            const int sx = x - layer.dx - camera.x, sy = y - layer.dy - camera.y;
            if (!use_stream || sx < 0 || sx >= 240 || sy < 0 || sy >= 160) return 0;
            tile = streamed(layer, x, y);
        }
        const int tx = (x & 7) ^ ((tile & 0x400) ? 7 : 0);
        const int ty = (y & 7) ^ ((tile & 0x800) ? 7 : 0);
        const int base = ((layer.control >> 2) & 3) * 0x4000;
        const int id = tile & 1023;
        if (layer.control & 0x80) {
            const int at = base + id * 64 + ty * 8 + tx;
            return at < 96 * 1024 ? vram[at] : 0;
        }
        const int pair = vram[base + id * 32 + ty * 4 + tx / 2];
        const int ink = (pair >> (4 * (tx & 1))) & 15;
        return ink ? (tile >> 12) * 16 + ink : 0;
    }

    int color_at(int x, int y, const Layer* layers, unsigned count) const {
        const int blend = half(io + 0x50);
        for (unsigned i = 0; i < count; ++i) {
            const int ink = pixel(layers[i], x, y);
            if (!ink) continue;
            const auto color = half(palette + 2 * ink);
            if (!(blend & (1 << layers[i].bg))) return color;
            switch ((blend >> 6) & 3) {
            case 1: {
                int under = 0, bg = 5; // backdrop
                for (++i; i < count; ++i) {
                    under = pixel(layers[i], x, y);
                    if (under) { bg = layers[i].bg; break; }
                }
                if (blend & (256 << bg))
                    return gba::blend_alpha_gba555(color, half(palette + 2 * under),
                                                   io[0x52] & 31, io[0x53] & 31);
                break;
            }
            case 2: return gba::brighten_gba555(color, io[0x54] & 31);
            case 3: return gba::darken_gba555(color, io[0x54] & 31);
            }
            return color;
        }
        return half(palette);
    }

    // A default camera clamp can cover a whole sheet of cave interiors. A
    // broad strip of empty terrain separates them. Keep every region seen by
    // the camera, including platforms separated by a jump or a narrow gap.
    static Rect cave_frame(const MapImage& image, Rect view, int scale) {
        constexpr int tile_size = 16;
        const int cell = tile_size / scale;
        std::array<bool, 128> columns{}, rows{};
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                if (image.pixels[y * image.width + x] & 0x7FFF)
                    columns[x / cell] = rows[y / cell] = true;
            }
        }
        auto span = [cell](const auto& used, int pixels, int near, int far) {
            const int size = (pixels + cell - 1) / cell;
            int first = size, last = 0;
            for (int i = 0; i < size;) {
                if (!used[i]) { ++i; continue; }
                const int begin = i++;
                int end = i;
                while (i < size && i - end < 2) {
                    if (used[i]) end = i + 1;
                    ++i;
                }
                if (begin * cell < far && end * cell > near) {
                    first = std::min(first, begin);
                    last = end;
                }
            }
            return first < last ? std::pair{first * cell, std::min(last * cell, pixels)}
                                : std::pair{0, pixels};
        };
        const auto [left, right] = span(columns, image.width, view.left, view.right);
        const auto [top, bottom] = span(rows, image.height, view.top, view.bottom);
        return {left, top, right, bottom};
    }

    Point origin;
    int scale = 2;
    Rect rect{};
    std::array<Rect, 2> holes{};
    unsigned hole_count = 0;

    bool excluded(int x, int y) const {
        return std::any_of(holes.begin(), holes.begin() + hole_count,
                           [=](Rect hole) { return hole.contains(x, y); });
    }
    Point chart_point(Point p, const MapImage& image) const {
        if (!rect.contains(p.x, p.y) || p.x < origin.x || p.y < origin.y || excluded(p.x, p.y)) return {};
        Point pin{(p.x - origin.x) / scale, (p.y - origin.y) / scale};
        return pin.x < image.width && pin.y < image.height ? pin : Point{};
    }
    // The chamber's bounds on the field, from the camera clamp and the room record; needs only `ram`.
    Rect room_rect() const {
        const auto* bounds = record(profile.room_rect_addr);
        return {std::int16_t(half(record(profile.clamp_min_x_addr))),
                std::int16_t(half(record(profile.clamp_min_y_addr))),
                integer(bounds), integer(bounds + 4)};
    }
    bool draw(Point actor, MapImage& image, Point& marker) {
        const int display = half(io);
        if ((display & 0x87) != 0) return false; // regular field layers, LCD active
        rect = room_rect();
        if (rect.left < 0 || rect.top < 0 || rect.right > 2048 || rect.bottom > 2048 ||
            rect.right <= rect.left || rect.bottom <= rect.top) return false;
        // On a doorway the actor's feet can sit on the far edge of the last tile.
        if (actor.x == rect.right) --actor.x;
        if (actor.y == rect.bottom) --actor.y;

        const auto* cam = record(profile.camera_addr);
        camera = {integer(cam), integer(cam + 4)};
        std::array<Layer, 3> layers;
        unsigned count = 0;
        bool scenery = false;
        for (int bg = 1; bg <= 3; ++bg) {
            if (!(display & (256 << bg))) continue;
            const auto* rec = record(profile.layer_record_addr) + (3 - bg) * profile.layer_record_bytes;
            // Camera ratios must be 1.0 on both axes, with no auto-scroll.
            if (word(rec + 16) != 0x10000 || word(rec + 20) != 0x10000 ||
                word(rec + 24) || word(rec + 28)) {
                scenery = true;
                continue;
            }
            Layer layer{bg, half(io + 8 + 2 * bg), integer(rec) - camera.x, integer(rec + 4) - camera.y};
            if (matches(layer, rect)) layers[count++] = layer;
        }
        if (!count) return false;
        std::sort(layers.begin(), layers.begin() + count, [](Layer a, Layer b) {
            return a.order() < b.order();
        });

        // Some field scripts carve a camera exclusion out of the chamber.
        // That part of the shared grid can store another layer's artwork.
        hole_count = 0;
        if (profile.keep_out_list_addr) {
            unsigned list = word(record(profile.keep_out_list_addr));
            while (hole_count < holes.size() && list >= 0x02000000u && list <= 0x0203FFF8u) {
                const auto* box = record(list);
                if (half(box) == 0xFFFF) break;
                holes[hole_count++] = {half(box), half(box + 2), half(box + 4), half(box + 6)};
                list += 8;
            }
        }

        return render(actor, layers.data(), count, scenery, image, marker);
    }

    bool render(Point actor, const Layer* layers, unsigned count, bool scenery, MapImage& image, Point& marker) {
        const int w = rect.right - rect.left, h = rect.bottom - rect.top;
        origin = {rect.left, rect.top};
        scale = 2;
        while (std::max(w, h) > 256 * scale) scale *= 2;
        image.width = (w + scale - 1) / scale;
        image.height = (h + scale - 1) / scale;
        image.pixels.resize(image.width * image.height);
        for (int y = 0; y < image.height; ++y) {
            const int py = std::min(rect.top + y * scale + scale / 2, rect.bottom - 1);
            for (int x = 0; x < image.width; ++x) {
                const int px = std::min(rect.left + x * scale + scale / 2, rect.right - 1);
                image.pixels[y * image.width + x] = excluded(px, py) ? 0 : color_at(px, py, layers, count);
            }
        }
        // Floating structures against a moving backdrop can legitimately
        // be far apart. Keep the full camera framing for those fields and
        // for chambers with an explicit camera offset.
        if (!scenery && !rect.left && !rect.top && !(half(palette) & 0x7FFF)) {
            Rect view{camera.x / scale, camera.y / scale,
                      (camera.x + 240 + scale - 1) / scale, (camera.y + 160 + scale - 1) / scale};
            Rect frame = cave_frame(image, view, scale);
            if (rect.contains(actor.x, actor.y)) {
                const int x = actor.x / scale, y = actor.y / scale;
                frame.left = std::min(frame.left, x);
                frame.top = std::min(frame.top, y);
                frame.right = std::max(frame.right, x + 1);
                frame.bottom = std::max(frame.bottom, y + 1);
            }
            const int width = frame.right - frame.left, height = frame.bottom - frame.top;
            if (width != image.width || height != image.height) {
                for (int y = 0; y < height; ++y) {
                    auto* src = image.pixels.data() + (frame.top + y) * image.width + frame.left;
                    auto* dst = image.pixels.data() + y * width;
                    std::memmove(dst, src, width * sizeof(*dst));
                }
                image.width = width;
                image.height = height;
                image.pixels.resize(width * height);
                origin = {frame.left * scale, frame.top * scale};
            }
        }
        // During scripted arrivals the camera can show a valid chamber while
        // the controlled actor is offstage. Only publish a pin inside it.
        marker = rect.contains(actor.x, actor.y)
            ? Point{(actor.x - origin.x) / scale, (actor.y - origin.y) / scale} : Point{};
        return true;
    }
};
} // namespace gsr::companion_map
