package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.text.Layout;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// The Party panel. Native builds every hero block and row and answers the touches: this view draws
// the last snapshot on the battle panel's kit and sends the row and target touched. It decides no
// eligibility; each row's state and targets say what a touch may do. Give, Equip, Remove and Djinn
// first ask native for a preview (Aim) and confirm on a second tap of the same choice. Change order
// exchanges two heroes' places by their Order rows; L and R take a Shortcut row.
final class CompanionPartyPanel extends LinearLayout {
    // One snapshot from companion_party.h; the layout is CompanionPartyPanel in android_display.h.
    static final class State {
        static final int CONDITIONS = 8, HERO_WORDS = 7 + CONDITIONS, ROW_WORDS = 21;
        // Row kinds, flags, targets, groups and states.
        static final int PSYNERGY = 1, ITEM = 2, GIVE = 3, EQUIP = 4, REMOVE = 5, DJINNI_SET = 6, DJINNI_GIVE = 7, DJINNI = 8,
                ORDER = 9, SHORTCUT = 10;
        static final int EQUIPPED = 1, BROKEN = 2, NEW = 4, SET = 8, RECOVERING = 16, SHORTCUT_L = 32, SHORTCUT_R = 64;
        static final int DISPLAY = 0, ONE_HERO = 1, WHOLE_PARTY = 2, FIELD = 3;
        static final int NO_GROUP = 0, REVIVE = 1, CURE_POISON = 2, HP_ONE = 3, HP_PARTY = 4, PP = 5, OTHER_ALLY = 6;
        static final int USABLE = 0, LOW_PP = 1, NOBODY = 2, FIELD_CLOSED = 3;
        // Request targets beside hero IDs.
        static final int TARGET_PARTY = 8, TARGET_FIELD = 9, TARGET_L = 11, TARGET_R = 12;
        static final State EMPTY = new State(0, 0, new String[0], new int[0], new String[0], new String[0], new int[0],
                new String[0], new int[0], new String[0], new String[0]);
        final int snapshot, field;
        private final String[] names, labels, descriptions, notes, shortcuts;
        private final int[] heroes, rows;
        // Each hero's Status page words and names, in `names` order.
        private final int[][] pages;
        private final String[][] pageNames;

        State(int snapshot, int field, String[] names, int[] heroes, String[] labels, String[] descriptions, int[] rows,
              String[] notes, int[] status, String[] statusNames, String[] shortcuts) {
            this.snapshot = snapshot;
            this.shortcuts = shortcuts;
            this.field = field;
            this.names = names;
            this.heroes = heroes;
            this.labels = labels;
            this.descriptions = descriptions;
            this.rows = rows;
            this.notes = notes;
            pages = new int[names.length][];
            pageNames = new String[names.length][];
            for (int i = 0, at = 0, named = 0; i < names.length; i++) {
                boolean whole = at + 2 <= status.length && at + 2 + status[at] <= status.length &&
                        named + status[at + 1] <= statusNames.length;
                pages[i] = whole ? Arrays.copyOfRange(status, at + 2, at + 2 + status[at]) : new int[0];
                pageNames[i] = whole ? Arrays.copyOfRange(statusNames, named, named + status[at + 1]) : new String[0];
                if (!whole) at = status.length;
                else {
                    named += status[at + 1];
                    at += 2 + status[at];
                }
            }
        }

        int heroCount() { return names.length; }
        String name(int i) { return names[i]; }
        int hero(int i, int word) { return heroes[i * HERO_WORDS + word]; }
        int heroId(int i) { return hero(i, 0); }
        boolean reserve(int i) { return hero(i, 1) != 0; }
        int level(int i) { return hero(i, 2); }
        int hp(int i) { return hero(i, 3); }
        int maxHp(int i) { return hero(i, 4); }
        int pp(int i) { return hero(i, 5); }
        int maxPp(int i) { return hero(i, 6); }
        int[] page(int i) { return pages[i]; }
        // The spell and caster on L (side 0) or R, "" for none.
        String shortcut(int side) { return side < shortcuts.length ? shortcuts[side] : ""; }
        String[] pageNames(int i) { return pageNames[i]; }
        int[] conditions(int i) {
            int at = i * HERO_WORDS + 7, n = 0;
            while (n < CONDITIONS && heroes[at + n] >= 0) n++;
            int[] out = new int[n];
            System.arraycopy(heroes, at, out, 0, n);
            return out;
        }

        int rowCount() { return labels.length; }
        String label(int i) { return labels[i]; }
        String description(int i) { return descriptions[i]; }
        int row(int i, int word) { return rows[i * ROW_WORDS + word]; }
        int rowHero(int i) { return row(i, 0); }
        int kind(int i) { return row(i, 1); }
        int icon(int i) { return row(i, 2); }
        int cost(int i) { return row(i, 3); }
        int count(int i) { return row(i, 4); }
        int flags(int i) { return row(i, 5); }
        int target(int i) { return row(i, 6); }
        int group(int i) { return row(i, 7); }
        int state(int i) { return row(i, 8); }
        int targets(int i) { return row(i, 9); }
        // Give: heroes the game refuses with its reason; Djinni Give or Trade: heroes taking it one way.
        int second(int i) { return row(i, 10); }
        // A hero's note on the row (Equip: that hero's comparison), by hero index.
        String note(int i, int hero) { return row(i, 11) < 0 ? "" : notes[row(i, 11) + hero]; }
        int slot(int i) { return row(i, 12); } // bag slot or Djinni ID
        int choice(int i, int hero) { return row(i, 13 + hero); } // Give: quantity | exchangeable slots << 5
    }

    static final int PSYNERGY_PAGE = 0, ITEMS_PAGE = 1, RECOVER_PAGE = 2, EQUIPMENT_PAGE = 3, DJINN_PAGE = 4, STATUS_PAGE = 5;

    // The activity keeps the chosen hero and page across a rebuild.
    interface Choice { void chose(int hero, int page); }

    // The smallest pane the panel is drawn for, in the game's pixels, as in the battle panel.
    private static final int GRID_WIDTH = 248, GRID_HEIGHT = 200;
    private final CompanionSkin skin;
    private final Consumer<CompanionView.Tab> selectTab;
    private final Choice choice;
    private CompanionBattlePanel.Art art;
    private State now = State.EMPTY;
    private int scale, small, touch, paneWidth, paneHeight;
    private boolean inBattle, reserveLabels, rosterScrolls;
    // The roster's form, chosen in onMeasure: its scale, every front hero in one row, the front cards'
    // HP and PP words; the party it was fitted for. The front portraits' scale (the roster's, or one
    // below in the bare one-row form). The page area's floor (the L/R line and three rows), a front card's
    // Downed line in pixels and its condition icons' scale (no taller than that line).
    private int rosterScale, rosterFace, pageMin, statusLine, rosterIcon = 1;
    private boolean rosterRow, frontLabels = true, refit;
    // The marked row is brought into view at the next layout, once the hint line has taken its height.
    private boolean reveal;
    private String fitWho = "";
    // The chosen hero ID and page, an armed row, the hero it aims at and the row held for its description.
    private int hero = -1, page = PSYNERGY_PAGE, armed = -1, aimed = -1, held = -1;
    // The item or Djinni chosen in the list, whose actions show in the strip (-1 none); the chooser's
    // choice (-1 none); the value sent to preview and the preview answering it.
    private int base = -1, extra = -1, sent = -1, previewed = -1;
    // The preview drawn in the list, and the one drawn when the current row press began: only a preview
    // the player saw before pressing confirms.
    private int drawn = -1, pressDrawn = -1;
    private boolean refused;
    private String[] preview = new String[0];
    // The overlay's hero cards, stepped down in onMeasure while they would scroll: 0 as built (one or two
    // columns), 1 as many columns as fit across, then the card text a size smaller per step (not below 3).
    // The overlay drawn in the list, and whether it holds cards.
    private int cardStep, overlayDrawn = NO_OVERLAY;
    private boolean overlayCards;
    // A row press: the snapshot and host turn at finger-down.
    private int rowSeen, rowTurn;
    // The arm a card was pressed under: its release does nothing once that arm has ended.
    private int cardArm;
    private boolean cardDown, actDown;
    // Change order: on until Done, a page or tab change, battle or the field closing; the hero marked
    // first (-1 none). The L (0) or R (1) shortcut chooser open in the list (-1 none).
    private boolean orderMode;
    private int orderFrom = -1, shoulder = -1;
    private String listKey = "", heroKey = "", listPlace = "", actionsKey = "";

    private TextView mapButton, described, hint, cancel, order, partyTitle, orderHint;
    private LinearLayout roster, reserves, list, strip, hintLine, actions;
    private CompanionScrollView scroll;
    private final TextView[] pages = new TextView[6];
    private final ArrayList<View> cards = new ArrayList<>();

    CompanionPartyPanel(Context context, CompanionSkin skin, Consumer<CompanionView.Tab> selectTab, Choice choice) {
        super(context);
        this.skin = skin;
        this.selectTab = selectTab;
        this.choice = choice;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
    }

    void art(CompanionBattlePanel.Art pictures) {
        art = pictures;
        if (scale != 0) build();
    }

    // The hero and page kept by the activity.
    void choose(int heroId, int pageIndex) {
        hero = heroId;
        page = pageIndex;
        if (scale != 0) refresh(true);
    }

    void battle(boolean active) {
        if (inBattle == active) return;
        inBattle = active;
        if (active) endModes(false);
        if (mapButton != null) say(mapButton, inBattle ? skin.monsters : skin.map, false);
        if (scale != 0) refresh(false);
    }

