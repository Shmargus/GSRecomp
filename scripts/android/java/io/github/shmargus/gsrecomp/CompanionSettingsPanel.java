package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.IntConsumer;
import java.util.function.IntSupplier;

// The Settings panel: the host's volume, Mute, Field puzzle hints and display settings on the battle kit, with
// the stock Settings menu a row away. The host owns every value (CompanionRequest Settings in android_display.h);
// this view draws the last values it sent and asks for the wanted one. A finger-down marks a control only; its
// lift on the same control acts, and a scroll never does. The volume bar previews while dragged and asks on lift.
final class CompanionSettingsPanel extends LinearLayout {
    // The request's action, CompanionSetting in android_display.h.
    static final int VOLUME = 1, MUTE = 2, FPS = 3, SHARP = 4, VSYNC = 5, MODE = 6, ASPECT = 7,
            PUZZLE_HINTS = 8, MENU = 9;

    enum Page {
        Root, Display, AspectRatio, Screen;

        Page parent() {
            return this == AspectRatio || this == Screen ? Display : Root;
        }
    }

    static final class DisplayState {
        final boolean fps, sharp, sharpLocked, vsync, aspectEnabled, puzzleHints;
        final int mode, aspect;
        final String[] modes, aspects;

        DisplayState(boolean fps, boolean sharp, boolean sharpLocked, boolean vsync,
                     int mode, int aspect, boolean aspectEnabled, boolean puzzleHints, String[] modes, String[] aspects) {
            this.fps = fps;
            this.sharp = sharp;
            this.sharpLocked = sharpLocked;
            this.vsync = vsync;
            this.mode = mode;
            this.aspect = aspect;
            this.aspectEnabled = aspectEnabled;
            this.puzzleHints = puzzleHints;
            this.modes = modes;
            this.aspects = aspects;
        }
    }

    private static final String TAG = "GSRSettings";
    private final CompanionSkin skin;
    private final CompanionKit.Tabs tabs;
    private final CompanionView.Selection selection; // the page shown (GameActivity keeps it)
    private final IntConsumer chooseScreen; // CompanionActivity.chooseCompanionScreen
    private DisplayState state;
    private CompanionActivity.Screens screens;
    private int volume = -1, maxVolume = 100;
    private boolean muted;
    private int scale, small, touch, paneWidth, paneHeight;
    // The body's text and row scale on every page: the panel's, less one per step while Root would scroll (not
    // below 3), chosen for the body's room `ladderRoom` (-1: choose again).
    private int step, ladderRoom = -1, captionFit = -1;
    // Root's group openers (Field puzzle hints, Display, View size), which share its spare height above them.
    private final List<View> groups = new ArrayList<>();
    private LinearLayout caption, list;
    private TextView title, back, level;
    private final List<TextView> tabButtons = new ArrayList<>(); // inert while the Screen page's rows are open
    private VolumeBar bar;
    private CompanionScrollView scroll;
    // Each body control's look from the values shown: run after every new value, never rebuilding a row.
    private final List<Runnable> marks = new ArrayList<>();

    CompanionSettingsPanel(Context context, CompanionSkin skin, CompanionKit.Tabs tabs,
                           CompanionView.Selection selection, IntConsumer chooseScreen) {
        super(context);
        this.skin = skin;
        this.tabs = tabs;
        this.selection = selection;
        this.chooseScreen = chooseScreen;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
    }

    // The Selection's page changed.
    void pageChanged() {
        if (scale != 0) render(); // Root's step stays (was step = 0: each page its own)
    }

    private Page page() { return selection.settings(); }

    // New sizes or aspects rebuild the page's rows; any other value only moves the marks.
    void showDisplay(DisplayState value) {
        boolean rows = (value == null) != (state == null) || value != null &&
                (!Arrays.equals(value.modes, state.modes) || !Arrays.equals(value.aspects, state.aspects));
        state = value;
        if (scale == 0) return;
        if (rows) ladderRoom = -1; // Root's rows changed: its step is chosen again
        if (rows) renderBody();
        else refresh();
    }

    // The screen chooser's rows (CompanionActivity owns them): the Companion screen row shows while offered.
    void screens(CompanionActivity.Screens rows) {
        screens = rows;
        if (scale != 0 && page() != Page.Root && page() != Page.AspectRatio) renderBody();
    }

