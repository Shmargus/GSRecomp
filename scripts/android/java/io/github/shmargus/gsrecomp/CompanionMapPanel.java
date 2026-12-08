package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.BitmapDrawable;
import android.text.Layout;
import android.text.StaticLayout;
import android.util.Log;
import android.util.SparseArray;
import android.util.TypedValue;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Arrays;

// The Map on the lower screen. One caption line holds the place, the route step with its
// bearing, and Party, Journal and Settings. Below it the room or world chart is drawn whole
// to cover its slot, still, with the party marker over it. The hint, the actions, the pin
// legend, the pickers and the world zoom sit in a column beside the chart.
final class CompanionMapPanel extends LinearLayout {
    // The side column's share of the pane, the same in every room and on the world chart so the
    // buttons stay put: room for the longest action label, Change destination, on one line.
    private static final int COLUMN_SHARE_NUMERATOR = 3, COLUMN_SHARE_DENOMINATOR = 8; // was 72 game pixels at the column's text scale, and the chart as wide as its art
    private static final int MAX_ZOOM = 8;

    // The activity keeps the world chart's zoom step and centre, in chart pixels, across display changes.
    static final class Viewport {
        int zoom; // 0 until the chart is placed, which then picks the world chart's default
        float centerX = -1, centerY = -1;
        int location;

        void enter(int key) {
            if (location == key) return;
            location = key;
            zoom = 0;
            centerX = centerY = -1;
        }
    }

    // The native CompanionMapSnapshot: the area, its chart and the party marker, the pins and their
    // labels, the hint, the route step and its bearing, the actions (a picker sends Back followed by
    // its rows), chamber pickers and the remaining walk with the point where the current leg ends.
    static final class Snapshot {
        final String area;
        final int location, x, y, facing;
        final Bitmap art;
        final int[] pins, pinTags;
        final String[] pinLabels;
        final String hint, step;
        final int bearing;
        final int[] actions;
        final String[] labels, chambers;
        final int[] destinations, walk;
        final int stop; // the walk point the end dot marks; -1 for the last
        final short[] pictures;

        Snapshot(String area, int location, Bitmap art, int x, int y, int facing, int[] pins, int[] pinTags, String[] pinLabels,
                 String hint, String step, int bearing, int[] actions, String[] labels, String[] chambers,
                 int[] destinations, short[] pictures, int[] walk, int stop) {
            this.area = area;
            this.location = location;
            this.art = art;
            this.x = x;
            this.y = y;
            this.facing = facing;
            this.pins = pins;
            this.pinTags = pinTags;
            this.pinLabels = pinLabels;
            this.hint = hint;
            this.step = step;
            this.bearing = bearing;
            this.actions = actions;
            this.labels = labels;
            this.chambers = chambers;
            this.destinations = destinations;
            this.pictures = pictures;
            this.walk = walk;
            this.stop = stop;
        }

        static final Snapshot NONE = new Snapshot("", 0, null, -1, -1, -1, new int[0], new int[0], new String[0], "", "", -1,
                new int[0], new String[0], new String[0], new int[0], null, new int[0], -1);
    }

    private static final int CHEST = 0, ENTRANCE = 2, CROSSED = 3, CROSSED_ENTRANCE = 4, WORLD_ENTRANCE = 5;
    private static final int GUIDE_PIN = 8, CHEST_BEARING = 16, GUIDED_EXIT = 32, PIN_KIND_MASK = GUIDE_PIN - 1;
    private static final int PIN_FIELDS = 5;
    static final int LETTER_TAG = 1 << 16; // CompanionMapSnapshot::LetterTag
    private static final int CURRENT_DESTINATION = 1, CHEST_DESTINATION = 2;
    private static final int ARRIVED = 8;
    private static final int OPEN_JUNCTIONS = -2, CLOSE_JUNCTIONS = -3, OPEN_CHESTS = -5, OPEN_UNEXPLORED = -6,
            OPEN_SERVICES = 3 << 16;

    private final CompanionSkin skin;
    private final Viewport viewport;
    private final CompanionKit.Tabs tabs;
    // Sizes from the integer fit: the caption's text scale, the column's, and the touch size.
    private int scale, small, touch, paneWidth, paneHeight;

    // What the game sent last.
    private String area = "";
    private int location;
    private Bitmap image;
    private int markerX = -1, markerY = -1, markerFacing;
    private int[] pins = {}, pinTags = {};
    private String[] pinLabels = {};
    private Snapshot menu = Snapshot.NONE;
    private int doorCount, guidePin = -1;

    // Pad browsing (R3) and the rows it moves over.
    private boolean padBrowsing;
    private int selectedChoice = -1, currentDestination = -1, axisDirection;
    private final ArrayList<View> pickerChoices = new ArrayList<>();
    private final ArrayList<View> legendRows = new ArrayList<>();
    private int[] shownActions = {}, shownDestinations = {};
    private String[] shownLabels = {}, shownChambers = {}, shownPins = {};
    private int[] shownMarkers = {};
    private short[] shownPictures;
    private boolean shownPreview, shownWorld;

    private TextView place, step, hint;
    private Mark bearing;
    private Chart chart;
    private CompanionScrollView scroll;
    private LinearLayout caption, list, zoomRow, routeLine;
    private int captionFit = -1; // the caption's fit (logged when it changes): button side and place lines
    private int stepLines = 1, stepTall; // the route step's lines and their height, kept while a row is held
    private String stepFit; // the route step they were counted for
    private TextView live;
    private Mark locate, zoomOut, zoomIn;
    private boolean pressing; // a row is held: its name stands on the caption line
    private static final int HELD_NONE = 0, HELD_ACTION = 1, HELD_CHOICE = 2, HELD_PIN = 3;
    private int heldRole, heldId;
    private String heldLabel;
    private boolean rowsHeld; // a rebuild waits for the held row's finger, while that row stays in the snapshot

    CompanionMapPanel(Context context, CompanionSkin skin, Viewport viewport, CompanionKit.Tabs tabs) {
        super(context);
        this.skin = skin;
        this.viewport = viewport;
        this.tabs = tabs;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
    }