    void show(State state) {
        // A row native no longer offers (its field closed, its PP or targets gone) ends its arm too.
        if (state.snapshot != now.snapshot) disarm();
        else if (armed >= 0 && state.state(armed) != State.USABLE) armed = aimed = -1; // a held row stays held
        else if (aimed >= 0 && (state.targets(armed) & 1 << aimed) == 0 &&
                (state.kind(armed) != State.GIVE || (state.second(armed) & 1 << aimed) == 0)) aimed = -1;
        if (aimed < 0) forget();
        if (state.field == 0) endModes(false);
        now = state;
        // A swap renumbers the snapshot: order mode stays on, its marked hero kept while it is offered.
        if (orderFrom >= 0 && orderRow(orderFrom) < 0) orderFrom = -1;
        if (scale != 0) refresh(false);
    }

    // Native's preview of the value sent last: one card per hero it changes, or the game's refusal.
    void preview(int snapshot, int value, boolean refusal, String[] lines) {
        if (snapshot != now.snapshot || value != sent || armed < 0) return;
        previewed = lines.length == 0 ? -1 : value;
        refused = refusal;
        preview = lines;
        if (scale != 0) refresh(false);
    }

    private void forget() {
        extra = sent = previewed = drawn = -1;
        refused = false;
        preview = new String[0];
    }

    // A send, Cancel, a new snapshot, a page or tab change and host input end an arm and its aim.
    void disarm() {
        boolean was = armed >= 0 || held >= 0 || base >= 0;
        armed = aimed = held = base = -1;
        forget();
        if (was && scale != 0) {
            scroll.cancelTap();
            refresh(false);
        }
    }

