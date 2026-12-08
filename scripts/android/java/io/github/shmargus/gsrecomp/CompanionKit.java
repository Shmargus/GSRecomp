package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.EnumMap;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import java.util.function.IntConsumer;
import java.util.function.IntSupplier;
import java.util.function.Supplier;

// The drawing helpers the battle, Party and Town panels share: lines, text in the game font at the
// panel's integer scale, pictures drawn without filtering, and rows of equal cells. Also every panel's
// shell: its scale on the grid, caption sizes and tab buttons, and the text measures rows pair by.
final class CompanionKit {
    private CompanionKit() {}

    // A panel State's text at i, "" outside its list: the States' one bounded row lookup.
    static String entry(String[] list, int i) { return i >= 0 && i < list.length ? list[i] : ""; }

    // The smallest pane a panel is drawn for, in the game's pixels.
    static final int GRID_WIDTH = 248, GRID_HEIGHT = 200;

    // A panel's integer scale: as many grids as fit the pane, at least one.
    static int fit(int width, int height) { return Math.max(1, Math.min(width / GRID_WIDTH, height / GRID_HEIGHT)); }

    // Caption buttons and hints: a step below the panel's scale, never the font's smallest text (1) where the
    // panel has room for 2.
    static int small(int scale) { return Math.max(Math.min(scale, 2), scale - 1); } // was Math.max(1, scale - 1)

    // A control's touch height: a finger's, or the panel's 12 game pixels.
    static int touch(Context c, int scale) { return Math.max(CompanionSkin.dp(c, 48), 12 * scale); }

    // The ladder a page that would scroll steps down: one scale per step, never below 3 (or the panel's own).
    static int floor(int scale) { return Math.min(scale, 3); }

    static int stepped(int scale, int steps) { return Math.max(floor(scale), scale - steps); }

    // Nonzero while a press may begin: nothing marks or acts while the quit prompt or Settings menu has input.
    static int free() { return CompanionTouch.hostOwnsInput() ? 0 : 1; }

    // A panel's press: CompanionTouch::hostPress, or a scrolling body's hostTap (CompanionScrollView).
    interface Press { void bind(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel); }

    interface Toggled { void accept(int seen, boolean wanted); }

    // A toggle (C0037): finger-down keeps the state shown and the lift asks for its opposite; a screen reader's
    // click (no finger-down) acts on the state shown now, and hears the toggle as checkable, on or off. `seen` is
    // the panel's token for a press (0: none; none either while not `ready`), handed to `act` with the wanted state.
    static void toggle(View view, Press press, IntSupplier seen, BooleanSupplier on, BooleanSupplier ready, Toggled act) {
        toggle(view, press, seen, on, ready, () -> ready.getAsBoolean() && on.getAsBoolean(), act);
    }

