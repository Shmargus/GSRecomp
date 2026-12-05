package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.text.StaticLayout;
import android.util.Log;
import android.util.SparseArray;
import android.view.Gravity;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.Arrays;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// The Journal panel: the stock trackers' Djinn and Treasure pages on the battle kit (android_display.h
// CompanionJournal). Native reads every count, name, place and chest; this view draws the last snapshot in
// the game font and sends Journal toggles (Show all, Chests only, the stock trackers' own settings) and the
// Map request a chest row starts. A finger-down marks a target only; its lift on the same target acts.
final class CompanionJournalPanel extends LinearLayout {
    enum Page { Djinn, Treasure }

    // One snapshot from companion_journal.h; the layout is CompanionJournal in android_display.h.
    static final class State {
        static final int SHOW_ALL = 1, CHESTS_ONLY = 2, WANTED = 0x100;
        // A Djinni's word: the element of the picture stock draws, found, named (found or Show all).
        static final int ELEMENT = 3, FOUND = 4, NAMED = 8;
        static final State EMPTY = new State(0, 0, 0, new int[0], new String[0], new String[0], new String[0],
                new String[0], 0, 0, "", "", new String[0], new int[0], "");
        final int snapshot, flags, perElement, location, selected;
        final String area, progress, chestsOnly;
        private final int[] djinn, keys;
        private final String[] elements, names, labels, locations, rows;

        State(int snapshot, int flags, int perElement, int[] djinn, String[] elements, String[] names, String[] labels,
              String[] locations, int location, int selected, String area, String progress, String[] rows, int[] keys,
              String chestsOnly) {
            this.snapshot = snapshot;
            this.flags = flags;
            this.perElement = perElement;
            this.djinn = djinn;
            this.elements = elements;
            this.names = names;
            this.labels = labels;
            this.locations = locations;
            this.location = location;
            this.selected = selected;
            this.area = area;
            this.progress = progress;
            this.rows = rows;
            this.keys = keys;
            this.chestsOnly = chestsOnly;
        }

        boolean showAll() { return (flags & SHOW_ALL) != 0; }
        boolean chestsOnly() { return (flags & CHESTS_ONLY) != 0; }
        int slots() { return perElement > 0 ? Math.min(djinn.length, elements.length * perElement) : 0; }
        int elementCount() { return perElement > 0 ? elements.length : 0; }
        String element(int e) { return elements[e]; }
        int word(int slot) { return djinn[slot]; }
        String name(int slot) { return slot < names.length ? names[slot] : ""; }
        String label(int slot) { return slot < labels.length ? labels[slot] : ""; } // shown only when named
        String location(int slot) { return slot < locations.length ? locations[slot] : ""; }
        int found(int e) {
            int n = 0;
            for (int i = 0; i < perElement; i++) if ((djinn[e * perElement + i] & FOUND) != 0) n++;
            return n;
        }
        int rowCount() { return Math.min(rows.length, keys.length); }
        int key(int i) { return keys[i]; }
        String row(int i) { return rows[i]; }
        boolean sameDjinn(State o) {
            return perElement == o.perElement && Arrays.equals(djinn, o.djinn) && Arrays.equals(elements, o.elements) &&
                    Arrays.equals(names, o.names) && Arrays.equals(labels, o.labels) &&
                    Arrays.equals(locations, o.locations);
        }
        boolean sameTreasure(State o) {
            return selected == o.selected && area.equals(o.area) && progress.equals(o.progress) &&
                    chestsOnly.equals(o.chestsOnly) && Arrays.equals(rows, o.rows) && Arrays.equals(keys, o.keys);
        }
    }

    // The Treasure page is on screen: native browses the room's chests for it (android_browsing_treasure).
    private static native void browseTreasure(boolean visible);