    // Done, Cancel, a page or tab change, battle and the field closing end order mode and the chooser.
    private void endModes(boolean redraw) {
        if (!orderMode && shoulder < 0) return;
        orderMode = false;
        orderFrom = shoulder = -1;
        if (redraw && scale != 0) refresh(false);
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE) {
            disarm();
            endModes(true);
        }
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = Math.max(1, Math.min(width / GRID_WIDTH, height / GRID_HEIGHT));
        if (fit != scale || width != paneWidth || height != paneHeight || refit) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            rosterScrolls = refit = false;
            rosterScale = rosterFace = fit;
            rosterRow = false;
            build();
        }
        super.onMeasure(widthSpec, heightSpec);
        // The one place the roster's form is chosen: while the page area is shorter than the L/R line
        // and three rows, the roster steps down a form; every page then fills the same area. A pane too
        // short even for the smallest form scrolls the heroes and page buttons with the rows.
        while (!rosterScrolls && pageArea() < pageMin) {
            if (smallerRoster()) refresh(false);
            else {
                rosterScrolls = true;
                build();
            }
            super.onMeasure(widthSpec, heightSpec);
        }
        // Then the overlay's hero cards, the roster's form kept: while they would scroll, they take more
        // columns, then smaller text. What fits no step scrolls.
        while (!rosterScrolls && overlayCards && scroll.getChildCount() > 0 &&
                scroll.getChildAt(0).getMeasuredHeight() > scroll.getMeasuredHeight() && smallerCards()) {
            buildOverlay(overlayDrawn, false);
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    // The card ladder's next step; false past the last. Reset only where the overlay is built for new content.
    private boolean smallerCards() {
        if (cardStep > 0 && cardText() <= 3) return false;
        cardStep++;
        return true;
    }

    // The card lines' text size at the card step: the panel's small text, a size smaller each step after the first.
    private int cardText() {
        return cardStep <= 1 ? small : Math.max(3, small - (cardStep - 1));
    }

    @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
        super.onLayout(changed, l, t, r, b);
        if (!reveal || held >= 0) return; // never under a held finger: the reveal waits for its release
        reveal = false;
        // The hint line took its height from the list: the marked row moves back into view.
        int marked = base >= 0 ? base : armed;
        for (int i = 0; i < list.getChildCount(); i++) {
            View row = list.getChildAt(i);
            boolean hit = Integer.valueOf(marked).equals(row.getTag());
            if (!hit && row.getTag() == null && row instanceof LinearLayout) // a line holding two rows
                for (int c = 0; c < ((ViewGroup) row).getChildCount(); c++)
                    hit |= Integer.valueOf(marked).equals(((ViewGroup) row).getChildAt(c).getTag());
            if (!hit) continue;
            int top = list.getTop() + row.getTop(), bottom = list.getTop() + row.getBottom(), y = scroll.getScrollY();
            if (bottom > y + scroll.getHeight()) scroll.scrollTo(0, Math.min(top, bottom - scroll.getHeight()));
            else if (top < y) scroll.scrollTo(0, top);
            return;
        }
    }

    // The page area as every page would have it idle: with the description lines (hidden without a
    // description and on the Status page, the whole strip with them), without the hint line, and with every
    // front card's Downed or Poisoned line shown where it can show, so a falling hero takes no row.
    private int pageArea() {
        int area = scroll.getMeasuredHeight() + (hintLine.getVisibility() == GONE ? 0 : hintLine.getMeasuredHeight()) -
                (described.getVisibility() == GONE ? 2 * 9 * small : 0) - (strip.getVisibility() == GONE ? 4 * scale : 0);
        // A labelled card's icons sit on its name line: its word line shows only for an icon the cartridge lacks.
        boolean words = art == null || art.conditions.get(1) == null || art.conditions.get(2) == null ||
                art.conditions.get(16) == null;
        for (int r = 0; r < roster.getChildCount(); r++) {
            LinearLayout line = (LinearLayout) roster.getChildAt(r);
            int tallest = line.getMeasuredHeight();
            for (int c = 0; c < line.getChildCount(); c++) {
                View card = line.getChildAt(c), status = card.findViewWithTag("under"), face = card.findViewWithTag("face");
                if (status == null && words) status = card.findViewWithTag("status");
                if (status == null || face == null || status.getVisibility() != GONE) continue;
                int values = ((View) status.getParent()).getMeasuredHeight() + statusLine;
                tallest = Math.max(tallest, card.getPaddingTop() + card.getPaddingBottom() +
                        Math.max(face.getVisibility() == GONE ? 0 : face.getMeasuredHeight(), values));
            }
            area -= tallest - line.getMeasuredHeight();
        }
        return area;
    }

    // The ladder, the text shrinking last: at each roster scale from the panel's down to 3, the natural
    // form (two columns, or one row when the cards fit across with their words) with the portraits at
    // that scale, then every front hero in one row with bare values, the portraits a scale smaller (not
    // below 2) when the bare cards would not fit across with them at the roster's. A labelled card's
    // text column is as tall as its portrait, so smaller portraits alone gain nothing there. A one-row
    // step that fits neither way is skipped. False past the last.
    private boolean smallerRoster() {
        int low = Math.min(scale, 3), front = 0, r = rosterScale, least = Math.max(Math.min(r, 2), r - 1);
        for (int i = 0; i < now.heroCount(); i++) if (!now.reserve(i)) front++;
        // A skipped step leaves the form as it was, so the scrolling fallback keeps the last form that fits across.
        if (!rosterRow) {
            boolean across = front <= 1 || paneWidth / front >= cardWidth(true, r, r);
            for (int face = r; !across && face >= least; face--)
                if (paneWidth / Math.max(1, front) >= cardWidth(false, r, face)) {
                    rosterRow = true;
                    rosterFace = face;
                    return true;
                }
        }
        if (rosterScale <= low) return false;
        rosterFace = --rosterScale;
        rosterRow = false;
        return true;
    }

    // A front card's width in pixels: the portrait at its scale, then the widest of its name line and
    // values at the text's. A bare card is measured to its padding (2 + 3 + 1 + 1 inside the frame) and its
    // name line's gaps (the level's 3 + 2 padding and a 5-pixel space, against width()'s 4 a word): + 5. A
    // labelled card keeps the earlier margin, so its forms are unchanged.
    private int cardWidth(boolean words, int text, int face) {
        int word = width(words ? skin.hp + " 9999/9999" : "9999/9999");
        for (int i = 0; i < now.heroCount(); i++)
            if (!now.reserve(i)) // a space typed into a name draws 5 pixels against width()'s 4
                word = Math.max(word, width(now.name(i) + " Lv 99") + now.name(i).split(" ", -1).length - 1);
        return (word + (words ? 8 : 5)) * text + CompanionBattlePanel.Art.PORTRAIT * face; // bare was + 4
    }

    // One line of the game font at a size, as Android measures it.
    private int lineHeight(int size) {
        TextView probe = text(false, size);
        say(probe, skin.downed, false);
        probe.measure(MeasureSpec.UNSPECIFIED, MeasureSpec.UNSPECIFIED);
        return probe.getMeasuredHeight();
    }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = Math.max(1, scale - 1);
        touch = Math.max(CompanionSkin.dp(c, 48), 12 * scale);
        // The L/R line, reserved on every page so the roster never changes between pages, and three
        // rows as buildRows makes them.
        pageMin = touch + 3 * Math.max(CompanionSkin.dp(c, 48),
                Math.max(CompanionBattlePanel.Art.SMALL_ICON * scale, lineHeight(scale)) + 6 * scale);
        // The caption row, as the Map's: Party, then the other tabs.
        LinearLayout caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(touch);
        caption.setPadding(4 * scale, 0, 0, 0);
        addView(caption, -1, -2);
        TextView title = partyTitle = text(false, scale);
        title.setAccessibilityHeading(true);
        say(title, skin.party, false);
        caption.addView(title, new LayoutParams(0, -2, 1));
        // Order mode's hint takes the title's place, beside Done; the strip below stays hidden. A step
        // smaller than the buttons, so two lines fit the caption's touch height and nothing below moves.
        orderHint = text(false, Math.max(1, small - 1));
        orderHint.setVisibility(GONE);
        caption.addView(orderHint, new LayoutParams(0, -2, 1));
        // Change order, while nothing is chosen and a hero can move; Done in order mode ends it.
        order = text(true, small);
        say(order, skin.changeOrder, false);
        // The press keeps the caption seen at finger-down: Done ends order mode even if the field closed meanwhile.
        CompanionTouch.hostPress(order, () -> orderMode ? 2 : 1, null, seen -> {
            if (seen == 2) {
                endModes(true);
                return;
            }
            disarm();
            shoulder = orderFrom = -1;
            orderMode = true;
            refresh(false);
        }, null);
        caption.addView(order, new LayoutParams(-2, touch));
        CompanionView.Tab[] tabs = {CompanionView.Tab.Map, CompanionView.Tab.Journal, CompanionView.Tab.Settings};
        String[] labels = {inBattle ? skin.monsters : skin.map, skin.journal, skin.settings};
        for (int i = 0; i < tabs.length; i++) {
            CompanionView.Tab tab = tabs[i];
            TextView button = text(true, small);
            say(button, labels[i], false);
            CompanionTouch.hostPress(button, () -> 1, null, seen -> selectTab.accept(tab), null);
            caption.addView(button, new LayoutParams(-2, touch));
            if (i == 0) mapButton = button;
        }
        scroll = new CompanionScrollView(c);
        scroll.setFocusable(false);
        LinearLayout content = column(), top = rosterScrolls ? content : this;
        scroll.addView(content, -1, -2);
        roster = column();
        top.addView(roster, -1, -2);
        reserves = column();
        top.addView(reserves, -1, -2);
        // Psynergy, Items, Recover, Equipment, Djinn and Status pages.
        LinearLayout tabsLine = line();
        tabsLine.setPadding(scale, scale, scale, 0);
        top.addView(tabsLine, -1, -2);
        String[] names = new String[pages.length];
        for (int i = 0; i < names.length; i++) names[i] = pageName(i);
        int wanted = 0;
        for (String name : names) wanted += width(name) + 8;
        int size = wanted * scale <= paneWidth ? scale : small;
        for (int i = 0; i < names.length; i++) {
            int index = i;
            TextView button = text(true, size);
            button.setGravity(Gravity.CENTER);
            button.setPadding(2 * size, 2 * size, 2 * size, 2 * size);
            say(button, names[i], false);
            CompanionTouch.hostPress(button, () -> 1, null, seen -> {
                if (index != page) {
                    page = index;
                    disarm();
                    endModes(false);
                    choice.chose(hero, page);
                    refresh(true);
                }
            }, null);
            pages[i] = button;
            // Each button's share follows its name, so six fit where equal shares would cut the longest.
            tabsLine.addView(button, new LayoutParams(0, touch, width(names[i]) + 8));
        }
        addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        list.setPadding(4 * scale, 0, 4 * scale, 0);
        content.addView(list, -1, -2);
        // The held or armed row's description, two lines while there is one, then, only while busy, a line
        // with the chosen item's or Djinni's actions, the hint and Cancel at the right (touch-high beside
        // buttons, one text line for a hint alone). Only the list's height gives way to it.
        strip = column();
        strip.setPadding(4 * scale, 2 * scale, scale, 2 * scale);
        addView(strip, -1, -2);
        // Heights in the game font's 9-pixel lines: an empty line measured by Android would be taller.
        described = text(false, small);
        strip.addView(described, -1, 2 * 9 * small);
        hintLine = line();
        hintLine.setGravity(Gravity.CENTER_VERTICAL);
        strip.addView(hintLine, -1, touch);
        actions = line();
        hintLine.addView(actions, -2, touch);
        // The hint wraps to a second line beside the actions rather than being cut.
        hint = text(false, small);
        hint.setPadding(2 * scale, 0, 0, 0);
        hint.setGravity(Gravity.CENTER_VERTICAL);
        hintLine.addView(hint, new LayoutParams(0, touch, 1));
        cancel = text(true, small);
        say(cancel, skin.cancel, false);
        CompanionTouch.hostPress(cancel, () -> 1, null, seen -> {
            disarm();
            endModes(true);
        }, null);
        hintLine.addView(cancel, new LayoutParams(-2, touch));
        listKey = heroKey = actionsKey = "";
        refresh(true);
    }

    // Front heroes and reserves in snapshot order.
    private int heroIndex(int id) {
        for (int i = 0; i < now.heroCount(); i++)
            if (now.heroId(i) == id) return i;
        return -1;
    }

    private void refresh(boolean rebuildList) {
        boolean status = false; // no page without the cartridge's Status labels
        for (int i = 0; i < now.heroCount(); i++) status |= now.page(i).length > 0;
        if (!status && now.heroCount() > 0 && page == STATUS_PAGE) {
            page = PSYNERGY_PAGE;
            choice.chose(hero, page);
        }
        if (heroIndex(hero) < 0 && now.heroCount() > 0) {
            hero = now.heroId(0);
            choice.chose(hero, page);
        }
        String who = Arrays.toString(heroIds());
        for (int i = 0; i < now.heroCount(); i++) who += "\n" + now.name(i); // a name holds no newline
        // Another party is fitted again from the largest form (onMeasure steps it down).
        if (!who.equals(fitWho)) {
            if (!fitWho.isEmpty() && rosterScrolls) refit = true;
            fitWho = who;
            rosterScale = rosterFace = scale;
            rosterRow = false;
        }
        String key = who + scale + "/" + rosterScale + "/" + rosterFace + rosterRow + (art == null ? "" : art.hashCode());
        if (!key.equals(heroKey)) {
            heroKey = key;
            buildRoster();
        }
        showHeroes();
        int[] shown = pageRows();
        int over = overlay();
        StringBuilder rows = new StringBuilder().append(page).append('/').append(hero).append(':');
        if (over == SHORTCUTS) {
            rows.append("shortcuts").append(shoulder).append(now.snapshot);
            for (int i : kindRows(State.SHORTCUT)) rows.append(i).append(now.label(i)).append(Arrays.toString(rowWords(i)));
        } else if (over != NO_OVERLAY) {
            rows.append("over").append(over).append('/').append(armed).append('/').append(aimed).append('/')
                    .append(extra).append('/').append(previewed).append(refused).append(Arrays.toString(preview))
                    .append(Arrays.toString(rowWords(overlayRow()))).append(now.snapshot);
        } else if (page == STATUS_PAGE) {
            int at = heroIndex(hero);
            if (at >= 0) rows.append(Arrays.toString(now.page(at))).append(Arrays.toString(now.pageNames(at)))
                    .append(now.hp(at)).append('/').append(now.maxHp(at)).append('/').append(now.pp(at)).append('/')
                    .append(now.maxPp(at)).append(Arrays.toString(now.conditions(at)));
        } else {
            if (page == PSYNERGY_PAGE) rows.append(now.shortcut(0)).append('/').append(now.shortcut(1)).append(usable(State.SHORTCUT));
            for (int i : shown) {
                rows.append(i).append(now.label(i)).append(Arrays.toString(rowWords(i)));
                if (page == RECOVER_PAGE || page == EQUIPMENT_PAGE) rows.append(now.name(now.rowHero(i)));
            }
        }
        // New values on the same snapshot wait while a finger is on a row, so the press is not cancelled.
        if (rebuildList || rowSeen != now.snapshot && !rows.toString().equals(listKey)) {
            listKey = rows.toString();
            // A used row's new values keep the list where it was; another page, hero or choice starts at the top.
            String place = page + "/" + hero + "/" + scale + "/" + over;
            overlayCards = false;
            cardStep = 0; // new content is fitted again from the first card step (onMeasure steps it down)
            if (over != NO_OVERLAY) buildOverlay(over, !place.equals(listPlace));
            else if (page == STATUS_PAGE) buildStatus(!place.equals(listPlace));
            else buildRows(shown, !place.equals(listPlace));
            listPlace = place;
        }
        for (int i = 0; i < pages.length; i++) {
            boolean on = i == page;
            ((CompanionSkin.Cell) pages[i].getBackground()).mark(on, false, false);
            set(pages[i], pageName(i), on);
            pages[i].setSelected(on);
        }
        pages[STATUS_PAGE].setVisibility(status || now.heroCount() == 0 ? VISIBLE : GONE);
        showActions();
        showMarks();
    }

    private String pageName(int button) {
        // The Items string carries the old view's legend after a wide gap.
        String items = skin.items.split("   ")[0];
        return new String[] {skin.psynergy, items, skin.recover, skin.equipment, skin.djinn, skin.status}[button];
    }

    private int[] heroIds() {
        int[] ids = new int[now.heroCount()];
        for (int i = 0; i < ids.length; i++) ids[i] = now.heroId(i) | (now.reserve(i) ? 8 : 0);
        return ids;
    }

    private int[] rowWords(int row) {
        int[] words = new int[State.ROW_WORDS];
        for (int w = 0; w < words.length; w++) words[w] = now.row(row, w);
        return words;
    }

    // The page's rows: the chosen hero's Psynergy, Items or Djinn; every hero's recovery by group; or every
    // hero's gear (Equip and Remove rows), the newly found piece first; then snapshot order.
    private int[] pageRows() {
        ArrayList<Integer> rows = new ArrayList<>();
        if (page == STATUS_PAGE) return new int[0];
        int at = heroIndex(hero);
        int kind = page == ITEMS_PAGE ? State.ITEM : page == DJINN_PAGE ? State.DJINNI : State.PSYNERGY;
        for (int i = 0; i < now.rowCount(); i++) {
            if (page == RECOVER_PAGE ? now.group(i) != State.NO_GROUP :
                    // A worn piece has Equip (to another hero) and Remove rows: listed once.
                    page == EQUIPMENT_PAGE ? now.kind(i) == State.EQUIP || now.kind(i) == State.REMOVE &&
                            !(i > 0 && now.kind(i - 1) == State.EQUIP && now.rowHero(i - 1) == now.rowHero(i) &&
                              now.slot(i - 1) == now.slot(i)) :
                    now.rowHero(i) == at && now.kind(i) == kind)
                rows.add(i);
        }
        if (page == RECOVER_PAGE) rows.sort((a, b) -> now.group(a) != now.group(b) ?
                Integer.compare(now.group(a), now.group(b)) : Integer.compare(a, b));
        if (page == EQUIPMENT_PAGE) rows.sort((a, b) -> Integer.compare(now.flags(b) & State.NEW, now.flags(a) & State.NEW));
        return rows.stream().mapToInt(Integer::intValue).toArray();
    }

    // The rows of one kind, in snapshot order.
    private int[] kindRows(int kind) {
        ArrayList<Integer> rows = new ArrayList<>();
        for (int i = 0; i < now.rowCount(); i++)
            if (now.kind(i) == kind) rows.add(i);
        return rows.stream().mapToInt(Integer::intValue).toArray();
    }

    // Whether native offers any row of the kind now.
    private boolean usable(int kind) {
        for (int i : kindRows(kind))
            if (now.state(i) == State.USABLE) return true;
        return false;
    }

    // Hero `id`'s Order row, or -1.
    private int orderRow(int id) {
        int at = heroIndex(id);
        for (int i : kindRows(State.ORDER))
            if (now.rowHero(i) == at) return i;
        return -1;
    }

    // A bag item's or Djinni's action rows: the rows of its hero and slot, in snapshot order.
    private int[] family(int row) {
        ArrayList<Integer> rows = new ArrayList<>();
        boolean djinni = now.kind(row) >= State.DJINNI_SET;
        for (int i = 0; i < now.rowCount(); i++) {
            int kind = now.kind(i);
            if (now.rowHero(i) != now.rowHero(row) || now.slot(i) != now.slot(row)) continue;
            if (djinni ? kind == State.DJINNI_SET || kind == State.DJINNI_GIVE :
                    kind >= State.GIVE && kind <= State.REMOVE || kind == State.ITEM && now.target(i) != State.DISPLAY)
                rows.add(i);
        }
        return rows.stream().mapToInt(Integer::intValue).toArray();
    }

    private boolean familyPage() {
        return page == ITEMS_PAGE || page == EQUIPMENT_PAGE || page == DJINN_PAGE;
    }

    // A row the list offers now: its own state, or on the item and Djinn pages any of its actions'.
    private boolean offered(int row) {
        if (!familyPage()) return now.state(row) == State.USABLE;
        for (int i : family(row))
            if (now.state(i) == State.USABLE) return true;
        return false;
    }

    private void buildRoster() {
        cards.clear();
        ArrayList<View> front = new ArrayList<>(), back = new ArrayList<>();
        // A card is the portrait with the values beside it, as battle's two-column cards, at the
        // roster's scale (onMeasure's ladder).
        int words = 0, r = rosterScale;
        for (int i = 0; i < now.heroCount(); i++) if (!now.reserve(i)) words++;
        boolean across = words <= 1 || paneWidth / words >= cardWidth(true, r, r);
        // In one row forced by the ladder, the front cards drop the HP and PP words (the spoken text keeps them).
        frontLabels = across || !rosterRow;
        across |= rosterRow;
        statusLine = lineHeight(r);
        rosterIcon = Math.max(1, statusLine / CompanionBattlePanel.Art.SMALL_ICON);
        for (int i = 0; i < now.heroCount(); i++) {
            View card = now.reserve(i) ? reserveCard(i) : heroCard(i);
            card.setTag(now.heroId(i));
            int id = now.heroId(i);
            CompanionTouch.hostPress(card, () -> now.snapshot == 0 ? 1 : now.snapshot, seen -> {
                cardArm = armed;
                cardDown = true;
                pressDrawn = drawn;
            }, seen -> tapHero(seen, id), () -> cardDown = false);
            cards.add(card);
            (now.reserve(i) ? back : front).add(card);
        }
        fill(roster, front.toArray(new View[0]), across ? Math.max(1, front.size()) : 2);
        // Reserves: one line of up to four compact cards under the front heroes, the HP and PP words
        // dropped when four labelled cards would not fit across (the spoken text keeps them).
        int need = width(skin.hp + " 9999/9999");
        for (int i = 0; i < now.heroCount(); i++)
            if (now.reserve(i)) need = Math.max(need, width(now.name(i)));
        reserveLabels = Math.min(4, back.size()) * (need * reserveScale() + 5 * r) <= paneWidth;
        fill(reserves, back.toArray(new View[0]), Math.max(1, Math.min(4, back.size())));
    }

    // The reserves' text: a step below the roster's, never below 3 (or the panel's own scale when smaller).
    private int reserveScale() {
        return Math.max(Math.min(3, scale), rosterScale - 1);
    }

    // The value at a list row's right: PP cost, count, [E], or a Djinni's state.
    private String rowEnd(int i) {
        int kind = now.kind(i);
        boolean item = kind >= State.ITEM && kind <= State.REMOVE, djinni = kind == State.DJINNI;
        String end = "";
        if (!item && !djinni && now.cost(i) >= 0) end = now.cost(i) + " " + skin.pp;
        if (item && now.count(i) > 1) end = String.valueOf(now.count(i));
        if ((now.flags(i) & State.EQUIPPED) != 0) end = end.isEmpty() ? "[E]" : end + " [E]";
        if (djinni) end = (now.flags(i) & State.RECOVERING) != 0 ? skin.recovering :
                (now.flags(i) & State.SET) != 0 ? skin.set : skin.standby;
        return end;
    }

    // Whether a list row fits half the panel (game pixels): padding, icon, the name's longest word and the value
    // as drawn (width() counts a gap after its last word). Earthquake 7 PP fits (117); Granite Recovering does not.
    private boolean halfWidth(int i) {
        int word = 0;
        for (String w : now.label(i).split(" ")) word = Math.max(word, skin.wordWidth(w));
        String end = rowEnd(i);
        return 12 + CompanionBattlePanel.Art.SMALL_ICON + 8 + word + (end.isEmpty() ? 0 : width(end) - 4) <= GRID_WIDTH / 2 - 4;
    }

    // A line's width in game pixels: its words and a space between them.
    private int width(String line) {
        int total = 0;
        for (String word : line.split(" ")) total += skin.wordWidth(word) + 4;
        return total;
    }

    private View heroCard(int i) {
        int scale = rosterScale; // the roster's own scale
        LinearLayout card = line();
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(2 * scale, scale, scale, scale);
        card.setBackground(skin.new Cell(8 * scale, false));
        ImageView face = picture();
        face.setTag("face");
        int size = rosterFace; // the roster's scale, or one smaller in the bare one-row form
        LayoutParams portrait = new LayoutParams(CompanionBattlePanel.Art.PORTRAIT * size, CompanionBattlePanel.Art.PORTRAIT * size);
        portrait.gravity = Gravity.CENTER;
        card.addView(face, portrait);
        // The card is as tall as its content: a smaller portrait is still a touch target above 48dp.
        LinearLayout values = column();
        // A pixel more above, below and right, so a marked card's frame never covers the values.
        values.setPadding(3 * scale, scale, scale, scale);
        card.addView(values, new LayoutParams(0, -2, 1));
        // The name, level and condition icons on one line, the icons in one row no taller than the name;
        // HP and PP; the Downed or Poisoned word only for an icon the cartridge lacks.
        LinearLayout title = line();
        title.setGravity(Gravity.CENTER_VERTICAL);
        values.addView(title, -1, -2);
        TextView name = text(false, scale);
        name.setTag("name");
        title.addView(name, -2, -2);
        TextView level = text(false, scale);
        level.setPadding(3 * scale, 0, 2 * scale, 0);
        level.setTag("level");
        title.addView(level, -2, -2);
        CompanionBattlePanel.Conditions icons = new CompanionBattlePanel.Conditions(getContext(), rosterIcon, art, true);
        icons.setTag("conditions");
        if (frontLabels) title.addView(icons, -2, -2);
        TextView stats = text(false, scale);
        stats.setTag("stats");
        values.addView(stats, -1, -2);
        TextView status = text(false, scale);
        status.setTag("status");
        if (frontLabels) values.addView(status, -1, -2);
        else { // a bare card has no room beside the name: the icons go on the Downed line, kept in the fit
            LinearLayout under = line();
            under.setGravity(Gravity.CENTER_VERTICAL);
            under.setTag("under");
            under.addView(status, -2, -2);
            under.addView(icons, -2, -2);
            values.addView(under, -1, -2);
        }
        return card;
    }

    private View reserveCard(int i) {
        int scale = rosterScale, small = reserveScale(); // the roster's own scale; reserves a step below it, not below 3
        LinearLayout card = column();
        card.setPadding(3 * scale, scale, 2 * scale, scale); // top, bottom were 2 * scale: room for Status below
        card.setBackground(skin.new Cell(8 * scale, false));
        LinearLayout title = line();
        title.setGravity(Gravity.CENTER_VERTICAL);
        card.addView(title, -2, -2);
        TextView name = text(false, small);
        name.setTag("name");
        name.setPadding(0, 0, small, 0);
        title.addView(name, -2, -2);
        // Icons a step smaller than the name, so the line keeps the name's height.
        CompanionBattlePanel.Conditions icons = new CompanionBattlePanel.Conditions(getContext(), Math.max(1, small - 1), art);
        icons.setTag("conditions");
        title.addView(icons, -2, -2);
        TextView stats = text(false, small);
        stats.setTag("stats");
        card.addView(stats, -2, -2);
        TextView status = text(false, small);
        status.setTag("status");
        status.setVisibility(GONE);
        card.addView(status, -2, -2);
        return card;
    }

    private void showHeroes() {
        for (View card : cards) {
            int i = heroIndex((Integer) card.getTag());
            if (i < 0) continue;
            boolean down = now.hp(i) == 0;
            int[] conditions = now.conditions(i);
            set(card.findViewWithTag("name"), now.name(i), false);
            String hp = skin.hp + " " + now.hp(i) + "/" + now.maxHp(i), pp = skin.pp + " " + now.pp(i) + "/" + now.maxPp(i);
            boolean bare = card.findViewWithTag("face") == null ? !reserveLabels : !frontLabels;
            set(card.findViewWithTag("stats"), bare ? now.hp(i) + "/" + now.maxHp(i) + "\n" + now.pp(i) + "/" + now.maxPp(i) :
                    hp + "\n" + pp, false);
            boolean poisoned = Arrays.stream(conditions).anyMatch(icon -> icon == 1 || icon == 2);
            String said = now.name(i) + ", " + hp + ", " + pp + (down ? ", " + skin.downed : poisoned ? ", " + skin.poisoned : "");
            card.setContentDescription(said);
            ImageView face = card.findViewWithTag("face");
            if (face == null) { // a reserve: its icons beside the name, dimmed when down
                card.setAlpha(down ? .5f : 1f);
                ((CompanionBattlePanel.Conditions) card.findViewWithTag("conditions")).show(conditions);
                // Languages without the icons get the Downed or Poisoned word, as the front cards.
                boolean word = Arrays.stream(conditions).anyMatch(icon -> (icon == 1 || icon == 2 || icon == 16) &&
                        (art == null || art.conditions.get(icon) == null));
                TextView status = card.findViewWithTag("status");
                status.setVisibility(word ? VISIBLE : GONE);
                set(status, down ? skin.downed : skin.poisoned, false);
                continue;
            }
            set(card.findViewWithTag("level"), "Lv " + now.level(i), false);
            Bitmap portrait = art == null ? null : art.portraits.get(now.heroId(i));
            draw(face, portrait);
            face.setVisibility(portrait == null ? GONE : VISIBLE);
            face.setAlpha(down ? .5f : 1f);
            // Languages without the status icons keep the Poisoned word, as in battle; without the down
            // icon (16) the Downed word stands for it.
            boolean downWord = down && (art == null || art.conditions.get(16) == null);
            boolean poisonWord = !down && Arrays.stream(conditions).anyMatch(icon ->
                    (icon == 1 || icon == 2) && (art == null || art.conditions.get(icon) == null));
            TextView status = card.findViewWithTag("status");
            status.setVisibility(downWord || poisonWord ? VISIBLE : GONE);
            set(status, downWord ? skin.downed : poisonWord ? skin.poisoned : "", false);
            // Only the icons the cartridge has: the row holds no gaps.
            int[] shown = Arrays.stream(conditions).filter(icon -> art != null && art.conditions.get(icon) != null).toArray();
            ((CompanionBattlePanel.Conditions) card.findViewWithTag("conditions")).show(shown);
            View under = card.findViewWithTag("under");
            if (under != null) under.setVisibility(downWord || poisonWord || shown.length > 0 ? VISIBLE : GONE);
        }
    }

    // Marks: the chosen hero when nothing is armed; the affected heroes of a whole-party row; the aimed hero;
    // in order mode only the hero marked to move.
    private void showMarks() {
        boolean party = armed >= 0 && now.target(armed) == State.WHOLE_PARTY;
        for (View card : cards) {
            int id = (Integer) card.getTag();
            boolean chosen = orderMode ? id == orderFrom : armed < 0 && id == hero, aim = armed >= 0 && id == aimed;
            boolean affected = party && (now.targets(armed) & 1 << id) != 0;
            ((CompanionSkin.Cell) card.getBackground()).mark(chosen || aim, aim, affected);
            card.setSelected(chosen || aim);
            set(card.findViewWithTag("name"), nameOf(id), chosen || aim);
        }
        int marked = base >= 0 ? base : armed;
        for (int i = 0; i < list.getChildCount(); i++) {
            View line = list.getChildAt(i);
            boolean pair = line.getTag() == null && line instanceof LinearLayout; // a line holding two rows
            for (int c = 0; c < (pair ? ((ViewGroup) line).getChildCount() : 1); c++) {
                View row = pair ? ((ViewGroup) line).getChildAt(c) : line;
                if (row.getBackground() instanceof CompanionSkin.Cell && row.getTag() instanceof Integer)
                    ((CompanionSkin.Cell) row.getBackground()).mark(Integer.valueOf(marked).equals(row.getTag()), false, false);
            }
        }
        String text = "";
        boolean use = armed >= 0 && now.kind(armed) <= State.ITEM;
        if (held >= 0 && held < now.rowCount()) {
            text = now.description(held);
        } else if (marked >= 0) {
            text = now.description(marked);
            int at = heroIndex(aimed);
            if (use && at >= 0) text += "\n" + now.name(at) + "  " + skin.hp + " " + now.hp(at) + "/" + now.maxHp(at) +
                    "  " + skin.pp + " " + now.pp(at) + "/" + now.maxPp(at);
        }
        set(described, text, false);
        // The description's lines show only with a description (the Status page arms nothing: its rows take
        // them); the hint line only while busy outside order mode. The fit counts the lines and not the hint
        // line, so the roster keeps its form. The marked row stays in view, never moved under a held finger.
        boolean busy = marked >= 0 || orderMode || shoulder >= 0;
        boolean ordering = !busy && !inBattle && usable(State.ORDER);
        boolean describe = page != STATUS_PAGE && !text.isEmpty(), hinted = busy && !orderMode;
        if (busy && held < 0 && (hinted && hintLine.getVisibility() == GONE ||
                describe && described.getVisibility() == GONE)) reveal = true;
        described.setVisibility(describe ? VISIBLE : GONE);
        hintLine.setVisibility(hinted ? VISIBLE : GONE);
        strip.setVisibility(hinted || describe ? VISIBLE : GONE);
        // Order mode ends by the caption's Done.
        cancel.setVisibility(marked >= 0 || shoulder >= 0 ? VISIBLE : GONE);
        // A touch-high line only beside buttons; a hint alone is one text line.
        int lineHeight = cancel.getVisibility() == VISIBLE || actions.getChildCount() > 0 ? touch : -2;
        if (hintLine.getLayoutParams().height != lineHeight) {
            hintLine.getLayoutParams().height = lineHeight;
            hint.getLayoutParams().height = lineHeight;
            hintLine.requestLayout();
        }
        set(order, orderMode ? skin.done : skin.changeOrder, false);
        order.setVisibility(ordering || orderMode ? VISIBLE : GONE);
        String line = "";
        if (orderMode) line = orderFrom < 0 ? skin.choosePair : String.format(skin.swapWith, nameOf(orderFrom));
        else if (shoulder >= 0) line = skin.psynergy + " → " + (shoulder == 0 ? "L" : "R");
        else if (use) line = party || aimed >= 0 ? skin.tapToConfirm : skin.chooseTarget;
        else if (armed >= 0 && previewed >= 0 && !refused) line = skin.tapToConfirm;
        else if (armed >= 0 && aimed >= 0 && options(aimed).length > 1)
            line = now.kind(armed) == State.GIVE && (now.choice(armed, heroIndex(aimed)) & 31) > 1 ? skin.howMany :
                   now.kind(armed) == State.GIVE || now.kind(armed) == State.EQUIP ? skin.swapFor : skin.chooseTarget;
        else if (armed >= 0) line = now.kind(armed) == State.GIVE ? skin.giveTo : skin.chooseTarget;
        set(hint, orderMode ? "" : line, false);
        set(orderHint, orderMode ? line : "", false);
        partyTitle.setVisibility(orderMode ? GONE : VISIBLE);
        orderHint.setVisibility(orderMode ? VISIBLE : GONE);
    }

    private String nameOf(int id) {
        int at = heroIndex(id);
        return at < 0 ? "" : now.name(at);
    }

    // A finger down marks the row and shows its description; lifting it on the same row confirms.
    // Sliding off or scrolling sends nothing, and a dimmed or closed row never arms.
    private void buildRows(int[] shown, boolean top) {
        scroll.cancelTap();
        held = -1;
        rowSeen = 0;
        list.removeAllViews();
        if (shown.length == 0) {
            TextView none = text(false, scale);
            none.setPadding(2 * scale, 2 * scale, 2 * scale, 2 * scale);
            say(none, now.heroCount() == 0 ? skin.noParty : skin.none, false);
            list.addView(none, -1, -2);
        }
        if (page == PSYNERGY_PAGE && now.heroCount() > 0) shortcutButtons();
        int nameWidth = 0;
        boolean owners = page == RECOVER_PAGE || page == EQUIPMENT_PAGE, family = familyPage();
        if (owners)
            for (int i = 0; i < now.heroCount(); i++) nameWidth = Math.max(nameWidth, width(now.name(i)));
        // Pages without an owner column put two rows to a line, when every row's longest word, icon and
        // value fit half the width; otherwise the page keeps full-width rows, so no name is cut.
        boolean paired = !owners;
        for (int i : shown) paired &= halfWidth(i);
        LinearLayout pair = null;
        for (int i : shown) {
            int target = now.target(i), state = now.state(i), kind = now.kind(i);
            LinearLayout row = line();
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setMinimumHeight(CompanionSkin.dp(getContext(), 48));
            row.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
            row.setBackground(skin.new Cell(8 * scale, family ? family(i).length > 0 : target != State.DISPLAY));
            if (owners) {
                TextView owner = text(false, scale);
                owner.setMinWidth((nameWidth + 4) * scale);
                say(owner, now.name(now.rowHero(i)), false);
                row.addView(owner, -2, -2);
            }
            ImageView picture = picture();
            int icon = now.icon(i);
            boolean item = kind >= State.ITEM && kind <= State.REMOVE, broken = (now.flags(i) & State.BROKEN) != 0;
            boolean djinni = kind == State.DJINNI, found = (now.flags(i) & State.NEW) != 0;
            if (art != null && icon >= 0) draw(picture, djinni ? skin.glyph(1 + icon, art.orbColours) :
                    (item ? art.items : art.psynergy).get(icon));
            if (broken) picture.setForeground(new CompanionBattlePanel.Broken(scale));
            row.addView(picture, centred(CompanionBattlePanel.Art.SMALL_ICON));
            TextView name = text(false, scale);
            name.setPadding(4 * scale, 0, 4 * scale, 0);
            say(name, now.label(i), found); // a newly found piece in gold
            if (broken) name.setContentDescription(now.label(i) + ", " + skin.broken);
            row.addView(name, new LayoutParams(0, -2, 1));
            String end = rowEnd(i);
            TextView value = text(false, scale);
            say(value, end, false);
            row.addView(value, -2, -2);
            boolean dimmed = family ? !offered(i) :
                    state == State.LOW_PP || state == State.NOBODY || state == State.FIELD_CLOSED;
            row.setAlpha(dimmed ? .5f : 1f);
            // Every row shows its description while held; a display-only or closed row then does nothing.
            boolean acts = family ? family(i).length > 0 : target != State.DISPLAY && state != State.FIELD_CLOSED;
            int index = i;
            scroll.onTap(row, () -> {
                rowSeen = now.snapshot;
                rowTurn = CompanionTouch.hostTurn();
                if (CompanionTouch.hostOwnsInput()) return;
                held = index;
                showMarks();
            }, () -> {
                rowSeen = 0;
                held = -1;
                refresh(false);
            }, v -> {
                // A screen reader's click has no finger down.
                boolean touched = rowSeen != 0;
                int seen = touched ? rowSeen : now.snapshot;
                rowSeen = 0;
                held = -1;
                // The row's live state: its values may have changed while it was held.
                if (seen == 0 || seen != now.snapshot || !v.isShown() || (touched ? !CompanionTouch.sameHostTurn(rowTurn) :
                        CompanionTouch.hostOwnsInput()) || !acts || !offered(index) || orderMode) {
                    refresh(false);
                    return;
                }
                if (family) pick(index, seen);
                else confirm(index, seen);
                refresh(false);
            });
            // A screen reader hears what a held finger would show, before any click acts.
            if (!acts) row.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
            if (dimmed || !acts) row.setAccessibilityDelegate(new AccessibilityDelegate() {
                @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                    super.onInitializeAccessibilityNodeInfo(host, info);
                    info.setEnabled(false); // read, not offered: the row cannot act now
                }
            });
            row.setContentDescription((owners ? now.name(now.rowHero(i)) + ", " : "") +
                    (broken ? now.label(i) + ", " + skin.broken : now.label(i)) + (end.isEmpty() ? "" : ", " + end) +
                    (now.description(i).isEmpty() ? "" : ", " + now.description(i)));
            row.setTag(i);
            if (!paired) list.addView(row, -1, -2);
            else {
                if (pair == null || pair.getChildCount() == 2) {
                    pair = line();
                    list.addView(pair, -1, -2);
                }
                pair.addView(row, new LayoutParams(0, -1, 1));
            }
        }
        if (pair != null && pair.getChildCount() == 1) pair.addView(new Space(getContext()), new LayoutParams(0, -1, 1));
        if (top) scroll.scrollTo(0, 0);
    }

    // The chosen hero's Status page, as the stock page and battle's Status show it.
    private void buildStatus(boolean top) {
        scroll.cancelTap();
        held = -1;
        rowSeen = 0;
        list.removeAllViews();
        int at = heroIndex(hero);
        // The class, which battle's Status shows beside the portrait.
        String[] names = at < 0 ? new String[0] : now.pageNames(at);
        if (names.length > 0 && !names[0].isEmpty()) {
            TextView title = text(false, scale);
            say(title, names[0], false);
            list.addView(title, -1, -2);
        }
        if (at >= 0) CompanionStatusPage.build(list, skin, scale, art, now.page(at), now.pageNames(at), now.hp(at),
                now.maxHp(at), now.pp(at), now.maxPp(at), now.conditions(at));
        if (top) scroll.scrollTo(0, 0);
    }

    private void confirm(int row, int seen) {
        int target = now.target(row);
        if (target == State.FIELD) {
            CompanionView.requestParty(seen, row, State.TARGET_FIELD);
            disarm();
            showMarks();
        } else if (target == State.WHOLE_PARTY && armed == row) {
            CompanionView.requestParty(seen, row, State.TARGET_PARTY);
            disarm();
            showMarks();
        } else {
            armed = row;
            aimed = -1;
            showMarks();
        }
    }

    // L and R with what they hold; each opens the chooser of every hero's assignable spells.
    private void shortcutButtons() {
        LinearLayout line = line();
        list.addView(line, -1, -2);
        boolean offered = usable(State.SHORTCUT);
        for (int side = 0; side < 2; side++) {
            String held = now.shortcut(side).isEmpty() ? skin.none : now.shortcut(side);
            TextView button = text(true, scale);
            say(button, (side == 0 ? "L  " : "R  ") + held, side == shoulder);
            ((CompanionSkin.Cell) button.getBackground()).mark(side == shoulder, false, false);
            button.setAlpha(offered ? 1f : .5f);
            line.addView(button, new LayoutParams(0, -2, 1));
            int chosen = side;
            listTap(button, false, seen -> {
                if (orderMode || !usable(State.SHORTCUT)) return;
                disarm();
                shoulder = chosen;
                refresh(false);
            });
        }
    }

    // A card with nothing armed chooses the hero for the pages; with a row armed it aims, then sends. In order
    // mode the first card is marked, the same card unmarks and another exchanges places with it.
    private void tapHero(int seen, int id) {
        boolean pressed = cardDown; // a screen reader's click has no finger down
        cardDown = false;
        if (pressed && cardArm != armed) return;
        if (!pressed) pressDrawn = drawn;
        if (orderMode) {
            int row = orderRow(id), from = orderRow(orderFrom);
            if (row < 0 || now.state(row) != State.USABLE) return;
            if (from < 0 || orderFrom == id) {
                orderFrom = orderFrom == id ? -1 : id;
            } else if ((now.targets(from) & 1 << id) != 0) {
                CompanionView.requestParty(seen, from, id);
                orderFrom = -1;
            }
            showMarks();
            return;
        }
        if (armed < 0) {
            if (id == hero) return;
            disarm(); // an item or Djinni chosen without an action belongs to the hero shown
            hero = id;
            choice.chose(hero, page);
            refresh(true);
            return;
        }
        if (now.kind(armed) > State.ITEM) {
            aim(seen, id);
            return;
        }
        if ((now.targets(armed) & 1 << id) == 0) return;
        if (now.target(armed) == State.WHOLE_PARTY) {
            CompanionView.requestParty(seen, armed, State.TARGET_PARTY);
        } else if (aimed != id) {
            aimed = id;
            showMarks();
            return;
        } else {
            CompanionView.requestParty(seen, armed, id);
        }
        disarm();
        showMarks();
    }

    // An item, gear or Djinni row on its page: it is chosen, and its actions show in the strip. Gear
    // arms its Equip or Remove; an item its Use when that takes a hero. A second tap uses a whole-party item.
    private void pick(int row, int seen) {
        if (base == row) {
            if (armed >= 0 && now.kind(armed) == State.ITEM && now.target(armed) == State.WHOLE_PARTY) {
                CompanionView.requestParty(seen, armed, State.TARGET_PARTY);
                disarm();
            }
            return;
        }
        armed = aimed = -1;
        forget();
        base = row;
        int kind = now.kind(row), target = now.target(row);
        if ((kind == State.EQUIP || kind == State.REMOVE) && now.state(row) == State.USABLE) armed = row;
        if (kind == State.ITEM && now.state(row) == State.USABLE && (target == State.ONE_HERO || target == State.WHOLE_PARTY))
            armed = row;
    }

    // The chosen item's or Djinni's actions in the strip: Use, Give, Equip or Remove; Set or Standby, Give/Trade.
    private void showActions() {
        int[] rows = base >= 0 ? family(base) : new int[0];
        StringBuilder key = new StringBuilder().append(armed).append('/').append(scale).append(':');
        for (int r : rows) key.append(r).append(now.state(r)).append(now.flags(r)).append(',');
        if (key.toString().equals(actionsKey)) return;
        actionsKey = key.toString();
        actions.removeAllViews();
        for (int r : rows) {
            int kind = now.kind(r);
            String label = kind == State.ITEM ? skin.use : kind == State.GIVE ? skin.give : kind == State.EQUIP ? skin.equip :
                    kind == State.REMOVE ? skin.remove : kind == State.DJINNI_GIVE ? skin.give + "/" + skin.trade :
                    (now.flags(r) & State.SET) != 0 ? skin.standby : skin.set;
            TextView button = text(true, small);
            button.setGravity(Gravity.CENTER);
            say(button, label, r == armed);
            ((CompanionSkin.Cell) button.getBackground()).mark(r == armed, false, false);
            button.setAlpha(now.state(r) == State.USABLE ? 1f : .5f);
            CompanionTouch.hostPress(button, () -> now.snapshot == 0 ? 1 : now.snapshot, seen -> {
                actDown = true;
                pressDrawn = drawn;
            }, seen -> {
                if (!actDown) pressDrawn = drawn; // a screen reader's click has no finger down
                actDown = false;
                act(seen, r);
            }, () -> actDown = false);
            actions.addView(button, new LayoutParams(-2, touch));
        }
    }

    // An action button. Use works as on the other pages; Remove and Set or Standby take only their hero,
    // so the button previews and a second press confirms; the others wait for a hero.
    private void act(int seen, int row) {
        if (seen != now.snapshot || row >= now.rowCount() || now.state(row) != State.USABLE) return;
        int kind = now.kind(row), target = now.target(row);
        if (kind == State.ITEM && target == State.FIELD) {
            CompanionView.requestParty(seen, row, State.TARGET_FIELD);
            disarm();
            return;
        }
        if (kind == State.ITEM && target == State.WHOLE_PARTY && armed == row) {
            CompanionView.requestParty(seen, row, State.TARGET_PARTY);
            disarm();
            return;
        }
        if (armed != row) {
            armed = row;
            aimed = -1;
            forget();
        }
        if (kind == State.REMOVE || kind == State.DJINNI_SET) send(seen, now.heroId(now.rowHero(row)), 0);
        else refresh(false);
    }

    // A hero tapped for Give, Equip, Remove or Djinn. A hero the row cannot take is ignored, except a Give
    // recipient the game refuses, which asks native for the game's message. A hero with several choices
    // (quantity, exchanged item, traded Djinni) opens them in the list; otherwise the hero is the choice.
    private void aim(int seen, int id) {
        int bit = 1 << id;
        boolean takes = (now.targets(armed) & bit) != 0;
        if (!takes && now.kind(armed) == State.GIVE && (now.second(armed) & bit) != 0) {
            send(seen, id, 0);
            return;
        }
        if (!takes) return;
        int[] options = options(id);
        if (options.length > 1) {
            if (aimed != id) {
                aimed = id;
                forget();
                refresh(false);
            }
            return;
        }
        send(seen, id, options.length == 1 ? options[0] : 0);
    }

    // The armed row's choices for hero `id`, as request extras.
    private int[] options(int id) {
        int at = heroIndex(id), kind = now.kind(armed);
        ArrayList<Integer> out = new ArrayList<>();
        if (at < 0) return new int[0];
        if (kind == State.GIVE || kind == State.EQUIP) {
            int choice = now.choice(armed, at), most = choice & 31, swaps = choice >>> 5;
            for (int n = 1; n <= most; n++) out.add(n);
            for (int i = 0; most == 0 && i < now.rowCount(); i++)
                if (now.kind(i) == State.ITEM && now.rowHero(i) == at && (swaps >> now.slot(i) & 1) != 0)
                    out.add(now.slot(i) + 1 << 5);
        } else if (kind == State.DJINNI_GIVE) {
            if ((now.second(armed) & 1 << id) != 0) out.add(0);
            for (int i = 0; i < now.rowCount(); i++)
                if (now.kind(i) == State.DJINNI && now.rowHero(i) == at && now.state(i) == State.USABLE)
                    out.add(now.slot(i) + 1);
        }
        return out.stream().mapToInt(Integer::intValue).toArray();
    }

    // The final choice: previewed already, it confirms; otherwise native previews it.
    private void send(int seen, int id, int choice) {
        int value = armed | id << 12 | choice << 16;
        if (value == previewed && value == pressDrawn && !refused) {
            CompanionView.requestPartyAction(seen, CompanionView.PARTY_USE, value);
            disarm();
            return;
        }
        aimed = id;
        forget();
        extra = choice;
        sent = value;
        CompanionView.requestPartyAction(seen, CompanionView.PARTY_AIM, value);
        refresh(false);
    }

    // What the list shows instead of the page's rows: Equip's comparison per hero before a hero is
    // chosen, or a hero's choices and native's preview.
    private static final int NO_OVERLAY = 0, NOTES = 1, CHOICES = 2, SHORTCUTS = 3;

    // A chosen Equip row nobody can take still shows each hero's comparison (cards ignore taps).
    private int overlayRow() { return armed >= 0 ? armed : base; }

    private int overlay() {
        if (shoulder >= 0) return SHORTCUTS;
        if (armed < 0 && base >= 0 && base < now.rowCount() && now.kind(base) == State.EQUIP) return NOTES;
        if (armed < 0 || armed >= now.rowCount() || now.kind(armed) <= State.ITEM) return NO_OVERLAY;
        if (previewed >= 0 || aimed >= 0 && options(aimed).length > 1) return CHOICES;
        return now.kind(armed) == State.EQUIP && aimed < 0 ? NOTES : NO_OVERLAY;
    }

    private void buildOverlay(int over, boolean top) {
        scroll.cancelTap();
        held = -1;
        rowSeen = 0;
        list.removeAllViews();
        overlayDrawn = over;
        overlayCards = false;
        if (over == SHORTCUTS) {
            // Every hero's assignable spells as "Spell · Hero", the one on this shoulder marked; a tap assigns it.
            int flag = shoulder == 0 ? State.SHORTCUT_L : State.SHORTCUT_R, side = shoulder;
            for (int i : kindRows(State.SHORTCUT)) {
                boolean current = (now.flags(i) & flag) != 0;
                TextView button = text(true, scale);
                say(button, now.label(i) + " · " + now.name(now.rowHero(i)), current);
                ((CompanionSkin.Cell) button.getBackground()).mark(current, false, false);
                // The spell's icon as on the Psynergy page rows, where the game's art is loaded.
                int icon = now.icon(i);
                if (art != null && icon >= 0 && art.psynergy.get(icon) != null) {
                    BitmapDrawable picture = new BitmapDrawable(getResources(), art.psynergy.get(icon));
                    picture.setFilterBitmap(false);
                    int edge = CompanionBattlePanel.Art.SMALL_ICON * scale;
                    picture.setBounds(0, 0, edge, edge);
                    button.setCompoundDrawables(picture, null, null, null);
                    button.setCompoundDrawablePadding(4 * scale);
                    button.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                }
                button.setAlpha(now.state(i) == State.USABLE ? 1f : .5f);
                list.addView(button, -1, -2);
                int row = i;
                listTap(button, false, seen -> {
                    if (shoulder != side || now.state(row) != State.USABLE) return;
                    CompanionView.requestParty(seen, row, side == 0 ? State.TARGET_L : State.TARGET_R);
                    shoulder = -1;
                    refresh(false);
                });
            }
        } else if (over == NOTES) {
            ArrayList<View> notes = new ArrayList<>();
            for (int at = 0; at < now.heroCount(); at++) {
                int id = now.heroId(at);
                View card = card(now.name(at), now.note(overlayRow(), at));
                card.setAlpha(armed >= 0 && (now.targets(armed) & 1 << id) != 0 ? 1f : .5f);
                listTap(card, seen -> aim(seen, id));
                notes.add(card);
            }
            overlayCards = !notes.isEmpty();
            pairs(notes, -1);
        } else {
            int[] options = aimed >= 0 ? options(aimed) : new int[0];
            // The preview goes under the chosen option, so a long choice list keeps both in view. A single
            // exchanged item or traded Djinni stays named above its preview.
            boolean listed = options.length > 1 || options.length == 1 &&
                    (now.kind(armed) == State.DJINNI_GIVE ? options[0] != 0 : options[0] >= 1 << 5);
            // A Djinni given away without a choice list is named above its preview, as in the list.
            if (!listed && now.kind(armed) == State.DJINNI_GIVE) leaving();
            int at = listed ? choices(options) : -1, first = at;
            drawn = previewed;
            int id = aimed, choice = extra;
            ArrayList<View> made = new ArrayList<>();
            for (String lines : preview) {
                int cut = lines.indexOf('\n');
                View card = card(refused || cut < 0 ? lines : lines.substring(0, cut), refused || cut < 0 ? "" : lines.substring(cut + 1));
                // A preview card confirms like the hero's roster card: the press rule decides.
                if (!refused && id >= 0) listTap(card, seen -> send(seen, id, choice));
                made.add(card);
            }
            overlayCards = !made.isEmpty();
            at = pairs(made, at);
            if (first > 0 && at > first) {
                View chosen = list.getChildAt(first - 1), last = list.getChildAt(at - 1), head = list.getChildAt(0);
                scroll.post(() -> {
                    int from = list.getTop() + chosen.getTop(), to = list.getTop() + last.getBottom();
                    // The line naming what is handed over stays in view with the choice when both fit.
                    int above = list.getTop() + head.getTop();
                    if (list.getTop() + chosen.getBottom() - above <= scroll.getHeight()) from = above;
                    if (from < scroll.getScrollY() || to > scroll.getScrollY() + scroll.getHeight()) scroll.scrollTo(0, from);
                });
                return;
            }
            // A preview without choices (Remove, Set or Standby, one hero's Give) is the list itself:
            // in a pane where the roster scrolls too, it comes into view rather than the roster.
            if (first < 0 && preview.length > 0) {
                View chosen = list.getChildAt(0), last = list.getChildAt(list.getChildCount() - 1);
                scroll.post(() -> {
                    int from = list.getTop() + chosen.getTop(), to = list.getTop() + last.getBottom();
                    if (from < scroll.getScrollY() || to > scroll.getScrollY() + scroll.getHeight()) scroll.scrollTo(0, from);
                });
                return;
            }
        }
        if (top) scroll.scrollTo(0, 0);
    }

    // Quantities in rows of up to five; exchanged items and traded Djinn one per row, by name.
    // Returns the list index after the chosen option's line, or -1 when none is chosen.
    private int choices(int[] options) {
        int kind = now.kind(armed), at = heroIndex(aimed), after = -1;
        boolean numbers = kind == State.GIVE && (now.choice(armed, at) & 31) > 1;
        LinearLayout line = null;
        // An exchange hands over the whole stack, a trade its Djinni: named above what comes back, as on its row.
        if (!numbers && (kind == State.DJINNI_GIVE ||
                (kind == State.GIVE || kind == State.EQUIP) && options.length > 0 && options[0] >= 1 << 5)) leaving();
        for (int n = 0; n < options.length; n++) {
            int option = options[n];
            String label = numbers ? String.valueOf(option) : option == 0 ? skin.give : "";
            for (int i = 0; label.isEmpty() && i < now.rowCount(); i++) {
                if (now.rowHero(i) != at) continue;
                // An exchange returns the whole stack: its count shows, as on the item's row.
                if ((kind == State.GIVE || kind == State.EQUIP) && now.kind(i) == State.ITEM && now.slot(i) + 1 << 5 == option)
                    label = now.label(i) + (now.count(i) > 1 ? "  " + now.count(i) : "") +
                            ((now.flags(i) & State.BROKEN) != 0 ? "  " + skin.broken : "") +
                            ((now.flags(i) & State.EQUIPPED) != 0 ? " [E]" : "");
                if (kind == State.DJINNI_GIVE && now.kind(i) == State.DJINNI && now.slot(i) + 1 == option)
                    label = skin.trade + " · " + now.label(i) + "  " +
                            ((now.flags(i) & State.SET) != 0 ? skin.set : skin.standby);
            }
            TextView button = text(true, scale);
            button.setGravity(Gravity.CENTER);
            say(button, label, option == extra);
            ((CompanionSkin.Cell) button.getBackground()).mark(option == extra, false, false);
            if (!numbers || n % 5 == 0) {
                line = line();
                list.addView(line, -1, -2);
            }
            line.addView(button, new LayoutParams(numbers ? 0 : -1, touch, numbers ? 1 : 0));
            listTap(button, seen -> send(seen, aimed, option));
            if (option == extra) after = list.getChildCount();
        }
        for (int n = options.length; numbers && n % 5 != 0; n++) line.addView(new Space(getContext()), new LayoutParams(0, touch, 1));
        return after;
    }

    // What the armed row hands over, by its row label and count.
    private void leaving() {
        TextView leaving = text(false, scale);
        say(leaving, now.label(armed) + (now.count(armed) > 1 ? "  " + now.count(armed) : ""), false);
        list.addView(leaving, -1, -2);
    }

    // A hero's card in the list: the name in gold, then lines. Placed by pairs().
    private View card(String title, String lines) {
        LinearLayout card = column();
        card.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
        card.setBackground(skin.new Cell(8 * scale, false));
        // The name a size above the lines, as built (the panel's scale) or at the card step's smaller text.
        TextView name = text(false, cardStep <= 1 ? scale : cardText() + 1);
        say(name, title, !refused);
        card.addView(name, -1, -2);
        if (!lines.isEmpty()) {
            TextView body = text(false, cardText());
            say(body, lines, false);
            card.addView(body, -1, -2);
        }
        card.setContentDescription(title + (lines.isEmpty() ? "" : ", " + lines));
        return card;
    }

    // Hero cards into the list at `at` (-1: the end), two to a row when the widest fits half the list,
    // so both heroes' cards and what is named above them show together. From the first card step, as
    // many to a row as fit across with no card line wrapping more than once, the rows evened out (eight
    // cards four by two, not five and three). Returns the index after them.
    private int pairs(ArrayList<View> made, int at) {
        int widest = 0;
        for (View card : made) {
            card.measure(MeasureSpec.UNSPECIFIED, MeasureSpec.UNSPECIFIED);
            widest = Math.max(widest, card.getMeasuredWidth());
        }
        int room = paneWidth - 8 * scale, columns = made.size() > 1 && 2 * widest <= room ? 2 : 1;
        if (cardStep > 0 && made.size() > 1) {
            // The card's side padding and half its widest line, and never narrower than its longest word
            // (an item name cannot wrap).
            int pad = 12 * scale, cell = pad + (widest - pad + 1) / 2;
            for (View card : made)
                for (int i = 0; i < ((ViewGroup) card).getChildCount(); i++) {
                    TextView line = (TextView) ((ViewGroup) card).getChildAt(i);
                    CharSequence text = line.getText(); // the game's glyphs are spans: measured with them
                    for (int start = 0, end; start < text.length(); start = end + 1) {
                        end = start;
                        while (end < text.length() && !Character.isWhitespace(text.charAt(end))) end++;
                        if (end > start) cell = Math.max(cell, pad +
                                (int) Math.ceil(Layout.getDesiredWidth(text, start, end, line.getPaint())));
                    }
                }
            int fit = Math.max(1, Math.min(made.size(), room / Math.max(1, cell))), rows = (made.size() + fit - 1) / fit;
            columns = Math.max(columns, (made.size() + rows - 1) / rows);
        }
        for (int i = 0; i < made.size(); i += columns) {
            View row = made.get(i);
            if (columns > 1) {
                LinearLayout line = line();
                for (int c = i; c < i + columns; c++)
                    line.addView(c < made.size() ? made.get(c) : new Space(getContext()), new LayoutParams(0, -1, 1));
                row = line;
            }
            list.addView(row, at, new LayoutParams(-1, -2));
            if (at >= 0) at++;
        }
        return at;
    }

    // A choice in the list: the rows' press rule, made on the snapshot seen at finger-down. An armed
    // row's choice needs its arm; the shortcut buttons and chooser do not.
    private void listTap(View view, IntConsumer act) {
        listTap(view, true, act);
    }

    private void listTap(View view, boolean armedOnly, IntConsumer act) {
        scroll.onTap(view, () -> {
            rowSeen = now.snapshot;
            rowTurn = CompanionTouch.hostTurn();
            pressDrawn = drawn;
        }, () -> {
            rowSeen = 0;
            post(() -> refresh(false)); // values held back while the finger was down draw now
        }, v -> {
            boolean touched = rowSeen != 0;
            if (!touched) pressDrawn = drawn; // a screen reader's click has no finger down
            int seen = touched ? rowSeen : now.snapshot;
            rowSeen = 0;
            if (seen == 0 || seen != now.snapshot || !v.isShown() || armedOnly && armed < 0 ||
                    (touched ? !CompanionTouch.sameHostTurn(rowTurn) : CompanionTouch.hostOwnsInput())) {
                post(() -> refresh(false));
                return;
            }
            act.accept(seen);
        });
    }

    // Rows of equal cells in order, as the battle panel's.
    private void fill(LinearLayout group, View[] cells, int columns) {
        group.removeAllViews();
        LinearLayout row = null;
        for (int i = 0; i < cells.length; i++) {
            if (i % columns == 0) {
                row = line();
                group.addView(row, new LayoutParams(-1, -2));
            }
            row.addView(cells[i], new LayoutParams(0, -1, 1));
        }
        for (int i = cells.length; row != null && i % columns != 0; i++)
            row.addView(new Space(getContext()), new LayoutParams(0, -1, 1));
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
            view.setBackground(skin.new Cell(8 * size, true));
            view.setPadding(6 * size, 2 * size, 6 * size, 2 * size);
            view.setMinHeight(touch);
        }
        return view;
    }

    private void say(TextView view, String value, boolean gold) {
        skin.text(view, value, gold);
        view.setActivated(gold);
    }

    private void set(TextView view, String value, boolean gold) {
        if (view.isActivated() == gold && value.contentEquals(view.getText())) return;
        say(view, value, gold);
    }

    private ImageView picture() {
        ImageView view = new ImageView(getContext());
        view.setScaleType(ImageView.ScaleType.FIT_XY);
        view.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); // its name is beside it
        return view;
    }

    private LayoutParams centred(int side) {
        LayoutParams size = new LayoutParams(side * scale, side * scale);
        size.gravity = Gravity.CENTER;
        return size;
    }

    private void draw(ImageView view, Bitmap picture) {
        BitmapDrawable next = picture == null ? null : new BitmapDrawable(getResources(), picture);
        if (next != null) next.setFilterBitmap(false);
        view.setImageDrawable(next);
    }
}