    void show(int level, boolean mute, int maximum) {
        volume = level;
        muted = mute;
        maxVolume = Math.max(1, maximum);
        if (scale != 0) refresh();
    }

    @Override public void onVisibilityAggregated(boolean visible) {
        super.onVisibilityAggregated(visible);
        if (!visible && scroll != null) {
            scroll.cancelTap();
            bar.end();
        }
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = CompanionKit.fit(width, height);
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            step = 0;
            ladderRoom = -1;
            build();
        }
        fitCaption(width);
        super.onMeasure(widthSpec, heightSpec);
        // One body step for every page: Journal's ladder on Root (while it would scroll, the body's text and rows
        // step down a scale; what fits no step scrolls), chosen again only in another room (C0044), so Display,
        // Aspect ratio and Companion screen take Root's row height and text size (was each page its own ladder).
        int room = scroll.getMeasuredHeight();
        if (room != ladderRoom) {
            ladderRoom = room;
            step = 0;
            renderBody(Page.Root);
            super.onMeasure(widthSpec, heightSpec);
            while (list.getMeasuredHeight() > room && body() > CompanionKit.floor(scale)) {
                Log.d(TAG, "fit Root step " + step + ": body " + list.getMeasuredHeight() + " > room " + room +
                        " at scale " + body());
                step++;
                renderBody(Page.Root);
                super.onMeasure(widthSpec, heightSpec);
            }
            Log.d(TAG, "fit: body scale " + body() + ", row " + rowHeight() + " in room " + room + " on " + page());
            if (page() != Page.Root) renderBody();
            fitCaption(width); // the title's inset follows the body's
            super.onMeasure(widthSpec, heightSpec);
        }
        if (page() == Page.Root && groups.size() > 0) {
            spread(0);
            super.onMeasure(widthSpec, heightSpec);
            int spare = room - list.getMeasuredHeight();
            if (spare > 0) {
                spread(spare);
                super.onMeasure(widthSpec, heightSpec);
            }
        }
    }

    // Root's spare height, given out evenly above its groups after the first (no band at the foot; C0044).
    private void spread(int spare) {
        for (int i = 0; i < groups.size(); i++) {
            LayoutParams params = (LayoutParams) groups.get(i).getLayoutParams();
            params.topMargin = spare / groups.size() + (i < spare % groups.size() ? 1 : 0);
        }
    }

    // Journal's fit: the caption buttons' side padding steps down the kit's ladder clear of the bevel (6, 5, then
    // 4, 3, 1 per text pixel) until the row fits. The text and the touch height stay.
    private void fitCaption(int width) {
        int[] sides = CompanionKit.clear(small); // was sides(small): 6, 4, 3, 1
        for (int i = 0; i < sides.length; i++) {
            for (int k = 0; k < caption.getChildCount(); k++) {
                View child = caption.getChildAt(k);
                if (child instanceof TextView && child != title) CompanionKit.pad(child, sides[i]);
            }
            // After Back, the title's gap steps down with the sides (4 and 2 per panel pixel, then 2 and 0), so a
            // long title with Town shown keeps side 5 rather than putting text on the bevel; Root's stays at the
            // body labels' x.
            if (page() != Page.Root) {
                int left = (i == 0 ? 4 : 2) * scale, right = i == 0 ? 2 * scale : 0;
                if (title.getPaddingLeft() != left || title.getPaddingRight() != right) title.setPadding(left, 0, right, 0);
            }
            int need = caption.getPaddingLeft() + caption.getPaddingRight();
            for (int k = 0; k < caption.getChildCount(); k++)
                if (caption.getChildAt(k).getVisibility() != GONE) need += natural(caption.getChildAt(k));
            if (need > width && i < sides.length - 1) continue;
            int at = (tabs.townOpen() ? 100 : 0) + page().ordinal() * 10 + i;
            if (at != captionFit) {
                captionFit = at;
                Log.d(TAG, "caption " + page() + (tabs.townOpen() ? " with Town" : "") + ": side " + sides[i] / small +
                        ", width " + need + " of " + width);
            }
            return;
        }
    }

    private int body() { return CompanionKit.stepped(scale, step); }

    // A body label's side inset from the list's edge: past the cells' margin and clear of their frames.
    private int inset() { return scale + 4 * body(); }

    // A body row's height: the battle bar's, at the body's scale, and never under a finger's.
    private int rowHeight() { return Math.max(CompanionSkin.dp(getContext(), 48), CompanionBattlePanel.BAR * body()); }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = CompanionKit.small(scale); // was max(min(scale, 3), scale - 1): one size larger at scale <= 3
        touch = CompanionKit.touch(c, scale);
        // The caption row, as Journal's: Back off the first page, the page's name, then the other tabs.
        caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(touch);
        addView(caption, -1, -2);
        back = text(true, small);
        say(back, skin.back, false);
        CompanionTouch.hostPress(back, this::free, null, seen -> selection.select(page().parent()), null);
        caption.addView(back, new LayoutParams(-2, touch));
        title = text(false, small);
        title.setAccessibilityHeading(true);
        title.setPadding(4 * scale, 0, 2 * scale, 0);
        title.setSingleLine(true);
        caption.addView(title, new LayoutParams(0, -2, 1));
        tabButtons.clear();
        tabButtons.addAll(tabs.add(caption, CompanionView.Tab.Settings, skin, () -> text(true, small), touch, this::tabFree, scale));
        caption.setPadding(caption.getPaddingRight(), 0, caption.getPaddingRight(), 0); // Back: the cells' frame edge
        scroll = new CompanionScrollView(c);
        scroll.setFocusable(false);
        addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        list.setPadding(4 * scale, scale, 4 * scale, scale);
        scroll.addView(list, -1, -2);
        bar = new VolumeBar(c);
        render();
    }

    private int free() { return CompanionKit.free(); }

    // The Screen page's rows are a choice to make or leave by Back: the other tabs wait.
    private int tabFree() { return page() == Page.Screen ? 0 : free(); }

    private static void request(int control, int value) {
        CompanionView.request(CompanionView.SURFACE_SETTINGS, 1, control, value);
    }

    // The caption and body of the page shown.
    private void render() {
        back.setVisibility(page() == Page.Root ? GONE : VISIBLE);
        say(title, page() == Page.Root ? skin.settings : page() == Page.Display ? skin.display
                : page() == Page.Screen ? skin.companionScreen : skin.aspectRatio, true);
        for (TextView tab : tabButtons) enabled(tab, page() != Page.Screen);
        captionFit = -1;
        renderBody();
        scroll.scrollTo(0, 0);
    }

    private void renderBody() { renderBody(page()); }

    // `shown`'s body (Root's while its step is chosen on another page).
    private void renderBody(Page shown) {
        scroll.cancelTap();
        bar.end();
        marks.clear();
        groups.clear();
        list.removeAllViews();
        level = null;
        // Root's title at the body labels' x (was 4 * scale from the caption's edge); after Back, its inset.
        title.setPadding(page() == Page.Root ? list.getPaddingLeft() + inset() - caption.getPaddingLeft() : 4 * scale,
                0, 2 * scale, 0);
        if (shown == Page.Root) rootBody();
        else if (shown == Page.Display) displayBody();
        else if (shown == Page.Screen) screenBody();
        else aspectBody();
        refresh();
    }

    private void rootBody() {
        // Volume and Mute as a two-cell grid line: Mute the size of the cells below, the label at the body inset.
        LinearLayout sound = line();
        sound.setGravity(Gravity.CENTER_VERTICAL);
        list.addView(sound, -1, -2);
        level = text(false, body());
        level.setPadding(inset() - scale, 0, inset() - scale, 0);
        LayoutParams label = new LayoutParams(0, -2, 1);
        label.setMargins(scale, scale, scale, scale);
        sound.addView(level, label);
        LayoutParams mute = new LayoutParams(0, rowHeight(), 1);
        mute.setMargins(scale, scale, scale, scale);
        sound.addView(toggle(skin.mute, MUTE, () -> muted, () -> volume >= 0), mute);
        LayoutParams slider = new LayoutParams(-1, rowHeight());
        slider.setMargins(scale, 0, scale, 0); // its frame in line with the cells'
        list.addView(bar, slider);
        bar.setBackground(skin.new Cell(8 * body(), true));
        groups.add(grid(new View[] {toggle(skin.fieldPuzzleHints, PUZZLE_HINTS, () -> state.puzzleHints, () -> state != null)}, 1));
        groups.add(grid(new View[] {row(skin.display, () -> 1, seen -> selection.select(Page.Display)),
                row(skin.settingsMenu, () -> 1, seen -> request(MENU, 1))}, 2));
        int sized = list.getChildCount();
        sizes();
        if (list.getChildCount() > sized) groups.add(list.getChildAt(sized));
    }

    private void displayBody() {
        TextView aspect = row(skin.aspectRatio, () -> state != null && state.aspectEnabled ? 1 : 0,
                seen -> selection.select(Page.AspectRatio));
        marks.add(() -> {
            set(aspect, state == null ? skin.aspectRatio : skin.aspectRatio + "  " + state.aspects[state.aspect], false);
            enabled(aspect, state != null && state.aspectEnabled);
        });
        grid(new View[] {aspect}, 1);
        if (screens != null && screens.offered)
            grid(new View[] {row(skin.companionScreen, () -> 1, seen -> selection.select(Page.Screen))}, 1);
        grid(new View[] {toggle(skin.showFps, FPS, () -> state.fps, () -> state != null),
                // Locked (wide, Pixel-perfect fit): its effective value greyed, as the stock menu's disabled box
                toggle(skin.sharpPixels, SHARP, () -> state.sharp, () -> state != null && !state.sharpLocked,
                        () -> state != null && state.sharp),
                toggle(skin.vsync, VSYNC, () -> state.vsync, () -> state != null)}, 3);
        sizes();
    }

    // One row per aspect; a choice goes back to Display.
    private void aspectBody() {
        if (state == null) return;
        View[] rows = new View[state.aspects.length];
        for (int i = 0; i < rows.length; i++) {
            int index = i;
            TextView choice = row(state.aspects[i], () -> state != null && state.aspectEnabled ? 1 : 0, seen -> {
                request(ASPECT, index);
                selection.select(Page.Display);
            });
            marks.add(() -> chosen(choice, state.aspects[index], index == state.aspect, state.aspectEnabled));
            rows[i] = choice;
        }
        grid(rows, 1);
    }

    // One row per screen choice, the chosen one marked; a choice goes back to Display.
    private void screenBody() {
        CompanionActivity.Screens rows = screens;
        if (rows == null) return;
        View[] cells = new View[rows.kinds.length];
        for (int i = 0; i < cells.length; i++) {
            int index = i;
            String label = GameActivity.screenLabel(rows.kinds[i], rows.numbers[i], rows.away[i]);
            TextView choice = row(label, () -> 1, seen -> {
                selection.select(Page.Display); // first: a choice can detach this panel
                chooseScreen.accept(rows.code(index));
            });
            marks.add(() -> chosen(choice, label, index == rows.checked, true));
            cells[i] = choice;
        }
        grid(cells, 1);
    }

    // The window sizes, on Root and Display as before: as many to a line as fit, the active one gold.
    private void sizes() {
        if (state == null || state.modes.length == 0) return;
        TextView heading = text(false, body());
        heading.setAccessibilityHeading(true);
        heading.setPadding(inset(), 5 * body(), inset(), 2 * body()); // a section gap above, its row close below
        say(heading, skin.viewSize, false);
        list.addView(heading, -1, -2);
        View[] cells = new View[state.modes.length];
        for (int i = 0; i < cells.length; i++) {
            int index = i;
            TextView choice = row(state.modes[i], () -> state != null ? 1 : 0, seen -> request(MODE, index));
            marks.add(() -> chosen(choice, state.modes[index], index == state.mode, true));
            cells[i] = choice;
        }
        grid(cells, cells.length);
    }

    private void chosen(TextView view, String label, boolean chosen, boolean ready) {
        set(view, label, chosen);
        mark(view, chosen);
        enabled(view, ready);
    }

    // Cells as many to a line as the widest one allows (at most `most`), of equal width, a scale apart.
    private View grid(View[] cells, int most) {
        int widest = 0;
        for (View cell : cells) widest = Math.max(widest, natural(cell) + 2 * scale);
        int room = paneWidth - list.getPaddingLeft() - list.getPaddingRight();
        int columns = Math.max(1, Math.min(Math.min(most, cells.length), room / Math.max(1, widest)));
        LinearLayout group = column();
        CompanionKit.fill(group, cells, columns, false, 0);
        for (int r = 0; r < group.getChildCount(); r++) {
            LinearLayout line = (LinearLayout) group.getChildAt(r);
            for (int i = 0; i < line.getChildCount(); i++)
                ((LayoutParams) line.getChildAt(i).getLayoutParams()).setMargins(scale, scale, scale, scale);
        }
        list.addView(group, -1, -2);
        return group;
    }

    private TextView control() {
        TextView view = CompanionKit.text(skin, getContext(), body(), true, rowHeight());
        view.setMinWidth(0); // the Button style's 88dp floor (C0050)
        view.setMinimumWidth(0);
        return view;
    }

    private TextView row(String label, IntSupplier shown, IntConsumer act) {
        TextView view = control();
        say(view, label, false);
        tap(view, shown, act);
        return view;
    }

    // A kit toggle (C0037) on the body's scroll-aware press; it asks for the wanted state, 1 on or 0 off.
    private TextView toggle(String label, int control, BooleanSupplier on, BooleanSupplier ready) {
        return toggle(label, control, on, ready, () -> ready.getAsBoolean() && on.getAsBoolean());
    }

    // As above, marked by `shown` (on while not ready, where the host fixes the value).
    private TextView toggle(String label, int control, BooleanSupplier on, BooleanSupplier ready, BooleanSupplier shown) {
        TextView view = control();
        say(view, label, false);
        CompanionKit.toggle(view, scroll::hostTap, () -> 1, on, ready, shown,
                (seen, wanted) -> request(control, wanted ? 1 : 0));
        marks.add(() -> chosen(view, label, shown.getAsBoolean(), ready.getAsBoolean()));
        return view;
    }

    // A body control's press: finger-down keeps what the control showed (`shown`, 0 for no press) and the host's
    // turn; a lift on it, with no scroll and no host turn since, acts on that. A screen reader's click acts on
    // what is shown now.
    private void tap(View view, IntSupplier shown, IntConsumer act) {
        scroll.hostTap(view, shown, null, act, null);
    }

    private void refresh() {
        for (Runnable mark : marks) mark.run();
        if (level != null) set(level, skin.volume + "  " + (volume < 0 ? "" : bar.shown() + "%"), false);
        bar.setAlpha(volume < 0 ? .5f : 1f);
        bar.invalidate();
    }

    private static void enabled(View view, boolean enabled) {
        view.setEnabled(enabled);
        view.setAlpha(enabled ? 1f : .5f);
    }

    private void mark(View view, boolean chosen) {
        if (view.getBackground() instanceof CompanionSkin.Cell) ((CompanionSkin.Cell) view.getBackground()).mark(chosen, false, false);
        view.setSelected(chosen);
    }

    private static int natural(View view) { return CompanionKit.natural(view); }

    private LinearLayout line() { return CompanionKit.line(getContext()); }

    private LinearLayout column() { return CompanionKit.column(getContext()); }

    private TextView text(boolean control, int size) {
        TextView view = CompanionKit.text(skin, getContext(), size, control, touch);
        if (control) { // the Button style's 88dp floor (C0050): the caption fits by its padding
            view.setMinWidth(0);
            view.setMinimumWidth(0);
        }
        return view;
    }

    private void say(TextView view, String value, boolean gold) { CompanionKit.say(skin, view, value, gold); }

    private void set(TextView view, String value, boolean gold) { CompanionKit.set(skin, view, value, gold); }

    // The volume bar, drawn as the Audio page's: a framed rail, the level filled, a silver handle. A finger-down
    // marks it; a sideways drag takes the finger from the scroll and previews the level under it; the lift asks
    // for that level unless the host took input since finger-down. A drag the scroll takes cancels the press.
    private final class VolumeBar extends View {
        private final Paint paint = new Paint();
        private final int slop;
        private boolean held, dragging;
        private int turn, preview;
        private float downX, downY;

        VolumeBar(Context c) {
            super(c);
            slop = ViewConfiguration.get(c).getScaledTouchSlop();
            setFocusable(false);
            setContentDescription(skin.volume);
        }

        int shown() { return dragging ? preview : volume; }

        void end() {
            held = dragging = false;
            setPressed(false);
            if (level != null) refresh();
        }

        private int at(float x) {
            int inset = 8 * body(), span = Math.max(1, getWidth() - 2 * inset);
            return Math.max(0, Math.min(maxVolume, Math.round((x - inset) * maxVolume / (float) span)));
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (volume < 0 || CompanionTouch.hostOwnsInput()) return false;
                    held = true;
                    dragging = false;
                    turn = CompanionTouch.hostTurn();
                    downX = e.getX();
                    downY = e.getY();
                    setPressed(true);
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (!held) return true;
                    if (e.getPointerCount() > 1 || !CompanionTouch.sameHostTurn(turn)) {
                        end();
                        return true;
                    }
                    float dx = Math.abs(e.getX() - downX), dy = Math.abs(e.getY() - downY);
                    if (!dragging && dy > slop && dy >= dx) { // a swipe down the page, not a level
                        end();
                        return true;
                    }
                    if (!dragging && dx > slop && dx > dy) {
                        dragging = true;
                        getParent().requestDisallowInterceptTouchEvent(true);
                    }
                    if (dragging) {
                        preview = at(e.getX());
                        refresh();
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    // The level shown stays until the host's answer (show), which is the true one.
                    float upX = Math.abs(e.getX() - downX), upY = Math.abs(e.getY() - downY);
                    boolean swiped = !dragging && upY > slop && upY >= upX; // a flick down the page
                    if (held && !swiped && CompanionTouch.sameHostTurn(turn)) {
                        volume = at(e.getX());
                        request(VOLUME, volume);
                    }
                    end();
                    return true;
                default:
                    end();
                    return true;
            }
        }

        @Override protected void onDraw(Canvas c) {
            int u = body(), inset = 8 * u, w = getWidth(), h = getHeight();
            int left = inset, right = w - inset, middle = h / 2;
            paint.setColor(skin.palette[12]);
            c.drawRect(left, middle - 3 * u, right, middle + 3 * u, paint);
            paint.setColor(skin.palette[7]);
            c.drawRect(left + u, middle - 2 * u, right - u, middle + 2 * u, paint);
            int value = Math.max(0, shown()), x = left + (right - left) * value / Math.max(1, maxVolume);
            paint.setColor(skin.palette[10]);
            c.drawRect(left + u, middle - 2 * u, Math.max(left + u, x), middle + 2 * u, paint);
            int half = Math.min(7 * u, middle - 4 * u);
            paint.setColor(skin.palette[12]);
            c.drawRect(x - 3 * u, middle - half, x + 3 * u, middle + half, paint);
        }

        // A screen reader's steps (today's slider's): a tenth of the range or a level set, asked at once.
        @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
            super.onInitializeAccessibilityNodeInfo(info);
            if (volume < 0) return;
            info.setRangeInfo(AccessibilityNodeInfo.RangeInfo.obtain(AccessibilityNodeInfo.RangeInfo.RANGE_TYPE_INT,
                    0, maxVolume, volume));
            info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
            info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
            info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SET_PROGRESS);
        }

        @Override public boolean performAccessibilityAction(int action, Bundle arguments) {
            int by = action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ? 1
                    : action == AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD ? -1 : 0;
            boolean set = action == android.R.id.accessibilityActionSetProgress && arguments != null
                    && arguments.containsKey(AccessibilityNodeInfo.ACTION_ARGUMENT_PROGRESS_VALUE);
            if (by == 0 && !set || volume < 0 || CompanionTouch.hostOwnsInput())
                return super.performAccessibilityAction(action, arguments);
            volume = Math.max(0, Math.min(maxVolume, set
                    ? Math.round(arguments.getFloat(AccessibilityNodeInfo.ACTION_ARGUMENT_PROGRESS_VALUE))
                    : volume + by * Math.max(1, maxVolume / 10)));
            request(VOLUME, volume);
            refresh();
            return true;
        }
    }
}