    private static final String TAG = "GSRJournal";
    // The smallest pane the panel is drawn for, in the game's pixels, as in the battle, Party and Town panels.
    private static final int GRID_WIDTH = 248, GRID_HEIGHT = 200, PICTURE = 32;
    private final CompanionSkin skin;
    private final Consumer<CompanionView.Tab> selectTab;
    private final Consumer<Page> selectPage;
    private final IntConsumer selectSlot;
    private CompanionBattlePanel.Art art; // the font's orb colours
    private SparseArray<Bitmap> bright, dim; // the Djinn pictures by element, as stock draws found and unfound
    private State now = State.EMPTY;
    private Page page = Page.Djinn;
    private int slot; // the chosen Djinni, element-major (GameActivity keeps it)
    private int scale, small, touch, bar, paneWidth, paneHeight;
    // The body's text and cell scale: the panel's, less one per step while the page would scroll (not below 3).
    private int step, ladderRoom;
    // The Djinni or Treasure row held under a finger (-1 none), and a row press's Map snapshot and host turn.
    private int held = -1, heldRow = -1, rowSeen, rowTurn;
    private int pressed = -1; // the Djinni a finger went down on (-1 none), marked or not
    private TextView djinnButton, treasureButton, townButton, mapButton, name, where, areaText, progressText;
    private boolean townOpen, inBattle; // as Party's caption: Town while a visit is open, Monsters in battle
    private LinearLayout caption, head, tabRow, list, strip; // tabRow: the element tabs when the head has no room
    private CompanionScrollView scroll;
    private View[] cells = {}, rowViews = {};
    // The strip's line counts for each element page: the longest name and place at the strip's width.
    private int[] nameLines = {}, placeLines = {};

    CompanionJournalPanel(Context context, CompanionSkin skin, Consumer<CompanionView.Tab> selectTab,
                          Consumer<Page> selectPage, IntConsumer selectSlot) {
        super(context);
        this.skin = skin;
        this.selectTab = selectTab;
        this.selectPage = selectPage;
        this.selectSlot = selectSlot;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
    }

    void art(CompanionBattlePanel.Art pictures) {
        art = pictures;
        if (scale != 0) render();
    }

    // The four element pictures (setJournalArt), and their dimmed copies for an unfound Djinni under Show all.
    void pictures(SparseArray<Bitmap> pictures) {
        if (pictures == null || pictures == bright) return;
        bright = pictures;
        dim = new SparseArray<>();
        for (int i = 0; i < pictures.size(); i++) {
            Bitmap from = pictures.valueAt(i);
            int[] p = new int[from.getWidth() * from.getHeight()];
            from.getPixels(p, 0, from.getWidth(), 0, 0, from.getWidth(), from.getHeight());
            for (int k = 0; k < p.length; k++) {
                if ((p[k] >>> 24) == 0) continue; // djinn_tracker.h draw_picture: darker and partly see-through
                int r = (p[k] >> 16 & 255) * 3 / 10, g = (p[k] >> 8 & 255) * 3 / 10, b = (p[k] & 255) * 3 / 10;
                p[k] = 150 << 24 | r << 16 | g << 8 | b;
            }
            dim.put(pictures.keyAt(i), Bitmap.createBitmap(p, from.getWidth(), from.getHeight(), Bitmap.Config.ARGB_8888));
        }
        if (scale != 0) renderBody();
    }

    // A snapshot that changes what a page shows rebuilds it; otherwise only the marks move.
    void show(State state) {
        if (state == null) return;
        boolean rebuild = state.snapshot != now.snapshot || state.flags != now.flags ||
                (page == Page.Djinn ? !state.sameDjinn(now) : !state.sameTreasure(now));
        boolean lines = state.perElement != now.perElement || !state.sameDjinn(now);
        // Rows or progress changed in the same area: the toggle's press and the scroll stay; the body refits.
        boolean rows = rebuild && page == Page.Treasure && state.snapshot == now.snapshot && state.flags == now.flags &&
                state.chestsOnly.equals(now.chestsOnly) && state.area.equals(now.area) && areaText != null;
        now = state;
        if (slot >= now.slots()) slot = 0;
        if (lines) nameLines = placeLines = new int[0];
        if (scale == 0) return;
        if (rows) {
            heldRow = -1;
            rowSeen = 0;
            step = 0;
            say(progressText, now.progress, false);
            renderBody();
        } else if (rebuild) {
            held = heldRow = -1;
            rowSeen = 0;
            step = 0;
            render();
        } else refresh();
    }

    void town(boolean open) {
        townOpen = open;
        if (townButton != null) townButton.setVisibility(open ? VISIBLE : GONE);
    }

