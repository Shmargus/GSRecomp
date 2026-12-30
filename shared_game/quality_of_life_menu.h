#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "menu_text.h"
#include "settings_help.h"

namespace gsr::qol_menu {

struct Row {
    const char* label = "";
    const char* help = "";
    std::function<std::string()> value;
    std::function<void(int)> change;
    // A row with a page opens it on A or Right; B comes back.
    std::function<std::vector<Row>()> page;
    const char* page_title = nullptr;
};

struct Widget {
    std::vector<Row> rows;
    const char* title = "Quality of Life";
    // The pages B returns to: their rows, title, cursor and scroll.
    struct Parent {
        std::vector<Row> rows;
        const char* title;
        int cursor, first;
    };
    std::vector<Parent> parents;
    bool showing = false;
    bool swallowing = false;
    int cursor = 0;
    int first = 0;
    std::uint16_t held = 0;
    std::vector<unsigned> sounds;
    // Presentation-thread state for the scrolling help line.
    mutable int help_cursor = -1;
    mutable double help_started = -1;

    void open(std::vector<Row> new_rows);
    void reset();
    // Input is the game's active-low ten-button value. The widget consumes
    // keys while open and keeps swallowing them until all are released.
    std::uint16_t keyinput(std::uint16_t value);

private:
    void keep_visible();
};

// Match Retreat's native 28x15-tile window and six visible 12-pixel rows.
constexpr int kTileX = 1, kTileY = 2, kTiles = 28, kRows = 15, kVisible = 6;
constexpr unsigned kA = 1, kB = 2, kStart = 8, kRight = 16, kLeft = 32;
constexpr unsigned kUp = 64, kDown = 128, kR = 256, kL = 512;
constexpr unsigned kMove = 0x6F, kBack = 0x71;

inline void Widget::open(std::vector<Row> new_rows) {
    rows = std::move(new_rows);
    title = "Quality of Life";
    parents.clear();
    showing = true;
    swallowing = false;
    cursor = 0;
    first = 0;
    held = 0x3FFu;
    help_started = -1;
    sounds.clear();
}

inline void Widget::reset() {
    rows.clear();
    title = "Quality of Life";
    parents.clear();
    showing = swallowing = false;
    cursor = first = 0;
    held = 0;
    sounds.clear();
}

inline void Widget::keep_visible() {
    if (cursor < first) first = cursor;
    else if (cursor >= first + kVisible)
        first = cursor - kVisible + 1;
    const int last = std::max(0, static_cast<int>(rows.size()) - kVisible);
    first = std::clamp(first, 0, last);
}

inline std::uint16_t Widget::keyinput(std::uint16_t value) {
    const auto pressed = static_cast<std::uint16_t>(~value & 0x3FFu);
    if (showing) {
        const unsigned down = pressed & ~held;
        held = pressed;
        if ((down & kB) && !parents.empty()) {
            Parent back = std::move(parents.back());
            parents.pop_back();
            rows = std::move(back.rows);
            title = back.title;
            cursor = back.cursor;
            first = back.first;
            help_started = -1;
            sounds.push_back(kBack);
        } else if (down & (kB | kStart)) {
            showing = false;
            swallowing = true;
            sounds.push_back(kBack);
        } else if (!rows.empty() && (down & (kA | kRight)) && rows[cursor].page) {
            // Copy before the rows move: the page's function lives in them.
            const auto page = rows[cursor].page;
            const char* page_title = rows[cursor].page_title;
            std::vector<Row> page_rows = page();
            parents.push_back({std::move(rows), title, cursor, first});
            rows = std::move(page_rows);
            title = page_title ? page_title : title;
            cursor = first = 0;
            help_started = -1;
            sounds.push_back(kMove);
        } else if (!rows.empty()) {
            const int count = static_cast<int>(rows.size());
            bool moved = false;
            if (down & kUp) {
                cursor = (cursor + count - 1) % count;
                moved = true;
            } else if (down & kDown) {
                cursor = (cursor + 1) % count;
                moved = true;
            } else if (down & kL) {
                const int before = cursor;
                cursor = std::max(0, cursor - kVisible);
                moved = cursor != before;
            } else if (down & kR) {
                const int before = cursor;
                cursor = std::min(count - 1, cursor + kVisible);
                moved = cursor != before;
            } else if (down & (kA | kRight | kLeft)) {
                const int direction = (down & kLeft) && !(down & (kA | kRight)) ? -1 : 1;
                if (rows[cursor].change)
                    rows[cursor].change(direction);
                moved = true;
            }
            if (moved) {
                keep_visible();
                sounds.push_back(kMove);
            }
        }
        return 0x3FFu;
    }
    if (swallowing) {
        if (pressed) return 0x3FFu;
        swallowing = false;
    }
    return value;
}

template<class Draw, class Width>
inline void paint(const Widget& widget, Draw& draw, Width& width, int x, int y) {
    constexpr int inner_width = (kTiles - 2) * 8;
    const auto fit = [&](std::string s, int available) {
        if (width(s) <= available) return s;
        while (!s.empty() && width(s + "...") > available) s.pop_back();
        return s + "...";
    };
    const auto title = gsr::menu_text(widget.title);
    draw(title, x + (inner_width - width(title)) / 2, y);
    if (!widget.rows.empty()) {
        const auto counter = std::to_string(widget.cursor + 1) + "/" +
            std::to_string(widget.rows.size());
        draw(counter, x + inner_width - width(counter) - 8, y);
    }

    for (int line = 0; line < kVisible; ++line) {
        const int index = widget.first + line;
        if (index >= static_cast<int>(widget.rows.size())) break;
        const auto& row = widget.rows[index];
        const bool selected = index == widget.cursor;
        const std::string marker = selected ? "> " : "  ";
        const auto label = gsr::menu_text(row.label ? row.label : "");
        const auto value = row.value ? gsr::menu_text(row.value().c_str()) : std::string{};
        const int left = x + 8;
        const int right = x + inner_width - 8;
        const auto fitted_value = value.empty() ? std::string{} : fit(value, right - left);
        const int value_width = fitted_value.empty() ? 0 : width(fitted_value);
        const int label_room = std::max(0, right - left - value_width -
            (fitted_value.empty() ? 0 : 8));
        const auto fitted_label = fit(marker + label, label_room);
        draw(fitted_label, left, y + 14 + line * 12);
        if (!fitted_value.empty())
            draw(fitted_value, right - value_width, y + 14 + line * 12);
    }

    if (widget.cursor >= 0 && widget.cursor < static_cast<int>(widget.rows.size())) {
        const char* help = widget.rows[widget.cursor].help;
        if (help && *help) {
            // A long line scrolls back and forth at the Settings help pace.
            // No clip is available here: whole characters leave on the left
            // and enter on the right, sliding inside the 8-pixel padding.
            auto footer = gsr::menu_text(help);
            const int left = x + 8, room = inner_width - 16;
            const double time = settings_help::Line::now();
            if (widget.help_cursor != widget.cursor || widget.help_started < 0) {
                widget.help_cursor = widget.cursor;
                widget.help_started = time;
            }
            int shift = settings_help::Line::offset(
                width(footer) - room, time - widget.help_started);
            // Slide by whole letters. The UTF-8 bytes of one CJK letter have
            // no width on their own, so measuring each byte would drop the
            // first letter even when the line has not started to scroll.
            std::size_t dropped = 0;
            while (dropped < footer.size()) {
                std::size_t next = dropped;
                gsr::next_letter(footer, next);
                if (next <= dropped || width(footer.substr(0, next)) > shift) break;
                dropped = next;
            }
            shift -= dropped ? width(footer.substr(0, dropped)) : 0;
            footer.erase(0, dropped);
            while (!footer.empty() && width(footer) - shift > room + 8) {
                std::size_t at = 0, last = 0;
                while (at < footer.size()) {
                    last = at;
                    gsr::next_letter(footer, at);
                    if (at <= last) break;
                }
                if (at <= last || last >= footer.size()) { footer.clear(); break; }
                footer.erase(last);
            }
            draw(footer, left - shift, y + (kRows - 2) * 8 - 8);
        }
    }
}

} // namespace gsr::qol_menu