    static boolean isPicker(int[] actions) {
        return actions.length > 0 && actions[0] == CLOSE_JUNCTIONS;
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = CompanionKit.fit(width, height);
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            build();
        }
        fitCaption(width);
        super.onMeasure(widthSpec, heightSpec);
    }

    // The place's whole name, as Journal's caption: the buttons' side padding steps down the kit's clear ladder (6, 5
    // per text pixel keep text off the frame's bevel) until the place fits its column on one line; a longer name then
    // takes two lines at the same size, broken at a word, and the caption keeps room for the step line under them so a
    // held row's name still moves nothing. The text and the touch height stay.
    // Two lines step the padding again from 6, so they keep the widest padding whose column holds both lines and
    // every word (a word never breaks inside). On a pane too narrow for that (below about 260 px with Town) the last
    // step takes the lines the name needs, so no word is hidden.
    private void fitCaption(int width) {
        if (caption == null) return;
        int[] sides = Arrays.copyOf(CompanionKit.clear(small), 4); // was sides(small), 3: no 5, a long name fell to 4
        // One line only at the clear sides (6, 5); a longer name takes two lines from 6 (was one line down to 3:
        // Road to Babi Lighthouse put the tab text on the bevel).
        int one = 2, i = 0, column = 0, need = 0, lines = 1;
        for (; i < one + sides.length; i++) {
            int side = sides[i < one ? i : i - one];
            CompanionKit.padControls(caption, side, null);
            column = width - caption.getPaddingLeft() - caption.getPaddingRight();
            for (int c = 0; c < caption.getChildCount(); c++) {
                View child = caption.getChildAt(c);
                if (child instanceof TextView && child.getVisibility() != GONE) column -= natural(child);
            }
            int room = column - place.getPaddingLeft() - place.getPaddingRight();
            if (i < one) {
                // From the text: a TextView measured unbounded reports its last layout's width, the old place's.
                need = (int) Math.ceil(Layout.getDesiredWidth(place.getText(), place.getPaint()));
                if (need <= room) break;
            } else if ((lines = lines(Math.max(1, room))) <= 2 || i == one + sides.length - 1) break;
        }
        int base = Math.max(touch, 18 * scale);
        if (place.getMaxLines() != lines) place.setMaxLines(lines);
        int any = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
        place.measure(MeasureSpec.makeMeasureSpec(Math.max(0, column), MeasureSpec.EXACTLY), any); // its lines there
        // The route step breaks at a word as the place does, at its width beside the arrow; a held row's name keeps
        // those lines, so a press moves nothing.
        int stepWidth = Math.max(0, column - (bearing.getVisibility() == GONE ? 0 : 9 * scale));
        if (!pressing) {
            stepFit = menu.step;
            stepLines = menu.step.isEmpty() ? 1
                    : layout(step, Math.max(1, stepWidth - step.getPaddingLeft() - step.getPaddingRight())).getLineCount();
        }
        if (!pressing || stepLines == 1) {
            if (step.getMinLines() != stepLines || step.getMaxLines() != stepLines) step.setLines(stepLines);
        } else if (step.getMinHeight() != stepTall || step.getMaxHeight() != stepTall) {
            step.setHeight(stepTall); // a shorter held name's empty line is the system font's, taller than the game's
        }
        int route = 9 * scale;
        if (stepLines > 1) {
            step.measure(MeasureSpec.makeMeasureSpec(stepWidth, MeasureSpec.EXACTLY), any);
            if (!pressing) stepTall = step.getMeasuredHeight();
            route = Math.max(route, stepTall);
        }
        // The route line under the place is its arrow's height, as a line of the game font (an empty step measures
        // taller), or the step's lines when it wraps, and a scale above and below keeps the top line off the panel's
        // edge; one line on a low-density pane can need more than the base too.
        int tall = Math.max(base, place.getMeasuredHeight() + route + 2 * scale);
        if (caption.getMinimumHeight() != tall) caption.setMinimumHeight(tall);
        int fit = (tabs.townOpen() ? 1000 : 0) + Math.min(lines, 99) * 10 + i;
        if (fit != captionFit) {
            captionFit = fit;
            Log.d("GSRMap", "caption" + (tabs.townOpen() ? " with Town" : "") + ": side " + sides[i < one ? i : i - one] / small +
                    ", place " + need + " of " + column + " less its inset, lines " + lines);
        }
    }

    // The lines of the place broken as its TextView breaks it (at least two), or more than any pane offers when a
    // word is wider than the room.
    private int lines(int room) {
        StaticLayout layout = layout(place, room);
        for (int line = 0; line < layout.getLineCount(); line++) if (layout.getLineMax(line) > room) return 99; // without a trailing space
        return Math.max(2, layout.getLineCount());
    }

    // A view's text broken as the view breaks it at `room`.
    private static StaticLayout layout(TextView view, int room) {
        CharSequence text = view.getText();
        return StaticLayout.Builder.obtain(text, 0, text.length(), view.getPaint(), room)
                .setIncludePad(view.getIncludeFontPadding()).setBreakStrategy(view.getBreakStrategy())
                .setHyphenationFrequency(view.getHyphenationFrequency()).build();
    }

    private static int natural(View view) { return CompanionKit.natural(view); }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = CompanionKit.small(scale);
        touch = CompanionKit.touch(c, scale);
        shownActions = new int[0];
        shownPins = new String[0];
        shownMarkers = new int[0];
        pickerChoices.clear();
        legendRows.clear();

        caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(Math.max(touch, 18 * scale)); // place and step, so a held row's name never moves the rest
        caption.setPadding(4 * scale, 0, 0, 0);
        addView(caption, -1, -2);
        // The place over the route step, so neither squeezes the other beside the buttons.
        LinearLayout names = column();
        names.setGravity(Gravity.CENTER_VERTICAL);
        caption.addView(names, new LayoutParams(0, -2, 1));
        place = text(false, scale);
        place.setAccessibilityHeading(true);
        place.setMaxLines(1); // fitCaption gives a name too long for one line two, at the same size
        place.setPadding(0, 0, 4 * scale, 0); // the title's inset (the caption's left) before the first button
        names.addView(place, -1, -2);
        routeLine = line();
        routeLine.setGravity(Gravity.CENTER_VERTICAL);
        names.addView(routeLine, -1, -2);
        bearing = new Mark(c, Mark.ARROW);
        routeLine.addView(bearing, new LayoutParams(9 * scale, 9 * scale));
        step = text(false, scale);
        step.setPadding(scale, 0, 2 * scale, 0);
        step.setMaxLines(1); // fitCaption gives a step too long for one line the lines it needs
        routeLine.addView(step, new LayoutParams(0, -2, 1));
        tabs.add(caption, CompanionView.Tab.Map, skin, () -> text(true, small), touch, () -> 1, scale); // Tabs.add clears the 88dp floor

        LinearLayout body = line();
        addView(body, new LayoutParams(-1, 0, 1));
        chart = new Chart(c);
        body.addView(chart, new LayoutParams(0, -1, 1));
        LinearLayout side = column();
        side.setPadding(scale, 0, scale, 2 * scale); // was 2 * scale at the sides: Change destination needs the width
        body.addView(side, new LayoutParams(paneWidth * COLUMN_SHARE_NUMERATOR / COLUMN_SHARE_DENOMINATOR, -1));
        hint = text(false, small);
        hint.setPadding(2 * scale, 2 * scale, 2 * scale, 2 * scale);
        side.addView(hint, -1, -2);
        scroll = new CompanionScrollView(c); // was ScrollView: the legend ends on a whole row, a cue below
        scroll.setFocusable(false);
        scroll.rows(skin, scale);
        side.addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        scroll.addView(list, -1, -2);
        zoomRow = line();
        side.addView(zoomRow, -1, -2);
        live = text(true, small);
        live.setMinHeight(touch);
        say(live, skin.liveMap, false);
        live.setContentDescription(skin.liveMap);
        CompanionTouch.hostPress(live, CompanionMapPanel::snapshot, seen -> held(skin.liveMap, HELD_NONE, 0), seen -> {
            release();
            returnToParty(seen);
        }, this::release);
        zoomRow.addView(live, new LayoutParams(0, touch, 1));
        locate = control(Mark.RING, skin.centerOnParty, () -> {
            centerOnParty();
            chart.place();
        });
        zoomOut = control(Mark.MINUS, skin.zoomOut, () -> chart.zoomTo(viewport.zoom - 1, chart.getWidth() / 2f, chart.getHeight() / 2f));
        zoomIn = control(Mark.PLUS, skin.zoomIn, () -> {
            boolean first = viewport.zoom == 1;
            chart.zoomTo(viewport.zoom + 1, chart.getWidth() / 2f, chart.getHeight() / 2f);
            if (first && hasPartyMarker()) { // the first step in centres on the party, after the zoom has moved the centre
                centerOnParty();
                chart.place();
            }
        });
        render(true);
    }

    private Mark control(int kind, String description, Runnable action) {
        Mark button = new Mark(getContext(), kind);
        button.setBackground(skin.new Cell(8 * small, true));
        button.setContentDescription(description);
        CompanionTouch.hostPress(button, () -> 1, null, seen -> action.run(), null);
        // Three in a row: narrower than the touch size only when the column is.
        int size = Math.min(touch, (paneWidth * COLUMN_SHARE_NUMERATOR / COLUMN_SHARE_DENOMINATOR - 2 * scale) / 3);
        zoomRow.addView(button, new LayoutParams(size, touch));
        return button;
    }

    private LinearLayout line() {
        LinearLayout view = new LinearLayout(getContext());
        view.setBaselineAligned(false);
        view.setMotionEventSplittingEnabled(false);
        return view;
    }

    private LinearLayout column() {
        LinearLayout view = line();
        view.setOrientation(VERTICAL);
        return view;
    }

    private TextView text(boolean control, int size) {
        TextView view = skin.label(getContext(), 8, control);
        view.setTextSize(TypedValue.COMPLEX_UNIT_PX, 8 * size);
        if (control) {
            view.setBackground(skin.new Cell(8 * size, true)); // framed, as the battle panel's cells
            view.setPadding(6 * size, 2 * size, 6 * size, 2 * size);
            view.setMinHeight(touch);
        }
        return view;
    }

    // The game font only: a done mark becomes ink, and an ellipsis three stops.
    private void say(TextView view, String value, boolean selected) {
        skin.row(view, value.replace("…", "..."), selected);
    }

    private static int snapshot() { return CompanionView.mapSnapshot; }

    private void request(int seen, int route) {
        clearSelection();
        CompanionView.requestMap(seen, location, route);
    }

    // A held row names itself on the caption line, whose height stays put, until it is released or confirmed.
    private void held(String label, int role, int id) {
        pressing = true;
        heldLabel = label;
        heldRole = role;
        heldId = id;
        bearing.setVisibility(GONE);
        routeLine.setVisibility(VISIBLE);
        step.setContentDescription(null); // the held label names itself; release() restores the route's
        say(step, label, true);
    }

    private void release() {
        pressing = false;
        heldRole = HELD_NONE;
        showStep();
        if (rowsHeld) post(() -> render(false));
    }

    // Whether the held row is still in this snapshot, with the same name and action.
    private boolean heldStays() {
        boolean choosing = choosing();
        switch (heldRole) {
        case HELD_ACTION: case HELD_CHOICE:
            for (int i = 0; i < menu.actions.length; ++i) {
                if (heldRole == HELD_ACTION ? i > 0 && choosing : i == 0 || !choosing) continue;
                if (menu.actions[i] == heldId && menu.labels[i].equals(heldLabel)) return true;
            }
            return false;
        case HELD_PIN:
            for (int i = 0; !choosing && i < pinLabels.length; ++i)
                if (pins[4 * i + 3] == heldId && legendLabel(i).equals(heldLabel)) return true;
            return false;
        default: return false;
        }
    }

    // Pad input acts on rows that match the snapshot: a waiting rebuild runs first.
    private void flushRows() {
        if (!rowsHeld) return;
        pressing = false;
        render(false); // cancels the held press
    }

    // A crossed entrance reads as done (yellow ink), as the chart's tick shows it.
    private String legendLabel(int index) {
        String tag = pinTag(index);
        String label = tag.isEmpty() ? pinLabels[index] : tag + ". " + pinLabels[index];
        return (kind(index) & PIN_KIND_MASK) == CROSSED_ENTRANCE ? CompanionSkin.DONE + label : label;
    }

    private void showStep() {
        if (pressing) return;
        say(step, menu.step, true); // the route, in the cursor's gold
        if (!menu.step.equals(stepFit) || step.getMaxLines() != stepLines) requestLayout(); // fitCaption counts its lines
        routeLine.setVisibility(menu.step.isEmpty() ? GONE : VISIBLE);
        bearing.setVisibility(!menu.step.isEmpty() && menu.bearing >= 0 ? VISIBLE : GONE);
        bearing.point(menu.bearing);
        // A screen reader hears the drawn mark as the glyph it replaces.
        step.setContentDescription(menu.step.isEmpty() ? null : menu.bearing == ARRIVED ? CompanionSkin.DONE + menu.step
                : menu.bearing >= 0 && menu.bearing < SAID_BEARINGS.length ? SAID_BEARINGS[menu.bearing] + menu.step : null);
    }

    // Eighths of a turn clockwise from east, as native CompanionMapSnapshot::bearing counts them.
    private static final String[] SAID_BEARINGS = {"→ ", "↘ ", "↓ ", "↙ ", "← ", "↖ ", "↑ ", "↗ "};

    void show(Snapshot next) {
        int key = next.location, x = next.x, y = next.y;
        Bitmap art = next.art;
        boolean changedRoom = key != location;
        boolean resized = art == null || image == null || art.getWidth() != image.getWidth() || art.getHeight() != image.getHeight();
        boolean moved = !changedRoom && x >= 0 && (x != markerX || y != markerY);
        boolean wasSelecting = padBrowsing;
        boolean wasChoosing = choosing();
        if (changedRoom || art == null) clearSelection();
        if (!next.area.equals(area)) requestLayout(); // the caption refits the new place in onMeasure
        area = next.area;
        location = key;
        image = art;
        markerX = x;
        markerY = y;
        markerFacing = next.facing;
        pins = next.pins;
        pinTags = next.pinTags;
        pinLabels = next.pinLabels;
        int doors = 0;
        while (doors < pinLabels.length && (kind(doors) & PIN_KIND_MASK) != CHEST) ++doors;
        doorCount = doors;
        menu = next;
        if (!choosing() && selectedChoice >= doorCount) clearSelection();
        if (changedRoom && isPreview() && wasSelecting) {
            padBrowsing = true;
            if (doorCount > 0) {
                selectedChoice = 0;
                chart.revealAfterPlace = 0; // once the new preview is laid out
            }
        }
        if (wasChoosing && !choosing()) clearSelection();
        if (scale == 0) return;
        render(changedRoom);
        if (resized || changedRoom) chart.requestLayout();
        else if (moved) chart.follow();
        else chart.invalidate();
    }

    // Fills the caption and the column from the last snapshot. Rows are rebuilt only when they change.
    private void render(boolean changedRoom) {
        if (scale == 0) return;
        say(place, area, false);
        showStep();
        showHint();

        boolean preview = isPreview(), world = world();
        int[] destinations = menu.destinations;
        boolean rows = rowsHeld || changedRoom || !Arrays.equals(menu.actions, shownActions) || !Arrays.equals(menu.labels, shownLabels) ||
                !Arrays.equals(menu.chambers, shownChambers) || !Arrays.equals(destinations, shownDestinations) ||
                menu.pictures != shownPictures || preview != shownPreview;
        // Pins come and go on the world chart as the party walks: only the legend is rebuilt then, so a
        // held action button stays under its finger. A pin's action and kind count, not just its name.
        boolean legend = !Arrays.equals(pinLabels, shownPins) || !Arrays.equals(pins, shownMarkers);
        if ((rows || legend && heldRole == HELD_PIN) && pressing && !changedRoom && heldStays()) {
            // Rebuilding would cancel a press whose row is still there: it waits for the finger.
            rowsHeld = true;
            rows = legend = false;
        }
        if (!rows && legend) {
            shownPins = pinLabels;
            shownMarkers = pins;
            if (!choosing()) {
                for (View row : legendRows) list.removeView(row);
                legendRows.clear();
                buildLegend();
            }
        }
        if (rows) {
            rowsHeld = false;
            int focused = choosing() && padBrowsing && selectedChoice >= 0 && selectedChoice + 1 < shownActions.length
                    ? shownActions[selectedChoice + 1] : 0;
            boolean wasChoosing = isPicker(shownActions);
            int wasCurrent = currentDestination;
            shownActions = menu.actions;
            shownLabels = menu.labels;
            shownChambers = menu.chambers;
            shownDestinations = destinations;
            shownPictures = menu.pictures;
            shownPins = pinLabels;
            shownMarkers = pins;
            shownPreview = preview;
            buildRows();
            // Only a picker that stays open keeps its scroll; a closed one leaves End route at the top.
            if (!wasChoosing || !choosing() || changedRoom) scroll.scrollTo(0, 0);
            if (choosing() && padBrowsing) {
                selectedChoice = -1;
                for (int i = 1; i < menu.actions.length; ++i)
                    if (menu.actions[i] == focused) selectedChoice = i - 1;
                // A focus that survives appended results keeps the scroll; a new one is brought into view.
                if (selectedChoice >= 0 && wasChoosing && !changedRoom) updateSelection();
                else if (choiceCount() > 0) selectChoice(selectedChoice >= 0 ? selectedChoice : Math.max(0, currentDestination));
            } else if (choosing() && currentDestination >= 0 && (!wasChoosing || changedRoom || wasCurrent < 0)) {
                // When the picker opens or its current destination first appears; later results keep the scroll.
                revealChoice(currentDestination);
            }
            // A route's guided pin is not scrolled to in the legend: End route, its first action, would
            // scroll out under the caption whenever the list overflows (T9.c7, five legend rows and Center).
            // The chart marks the guided pin; the pad still reveals any row it focuses.
        }
        guidePin = guidedPin();
        updateSelection();
        live.setVisibility(preview ? VISIBLE : GONE);
        for (View button : new View[]{zoomOut, zoomIn}) button.setVisibility(world && !preview ? VISIBLE : GONE);
        if (world != shownWorld) {
            shownWorld = world;
            chart.requestLayout();
        }
        updateButtons();
    }

    private void showHint() {
        String value = menu.hint;
        hint.setVisibility(value.isEmpty() ? GONE : VISIBLE);
        if (!value.isEmpty()) say(hint, value, false);
    }

    private void buildRows() {
        list.removeAllViews();
        pickerChoices.clear();
        legendRows.clear();
        currentDestination = -1;
        int[] actions = menu.actions;
        boolean choosing = choosing();
        // Actions: every button, or a picker's Back.
        for (int i = 0; i < actions.length && (i == 0 || !choosing); ++i) {
            final int id = actions[i];
            final String label = menu.labels[i];
            TextView button = text(true, small);
            button.setTag(id);
            button.setContentDescription(label);
            CompanionTouch.hostPress(button, CompanionMapPanel::snapshot, seen -> held(label, HELD_ACTION, id), seen -> {
                release();
                request(seen, id);
            }, this::release);
            list.addView(button, -1, -2);
        }
        if (choosing) {
            ChamberPickerView chamber = null;
            for (int i = 1; i < actions.length; ++i) {
                final int id = actions[i];
                final String label = menu.labels[i];
                View row;
                if (menu.destinations.length > 0) {
                    int offset = (i - 1) * PIN_FIELDS;
                    int picture = menu.destinations[offset];
                    int flags = menu.destinations[offset + 4];
                    if (chamber == null || picture != menu.destinations[offset - PIN_FIELDS]) {
                        chamber = new ChamberPickerView(getContext(), skin, menu.pictures, picture, menu.chambers[picture],
                                (flags & CHEST_DESTINATION) != 0);
                        list.addView(chamber, -1, -2);
                    }
                    boolean current = (flags & CURRENT_DESTINATION) != 0;
                    if (current) currentDestination = i - 1;
                    // The chest name beside the picture and its pin both take the press rule.
                    row = chamber.addDestination(menu.destinations[offset + 1], menu.destinations[offset + 2],
                            menu.destinations[offset + 3], current, label, v -> choice(v, label, id));
                } else {
                    TextView choice = text(true, small);
                    say(choice, label, false);
                    choice.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                    final int w = 64, h = 48, start = (i - 1) * w * h;
                    if (menu.pictures != null && start + w * h <= menu.pictures.length) {
                        short[] tile = Arrays.copyOfRange(menu.pictures, start, start + w * h);
                        Bitmap bitmap = Bitmap.createBitmap(CompanionSkin.colors(tile), w, h, Bitmap.Config.ARGB_8888);
                        BitmapDrawable picture = new BitmapDrawable(getResources(), bitmap);
                        picture.setFilterBitmap(false);
                        picture.setBounds(0, 0, w * small, h * small);
                        choice.setCompoundDrawables(null, picture, null, null);
                        choice.setGravity(Gravity.CENTER);
                    }
                    if (label.startsWith(CompanionSkin.DONE)) currentDestination = i - 1;
                    list.addView(choice, -1, -2);
                    choice(choice, label, id);
                    row = choice;
                }
                pickerChoices.add(row);
            }
            return;
        }
        buildLegend();
    }

    private void buildLegend() {
        // The pin legend: each doorway, entrance and chest on the chart. A list below a gap, not
        // framed as the actions are: a row is framed only while held or chosen, within its own bounds.
        for (int i = 0; i < pinLabels.length; ++i) {
            final int index = i;
            final String label = legendLabel(index);
            final int pinKind = kind(index), action = pins[4 * index + 3];
            TextView row = text(true, small);
            row.setBackground(skin.new Cell(8 * small, false));
            row.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            row.setTag(label);
            CompanionTouch.hostPress(row, CompanionMapPanel::snapshot, seen -> held(label, HELD_PIN, action), seen -> {
                release();
                clearSelection();
                sendPin(seen, pinKind, action);
            }, this::release);
            legendRows.add(row);
            LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(-1, -2);
            if (i == 0 && list.getChildCount() > 0) at.topMargin = 6 * scale; // set apart from the actions
            list.addView(row, at);
        }
    }

    // A picker row: held, it names itself on the caption line; released over it, it chooses.
    private void choice(View row, String label, int id) {
        CompanionTouch.hostPress(row, CompanionMapPanel::snapshot, seen -> held(label, HELD_CHOICE, id), seen -> {
            release();
            request(seen, id);
        }, this::release);
    }

    // Labels follow pad browsing: its shortcut names each button.
    private void labelButtons() {
        boolean choosing = choosing();
        for (int i = 0; i < list.getChildCount(); ++i) {
            View child = list.getChildAt(i);
            if (!(child instanceof TextView) || !(child.getTag() instanceof Integer)) continue;
            int id = (Integer) child.getTag();
            String label = child.getContentDescription().toString(); // the label it was built with
            String key = !padBrowsing ? null : i == 0 && !choosing ? "Y" : choosing ? null :
                    id == OPEN_SERVICES ? "R1" : id == OPEN_CHESTS ? "X" : id == OPEN_UNEXPLORED ? "L1" : null;
            say((TextView) child, key == null ? label : "(" + key + ") " + label, false);
        }
        for (View row : legendRows) {
            int index = legendRows.indexOf(row);
            say((TextView) row, (String) row.getTag(), index == selectedChoice && !choosing);
        }
    }

    private boolean has(int action) {
        for (int i = choosing() ? menu.actions.length : 0; i < menu.actions.length; ++i)
            if (menu.actions[i] == action) return true;
        return false;
    }

    private boolean choosing() { return isPicker(menu.actions); }

    private static boolean opensPicker(int action) {
        return action == OPEN_JUNCTIONS || action == OPEN_CHESTS || action == OPEN_UNEXPLORED || action == OPEN_SERVICES;
    }

    private int choiceCount() { return choosing() ? pickerChoices.size() : doorCount; }

    private boolean isPreview() { return location < 0 && image != null; }

    private boolean world() {
        int key = location < 0 ? ~location : location;
        return (key >>> 16) == 2 && image != null;
    }

    private void returnToParty(int seen) {
        clearSelection();
        if (choosing()) CompanionView.requestMap(seen, location, CLOSE_JUNCTIONS);
        else if (isPreview()) CompanionView.requestMap(seen, location, 0);
    }

    private void toggleSelection() {
        if (padBrowsing) returnToParty(snapshot());
        else if (choiceCount() > 0) selectChoice(Math.max(0, currentDestination));
        else if (menu.actions.length > 0) {
            padBrowsing = true;
            updateSelection();
        }
    }

    private int guidedPin() {
        int guided = -1;
        for (int i = 0; i < pinLabels.length; ++i)
            if ((kind(i) & GUIDE_PIN) != 0) guided = i;
        return guided;
    }

    private void selectChoice(int index) {
        padBrowsing = true;
        selectedChoice = index;
        updateSelection();
        revealChoice(index);
    }

    private void revealChoice(int index) {
        if (index < 0) return;
        if (!choosing()) {
            if (index < legendRows.size()) {
                reveal(legendRows.get(index));
                chart.revealPin(index); // a legend row is its pin: bring the pin into a panned chart's view
            }
            return;
        }
        if (index >= pickerChoices.size()) return;
        View target = pickerChoices.get(index);
        if (menu.destinations.length > 0 && target.getParent() != null && target.getParent().getParent() instanceof ChamberPickerView)
            ((ChamberPickerView) target.getParent().getParent()).revealDestination(target, scroll);
        else reveal(target);
    }

    private void reveal(View row) {
        row.post(() -> row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true));
    }

    void clearSelection() {
        axisDirection = 0;
        if (!padBrowsing) return;
        padBrowsing = false;
        selectedChoice = -1;
        updateSelection();
    }

    private void updateSelection() {
        if (scale == 0) return;
        labelButtons();
        for (int i = 0; i < pickerChoices.size(); ++i) mark(pickerChoices.get(i), i == selectedChoice);
        for (int i = 0; i < legendRows.size(); ++i) mark(legendRows.get(i), i == selectedChoice && !choosing());
        chart.invalidate();
    }

    private static void mark(View row, boolean chosen) {
        row.setSelected(chosen);
        if (row.getBackground() instanceof CompanionSkin.Cell) ((CompanionSkin.Cell) row.getBackground()).mark(chosen, false, false);
    }

    private void moveChoice(int direction, boolean vertical) {
        int count = choiceCount();
        if (count == 0) return;
        int[] spots = menu.destinations;
        if (!choosing() || spots.length == 0 || selectedChoice < 0) {
            selectChoice((selectedChoice + direction + count) % count);
            return;
        }
        int picture = spots[selectedChoice * PIN_FIELDS];
        int first = selectedChoice, end = first + 1;
        while (first > 0 && spots[(first - 1) * PIN_FIELDS] == picture) --first;
        while (end < count && spots[end * PIN_FIELDS] == picture) ++end;
        if (vertical) {
            if (menu.chambers.length == 1) return;
            int next = direction > 0 ? end % count : (first + count - 1) % count;
            while (next > 0 && spots[(next - 1) * PIN_FIELDS] == spots[next * PIN_FIELDS]) --next;
            selectChoice(next);
        } else {
            int size = end - first;
            selectChoice(first + (selectedChoice - first + direction + size) % size);
        }
    }

    // Each key the Map takes runs a waiting rebuild first (flushRows); a key it leaves to the game does not.
    boolean controllerKey(int key) {
        int count = choiceCount();
        int seen = snapshot();
        if (key == KeyEvent.KEYCODE_BUTTON_THUMBR && (count > 0 || menu.actions.length > 0 || isPreview())) {
            flushRows();
            count = choiceCount();
            seen = snapshot();
            if (count == 0 && (isPreview() || choosing())) returnToParty(seen);
            else toggleSelection();
            return true;
        }
        if (!padBrowsing) return false;
        switch (key) {
        case KeyEvent.KEYCODE_BUTTON_R1:
            if (!has(OPEN_SERVICES)) return false;
            flushRows();
            CompanionView.requestMap(seen, location, OPEN_SERVICES);
            return true;
        case KeyEvent.KEYCODE_BUTTON_L1:
            if (!has(OPEN_UNEXPLORED)) return false;
            flushRows();
            CompanionView.requestMap(seen, location, OPEN_UNEXPLORED);
            return true;
        case KeyEvent.KEYCODE_BUTTON_X:
            if (!has(OPEN_CHESTS)) return false;
            flushRows();
            CompanionView.requestMap(seen, location, OPEN_CHESTS);
            return true;
        case KeyEvent.KEYCODE_BUTTON_Y:
            if (menu.actions.length == 0) return false;
            flushRows();
            CompanionView.requestMap(seen, location, menu.actions[0]);
            if (!choosing() && !opensPicker(menu.actions[0])) clearSelection();
            return true;
        case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_DPAD_UP:
            flushRows();
            moveChoice(-1, key == KeyEvent.KEYCODE_DPAD_UP);
            return true;
        case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_DPAD_DOWN:
            flushRows();
            moveChoice(1, key == KeyEvent.KEYCODE_DPAD_DOWN);
            return true;
        case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER:
            flushRows();
            if (choosing() && selectedChoice >= 0) {
                CompanionView.requestMap(seen, location, menu.actions[1 + selectedChoice]);
                clearSelection();
            } else if (selectedChoice >= 0) activatePin(seen, selectedChoice);
            else returnToParty(seen);
            return true;
        case KeyEvent.KEYCODE_BUTTON_B:
            flushRows();
            returnToParty(seen);
            return true;
        default: return false;
        }
    }

    boolean browsing() { return padBrowsing; }

    boolean controllerMotion(MotionEvent event) {
        if (!padBrowsing) return false;
        float x = event.getAxisValue(MotionEvent.AXIS_HAT_X), y = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (x == 0 && y == 0) {
            x = event.getAxisValue(MotionEvent.AXIS_X);
            y = event.getAxisValue(MotionEvent.AXIS_Y);
        }
        boolean vertical = Math.abs(y) > Math.abs(x);
        float axis = vertical ? y : x;
        int direction = axis > .55f ? 1 : axis < -.55f ? -1 : 0;
        int held = vertical && choosing() && menu.destinations.length > 0 ? 2 * direction : direction;
        if (held != axisDirection && direction != 0) {
            flushRows();
            moveChoice(direction, vertical);
        }
        axisDirection = held;
        // Browsing owns the stick and D-pad: CompanionGame passes the game a centred copy (D6).
        return true; // was direction != 0: a 40% push walked the party while browsing
    }

    private int kind(int index) { return pins[4 * index + 2]; }

    // The tag native gave a pin (CompanionMapSnapshot::tags).
    private String pinTag(int index) { return index < pinTags.length ? tagText(pinTags[index]) : ""; }

    // A sent tag as drawn: none, a number, or LETTER_TAG + i for the letter 'A' + i.
    static String tagText(int tag) {
        if (tag == 0) return "";
        return tag >= LETTER_TAG ? Character.toString((char) ('A' + tag - LETTER_TAG)) : Integer.toString(tag);
    }

    private void activatePin(int seen, int index) {
        if (image == null || index >= pinLabels.length) return;
        sendPin(seen, kind(index), pins[4 * index + 3]);
    }

    private void sendPin(int seen, int pinKind, int action) {
        if ((pinKind & PIN_KIND_MASK) == WORLD_ENTRANCE) clearSelection();
        CompanionView.requestMap(seen, location, action);
    }

    private boolean hasPartyMarker() {
        return image != null && markerX >= 0 && markerY >= 0;
    }

    private void centerOnParty() {
        if (!hasPartyMarker()) return;
        viewport.centerX = markerX + .5f;
        viewport.centerY = markerY + .5f;
    }

    private void updateButtons() {
        // Center on party shows on the world and in a live room whose art pans; the zoom buttons stay world-only.
        boolean preview = isPreview(), world = world();
        locate.setVisibility(!preview && (world || chart.pans()) ? VISIBLE : GONE);
        zoomRow.setVisibility(preview || world || locate.getVisibility() == VISIBLE ? VISIBLE : GONE);
        enable(locate, hasPartyMarker() && chart.pans());
        enable(zoomOut, image != null && viewport.zoom > 1);
        enable(zoomIn, image != null && viewport.zoom < MAX_ZOOM);
    }

    private void enable(View button, boolean enabled) {
        button.setEnabled(enabled);
        button.setAlpha(enabled ? 1f : .4f);
    }

    // Drawn marks for what the game font has no glyph for.
    private final class Mark extends View {
        static final int ARROW = 0, RING = 1, MINUS = 2, PLUS = 3;
        private final int kind;
        private int direction = -1;
        private final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path shape = new Path();

        Mark(Context context, int kind) {
            super(context);
            this.kind = kind;
        }

        void point(int bearing) {
            if (bearing == direction) return;
            direction = bearing;
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f, cy = getHeight() / 2f, u = scale;
            ink.setStyle(Paint.Style.FILL);
            ink.setColor(skin.palette[1]);
            if (kind == ARROW && direction == ARRIVED) {
                // A tick: the route's goal is reached.
                ink.setStyle(Paint.Style.STROKE);
                ink.setStrokeWidth(2 * u);
                ink.setStrokeCap(Paint.Cap.SQUARE);
                ink.setColor(CompanionSkin.GOLD);
                shape.rewind();
                shape.moveTo(cx - 3.5f * u, cy);
                shape.lineTo(cx - u, cy + 2.5f * u);
                shape.lineTo(cx + 3.5f * u, cy - 2.5f * u);
                canvas.drawPath(shape, ink);
            } else if (kind == ARROW && direction >= 0) {
                canvas.save();
                canvas.translate(cx, cy);
                canvas.rotate(direction * 45f);
                shape.rewind();
                shape.moveTo(4.5f * u, 0);
                shape.lineTo(-.5f * u, -4 * u);
                shape.lineTo(-.5f * u, -1.5f * u);
                shape.lineTo(-4.5f * u, -1.5f * u);
                shape.lineTo(-4.5f * u, 1.5f * u);
                shape.lineTo(-.5f * u, 1.5f * u);
                shape.lineTo(-.5f * u, 4 * u);
                shape.close();
                ink.setColor(CompanionSkin.GOLD);
                canvas.drawPath(shape, ink);
                canvas.restore();
            } else if (kind == RING) {
                ink.setStyle(Paint.Style.STROKE);
                ink.setStrokeWidth(1.5f * small);
                canvas.drawCircle(cx, cy, 4 * small, ink);
                ink.setStyle(Paint.Style.FILL);
                canvas.drawCircle(cx, cy, 1.5f * small, ink);
            } else if (kind == MINUS || kind == PLUS) {
                canvas.drawRect(cx - 4 * small, cy - small, cx + 4 * small, cy + small, ink);
                if (kind == PLUS) canvas.drawRect(cx - small, cy - 4 * small, cx + small, cy + 4 * small, ink);
            }
        }
    }

    private final class Chart extends View {
        private static final int CHEST_TIP_DP = 22;
        private final RectF bounds = new RectF();
        private final RectF visibleMap = new RectF();
        private final Paint paint = new Paint();
        private final Path heading = new Path();
        private final Path routeTick = new Path(), street = new Path();
        private final GestureDetector drag;
        private final ScaleGestureDetector pinch;
        private final SparseArray<Bitmap> glyphs = new SparseArray<>();
        private final Rect glyphTo = new Rect();
        private float fit, scale, pinched = 1;
        private int downSnapshot, downAction, downTurn; // a tap on a replaced chart is refused natively

        Chart(Context context) {
            super(context);
            paint.setFilterBitmap(false);
            heading.moveTo(12, 0);
            heading.lineTo(-8, -8);
            heading.lineTo(-4, 0);
            heading.lineTo(-8, 8);
            heading.close();
            routeTick.moveTo(0, 0);
            routeTick.lineTo(-7, -4.5f);
            routeTick.lineTo(-7, 4.5f);
            routeTick.close();
            drag = new GestureDetector(context, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent event) {
                    downSnapshot = snapshot();
                    downTurn = CompanionTouch.hostTurn();
                    int hit = pinAt(event.getX(), event.getY());
                    downAction = hit >= 0 ? pins[4 * hit + 3] : 0;
                    return true;
                }

                // A chart pin keeps its one-tap pick: the pin under the finger at lift, if it went down there.
                @Override public boolean onSingleTapUp(MotionEvent event) {
                    int hit = pinAt(event.getX(), event.getY());
                    boolean same = hit >= 0 && pins[4 * hit + 3] == downAction;
                    if (same && downSnapshot != 0 && CompanionTouch.sameHostTurn(downTurn)) {
                        clearSelection();
                        activatePin(downSnapshot, hit);
                    }
                    return same;
                }

                @Override public boolean onScroll(MotionEvent down, MotionEvent move, float dx, float dy) {
                    if (!pans()) return false; // a room drags as the world chart does
                    panBy(dx, dy);
                    return true;
                }
            });
            drag.setIsLongpressEnabled(false);
            drag.setOnDoubleTapListener(null);
            // Pinching moves the zoom one whole step at a time.
            pinch = new ScaleGestureDetector(context, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                @Override public boolean onScaleBegin(ScaleGestureDetector detector) {
                    pinched = 1;
                    return world();
                }

                @Override public boolean onScale(ScaleGestureDetector detector) {
                    pinched *= detector.getScaleFactor();
                    if (pinched >= 1.4f || pinched <= 1 / 1.4f) {
                        zoomTo(viewport.zoom + (pinched > 1 ? 1 : -1), detector.getFocusX(), detector.getFocusY());
                        pinched = 1;
                    }
                    return true;
                }
            });
            pinch.setQuickScaleEnabled(false);
            pinch.setStylusScaleEnabled(false);
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            if (scale > 0) {
                if (world()) pinch.onTouchEvent(event);
                drag.onTouchEvent(event);
            }
            return true;
        }

        // The smallest scale that leaves no empty band beside the art, a fraction when it falls between
        // whole steps: rooms and the world chart alike. was the largest integer scale showing the whole art.
        private float fitting(int width, int height) {
            return Math.max((float) width / image.getWidth(), (float) height / image.getHeight());
        }

        // Whether the art runs past the view, so a drag or the party's walk can move it.
        boolean pans() {
            return image != null && scale > 0 && (image.getWidth() * scale > getWidth() + .5f
                    || image.getHeight() * scale > getHeight() + .5f);
        }

        // The whole area left of the column; place() centres the art in it.
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            setMeasuredDimension(MeasureSpec.getSize(widthSpec), MeasureSpec.getSize(heightSpec));
        }

        @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            place();
        }

        void zoomTo(int step, float focusX, float focusY) {
            if (scale <= 0 || !world()) return;
            int next = Math.max(1, Math.min(MAX_ZOOM, step));
            if (next == viewport.zoom) return;
            // Keep the chart pixel under the focus there after the step.
            float x = (focusX - bounds.left) / scale, y = (focusY - bounds.top) / scale;
            float after = fit * next;
            viewport.zoom = next;
            scale = after; // clamp against the new step
            viewport.centerX = clampCenter(x - (focusX - getWidth() / 2f) / after, image.getWidth(), getWidth());
            viewport.centerY = clampCenter(y - (focusY - getHeight() / 2f) / after, image.getHeight(), getHeight());
            place();
            updateButtons();
        }

        // Moves the chart only on an axis it scrolls along where the marker would leave the view.
        void follow() {
            if (!pans() || !hasPartyMarker()) {
                invalidate();
                return;
            }
            float x = chartX(markerX), y = chartY(markerY);
            float marginX = getWidth() * .15f, marginY = getHeight() * .15f;
            boolean moveX = image.getWidth() * scale > getWidth() + .5f && (x < marginX || x > getWidth() - marginX);
            boolean moveY = image.getHeight() * scale > getHeight() + .5f && (y < marginY || y > getHeight() - marginY);
            if (!moveX && !moveY) {
                invalidate();
                return;
            }
            if (moveX) viewport.centerX = markerX + .5f;
            if (moveY) viewport.centerY = markerY + .5f;
            place();
        }

        int revealAfterPlace = -1; // a pin the next `place()` brings into view

        // Pans just enough, on each axis the art scrolls along, to put pin `i` inside the view's margins.
        void revealPin(int i) {
            if (!pans() || i < 0 || 4 * i + 1 >= pins.length) return;
            float marginX = getWidth() * .15f, marginY = getHeight() * .15f;
            float x = chartX(pins[4 * i]), y = chartY(pins[4 * i + 1]);
            float dx = x < marginX ? x - marginX : x > getWidth() - marginX ? x - (getWidth() - marginX) : 0;
            float dy = y < marginY ? y - marginY : y > getHeight() - marginY ? y - (getHeight() - marginY) : 0;
            if (dx == 0 && dy == 0) return;
            panBy(dx, dy);
        }

        // Pans by view pixels from where the art shows and stores a centre it can reach, so an edge leaves no dead zone.
        private void panBy(float dx, float dy) {
            int w = getWidth(), h = getHeight();
            viewport.centerX = clampCenter(clampCenter(viewport.centerX, image.getWidth(), w) + dx / scale, image.getWidth(), w);
            viewport.centerY = clampCenter(clampCenter(viewport.centerY, image.getHeight(), h) + dy / scale, image.getHeight(), h);
            place();
        }

        private float clampCenter(float center, int size, int available) {
            float half = available / (2 * scale);
            if (size * scale <= available) return size / 2f;
            return Math.max(half, Math.min(size - half, center));
        }

        void place() {
            int w = getWidth(), h = getHeight();
            if (image == null || w == 0 || h == 0) {
                scale = 0;
                bounds.setEmpty();
            } else {
                fit = fitting(w, h);
                if (!world()) viewport.zoom = 1;
                else if (viewport.zoom == 0) viewport.zoom = 1; // the world chart opens covering its slot; zoom steps from there
                scale = fit * viewport.zoom;
                if (viewport.centerX < 0) { // a new place opens on the party, or the art's middle without one
                    viewport.centerX = image.getWidth() / 2f;
                    viewport.centerY = image.getHeight() / 2f;
                    centerOnParty();
                }
                // Clamped for this layout only: the stored centre outlives the view, and a passing layout
                // (a reattach measures before its insets land) must not move the player's view.
                float centerX = clampCenter(viewport.centerX, image.getWidth(), w);
                float centerY = clampCenter(viewport.centerY, image.getHeight(), h);
                // Whole pixels, so the still art never shimmers.
                float left = Math.round(w / 2f - centerX * scale);
                float top = Math.round(h / 2f - centerY * scale);
                bounds.set(left, top, left + image.getWidth() * scale, top + image.getHeight() * scale);
            }
            visibleMap.set(bounds);
            visibleMap.intersect(0, 0, w, h);
            updateButtons(); // Center on party follows whether the art pans
            invalidate();
            if (revealAfterPlace >= 0 && scale != 0) {
                int pin = revealAfterPlace;
                revealAfterPlace = -1;
                revealPin(pin);
            }
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            super.onLayout(changed, l, t, r, b);
            place();
        }

        // The pin nearest the point, within 24 dp, or -1.
        private int pinAt(float x, float y) {
            float nearest = CompanionSkin.dp(getContext(), 24);
            int hit = -1;
            int hiddenExit = offscreenExit();
            for (int i = 0; i < pinLabels.length; ++i) {
                if (i == hiddenExit) continue;
                float distance = (float) Math.hypot(pinX(i) - x, pinY(i) - y);
                if (distance < nearest) {
                    nearest = distance;
                    hit = i;
                }
            }
            return hit;
        }

        private float chartX(int x) { return bounds.left + (x + .5f) * scale; }
        private float chartY(int y) { return bounds.top + (y + .5f) * scale; }

        private int offscreenExit() {
            if (guidePin < 0 || guidePin >= pinLabels.length || (kind(guidePin) & GUIDED_EXIT) == 0) return -1;
            return visibleMap.contains(chartX(pins[4 * guidePin]), chartY(pins[4 * guidePin + 1])) ? -1 : guidePin;
        }

        // Keep a visible edge doorway's letter and selection ring inside the
        // touch surface. Hit testing uses the same center as the drawing.
        private float pinX(int i) {
            float x = chartX(pins[4 * i]);
            if (i >= doorCount || x < 0 || x >= getWidth()) return x;
            float margin = 6 * CompanionSkin.dp(getContext(), 2);
            return Math.max(margin, Math.min(x, getWidth() - margin));
        }

        private float pinY(int i) {
            float y = chartY(pins[4 * i + 1]);
            if (i >= doorCount || y < 0 || y >= getHeight()) return y;
            float unit = CompanionSkin.dp(getContext(), 2);
            return Math.max(9 * unit, Math.min(y, getHeight() - 3 * unit));
        }

        // A pin's letter or number in the game font, centred on x with its baseline at y.
        private void drawTag(Canvas canvas, String tag, float x, float y, int size) {
            float left = x - skin.wordWidth(tag) * size / 2f;
            for (int i = 0; i < tag.length(); ++i) {
                char code = tag.charAt(i);
                Bitmap glyph = glyphs.get(code);
                if (glyph == null) {
                    glyph = skin.glyph(code, null);
                    glyphs.put(code, glyph);
                }
                int l = Math.round(left);
                glyphTo.set(l, Math.round(y) - 8 * size, l + 8 * size, Math.round(y));
                canvas.drawBitmap(glyph, null, glyphTo, paint);
                left += skin.wordWidth(Character.toString(code)) * size;
            }
        }

        // `goal` draws only the guided pin, which sits over the route line; otherwise all the others.
        private void drawChests(Canvas canvas, boolean goal) {
            float u = CompanionSkin.dp(getContext(), 2);
            int size = Math.max(1, Math.round(5 * u / 8));
            for (int i = doorCount; i < pinLabels.length; ++i) {
                if ((i == guidePin) != goal) continue;
                float x = pinX(i), y = pinY(i);
                if ((kind(i) & GUIDE_PIN) != 0) {
                    paint.setColor(0xff402218);
                    canvas.drawCircle(x, y, 9 * u, paint);
                    paint.setColor(0xffffbf47);
                    canvas.drawCircle(x, y, 8 * u, paint);
                }
                paint.setColor(0xff22190e);
                canvas.drawRect(x - 6 * u, y - 5 * u, x + 6 * u, y + 4 * u, paint);
                paint.setColor(0xffedbc61);
                canvas.drawRect(x - 5 * u, y - 4 * u, x + 5 * u, y - 1 * u, paint);
                canvas.drawRect(x - 5 * u, y, x + 5 * u, y + 3 * u, paint);
                paint.setColor(0xffffffff);
                canvas.drawRect(x - u, y - 2 * u, x + u, y + u, paint);
                String number = pinTag(i);
                if (!number.isEmpty()) {
                    float half = skin.wordWidth(number) * size / 2f + u;
                    paint.setColor(0xff22190e);
                    canvas.drawRect(x - half, y - 6 * u - 8 * size, x + half, y - 5 * u, paint);
                    paint.setColor(0xffffffff);
                    drawTag(canvas, number, x, y - 5.5f * u, size);
                }
            }
        }

        private void drawDoorways(Canvas canvas, int hiddenExit, boolean goal) {
            float u = CompanionSkin.dp(getContext(), 2);
            int size = Math.max(1, Math.round(5 * u / 8));
            for (int i = 0; i < doorCount; ++i) {
                if (i == hiddenExit || (i == guidePin) != goal) continue;
                float x = pinX(i), y = pinY(i);
                boolean exit = (kind(i) & GUIDED_EXIT) != 0;
                if (i == guidePin && !exit) {
                    paint.setColor(0xff402218);
                    canvas.drawCircle(x, y - 3 * u, 8 * u, paint);
                    paint.setColor(0xffffbf47);
                    canvas.drawCircle(x, y - 3 * u, 7 * u, paint);
                }
                if (i == selectedChoice && !choosing()) {
                    paint.setColor(0xffffdd74);
                    canvas.drawRect(x - 6 * u, y - 9 * u, x + 6 * u, y + 3 * u, paint);
                }
                int kind = kind(i) & PIN_KIND_MASK;
                boolean entry = kind == ENTRANCE || kind == CROSSED_ENTRANCE;
                boolean crossed = kind == CROSSED || kind == CROSSED_ENTRANCE;
                // A lintel and two jambs, with the threshold on the event tile.
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 5 * u, y - 8 * u, x + 5 * u, y + 2 * u, paint);
                paint.setColor(exit ? skin.palette[13] : entry ? 0xff9cf3ae : crossed ? 0xffccbddc : 0xff83d9f3);
                canvas.drawRect(x - 4 * u, y - 7 * u, x + 4 * u, y + u, paint);
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 2.75f * u, y - 5.5f * u, x + 2.75f * u, y + u, paint);
                if (crossed) {
                    // Close the sill, with a tick beside the letter.
                    paint.setColor(0xffffffff);
                    canvas.drawRect(x - 4 * u, y, x + 4 * u, y + u, paint);
                    paint.setStrokeWidth(1.3f * u);
                    canvas.drawLine(x + u, y - 7 * u, x + 2.5f * u, y - 5.5f * u, paint);
                    canvas.drawLine(x + 2.5f * u, y - 5.5f * u, x + 5.5f * u, y - 8.5f * u, paint);
                }
                String tag = pinTag(i);
                if (!tag.isEmpty()) drawTag(canvas, tag, x, y + u / 2, size);
            }
        }

        private void drawChestBearing(Canvas canvas, float density) {
            if (guidePin < 0 || guidePin >= pinLabels.length || (kind(guidePin) & CHEST_BEARING) == 0) return;
            // Use the chart positions even when zoom clips the target or its icon is inset.
            int dx = pins[4 * guidePin] - markerX, dy = pins[4 * guidePin + 1] - markerY;
            if (dx == 0 && dy == 0) return;
            canvas.rotate((float) Math.toDegrees(Math.atan2(dy, dx)));
            // Draw closer to the party on the final steps.
            float distanceDp = (float) Math.hypot(dx, dy) * scale / density;
            canvas.translate(Math.max(12, Math.min(CHEST_TIP_DP, distanceDp / 2)), 0);
            drawMarker(canvas, routeTick, skin.palette[13]); // Window red
        }

        private void drawEdgeArrow(Canvas canvas, int exit, float density) {
            float cx = visibleMap.centerX(), cy = visibleMap.centerY();
            float dx = chartX(pins[4 * exit]) - cx, dy = chartY(pins[4 * exit + 1]) - cy;
            // Intersect the ray from the visible map's center with its inset edge.
            // The 12 dp arrow and its outline stay on the chart even near a corner.
            float inset = 14 * density;
            float halfW = Math.max(0, visibleMap.width() / 2 - inset);
            float halfH = Math.max(0, visibleMap.height() / 2 - inset);
            float t = Math.min(dx == 0 ? Float.POSITIVE_INFINITY : halfW / Math.abs(dx),
                               dy == 0 ? Float.POSITIVE_INFINITY : halfH / Math.abs(dy));
            canvas.save();
            canvas.translate(cx + t * dx, cy + t * dy);
            canvas.rotate((float) Math.toDegrees(Math.atan2(dy, dx)));
            canvas.scale(density, density);
            drawMarker(canvas, heading, skin.palette[13]);
            canvas.restore();
        }

        private void drawMarker(Canvas canvas, Path shape, int fill) {
            paint.setStyle(Paint.Style.FILL_AND_STROKE);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setStrokeWidth(2);
            paint.setColor(skin.palette[3]);
            canvas.drawPath(shape, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(fill);
            canvas.drawPath(shape, paint);
        }

        @Override protected void onDraw(Canvas canvas) {
            if (bounds.isEmpty()) return;
            paint.setColor(0xffffffff);
            canvas.drawBitmap(image, null, bounds, paint);
            int[] walk = menu.walk;
            if (walk.length >= 2 && (guidePin < 0 || guidePin >= pinLabels.length || (kind(guidePin) & GUIDED_EXIT) == 0)) {
                // The current leg's end (a landing or takeoff) when later legs follow, else the walk's end.
                int end = menu.stop >= 0 && 2 * menu.stop + 1 < walk.length ? 2 * menu.stop : walk.length - 2;
                float x = chartX(walk[end]), y = chartY(walk[end + 1]);
                paint.setColor(0xff402218);
                canvas.drawCircle(x, y, CompanionSkin.dp(getContext(), 6), paint);
                paint.setColor(0xffffc15a);
                canvas.drawCircle(x, y, CompanionSkin.dp(getContext(), 4), paint);
            }
            int hiddenExit = offscreenExit();
            drawDoorways(canvas, hiddenExit, false);
            drawChests(canvas, false);
            // The line over the other pins and under its goal pin and the party, so its last stretch stays
            // in sight (C0025) and the goal's letter stays readable.
            if (walk.length >= 4) {
                street.rewind();
                street.moveTo(chartX(walk[0]), chartY(walk[1]));
                for (int i = 2; i + 1 < walk.length; i += 2) street.lineTo(chartX(walk[i]), chartY(walk[i + 1]));
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeJoin(Paint.Join.ROUND);
                paint.setStrokeWidth(CompanionSkin.dp(getContext(), 5));
                paint.setColor(0xff402218);
                canvas.drawPath(street, paint);
                paint.setStrokeWidth(CompanionSkin.dp(getContext(), 3));
                paint.setColor(0xffffc15a);
                canvas.drawPath(street, paint);
                paint.setStyle(Paint.Style.FILL);
            }
            drawDoorways(canvas, hiddenExit, true);
            drawChests(canvas, true);
            float density = getResources().getDisplayMetrics().density;
            if (hasPartyMarker()) {
                canvas.save();
                canvas.translate(chartX(markerX), chartY(markerY));
                canvas.scale(density, density);
                canvas.save();
                canvas.rotate(markerFacing * (360f / 65536));
                drawMarker(canvas, heading, skin.palette[1]);
                canvas.restore();
                drawChestBearing(canvas, density);
                canvas.restore();
            }
            if (hiddenExit >= 0) drawEdgeArrow(canvas, hiddenExit, density);
        }
    }
}