    void battle(boolean active) {
        inBattle = active;
        if (mapButton != null) say(mapButton, active ? skin.monsters : skin.map, false);
    }

    void page(Page shown) {
        if (shown == null || shown == page) return;
        page = shown;
        step = 0;
        if (scale != 0) render();
        browse();
    }

    // The Djinni GameActivity keeps: a new element page rebuilds the body, a Djinni of the same one moves the mark.
    void djinni(int chosen) {
        boolean element = now.perElement == 0 || chosen / now.perElement != slot / now.perElement;
        slot = chosen >= 0 && chosen < Math.max(1, now.slots()) ? chosen : 0;
        held = -1;
        if (scale == 0) return;
        if (element && page == Page.Djinn) {
            step = 0;
            render();
        } else refresh();
    }

    void reveal() {
        if (scroll != null) scroll.scrollTo(0, 0);
    }

    @Override public void onVisibilityAggregated(boolean visible) {
        super.onVisibilityAggregated(visible);
        if (!visible && scroll != null) {
            scroll.cancelTap();
            pressed = held = heldRow = -1;
            rowSeen = 0;
        }
        browse();
    }

    private void browse() {
        browseTreasure(isShown() && page == Page.Treasure);
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = Math.max(1, Math.min(width / GRID_WIDTH, height / GRID_HEIGHT));
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            step = 0;
            nameLines = placeLines = new int[0];
            build();
        }
        fitCaption(width);
        super.onMeasure(widthSpec, heightSpec);
        // Town's ladder: while the page would scroll, the body's text and cells step down a scale; what fits no
        // step scrolls. A pass with more room than the steps were taken in starts the ladder again.
        if (step > 0 && scroll.getMeasuredHeight() > ladderRoom) {
            step = 0;
            renderBody();
            super.onMeasure(widthSpec, heightSpec);
        }
        while (list.getMeasuredHeight() > scroll.getMeasuredHeight() &&
                (body() > Math.min(scale, 3) || page == Page.Djinn && !bare())) {
            Log.d(TAG, "fit " + page + " step " + step + ": body " + list.getMeasuredHeight() + " > room " +
                    scroll.getMeasuredHeight() + " at scale " + body() + " art " + art() + (bare() ? " bare" : ""));
            ladderRoom = scroll.getMeasuredHeight();
            step++;
            renderBody();
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    // Six buttons while a visit is open can be wider than the pane: their side padding steps down (6, 3, 1 per
    // text pixel) until the row fits; the text and the touch height stay.
    private void fitCaption(int width) {
        int[] sides = {6 * small, 3 * small, small};
        for (int side : sides) {
            for (int i = 0; i < caption.getChildCount(); i++) {
                View child = caption.getChildAt(i);
                if (child instanceof TextView && child.getPaddingLeft() != side)
                    child.setPadding(side, child.getPaddingTop(), side, child.getPaddingBottom());
            }
            caption.measure(MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED),
                    MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
            if (caption.getMeasuredWidth() <= width) return;
        }
    }

    private int body() { return Math.max(Math.min(scale, 3), scale - step); }

    // The Djinn pictures take one step past the text's floor (to 2), names staying at 3; then the cells drop
    // their names (bare: the strip still names the chosen one) before the page scrolls.
    private int art() { return Math.max(Math.min(scale, 2), scale - step); }

    private boolean bare() { return page == Page.Djinn && scale - step < Math.min(scale, 2); }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = Math.max(1, scale - 1);
        touch = Math.max(CompanionSkin.dp(c, 48), 12 * scale);
        bar = Math.max(CompanionSkin.dp(c, 48), CompanionBattlePanel.BAR * scale);
        // The caption row, as Town's: the two pages (the page's name and the switch), then the other tabs.
        caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(touch);
        addView(caption, -1, -2);
        djinnButton = text(true, small);
        CompanionTouch.hostPress(djinnButton, this::free, null, seen -> selectPage.accept(Page.Djinn), null);
        caption.addView(djinnButton, new LayoutParams(-2, touch));
        treasureButton = text(true, small);
        CompanionTouch.hostPress(treasureButton, this::free, null, seen -> selectPage.accept(Page.Treasure), null);
        caption.addView(treasureButton, new LayoutParams(-2, touch));
        caption.addView(new Space(c), new LayoutParams(0, 1, 1));
        townButton = text(true, small);
        say(townButton, skin.town, false);
        CompanionTouch.hostPress(townButton, this::free, null, seen -> selectTab.accept(CompanionView.Tab.Town), null);
        townButton.setVisibility(townOpen ? VISIBLE : GONE);
        caption.addView(townButton, new LayoutParams(-2, touch));
        CompanionView.Tab[] tabs = {CompanionView.Tab.Map, CompanionView.Tab.Party, CompanionView.Tab.Settings};
        String[] labels = {inBattle ? skin.monsters : skin.map, skin.party, skin.settings};
        for (int i = 0; i < tabs.length; i++) {
            CompanionView.Tab tab = tabs[i];
            TextView button = text(true, small);
            say(button, labels[i], false);
            CompanionTouch.hostPress(button, this::free, null, seen -> selectTab.accept(tab), null);
            caption.addView(button, new LayoutParams(-2, touch));
            if (i == 0) mapButton = button;
        }
        head = line();
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(2 * scale, scale, 2 * scale, scale);
        addView(head, new LayoutParams(-1, bar));
        tabRow = line();
        tabRow.setPadding(2 * scale, 0, 2 * scale, scale);
        tabRow.setMinimumHeight(touch);
        addView(tabRow, -1, -2);
        scroll = new CompanionScrollView(c);
        scroll.setFocusable(false);
        addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        list.setPadding(4 * scale, 0, 4 * scale, 0);
        scroll.addView(list, -1, -2);
        // The strip below the Djinn, never above them (C0020): the held or chosen Djinni's name and where it is
        // found. Its height is the element page's longest entry, so a press never moves anything.
        strip = column();
        strip.setPadding(6 * scale, 2 * scale, 6 * scale, 2 * scale); // Town's heading inset: no text at the edge
        addView(strip, -1, -2);
        name = text(false, small);
        strip.addView(name, -1, 9 * small);
        where = text(false, small);
        strip.addView(where, -1, 9 * small);
        render();
    }

