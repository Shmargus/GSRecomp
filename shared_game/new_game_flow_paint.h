#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "menu_text.h"
#include "new_game_flow.h"
#include "run_code.h"

// Shared painter for the New Game onboarding checklist and seed entry dialog.
// Both games pass their own window/text/pixel painters and label translator.
namespace gsr::new_game {

template <typename PaintWindow, typename DrawText, typename TextWidth,
          typename PutPixel, typename Translate>
void paint_flow_ui(const View& view,
                   unsigned long long since_row_frames,
                   PaintWindow&& paint_window,
                   DrawText&& draw_text,
                   TextWidth&& text_width,
                   PutPixel&& put_pixel,
                   Translate&& translate,
                   std::uint8_t glyph_letter,
                   std::uint8_t glyph_shadow,
                   int window_tile_y = 3,
                   int window_rows = 17,
                   int label_x = 8) {
    namespace rc = gsr::run_code;
    constexpr int kTileX = 1, kTiles = 28;
    constexpr int kInnerX = (kTileX + 1) * 8;
    constexpr int kInnerWidth = (kTiles - 2) * 8;
    // Scrolling: hold the start for kHoldFrames, then step 1px every kStepFrames.
    constexpr unsigned long long kHoldFrames = 60, kStepFrames = 2;
    constexpr int kGap = 48;

    const std::string help = view.entry
        ? translate("A types, B erases, Start is OK.")
        : view.cursor < static_cast<int>(view.rows.size())
            ? view.rows[static_cast<std::size_t>(view.cursor)].help
            : std::string();

    paint_window(kTileX, 0, kTiles, 3);
    {
        const int tw = text_width(help);
        const int y = 8;
        if (tw <= kInnerWidth) {
            draw_text(help, kInnerX + (kInnerWidth - tw) / 2, y, -0x7FFF, 0x7FFF);
        } else {
            const int offset = since_row_frames <= kHoldFrames ? 0
                : static_cast<int>(((since_row_frames - kHoldFrames) / kStepFrames) %
                                   static_cast<unsigned long long>(tw + kGap));
            const int left = kInnerX, right = kInnerX + kInnerWidth;
            draw_text(help, left - offset, y, left, right);
            draw_text(help, left - offset + tw + kGap, y, left, right);
        }
    }

    paint_window(kTileX, window_tile_y, kTiles, window_rows);
    const int inner_y = (window_tile_y + 1) * 8;
    const auto centred = [&](const std::string& text, int y) {
        draw_text(text, kInnerX + (kInnerWidth - text_width(text)) / 2, inner_y + y,
                  -0x7FFF, 0x7FFF);
    };

    if (view.entry) {
        const auto& e = *view.entry;
        centred(translate(e.invalid ? "Not a valid seed." : "Type a seed"), 0);
        centred(e.shown(), 16);
        const int column_width = kInnerWidth / rc::kColumns;
        for (int row = 0; row < rc::kGridRows; ++row) {
            for (int column = 0; column < rc::kColumns; ++column) {
                const int x = kInnerX + column * column_width + column_width / 2;
                const int y = inner_y + 36 + row * 14;
                const std::string symbol(1, rc::kAlphabet[row * rc::kColumns + column]);
                if (e.row == row && e.column == column)
                    draw_text(">", x - 8, y, -0x7FFF, 0x7FFF);
                draw_text(symbol, x - text_width(symbol) / 2 + 1, y, -0x7FFF, 0x7FFF);
            }
        }
        const int action_width = kInnerWidth / rc::kActions;
        for (int i = 0; i < rc::kActions; ++i) {
            const std::string label = translate(rc::kActionLabels[i]);
            const int x = kInnerX + i * action_width + (action_width - text_width(label)) / 2;
            if (e.row == rc::kGridRows && e.column == i)
                draw_text(">", x - 8, inner_y + 100, -0x7FFF, 0x7FFF);
            draw_text(label, x, inner_y + 100, -0x7FFF, 0x7FFF);
        }
        return;
    }

    // A 7x7 box in the letters' colour with their shadow below-right;
    // ticked, a 3x3 block fills its middle; locked, in the shadow colour.
    const auto checkbox = [&](int x, int y, bool ticked, bool locked) {
        const std::uint8_t ink = locked ? glyph_shadow : glyph_letter;
        for (int i = 0; i < 7; ++i) {
            put_pixel(x + i + 1, y + 7, glyph_shadow);
            put_pixel(x + 7, y + i + 1, glyph_shadow);
        }
        for (int i = 0; i < 7; ++i) {
            put_pixel(x + i, y, ink);
            put_pixel(x + i, y + 6, ink);
            put_pixel(x, y + i, ink);
            put_pixel(x + 6, y + i, ink);
        }
        if (ticked) {
            for (int dy = 2; dy < 5; ++dy)
                for (int dx = 2; dx < 5; ++dx)
                    put_pixel(x + dx, y + dy, ink);
        }
    };

    centred(view.title, 0);
    int first = 18;
    if (!view.subtitle.empty()) {
        centred(view.subtitle, 12);
        first = 30;
    }
    constexpr int kGapY = 4;
    const int pitch = menu_row_pitch();
    for (int row = 0; row < static_cast<int>(view.rows.size()); ++row) {
        const auto& r = view.rows[static_cast<std::size_t>(row)];
        const int y = inner_y + first + row * pitch +
            (view.gap_before >= 0 && row >= view.gap_before ? kGapY : 0);
        if (row == view.cursor)
            draw_text(">", kInnerX + label_x, y, -0x7FFF, 0x7FFF);
        int x = kInnerX + label_x + 10 + r.indent;
        if (r.box >= 0) {
            checkbox(x, y, r.box == 1, r.locked);
            x += 12;
        }
        draw_text(r.label, x, y, -0x7FFF, 0x7FFF);
    }
}

}  // namespace gsr::new_game