    // As above, read out as `checked` (a locked toggle shows the value the host fixes).
    static void toggle(View view, Press press, IntSupplier seen, BooleanSupplier on, BooleanSupplier ready,
            BooleanSupplier checked, Toggled act) {
        boolean[] down = {false, false}; // a finger-down's: whether there was one, and the state it saw
        press.bind(view, () -> ready.getAsBoolean() ? seen.getAsInt() : 0, token -> {
            down[0] = true;
            down[1] = on.getAsBoolean();
        }, token -> {
            boolean shown = down[0] ? down[1] : on.getAsBoolean();
            down[0] = false;
            act.accept(token, !shown);
        }, () -> down[0] = false);
        view.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setCheckable(true);
                info.setChecked(checked.getAsBoolean()); // was ready && on: a locked Sharp pixels read unchecked
            }
        });
    }

    // A caption fit's side paddings per text pixel, widest first (less than 3 lets text touch the frame).
    static int[] sides(int small) { return new int[] {6 * small, 4 * small, 3 * small, small}; }

    // The caption ladder clear of the bevel (Journal, Settings): 6, then 5 per text pixel keep the text a text pixel
    // or more off a cell's 4-pixel bevel line (4 puts it on the line); the smaller sides only where neither fits.
    static int[] clear(int small) { return new int[] {6 * small, 5 * small, 4 * small, 3 * small, small}; }

    static void pad(View view, int side) {
        if (view.getPaddingLeft() != side) view.setPadding(side, view.getPaddingTop(), side, view.getPaddingBottom());
    }

    // A caption's fit (Party, Town, Settings): its controls' side padding steps down clear(small) until the row's
    // natural width (rowWidth, less `loose`) fits `width`; the last step is taken anyway. `step` (null: none) sets
    // the caption's other padding for each step before it is measured. Returns the step taken. Map and Journal
    // step their own rungs with padControls and rowWidth.
    static int fitCaption(LinearLayout caption, int width, int small, View loose, IntConsumer step) {
        int[] sides = clear(small);
        for (int i = 0; ; i++) {
            padControls(caption, sides[i], null);
            if (step != null) step.accept(i);
            if (i == sides.length - 1 || rowWidth(caption, loose) <= width) return i;
        }
    }

    // Every control (a kit Button) in `row` but `except` at side padding `side`.
    static void padControls(LinearLayout row, int side, View except) {
        for (int i = 0; i < row.getChildCount(); i++) {
            View child = row.getChildAt(i);
            if (child instanceof Button && child != except) pad(child, side);
        }
    }

    // A row's natural width: its padding and every shown child's but `loose`'s (one that wraps or is placed apart).
    static int rowWidth(LinearLayout row, View loose) {
        int sum = row.getPaddingLeft() + row.getPaddingRight();
        for (int i = 0; i < row.getChildCount(); i++) {
            View child = row.getChildAt(i);
            if (child != loose && child.getVisibility() != View.GONE) sum += natural(child);
        }
        return sum;
    }

    static int natural(View view) {
        int any = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        view.measure(any, any);
        return view.getMeasuredWidth();
    }

    // A line's width in game pixels: its words and a space after each.
    static int width(CompanionSkin skin, String line) {
        int total = 0;
        for (String word : line.split(" ")) total += skin.wordWidth(word) + 4;
        return total;
    }

    // Whether an item row fits half the panel (game pixels): padding, icon, the name's longest word and the
    // value at its right as drawn (width() counts a gap after its last word).
    static boolean halfWidth(CompanionSkin skin, String label, String end) {
        int word = 0;
        for (String w : label.split(" ")) word = Math.max(word, skin.wordWidth(w));
        return 12 + CompanionBattlePanel.Art.SMALL_ICON + 8 + word + (end.isEmpty() ? 0 : width(skin, end) - 4) <= GRID_WIDTH / 2 - 4;
    }

    // "HP 16/41": a meter's word, then its value over its most.
    static String meter(String word, int value, int most) { return meter(word, " ", value, most); }

    static String meter(String word, String gap, int value, int most) { return word + gap + value + "/" + most; }

    // A bag piece's item flags (companion_party::item_flags: Party's rows, the Status page, Town's bag rows).
    static boolean worn(int flags) { return (flags & CompanionPartyPanel.State.EQUIPPED) != 0; }

    static boolean broken(int flags) { return (flags & CompanionPartyPanel.State.BROKEN) != 0; }

    // `text` (a name, count or price) with the piece's marks after it: "[Broken]" when `named` (where no
    // stroked icon says it), then "[E]" when worn.
    static String marked(CompanionSkin skin, String text, int flags, boolean named) {
        if (named && broken(flags)) text += (text.isEmpty() ? "" : " ") + "[" + skin.broken + "]";
        if (worn(flags)) text += text.isEmpty() ? "[E]" : " [E]";
        return text;
    }

    // The panels' way to each other: Town while a shop visit is open, then Map (Monsters in battle), Party,
    // Journal and Settings, each panel's caption less its own. CompanionView keeps the visit and battle here
    // and tells it once; a tab press is refused at finger-down while the host owns input.
    static final class Tabs {
        private static final CompanionView.Tab[] ORDER = {CompanionView.Tab.Town, CompanionView.Tab.Map,
                CompanionView.Tab.Party, CompanionView.Tab.Journal, CompanionView.Tab.Settings};
        private final Consumer<CompanionView.Tab> select;
        private CompanionSkin skin;
        private boolean townOpen, inBattle;
        // Each panel's caption buttons now, by its own tab: its Town and Map buttons (null where it has none).
        private final EnumMap<CompanionView.Tab, TextView[]> shown = new EnumMap<>(CompanionView.Tab.class);

        Tabs(Consumer<CompanionView.Tab> select) { this.select = select; }

        boolean townOpen() { return townOpen; }

        void town(boolean open) {
            townOpen = open;
            for (TextView[] buttons : shown.values()) if (buttons[0] != null) buttons[0].setVisibility(open ? View.VISIBLE : View.GONE);
        }

        void battle(boolean active) {
            if (inBattle == active) return;
            inBattle = active;
            for (TextView[] buttons : shown.values()) if (buttons[1] != null) say(skin, buttons[1], label(CompanionView.Tab.Map), false);
        }

        // The other tabs' buttons at the end of `caption`, each `button` made as the panel draws its controls,
        // `touch` high. `free` (nonzero: may press) adds a panel's own wait. Returns them in order. The caption's
        // right padding is the tabs' inset (inset(scale), the panel's `scale`), the same on every panel so no tab
        // moves between them.
        List<TextView> add(LinearLayout caption, CompanionView.Tab own, CompanionSkin art, Supplier<TextView> button,
                           int touch, IntSupplier free, int scale) {
            skin = art;
            List<TextView> added = new ArrayList<>();
            TextView[] kept = new TextView[2];
            for (CompanionView.Tab tab : ORDER) {
                if (tab == own) continue;
                TextView view = button.get();
                view.setMinWidth(0); // the Button style's 88dp floor (C0050): every caption fits by its padding
                view.setMinimumWidth(0);
                if (added.isEmpty()) caption.setPadding(caption.getPaddingLeft(), caption.getPaddingTop(),
                        inset(scale), caption.getPaddingBottom());
                say(skin, view, label(tab), false);
                CompanionTouch.hostPress(view, () -> CompanionKit.free() == 0 ? 0 : free.getAsInt(), null, seen -> select.accept(tab), null);
                if (tab == CompanionView.Tab.Town) {
                    view.setVisibility(townOpen ? View.VISIBLE : View.GONE);
                    kept[0] = view;
                } else if (tab == CompanionView.Tab.Map) kept[1] = view;
                caption.addView(view, new LinearLayout.LayoutParams(-2, touch));
                added.add(view);
            }
            shown.put(own, kept);
            return added;
        }

        // The tabs' inset from the pane's right edge at the panel's `scale`: the Settings body cells' frame edge (its
        // list's 4 and the cells' margin of 1 per scale).
        static int inset(int scale) { return 5 * scale; }

        private String label(CompanionView.Tab tab) {
            switch (tab) {
                case Town: return skin.town;
                case Map: return inBattle ? skin.monsters : skin.map;
                case Party: return skin.party;
                case Journal: return skin.journal;
                default: return skin.settings;
            }
        }
    }

    static LinearLayout line(Context c) {
        LinearLayout view = new LinearLayout(c);
        view.setBaselineAligned(false);
        view.setMotionEventSplittingEnabled(false);
        return view;
    }

    static LinearLayout column(Context c) {
        LinearLayout view = line(c);
        view.setOrientation(LinearLayout.VERTICAL);
        return view;
    }

    // Game-font text at `size` times the font's 8 pixels; a control is a framed cell at least `touch` high.
    static TextView text(CompanionSkin skin, Context c, int size, boolean control, int touch) {
        TextView view = skin.label(c, 8, control);
        view.setTextSize(TypedValue.COMPLEX_UNIT_PX, 8 * size);
        if (control) {
            view.setBackground(skin.new Cell(8 * size, true));
            view.setPadding(6 * size, 2 * size, 6 * size, 2 * size);
            view.setMinHeight(touch);
        }
        return view;
    }

    // An item row's cell (Party, Town and Battle lists): a frame at least a finger high, its icon, name (itemName) and
    // value added by the caller, centred.
    static LinearLayout itemRow(CompanionSkin skin, Context c, int scale, boolean selectable) {
        LinearLayout row = line(c);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(CompanionSkin.dp(c, 48));
        row.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
        row.setBackground(skin.new Cell(8 * scale, selectable));
        return row;
    }

    // An item row's name. Its 3 text pixels above and below keep a wrapped name's lines 2 text pixels off the cell's
    // bevel line (the row's 3 and the glyphs' inked top row put them on it; 2 left them exactly one off, which
    // pads.py reads as touching); a one-line name stays shorter than the row's icon, so its row keeps its height.
    static TextView itemName(CompanionSkin skin, Context c, int scale) {
        TextView name = text(skin, c, scale, false, 0);
        name.setPadding(4 * scale, 3 * scale, 4 * scale, 3 * scale); // was 4 * scale, 0, 4 * scale, 0 (each page's)
        return name;
    }

    static void say(CompanionSkin skin, TextView view, String value, boolean gold) {
        skin.text(view, value, gold);
        view.setActivated(gold);
    }

    // As say(), skipped when the view already shows it.
    static void set(CompanionSkin skin, TextView view, String value, boolean gold) {
        if (view.isActivated() == gold && value.contentEquals(view.getText())) return;
        say(skin, view, value, gold);
    }

    static ImageView picture(Context c) {
        ImageView view = new ImageView(c);
        view.setScaleType(ImageView.ScaleType.FIT_XY);
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); // its name is beside it
        return view;
    }

    static LinearLayout.LayoutParams centred(int side, int scale) {
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(side * scale, side * scale);
        size.gravity = Gravity.CENTER;
        return size;
    }

    static void draw(ImageView view, Bitmap picture) {
        BitmapDrawable shown = (BitmapDrawable) view.getDrawable();
        if ((shown == null ? null : shown.getBitmap()) == picture) return;
        BitmapDrawable next = picture == null ? null : new BitmapDrawable(view.getResources(), picture);
        if (next != null) next.setFilterBitmap(false);
        view.setImageDrawable(next);
    }

    // Rows of equal cells in order, each row as tall as its content or (`stretch`) an equal share.
    // A Space is a gap `gap` pixels wide. A short last row's cells keep the size of the others.
    static void fill(LinearLayout group, View[] cells, int columns, boolean stretch, int gap) {
        group.removeAllViews();
        LinearLayout row = null;
        for (int i = 0; i < cells.length; i++) {
            if (i % columns == 0) {
                row = line(group.getContext());
                group.addView(row, stretch ? new LinearLayout.LayoutParams(-1, 0, 1) : new LinearLayout.LayoutParams(-1, -2));
            }
            boolean space = cells[i] instanceof Space;
            row.addView(cells[i], space ? new LinearLayout.LayoutParams(gap, -1) : new LinearLayout.LayoutParams(0, -1, 1));
        }
        for (int i = cells.length; row != null && i % columns != 0; i++)
            row.addView(new Space(group.getContext()), new LinearLayout.LayoutParams(0, -1, 1));
    }
}