    // Nonzero while a press may begin: nothing marks or acts while the quit prompt or Settings menu has input.
    private int free() { return CompanionTouch.hostOwnsInput() ? 0 : 1; }

    private void request(int seen, int value) {
        if (seen != 0 && seen == now.snapshot) CompanionView.requestJournal(seen, CompanionView.BATTLE_TAP, value);
    }

    // The head line and body of the page shown.
    private void render() {
        boolean djinn = page == Page.Djinn;
        say(djinnButton, skin.djinn, djinn);
        say(treasureButton, skin.treasure, !djinn);
        mark(djinnButton, djinn);
        mark(treasureButton, !djinn);
        head.removeAllViews();
        tabRow.removeAllViews();
        tabRow.setVisibility(GONE);
        if (djinn) djinnHead();
        else treasureHead();
        strip.setVisibility(djinn ? VISIBLE : GONE);
        renderBody();
        scroll.scrollTo(0, 0);
    }

    private void renderBody() {
        cells = new View[0]; // first: the held target's cancel refreshes, and the old views name old rows
        rowViews = new View[0];
        scroll.cancelTap();
        list.removeAllViews();
        if (page == Page.Djinn) djinnBody();
        else treasureBody();
        refresh();
    }

    // A toggle (C0037): the wanted state is the opposite of the label shown at finger-down. The button is
    // rebuilt whenever its flag changes, so the label it was built with is that label, for a screen reader's
    // click (no finger-down) too.
    private TextView toggle(String label, boolean on, int value) {
        TextView button = text(true, small);
        say(button, label, on);
        mark(button, on);
        CompanionTouch.hostPress(button, () -> CompanionTouch.hostOwnsInput() ? 0 : now.snapshot, null,
                seen -> request(seen, value | (on ? 0 : State.WANTED)), null);
        button.setAccessibilityDelegate(new AccessibilityDelegate() { // a screen reader hears on or off
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setCheckable(true);
                info.setChecked(on);
            }
        });
        return button;
    }

    // Four element tabs: the font's orb, the element's name and found/total, the chosen one gold; then the page's
    // total and Show all. The tabs share the head line when all of it fits the pane: side by side, else name over
    // count, else with the total over two lines too, else each tab at its own width plus a share of the rest;
    // else they take their own line below it, name over count when side by side is still too wide.
    private void djinnHead() {
        int found = 0;
        for (int e = 0; e < now.elementCount(); e++) found += now.found(e);
        String count = found + "/" + now.slots();
        TextView total = null, show = now.snapshot != 0 ? toggle(skin.showAll, now.showAll(), State.SHOW_ALL) : null;
        int room = paneWidth - head.getPaddingLeft() - head.getPaddingRight() - (show == null ? 0 : natural(show));
        View[] row = null;
        boolean shared = false, own = false; // own: each tab at its measured width, not the widest one's
        for (int fit = 0; fit < 4 && !shared; fit++) {
            row = elementTabs(fit > 0);
            total = total(skin.djinn + (fit >= 2 ? "\n" : " ") + count); // new: a measured view has no LayoutParams
            own = fit == 3;
            shared = tabsWidth(row, own) + natural(total) <= room;
        }
        if (!shared) {
            total = total(skin.djinn + " " + count);
            row = elementTabs(false);
            if (tabsWidth(row, false) > paneWidth - tabRow.getPaddingLeft() - tabRow.getPaddingRight()) row = elementTabs(true);
        }
        for (View tab : row) {
            LayoutParams weight = new LayoutParams(shared && own ? -2 : 0, -1, 1);
            weight.rightMargin = scale;
            (shared ? head : tabRow).addView(tab, weight);
        }
        tabRow.setVisibility(shared ? GONE : VISIBLE);
        head.addView(total, shared ? new LayoutParams(-2, -2) : new LayoutParams(0, -2, 1));
        if (show != null) head.addView(show, new LayoutParams(-2, -1));
    }

    private View[] elementTabs(boolean stacked) {
        int chosen = now.perElement > 0 ? slot / now.perElement : 0;
        View[] made = new View[now.elementCount()];
        for (int e = 0; e < made.length; e++) {
            int element = e;
            LinearLayout button = line();
            button.setGravity(Gravity.CENTER);
            button.setBackground(skin.new Cell(8 * small, true));
            button.setPadding(6 * small, small, 6 * small, small); // was 3: clear of the frame, as the kit's controls
            ((CompanionSkin.Cell) button.getBackground()).mark(e == chosen, false, false);
            button.setSelected(e == chosen);
            ImageView orb = picture();
            draw(orb, orb(e));
            LayoutParams size = centred(8, small);
            size.rightMargin = 2 * small;
            button.addView(orb, size);
            String count = now.found(e) + "/" + now.perElement;
            if (stacked) {
                LinearLayout words = column();
                TextView label = text(false, small);
                say(label, now.element(e), e == chosen);
                words.addView(label, -2, -2);
                TextView number = text(false, small);
                say(number, count, e == chosen);
                words.addView(number, -2, -2);
                button.addView(words, -2, -2);
            } else {
                TextView label = text(false, small);
                say(label, now.element(e) + " " + count, e == chosen);
                button.addView(label, -2, -2);
            }
            button.setContentDescription(now.element(e) + " " + count);
            CompanionTouch.hostPress(button, this::free, null, seen -> {
                if (now.perElement > 0 && slot / now.perElement != element) selectSlot.accept(element * now.perElement);
            }, null);
            made[e] = button;
        }
        return made;
    }

    private TextView total(String value) {
        TextView total = text(false, small);
        total.setPadding(4 * scale, 0, 4 * scale, 0); // with the head's, Town's heading inset
        say(total, value, false);
        return total;
    }

    // The tabs' width on a line: shared equally, the widest one times their count; or each its own.
    private int tabsWidth(View[] tabs, boolean own) {
        int wide = 0, sum = 0;
        for (View tab : tabs) {
            int one = natural(tab) + scale;
            wide = Math.max(wide, one);
            sum += one;
        }
        return own ? sum : wide * tabs.length;
    }

    private static int natural(View view) {
        int any = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
        view.measure(any, any);
        return view.getMeasuredWidth();
    }

    // The area's name in gold over its progress, then Chests only.
    private void treasureHead() {
        LinearLayout names = column();
        names.setGravity(Gravity.CENTER_VERTICAL);
        names.setPadding(4 * scale, 0, 4 * scale, 0); // with the head's, Town's heading inset
        TextView area = areaText = text(false, scale);
        area.setAccessibilityHeading(true);
        say(area, now.area, true);
        names.addView(area, -1, -2);
        TextView progress = progressText = text(false, small);
        say(progress, now.progress, false);
        names.addView(progress, -1, -2);
        head.addView(names, new LayoutParams(0, -2, 1));
        if (now.snapshot != 0 && !now.chestsOnly.isEmpty())
            head.addView(toggle(now.chestsOnly, now.chestsOnly(), State.CHESTS_ONLY), new LayoutParams(-2, -1));
    }

    private Bitmap orb(int element) {
        return skin.glyph(1 + element, art == null ? null : art.orbColours);
    }

    // The chosen element's Djinn as cells, as many across as fit: found ones bright with their name in yellow,
    // unfound ones dimmed under Show all, else the font's "?". Every cell is at least the bar's touch size and
    // tall enough for a name under the picture; the names step their text down (not below 3) to fit its width
    // before the cells widen, so Show all does not move the grid.
    private void djinnBody() {
        if (now.perElement == 0) return;
        boolean bare = bare();
        int at = body(), pic = bare ? at : art();
        int side = Math.max(CompanionSkin.dp(getContext(), 48), CompanionBattlePanel.BAR * at);
        int first = slot - slot % now.perElement, longest = 0;
        // One name size and cell width per title: every label counts, named or not, so Show all moves nothing.
        if (!bare) for (int i = 0; i < now.slots(); i++) longest = Math.max(longest, width(now.label(i)));
        int frame = 3 * at, words = at; // the name clears the cell's frame
        while (words > Math.min(at, 3) && longest * words > side - 2 * frame) words--;
        // The height holds a name at the step's own size, so a smaller name (Show all) never moves the rows.
        int wide = Math.max(side, longest * words + 2 * frame);
        int tall = bare ? side : Math.max(side, PICTURE * pic + 18 * at);
        int across = Math.max(1, (paneWidth - 8 * scale) / wide);
        cells = new View[now.perElement];
        LinearLayout row = null;
        for (int i = 0; i < now.perElement; i++) {
            if (i % across == 0) {
                row = line();
                row.setGravity(Gravity.CENTER_HORIZONTAL);
                list.addView(row, -1, -2);
            }
            int s = first + i, word = now.word(s);
            LinearLayout cell = column();
            cell.setGravity(Gravity.CENTER);
            cell.setBackground(skin.new Cell(8 * at, true));
            boolean found = (word & State.FOUND) != 0, named = (word & State.NAMED) != 0;
            Bitmap face = !named ? null : (found ? bright : dim) == null ? null : (found ? bright : dim).get(word & State.ELEMENT);
            if (!named) {
                TextView mark = text(false, at);
                mark.setGravity(Gravity.CENTER);
                say(mark, "?", false);
                cell.addView(mark, -2, -2);
                cell.setAlpha(.5f);
            } else if (face != null) {
                ImageView picture = picture();
                draw(picture, face);
                cell.addView(picture, centred(PICTURE, pic));
            } else {
                ImageView picture = picture(); // no art yet: the element's orb
                draw(picture, orb(word & State.ELEMENT));
                cell.addView(picture, centred(8, 2 * pic));
                if (!found) cell.setAlpha(.5f);
            }
            if (named && !bare) {
                TextView label = text(false, words);
                label.setGravity(Gravity.CENTER_HORIZONTAL);
                label.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); // the cell names it
                skin.text(label, now.label(s), found ? CompanionSkin.YELLOW : CompanionSkin.WHITE);
                if (!found && face != null) label.setAlpha(.5f); // as its dimmed picture
                LayoutParams under = new LayoutParams(-1, -2);
                under.topMargin = at;
                cell.addView(label, under);
            }
            cell.setContentDescription((i + 1) + ". " + CompanionSkin.shown(now.name(s)) + ", " + now.location(s));
            scroll.onTap(cell, () -> {
                pressed = s;
                rowTurn = CompanionTouch.hostTurn();
                if (CompanionTouch.hostOwnsInput()) return;
                held = s;
                refresh();
            }, () -> {
                pressed = held = -1;
                refresh();
            }, v -> {
                boolean touched = pressed == s; // a screen reader's click has no finger down
                pressed = held = -1;
                if (v.isShown() && (touched ? CompanionTouch.sameHostTurn(rowTurn) : !CompanionTouch.hostOwnsInput()))
                    selectSlot.accept(s);
                refresh();
            });
            cells[i] = cell;
            row.addView(cell, new LayoutParams(wide, tall));
        }
        fitStrip();
    }

    // The strip's height for this element page: its longest name and place at the strip's width (C0039).
    private void fitStrip() {
        int e = slot / now.perElement;
        if (nameLines.length != now.elementCount()) {
            nameLines = new int[now.elementCount()];
            placeLines = new int[now.elementCount()];
        }
        if (nameLines[e] == 0) {
            int width = Math.max(1, paneWidth - strip.getPaddingLeft() - strip.getPaddingRight());
            TextView probe = text(false, small);
            for (int i = 0; i < now.perElement; i++) {
                int s = e * now.perElement + i;
                skin.row(probe, now.name(s), false);
                nameLines[e] = Math.max(nameLines[e], lines(probe, width));
                skin.text(probe, now.location(s), false);
                placeLines[e] = Math.max(placeLines[e], lines(probe, width));
            }
        }
        name.getLayoutParams().height = Math.max(1, nameLines[e]) * 9 * small;
        where.getLayoutParams().height = Math.max(1, placeLines[e]) * 9 * small;
        name.requestLayout();
    }

    private static int lines(TextView view, int width) {
        CharSequence text = view.getText();
        if (text.length() == 0) return 1;
        return StaticLayout.Builder.obtain(text, 0, text.length(), view.getPaint(), width)
                .setBreakStrategy(view.getBreakStrategy()).setHyphenationFrequency(view.getHyphenationFrequency())
                .setIncludePad(false).build().getLineCount();
    }

    // Room headings as text lines; chests as framed rows with Map at the right, which start the chest's route;
    // passive entries as text lines. Two to a line when every row fits half the width; a heading or a change
    // between chests and passive entries starts a new line.
    private void treasureBody() {
        int at = body(), side = Math.max(CompanionSkin.dp(getContext(), 48), CompanionBattlePanel.BAR * at);
        int n = now.rowCount();
        rowViews = new View[n];
        boolean pairs = n > 1;
        for (int i = 0; i < n; i++) pairs &= now.key(i) == 0 || halfWidth(i);
        LinearLayout pair = null;
        int pairKind = 0;
        for (int i = 0; i < n; i++) {
            int key = now.key(i);
            String label = now.row(i);
            if (key == 0) {
                fillPair(pair);
                pair = null;
                TextView heading = text(false, at);
                heading.setAccessibilityHeading(true);
                heading.setPadding(2 * at, 3 * at, 2 * at, at);
                say(heading, label, false);
                list.addView(heading, -1, -2);
                continue;
            }
            View row = key > 0 ? chestRow(i, side, at) : passiveRow(i, at);
            rowViews[i] = row;
            int kind = key > 0 ? 1 : -1;
            if (!pairs) {
                list.addView(row, -1, -2);
                continue;
            }
            if (pair == null || pair.getChildCount() == 2 || pairKind != kind) {
                fillPair(pair);
                pair = line();
                pairKind = kind;
                list.addView(pair, -1, -2);
            }
            pair.addView(row, new LayoutParams(0, -2, 1));
        }
        fillPair(pair);
    }

    private void fillPair(LinearLayout pair) {
        if (pair != null && pair.getChildCount() == 1) pair.addView(new Space(getContext()), new LayoutParams(0, 1, 1));
    }

    // Whether a row fits half the panel (game pixels), as Town's: padding, the longest word and Map.
    private boolean halfWidth(int i) {
        String end = now.key(i) > 0 ? skin.map : "";
        return 12 + skin.wordWidth(CompanionSkin.shown(now.row(i))) + (end.isEmpty() ? 0 : 4 + width(end)) <= GRID_WIDTH / 2 - 4;
    }

    private int width(String line) {
        int total = 0;
        for (String word : line.split(" ")) total += skin.wordWidth(word) + 4;
        return total;
    }

    private View chestRow(int i, int side, int at) {
        int key = now.key(i);
        LinearLayout row = line();
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(side);
        row.setPadding(6 * at, 3 * at, 6 * at, 3 * at);
        row.setBackground(skin.new Cell(8 * at, true));
        TextView label = text(false, at);
        label.setTag("name");
        row.addView(label, new LayoutParams(0, -2, 1));
        TextView value = text(false, at);
        say(value, skin.map, false);
        row.addView(value, -2, -2);
        row.setContentDescription(now.row(i) + ", " + skin.map);
        // The row names the Map snapshot its finger went down on, as the Map's own rows do.
        scroll.onTap(row, () -> {
            rowSeen = CompanionView.mapSnapshot;
            rowTurn = CompanionTouch.hostTurn();
            if (CompanionTouch.hostOwnsInput()) return;
            heldRow = i;
            refresh();
        }, () -> {
            rowSeen = 0;
            heldRow = -1;
            refresh();
        }, v -> {
            boolean pressed = rowSeen != 0;
            int seen = pressed ? rowSeen : CompanionView.mapSnapshot; // a screen reader's click
            rowSeen = 0;
            heldRow = -1;
            if (seen != 0 && v.isShown() && (pressed ? CompanionTouch.sameHostTurn(rowTurn) : !CompanionTouch.hostOwnsInput()))
                CompanionView.requestMap(seen, now.location, key);
            refresh();
        });
        return row;
    }

    private View passiveRow(int i, int at) {
        TextView row = text(false, at);
        row.setTag("name");
        row.setPadding(6 * at, 2 * at, 6 * at, 2 * at);
        return row;
    }

    // The marks: the chosen element's cells and strip, the chosen chest; a held target is marked instead.
    private void refresh() {
        if (page == Page.Djinn) {
            int first = now.perElement > 0 ? slot - slot % now.perElement : 0, marked = held >= 0 ? held : slot;
            for (int i = 0; i < cells.length; i++) {
                ((CompanionSkin.Cell) cells[i].getBackground()).mark(first + i == marked, false, false);
                cells[i].setSelected(first + i == marked);
            }
            boolean any = marked < now.slots();
            skin.row(name, any ? now.name(marked) : "", false);
            set(where, any ? now.location(marked) : "", false);
        } else {
            for (int i = 0; i < rowViews.length; i++) {
                View row = rowViews[i];
                if (row == null) continue;
                int key = now.key(i);
                boolean chosen = heldRow >= 0 ? i == heldRow : Math.abs(key) == now.selected;
                if (row.getBackground() instanceof CompanionSkin.Cell)
                    ((CompanionSkin.Cell) row.getBackground()).mark(chosen, false, false);
                row.setSelected(chosen);
                View label = row.findViewWithTag("name");
                if (label instanceof TextView) skin.row((TextView) label, now.row(i), chosen);
            }
        }
    }

    private void mark(View view, boolean chosen) {
        if (view.getBackground() instanceof CompanionSkin.Cell) ((CompanionSkin.Cell) view.getBackground()).mark(chosen, false, false);
        view.setSelected(chosen);
    }

    private LinearLayout line() { return CompanionKit.line(getContext()); }

    private LinearLayout column() { return CompanionKit.column(getContext()); }

    private TextView text(boolean control, int size) { return CompanionKit.text(skin, getContext(), size, control, touch); }

    private void say(TextView view, String value, boolean gold) { CompanionKit.say(skin, view, value, gold); }

    private void set(TextView view, String value, boolean gold) { CompanionKit.set(skin, view, value, gold); }

    private ImageView picture() { return CompanionKit.picture(getContext()); }

    private LayoutParams centred(int side, int times) { return CompanionKit.centred(side, times); }

    private void draw(ImageView view, Bitmap picture) { CompanionKit.draw(view, picture); }
}
