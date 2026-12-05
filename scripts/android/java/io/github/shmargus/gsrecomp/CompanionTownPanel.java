package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.text.Layout;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.function.Consumer;
import java.util.function.IntSupplier;

// The Town panel: the shop's, inn's or Sanctum's stock menu on the lower screen during a visit. Native
// reads every page, price, fee, reason and comparison (android_display.h CompanionTownPanel); this view
// draws the last snapshot on the battle and Party kit and sends Town requests that move the stock cursor
// or press A or B. The merchant, innkeeper and priest perform every sale, repair, rest, treatment and payment. A row's finger-down holds it and shows
// its description, as Party's rows, so a scroll never moves the game's cursor; finger-up on the same
// row aims the stock cursor there and presses A. A hero card is aimed by its first tap and taken by
// the second, as the stock picker.
final class CompanionTownPanel extends LinearLayout {
    // One snapshot from companion_town_panel.h; the layout is CompanionTownPanel in android_display.h.
    static final class State {
        static final int HEADER = 12, ROW = 7, CARD = 10;
        static final int NONE = 0, SERVICES = 1, SHELF = 2, RECIPIENT = 3, QUANTITY = 4, HEROES = 5, BAG = 6, CONFIRM = 7,
                MESSAGE = 8, PATIENTS = 9;
        // Header words.
        static final int COINS = 0, SERVICE = 1, KIND = 2, ITEM = 3, HERO = 4, COUNT = 5, MOST = 6, UNIT = 7, TOTAL = 8,
                ASKED = 9, ITEM_ICON = 10, AIMED = 11;
        static final int REPAIR_SERVICE = 3; // the SERVICE word's Repair (0 Buy, 1 Sell, 2 Artifacts)
        static final int INN = 5, SANCTUM = 6; // the KIND word of an inn's or Sanctum's visit
        // Row words and reasons.
        static final int KEY = 0, WORD = 1, SLOT = 2, ICON = 3, PRICE = 4, HELD = 5, REASON = 6;
        static final int USABLE = 0, BAG_FULL = 1, TOO_FEW_COINS = 2, REFUSED = 3, UNDAMAGED = 4, UNREPAIRABLE = 5, LOCKED = 6,
                STACK_FULL = 7, NO_NEED = 8;
        // Card words: hero ID, equip verdict, copies carried, the worn piece, then ATK, DEF and AGL before and after.
        static final int ID = 0, EQUIP = 1, CARRIED = 2, WORN = 3, STATS = 4;
        // An inn's or Sanctum's card: hero ID, HP, max HP, PP, max PP, then the fee of each of the four services.
        static final int HP = 1, MAX_HP = 2, PP = 3, MAX_PP = 4, FEES = 5;
        // Confirm questions.
        static final int STILL_WANT = 1, EQUIP_NOW = 2, SALE = 3, REPAIR = 4, STAY = 5, DONATION = 6;
        static final int WORN_FLAG = 0x200, BROKEN_FLAG = 0x400;
        static final State CLOSED = new State(0, NONE, -1, "", "", new int[0], new int[0], new int[0], new String[0],
                new String[0], new String[0]);
        final int snapshot, page, cursor;
        final String title, item;
        private final int[] header, rows, cards;
        private final String[] labels, names, descriptions;

        State(int snapshot, int page, int cursor, String title, String item, int[] header, int[] rows, int[] cards,
              String[] labels, String[] names, String[] descriptions) {
            this.snapshot = snapshot;
            this.page = page;
            this.cursor = cursor;
            this.title = title;
            this.item = item;
            this.header = header;
            this.rows = rows;
            this.cards = cards;
            this.labels = labels;
            this.names = names;
            this.descriptions = descriptions;
        }

        boolean open() { return snapshot != 0; }
        int header(int word) { return word < header.length ? header[word] : -1; }
        int rowCount() { return rows.length / ROW; }
        int row(int i, int word) { return rows[i * ROW + word]; }
        String label(int i) { return i < labels.length ? labels[i] : ""; }
        String description(int i) { return i >= 0 && i < descriptions.length ? descriptions[i] : ""; }
        int cardCount() { return cards.length / CARD; }
        int card(int i, int word) { return cards[i * CARD + word]; }
        String heroName(int card) { return card >= 0 && 2 * card < names.length ? names[2 * card] : ""; }
        String wornName(int card) { return card >= 0 && 2 * card + 1 < names.length ? names[2 * card + 1] : ""; }
        // The cartridge's "You have" caption before a count, after the cards' names; "" unknown.
        String have() { return 2 * cardCount() < names.length ? names[2 * cardCount()] : ""; }
        // The card of a hero ID, -1 when not listed.
        int cardOf(int id) {
            for (int i = 0; i < cardCount(); i++) if (card(i, ID) == id) return i;
            return -1;
        }
        boolean back() { return page != NONE && page != MESSAGE; }
        boolean town() { return header(KIND) == INN || header(KIND) == SANCTUM; }
        // A page of hero cards taken by a first tap that aims and a second that presses A.
        boolean picks() { return page == RECIPIENT || page == PATIENTS; }
    }

    // The smallest pane the panel is drawn for, in the game's pixels, as in the battle and Party panels.
    private static final int GRID_WIDTH = 248, GRID_HEIGHT = 200;
    private final CompanionSkin skin;
    private final Consumer<CompanionView.Tab> selectTab;
    private CompanionBattlePanel.Art art;
    private State now = State.CLOSED;
    private int scale, small, touch, paneWidth, paneHeight;
    // The row held under a finger (-1 none). The card a first tap aimed is native's (header AIMED).
    private int held = -1;
    // A row press: the snapshot and host turn at finger-down.
    private int rowSeen, rowTurn;
    private TextView title, wallet, described, hint, back, count, total;
    private LinearLayout list;
    private CompanionScrollView scroll;
    // Each row's view by row index, each hero heading by card index (Heroes), each card by row index (Recipient).
    private View[] rowViews = {}, heads = {}, cardViews = {};
    private View revealed; // the marked row or heading last brought into view
    // An inn's or Sanctum's cards: the longest word on any card, in pixels as drawn.
    private int cardWord;
    // Recipient: the cards' text size below the name, chosen by buildRecipient so no card line wraps.
    private int cardText;
    // Hero cards' portrait and text scale: Party's roster size, the panel's scale less one per step while the
    // page would scroll (not below 3). The step resets with a new snapshot or pane.
    private int cardStep, cardScale, ladderRoom; // ladderRoom: the scroll's height when the last step was taken
    private boolean carded; // the page shows hero cards
    // Recipient of a consumable: the aimed hero's bag under the cards (null on other pages), and whose it shows.
    private LinearLayout bag;
    private int bagOf;
    // The lines a page that fits stretches, its touch targets: rows of cells, item rows or pairs, Quantity's
    // spinner, lines of cards to choose from.
    private final ArrayList<View> fills = new ArrayList<>();

    CompanionTownPanel(Context context, CompanionSkin skin, Consumer<CompanionView.Tab> selectTab) {
        super(context);
        this.skin = skin;
        this.selectTab = selectTab;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
    }

    void art(CompanionBattlePanel.Art pictures) {
        art = pictures;
        if (scale != 0) render();
    }

    // A new snapshot id or page rebuilds the page; the same snapshot moves only the marks, the wallet and
    // Quantity's count, so a finger already down keeps its row.
    void show(State state) {
        boolean rebuild = state.snapshot != now.snapshot || state.page != now.page;
        now = state;
        if (rebuild) {
            held = -1;
            rowSeen = 0;
            cardStep = 0;
        }
        if (scale == 0) return;
        if (rebuild) render();
        else refresh();
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE && scroll != null) {
            scroll.cancelTap();
            held = -1;
            rowSeen = 0;
        } else if (visibility == VISIBLE && scale != 0 && isShown()) refresh(); // a pad move made while hidden
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = Math.max(1, Math.min(width / GRID_WIDTH, height / GRID_HEIGHT));
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            cardStep = 0;
            build();
        }
        for (View line : fills) line.getLayoutParams().height = LayoutParams.WRAP_CONTENT;
        super.onMeasure(widthSpec, heightSpec);
        // Party's rule: while the page would scroll, its hero cards step down a scale; what fits no step scrolls.
        // A pass with more room than the steps were taken in (a passing shorter measure) starts the ladder again.
        if (cardStep > 0 && scroll.getMeasuredHeight() > ladderRoom) {
            cardStep = 0;
            render();
            super.onMeasure(widthSpec, heightSpec);
        }
        while (carded && list.getMeasuredHeight() > scroll.getMeasuredHeight() && cardScale > Math.min(scale, 3)) {
            ladderRoom = scroll.getMeasuredHeight();
            cardStep++;
            render();
            super.onMeasure(widthSpec, heightSpec);
        }
        if (stretch()) super.onMeasure(widthSpec, heightSpec);
    }

    // One rule for every page, as the battle panel's commands (CompanionKit.fill's stretch): a page that fits
    // without scrolling shares all the room above the strip evenly among its touch targets (fills); its
    // information keeps its natural height, and a page that scrolls keeps natural heights. The lines' heights
    // are set in place (no new layout request) after a measure at their natural heights.
    private boolean stretch() {
        int natural = list.getPaddingTop() + list.getPaddingBottom(), n = fills.size();
        for (int i = 0; i < list.getChildCount(); i++) natural += list.getChildAt(i).getMeasuredHeight();
        int extra = scroll.getMeasuredHeight() - natural;
        if (extra <= 0 || n == 0) return false;
        for (int i = 0; i < n; i++)
            fills.get(i).getLayoutParams().height = fills.get(i).getMeasuredHeight() + extra / n + (i < extra % n ? 1 : 0);
        return true;
    }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = Math.max(1, scale - 1);
        touch = Math.max(CompanionSkin.dp(c, 48), 12 * scale);
        // The caption row, as Party's: the shop's name and the wallet, then the other tabs.
        LinearLayout caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(touch);
        caption.setPadding(4 * scale, 0, 0, 0);
        addView(caption, -1, -2);
        LinearLayout names = column();
        names.setGravity(Gravity.CENTER_VERTICAL);
        caption.addView(names, new LayoutParams(0, -2, 1));
        title = text(false, scale);
        title.setAccessibilityHeading(true);
        names.addView(title, -1, -2);
        wallet = text(false, small);
        names.addView(wallet, -1, -2);
        CompanionView.Tab[] tabs = {CompanionView.Tab.Map, CompanionView.Tab.Party, CompanionView.Tab.Journal,
                CompanionView.Tab.Settings};
        String[] labels = {skin.map, skin.party, skin.journal, skin.settings};
        for (int i = 0; i < tabs.length; i++) {
            CompanionView.Tab tab = tabs[i];
            TextView button = text(true, small);
            say(button, labels[i], false);
            CompanionTouch.hostPress(button, () -> 1, null, seen -> selectTab.accept(tab), null);
            caption.addView(button, new LayoutParams(-2, touch));
        }
        scroll = new CompanionScrollView(c);
        scroll.setFocusable(false);
        scroll.setFillViewport(true); // a message's tap area fills the page
        addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        list.setPadding(4 * scale, 0, 4 * scale, 0);
        scroll.addView(list, -1, -2);
        // The strip below the rows, never above them (C0020): the held or marked row's reason and description
        // in two game-font lines, only on a page that has one (its height is chosen per page, never per press),
        // then the hint and Back. Back is hidden INVISIBLE where B does nothing, so nothing moves (C0034).
        LinearLayout strip = column();
        strip.setPadding(4 * scale, 2 * scale, scale, 2 * scale);
        addView(strip, -1, -2);
        described = text(false, small);
        strip.addView(described, -1, 2 * 9 * small);
        LinearLayout hintLine = line();
        hintLine.setGravity(Gravity.CENTER_VERTICAL);
        strip.addView(hintLine, -1, touch);
        hint = text(false, small);
        hint.setGravity(Gravity.CENTER_VERTICAL);
        hintLine.addView(hint, new LayoutParams(0, touch, 1));
        back = text(true, small);
        say(back, skin.back, false);
        CompanionTouch.hostPress(back, () -> now.back() ? now.snapshot : 0, null,
                seen -> request(seen, CompanionView.BATTLE_BACK, 0), null);
        hintLine.addView(back, new LayoutParams(-2, touch));
        render();
    }

    private void request(int seen, int action, int value) {
        if (seen != 0 && seen == now.snapshot) CompanionView.requestTown(seen, action, value);
    }

    // The page from the snapshot. Rows only change with a new snapshot id.
    private void render() {
        scroll.cancelTap();
        list.removeAllViews();
        // Only a Message takes a tap on the page itself.
        list.setOnTouchListener(null);
        list.setOnClickListener(null);
        list.setClickable(false);
        fills.clear();
        carded = false;
        cardScale = Math.max(Math.min(scale, 3), scale - cardStep);
        rowViews = new View[now.rowCount()];
        heads = new View[now.cardCount()];
        cardViews = new View[now.rowCount()];
        count = total = null;
        bag = null;
        set(title, now.title.isEmpty() ? skin.town : now.title, false);
        switch (now.page) {
            case State.SERVICES:
                if (now.town()) buildSanctum();
                else buildCells();
                break;
            case State.PATIENTS: buildPatients(); break;
            case State.SHELF: buildRows(allRows(), pairs(allRows())); break;
            case State.RECIPIENT: buildRecipient(); break;
            case State.QUANTITY: buildQuantity(); break;
            case State.HEROES:
            case State.BAG: buildBags(); break;
            case State.CONFIRM:
                if (now.town()) buildTownConfirm();
                else buildConfirm();
                break;
            case State.MESSAGE: buildMessage(); break;
            default: break;
        }
        // The description lines show on a page that has a description or a reason anywhere; Recipient's
        // and Patients' heading names the item or service and each card gives its own reason.
        boolean lines = false;
        for (int i = 0; i < now.rowCount() && !now.picks() && now.page != State.QUANTITY; i++) // Quantity's bag is shown only
            lines |= !now.description(i).isEmpty() || now.row(i, State.REASON) != State.USABLE;
        described.setVisibility(lines ? VISIBLE : GONE);
        scroll.scrollTo(0, 0);
        refresh();
    }

    private int[] allRows() {
        int[] shown = new int[now.rowCount()];
        for (int i = 0; i < shown.length; i++) shown[i] = i;
        return shown;
    }

    // The row the stock cursor is on, -1 for none (Heroes marks the hero's heading instead).
    private int marked() {
        for (int i = 0; i < now.rowCount(); i++) {
            switch (now.page) {
                case State.SERVICES:
                case State.CONFIRM:
                    if (now.row(i, State.KEY) == now.cursor) return i;
                    break;
                case State.SHELF:
                case State.RECIPIENT:
                case State.PATIENTS:
                    if (i == now.cursor) return i;
                    break;
                case State.BAG:
                    if (now.row(i, State.SLOT) == now.cursor) return i;
                    break;
                default:
                    return -1;
            }
        }
        return -1;
    }

    // Marks, wallet, Quantity's count and the strip, from the current snapshot.
    private void refresh() {
        set(wallet, now.open() ? now.header(State.COINS) + " " + skin.coins : "", false);
        int marked = marked();
        int tapped = now.picks() ? now.header(State.AIMED) : -1;
        // Framed only where a second tap presses A: native aims an unusable card but never presses it.
        if (tapped >= now.rowCount() || (tapped >= 0 && now.row(tapped, State.REASON) != State.USABLE)) tapped = -1;
        for (int i = 0; i < rowViews.length; i++) {
            View row = rowViews[i];
            if (row == null) continue;
            boolean chosen = i == marked;
            if (row.getBackground() instanceof CompanionSkin.Cell)
                ((CompanionSkin.Cell) row.getBackground()).mark(chosen, i == tapped, false);
            row.setSelected(chosen);
            View name = row.findViewWithTag("name");
            if (name instanceof TextView) set((TextView) name, now.page == State.RECIPIENT ?
                    now.heroName(now.cardOf(now.row(i, State.KEY))) : now.label(i), chosen);
        }
        for (int i = 0; i < heads.length; i++)
            if (heads[i] != null) set((TextView) heads[i], now.heroName(i), i == now.cursor);
        if (count != null) {
            set(count, String.valueOf(now.header(State.COUNT)), true);
            set(total, now.header(State.TOTAL) + " " + skin.coins, false);
        }
        int aimed = now.page == State.RECIPIENT && now.cursor >= 0 && now.cursor < now.rowCount() &&
                now.row(now.cursor, State.SLOT) < 0 ? now.row(now.cursor, State.KEY) : -1;
        if (bag != null && aimed != bagOf) {
            bagOf = aimed;
            bag.removeAllViews();
            if (aimed >= 0) bag.addView(bagIcons(aimed), -2, -2);
        }
        // The held row's, else the marked row's, reason then description.
        int shown = held >= 0 && held < now.rowCount() ? held : marked;
        String text = "";
        if (shown >= 0 && !now.picks()) {
            String reason = reason(now.row(shown, State.REASON));
            String about = now.description(shown);
            text = reason.isEmpty() ? about : about.isEmpty() ? reason : reason + "\n" + about;
        }
        set(described, text, false);
        String line = "";
        if (now.picks()) line = tapped >= 0 && tapped == marked && tapped < now.rowCount() &&
                now.row(tapped, State.REASON) == State.USABLE ? skin.tapToConfirm : skin.chooseHero;
        else if (now.page == State.QUANTITY) line = skin.howMany;
        set(hint, line, false);
        back.setVisibility(now.back() ? VISIBLE : INVISIBLE);
        // Follow a cursor the pad moved, as Battle's list does; a row a finger chose is already in view.
        // A hero's heading comes with the line under it, so an empty bag's dimmed line shows too.
        boolean heading = now.page == State.HEROES;
        View target = heading ? (now.cursor >= 0 && now.cursor < heads.length ? heads[now.cursor] : null) :
                marked >= 0 && marked < rowViews.length ? rowViews[marked] : null;
        if (target == revealed) return;
        if (target != null && (held >= 0 || !target.isShown())) return; // retried at the next refresh or return
        revealed = target;
        if (target == null) return;
        target.post(() -> {
            if (!target.isShown() || revealed != target) return;
            int next = heading ? list.indexOfChild(target) + 1 : 0;
            View under = next > 0 && next < list.getChildCount() ? list.getChildAt(next) : null;
            int bottom = under != null ? under.getBottom() - target.getTop() : target.getHeight();
            target.requestRectangleOnScreen(new Rect(0, 0, target.getWidth(), bottom), true);
        });
    }

    private String reason(int code) {
        switch (code) {
            case State.BAG_FULL: return skin.bagFull;
            case State.TOO_FEW_COINS: return skin.tooFewCoins;
            case State.REFUSED: return skin.refused;
            case State.UNDAMAGED: return skin.undamaged;
            case State.UNREPAIRABLE: return skin.unrepairable;
            case State.LOCKED: return skin.locked;
            case State.STACK_FULL: return skin.carryMore;
            case State.NO_NEED: return skin.needsNoHealing;
            default: return "";
        }
    }

    // The press of a row or cell: finger-down holds it and shows its reason and description, sending
    // nothing (Party's list rule: a scroll never aims); finger-up on it sends `up` for it, which aims
    // the stock cursor first, never for an unusable row. A drag, a new snapshot or host input since
    // finger-down sends nothing.
    private void press(View view, int index, int up) {
        scroll.onTap(view, () -> {
            rowSeen = now.snapshot;
            rowTurn = CompanionTouch.hostTurn();
            if (CompanionTouch.hostOwnsInput()) return;
            held = index;
            refresh();
        }, () -> {
            rowSeen = 0;
            held = -1;
            refresh();
        }, v -> {
            boolean touched = rowSeen != 0; // a screen reader's click has no finger down
            int seen = touched ? rowSeen : now.snapshot;
            rowSeen = 0;
            held = -1;
            if (seen != 0 && seen == now.snapshot && v.isShown() && index < now.rowCount() &&
                    (touched ? CompanionTouch.sameHostTurn(rowTurn) : !CompanionTouch.hostOwnsInput())) {
                if (up == CompanionView.BATTLE_TAP) request(seen, up, index);
                else request(seen, now.row(index, State.REASON) == State.USABLE ? up : CompanionView.BATTLE_AIM,
                        index); // an unusable row only moves the stock cursor
            }
            refresh();
        });
    }

    // Services and Confirm: the stock icons or Yes and No as cells, all across when their names fit.
    private void cells(LinearLayout into) {
        View[] cells = new View[now.rowCount()];
        int widest = 0;
        for (int i = 0; i < cells.length; i++) {
            // The cartridge's icon above its caption, as the stock picker draws it.
            LinearLayout cell = column();
            cell.setGravity(Gravity.CENTER);
            cell.setMinimumHeight(touch);
            cell.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
            cell.setBackground(skin.new Cell(8 * scale, true));
            int icon = now.row(i, State.ICON);
            Bitmap picture = art == null || icon < 0 ? null : art.icons.get(icon);
            if (picture != null) {
                ImageView face = picture();
                draw(face, picture);
                cell.addView(face, centred(CompanionBattlePanel.Art.ICON));
            }
            TextView name = text(false, scale);
            name.setTag("name");
            name.setGravity(Gravity.CENTER);
            say(name, now.label(i), false);
            cell.addView(name, -2, -2);
            cell.setContentDescription(now.label(i));
            cell.setAlpha(now.row(i, State.REASON) == State.USABLE ? 1f : .5f);
            press(cell, i, CompanionView.BATTLE_ACCEPT);
            rowViews[i] = cells[i] = cell;
            widest = Math.max(widest, Math.max(width(now.label(i)), CompanionBattlePanel.Art.ICON) + 12);
        }
        int across = Math.max(1, cells.length), room = paneWidth / scale - 8;
        int columns = widest * across <= room ? across : Math.min(2, across);
        LinearLayout group = column();
        CompanionKit.fill(group, cells, columns, false, 0);
        for (int i = 0; i < group.getChildCount(); i++) fills.add(group.getChildAt(i));
        into.addView(group, -1, -2);
    }

    private void buildCells() {
        list.addView(spacer(), -1, 2 * scale);
        cells(list);
    }

    // The value at a row's right: the price, a bag piece's count and [E].
    private String rowEnd(int i) {
        String end = "";
        int held = now.row(i, State.HELD), price = now.row(i, State.PRICE);
        if (held > 1) end = "x" + held;
        if (price > 0) end = end.isEmpty() ? String.valueOf(price) : end + " " + price;
        if ((now.row(i, State.WORD) & State.WORN_FLAG) != 0) end = end.isEmpty() ? "[E]" : end + " [E]";
        return end;
    }

    // Whether a row fits half the panel (game pixels), as Party's: padding, icon, the name's longest
    // word and the value as drawn.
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

    // Item rows: two to a line when every row of the page fits half the width, else every row full width
    // (R183), so no name is cut. `pairs` is decided by the caller for the whole page.
    private void buildRows(int[] shown, boolean pairs) {
        LinearLayout pair = null;
        for (int i : shown) {
            View row = itemRow(i);
            if (!pairs) {
                list.addView(row, -1, -2);
                fills.add(row);
            } else {
                if (pair == null || pair.getChildCount() == 2) {
                    pair = line();
                    list.addView(pair, -1, -2);
                    fills.add(pair);
                }
                pair.addView(row, new LayoutParams(0, -1, 1));
            }
        }
        if (pair != null && pair.getChildCount() == 1) pair.addView(new Space(getContext()), new LayoutParams(0, -1, 1));
    }

    private boolean pairs(int[] shown) {
        boolean paired = shown.length > 1;
        for (int i : shown) paired &= halfWidth(i);
        return paired;
    }

    private View itemRow(int i) {
        LinearLayout row = line();
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(CompanionSkin.dp(getContext(), 48));
        row.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
        row.setBackground(skin.new Cell(8 * scale, true));
        ImageView picture = picture();
        int icon = now.row(i, State.ICON), word = now.row(i, State.WORD);
        boolean broken = (word & State.BROKEN_FLAG) != 0;
        if (art != null && icon >= 0) draw(picture, art.items.get(icon));
        if (broken) picture.setForeground(new CompanionBattlePanel.Broken(scale));
        row.addView(picture, centred(CompanionBattlePanel.Art.SMALL_ICON));
        TextView name = text(false, scale);
        name.setTag("name");
        name.setPadding(4 * scale, 0, 4 * scale, 0);
        say(name, now.label(i), false);
        row.addView(name, new LayoutParams(0, -2, 1));
        String end = rowEnd(i);
        TextView value = text(false, scale);
        say(value, end, false);
        row.addView(value, -2, -2);
        int reason = now.row(i, State.REASON);
        row.setAlpha(reason == State.USABLE ? 1f : .5f);
        String why = reason(reason);
        row.setContentDescription(now.label(i) + (broken ? ", " + skin.broken : "") + (end.isEmpty() ? "" : ", " + end) +
                (why.isEmpty() ? "" : ", " + why) + (now.description(i).isEmpty() ? "" : ", " + now.description(i)));
        press(row, i, CompanionView.BATTLE_ACCEPT);
        rowViews[i] = row;
        return row;
    }

    // Heroes: each hero's name, then its bag, an empty one as one dimmed line so the stock cursor's hero
    // is always marked; Bag: the open bag under its hero's name. Repair's Heroes lists only broken pieces
    // (each a repair or a refusal worth reading); its Bag keeps the stock's full grid, so the stock
    // cursor's slot is always shown.
    private void buildBags() {
        boolean heroes = now.page == State.HEROES;
        boolean broken = heroes && now.header(State.SERVICE) == State.REPAIR_SERVICE;
        ArrayList<int[]> groups = new ArrayList<>();
        ArrayList<Integer> all = new ArrayList<>();
        for (int c = 0; c < now.cardCount(); c++) {
            int id = now.card(c, State.ID);
            ArrayList<Integer> mine = new ArrayList<>();
            for (int i = 0; i < now.rowCount(); i++)
                if (now.row(i, State.KEY) == id && (!broken || (now.row(i, State.WORD) & State.BROKEN_FLAG) != 0)) mine.add(i);
            int[] shown = new int[mine.size()];
            for (int k = 0; k < shown.length; k++) shown[k] = mine.get(k);
            all.addAll(mine);
            groups.add(shown);
        }
        int[] listed = new int[all.size()];
        for (int k = 0; k < listed.length; k++) listed[k] = all.get(k);
        boolean paired = pairs(listed);
        for (int c = 0; c < now.cardCount(); c++) {
            int[] shown = groups.get(c);
            if (shown.length == 0 && !heroes) continue; // only Heroes names a hero with nothing listed
            TextView head = text(false, scale);
            head.setPadding(2 * scale, 3 * scale, 2 * scale, scale);
            head.setAccessibilityHeading(true);
            say(head, now.heroName(c), false);
            list.addView(head, -1, -2);
            if (heroes) heads[c] = head;
            if (shown.length == 0) {
                TextView none = text(false, scale);
                none.setPadding(6 * scale, 2 * scale, 6 * scale, 2 * scale);
                none.setAlpha(.5f);
                say(none, broken ? skin.nothingToRepair : skin.none, false);
                list.addView(none, -1, -2);
            }
            buildRows(shown, paired);
        }
    }

    // The item the prompt concerns: its icon, name, count, broken and worn marks (as its row) and `price`, then
    // the hero it is for unless that hero's card follows (`card`).
    private void itemHeading(String price, boolean card) {
        int word = now.header(State.ITEM), hero = now.cardOf(now.header(State.HERO)), icon = now.header(State.ITEM_ICON);
        String name = now.item;
        if (name.isEmpty()) return;
        int copies = now.page == State.QUANTITY ? 1 : now.header(State.COUNT);
        if (copies > 1) name += " x" + copies;
        if ((word & State.BROKEN_FLAG) != 0) name += " [" + skin.broken + "]";
        if ((word & State.WORN_FLAG) != 0) name += " [E]";
        if (!price.isEmpty()) name += "  " + price;
        LinearLayout title = line();
        title.setGravity(Gravity.CENTER_VERTICAL);
        title.setPadding(2 * scale, 3 * scale, 2 * scale, scale);
        Bitmap picture = art == null || icon < 0 ? null : art.items.get(icon);
        if (picture != null) {
            ImageView face = picture();
            draw(face, picture);
            if ((word & State.BROKEN_FLAG) != 0) face.setForeground(new CompanionBattlePanel.Broken(scale));
            title.addView(face, centred(CompanionBattlePanel.Art.SMALL_ICON));
        }
        TextView heading = text(false, scale);
        heading.setPadding(picture != null ? 4 * scale : 0, 0, 0, 0);
        heading.setAccessibilityHeading(true);
        say(heading, name, true);
        title.addView(heading, new LayoutParams(0, -2, 1));
        list.addView(title, -1, -2);
        String about = hero >= 0 && !card ? now.heroName(hero) : "";
        if (about.isEmpty()) return;
        TextView line = text(false, small);
        line.setPadding(2 * scale, 0, 2 * scale, 2 * scale);
        say(line, about, false);
        list.addView(line, -1, -2);
    }

    // Recipient: the offered item and its price, then every hero's card with the game's verdict and the
    // stat change, and for a consumable the aimed hero's bag; the first tap aims a card, the second takes it.
    private void buildRecipient() {
        int unit = now.header(State.UNIT);
        itemHeading(unit >= 0 ? unit + " " + skin.coins : "", false);
        // The fit, as Party's previews (R183): every card in one row with whole lines, the card text a size
        // smaller per step (not below 3); else as many across as fit whole lines at the cards' size.
        int n = 0, line = 0, name = 0;
        while (n < now.rowCount() && now.row(n, State.SLOT) < 0) n++; // the recipients; bag rows follow
        String[] texts = new String[n];
        for (int i = 0; i < n; i++) {
            int c = now.cardOf(now.row(i, State.KEY));
            texts[i] = cardLines(i, c);
            for (String l : texts[i].split("\n")) line = Math.max(line, width(l));
            if (c >= 0) name = Math.max(name, width(now.heroName(c)));
        }
        cardText = cardScale;
        int across = across(name, line, cardScale);
        for (int size = cardScale - 1; across < n && size >= 3; size--)
            if (across(name, line, size) >= n) {
                cardText = size;
                across = n;
            }
        ArrayList<View> made = new ArrayList<>();
        for (int i = 0; i < n; i++) {
            View card = heroCard(i, now.cardOf(now.row(i, State.KEY)), texts[i], null);
            made.add(card);
            rowViews[i] = cardViews[i] = card;
        }
        grid(made, across);
        if (n == now.rowCount()) return;
        // As tall as the largest bag, so nothing moves as the aim does; refresh() fills it.
        int lines = 0, fit = bagFit();
        for (int i = 0; i < n; i++) {
            int held = 0;
            for (int r = n; r < now.rowCount(); r++) if (now.row(r, State.KEY) == now.row(i, State.KEY)) held++;
            lines = Math.max(lines, (held + fit - 1) / fit);
        }
        bag = column();
        bag.setPadding(2 * scale, 0, 2 * scale, 0);
        bagOf = Integer.MIN_VALUE;
        list.addView(bag, -1, lines * (CompanionBattlePanel.Art.SMALL_ICON * cardScale + scale));
    }

    // How many cards fit across with their name and lines whole (game-pixel widths) at card text `size`:
    // the frame and padding, the portrait, then the wider of the name and the longest line.
    private int across(int name, int line, int size) {
        int cell = 8 * scale + CompanionBattlePanel.Art.PORTRAIT * cardScale + Math.max(name * cardScale, line * size) +
                4 * scale;
        return Math.max(1, (paneWidth - 8 * scale) / Math.max(1, cell));
    }

    // An inn's or Sanctum's cards: as many across as fit with no word cut (lines may wrap, C0039): the
    // frame and padding, the portrait, then the longest name or line word (cardWord).
    private void grid(ArrayList<View> made) {
        int cell = 8 * scale + CompanionBattlePanel.Art.PORTRAIT * cardScale + cardWord + 4 * scale;
        grid(made, (paneWidth - 8 * scale) / Math.max(1, cell));
    }

    // `fit` cards across at most, the rows evened out (three cards two and one).
    private void grid(ArrayList<View> made, int fit) {
        int n = Math.max(1, made.size());
        fit = Math.max(1, Math.min(n, fit));
        int rows = (n + fit - 1) / fit, columns = (n + rows - 1) / rows;
        for (int i = 0; i < made.size(); i += columns) {
            View row = made.get(i);
            if (columns > 1) {
                LinearLayout line = line();
                for (int c = i; c < i + columns; c++)
                    line.addView(c < made.size() ? made.get(c) : new Space(getContext()), new LayoutParams(0, -1, 1));
                row = line;
            }
            list.addView(row, -1, -2);
            if (now.picks()) fills.add(row); // other cards are information, at their natural height
        }
        carded |= !made.isEmpty();
    }

    // A hero card in Party's look at the cards' scale: the portrait, the name, then its `lines` (cardLines)
    // at cardText and `under` (Quantity's bag). A card for row -1 is shown only, never taken.
    private View heroCard(int row, int c, String lines, View under) {
        LinearLayout card = line();
        card.setGravity(Gravity.CENTER_VERTICAL);
        // Two pixels inside the frame all round, so a marked card's frame never covers the name.
        card.setPadding(2 * scale, 2 * scale, 2 * scale, 2 * scale);
        card.setBackground(skin.new Cell(8 * scale, false));
        int id = c >= 0 ? now.card(c, State.ID) : now.row(row, State.KEY);
        ImageView face = picture();
        draw(face, art == null ? null : art.portraits.get(id));
        card.addView(face, centred(CompanionBattlePanel.Art.PORTRAIT * cardScale, 1));
        LinearLayout values = column();
        values.setPadding(3 * scale, scale, scale, scale);
        card.addView(values, new LayoutParams(0, -2, 1));
        TextView name = text(false, cardScale);
        if (row >= 0) name.setTag("name");
        say(name, c >= 0 ? now.heroName(c) : "", false);
        values.addView(name, -1, -2);
        if (lines.length() > 0) {
            TextView body = text(false, cardText);
            say(body, lines, false);
            values.addView(body, -1, -2);
        }
        if (under != null) values.addView(under, -1, -2);
        card.setAlpha(row < 0 || now.row(row, State.REASON) == State.USABLE ? 1f : .5f);
        card.setContentDescription(name.getText() + (lines.length() == 0 ? "" : ", " + lines.replace('\n', ' ')));
        if (row >= 0) press(card, row, CompanionView.BATTLE_TAP);
        return card;
    }

    // The chosen hero's card on its own (Quantity, Confirm, Message), the lines at the cards' scale.
    private void chosenCard(int c, String lines, View under) {
        cardText = cardScale;
        ArrayList<View> made = new ArrayList<>();
        made.add(heroCard(-1, c, lines, under));
        grid(made, 1);
    }

    // A Recipient card's lines (row -1: a card shown after the choice): the verdict, the piece it replaces,
    // each stat before and after, and the reason a purchase would be refused.
    private String cardLines(int row, int c) {
        StringBuilder lines = new StringBuilder();
        if (c >= 0) {
            int equip = now.card(c, State.EQUIP), carried = now.card(c, State.CARRIED);
            boolean curses = equip > 0 && (equip & 4) != 0; // the offer locks when equipped
            if (equip > 0) equip &= 3;
            if (equip == 1 || equip == 2) lines.append(skin.canEquip);
            else if (equip == 0) lines.append(skin.cannotEquip);
            else if (carried >= 0) lines.append(carried(carried));
            if (equip == 2) append(lines, skin.locked); // the worn piece it would replace is cursed
            if (curses) append(lines, skin.locksWhenEquipped);
            if (!now.wornName(c).isEmpty()) append(lines, skin.replaces.replace("%s", now.wornName(c)));
            String[] stats = {skin.attack, skin.defense, skin.agility};
            for (int s = 0; s < stats.length; s++) {
                int before = now.card(c, State.STATS + 2 * s), after = now.card(c, State.STATS + 2 * s + 1);
                if (before >= 0 && after >= 0) append(lines, stats[s] + " " + before + " → " + after);
            }
        }
        String why = row < 0 ? "" : reason(now.row(row, State.REASON));
        if (!why.isEmpty()) append(lines, why);
        return lines.toString();
    }

    // Copies carried: the cartridge's "You have N", else the skin's caption.
    private String carried(int n) {
        String have = now.have();
        return have.isEmpty() ? skin.carried.replace("%s", String.valueOf(n)) : have + " " + n;
    }

    // The widest word of some lines, in game pixels.
    private int longestWord(String lines) {
        int word = 0;
        for (String w : lines.split("[ \n]")) word = Math.max(word, skin.wordWidth(w));
        return word;
    }

    private static void append(StringBuilder lines, String line) {
        if (lines.length() > 0) lines.append('\n');
        lines.append(line);
    }

    // Quantity: the item at its unit price; the count between - and +, its total, and OK at that count; then
    // the buyer's card with stock's "You have N" and the bag's icons.
    private void buildQuantity() {
        int unit = now.header(State.UNIT), c = now.cardOf(now.header(State.HERO));
        itemHeading(unit > 0 ? unit + " " + skin.coins : "", c >= 0);
        LinearLayout spinner = line();
        spinner.setGravity(Gravity.CENTER);
        spinner.setPadding(0, 3 * scale, 0, 3 * scale);
        list.addView(spinner, -1, -2);
        fills.add(spinner);
        TextView minus = text(true, scale), plus = text(true, scale), ok = text(true, scale);
        say(minus, "-", false);
        say(plus, "+", false);
        say(ok, skin.ok, false);
        minus.setPadding(0, 0, 0, 0); // square: the sign alone in its cell
        plus.setPadding(0, 0, 0, 0);
        ok.setPadding(0, 0, 0, 0);
        count = text(false, scale);
        count.setGravity(Gravity.CENTER);
        count.setMinWidth((width("99") + 8) * scale);
        CompanionTouch.hostPress(minus, () -> now.snapshot, null, seen -> {
            if (now.header(State.COUNT) > 1) request(seen, CompanionView.BATTLE_AIM, now.header(State.COUNT) - 1);
        }, null);
        CompanionTouch.hostPress(plus, () -> now.snapshot, null, seen -> {
            if (now.header(State.COUNT) < now.header(State.MOST)) request(seen, CompanionView.BATTLE_AIM, now.header(State.COUNT) + 1);
        }, null);
        CompanionTouch.hostPress(ok, () -> now.snapshot, null,
                seen -> request(seen, CompanionView.BATTLE_ACCEPT, now.header(State.COUNT)), null);
        total = text(false, scale);
        total.setPadding(6 * scale, 0, 6 * scale, 0);
        // As wide as the largest total, so the buttons stay put as the count changes.
        int most = Math.max(0, now.header(State.MOST)) * Math.max(0, now.header(State.UNIT));
        say(total, most + " " + skin.coins, false); // measured as drawn (game glyphs, C0039); refresh() sets the count's
        total.setMinWidth((int) Math.ceil(Layout.getDesiredWidth(total.getText(), total.getPaint())) + 14 * scale);
        total.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        // A stepper of square buttons at the battle bar's button size, smaller only when the line would not
        // fit the pane (never below a touch), centred on the line, which takes the page's extra room around
        // them. OK stays square unless its word is wider.
        int side = Math.max(touch, Math.min(Math.max(touch, CompanionBattlePanel.BAR * scale),
                (paneWidth - count.getMinWidth() - total.getMinWidth() - 8 * scale) / 3));
        int okWidth = Math.max(side, (int) Math.ceil(Layout.getDesiredWidth(ok.getText(), ok.getPaint())) + 6 * scale);
        spinner.addView(minus, new LayoutParams(side, side));
        spinner.addView(count, new LayoutParams(-2, -2));
        spinner.addView(plus, new LayoutParams(side, side));
        spinner.addView(total, new LayoutParams(-2, -2));
        spinner.addView(ok, new LayoutParams(okWidth, side)); // an exact width: a control's own minimum is wider
        if (c < 0) return;
        int held = now.card(c, State.CARRIED);
        chosenCard(c, held < 0 ? "" : carried(held), bagIcons(now.header(State.HERO)));
    }

    // Bag icons to a line, as many as fit beside a card's portrait.
    private int bagFit() {
        return Math.max(1, (paneWidth - 20 * scale - CompanionBattlePanel.Art.PORTRAIT * cardScale) /
                (CompanionBattlePanel.Art.SMALL_ICON * cardScale + scale));
    }

    // A hero's bag rows (Quantity's, a consumable Recipient's) as stock's window draws them: each item's icon,
    // its count or E (worn) on it, as many to a line as fit beside the portrait.
    private View bagIcons(int hero) {
        LinearLayout lines = column();
        int side = CompanionBattlePanel.Art.SMALL_ICON * cardScale, gap = scale, fit = bagFit(), shown = 0;
        LinearLayout line = null;
        for (int i = 0; i < now.rowCount(); i++) {
            if (now.row(i, State.SLOT) < 0 || now.row(i, State.KEY) != hero) continue;
            if (shown++ % fit == 0) {
                line = line();
                lines.addView(line, -2, -2);
            }
            FrameLayout slot = new FrameLayout(getContext());
            ImageView face = picture();
            int icon = now.row(i, State.ICON), word = now.row(i, State.WORD), count = now.row(i, State.HELD);
            if (art != null && icon >= 0) draw(face, art.items.get(icon));
            if ((word & State.BROKEN_FLAG) != 0) face.setForeground(new CompanionBattlePanel.Broken(cardScale));
            slot.addView(face, new FrameLayout.LayoutParams(side, side));
            String mark = count > 1 ? String.valueOf(count) : (word & State.WORN_FLAG) != 0 ? "E" : "";
            if (!mark.isEmpty()) {
                TextView on = text(false, Math.max(1, cardScale - 1));
                say(on, mark, false);
                slot.addView(on, new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.END));
            }
            slot.setContentDescription(now.label(i) + (mark.isEmpty() ? "" : " " + mark));
            LayoutParams at = new LayoutParams(side, side);
            at.setMargins(0, gap, gap, 0);
            line.addView(slot, at);
        }
        return lines;
    }

    // Confirm: the item, the buyer's card for "Still want it?" and "Equip it now?" (its verdict and stat
    // change, as stock's window keeps them), and the game's question with its price, then Yes and No.
    private void buildConfirm() {
        int asked = now.header(State.ASKED), price = now.header(State.TOTAL);
        int c = asked == State.STILL_WANT || asked == State.EQUIP_NOW ? now.cardOf(now.header(State.HERO)) : -1;
        String coins = price >= 0 ? price + " " + skin.coins : "";
        String question = asked == State.STILL_WANT ? (c >= 0 ? "" : skin.cannotEquip + "\n") + skin.stillWant :
                asked == State.EQUIP_NOW ? skin.equipNow :
                asked == State.SALE && price >= 0 ? skin.sellFor.replace("%s", coins) :
                asked == State.REPAIR && price >= 0 ? skin.repairFor.replace("%s", coins) : coins;
        // Stock keeps the choice's price beside the comparison; a sale or repair says it in the question.
        int unit = asked == State.STILL_WANT || asked == State.EQUIP_NOW ? now.header(State.UNIT) : -1;
        itemHeading(unit > 0 ? unit + " " + skin.coins : "", c >= 0);
        if (c >= 0) chosenCard(c, cardLines(-1, c), null);
        if (!question.isEmpty()) {
            TextView line = text(false, scale);
            line.setPadding(2 * scale, 2 * scale, 2 * scale, 3 * scale);
            say(line, question, false);
            list.addView(line, -1, -2);
        }
        cells(list);
    }

    // The Sanctum's four services as cells, then the party's cards, each with the services it needs.
    private void buildSanctum() {
        buildCells();
        cardWord = 0;
        ArrayList<View> made = new ArrayList<>();
        for (int c = 0; c < now.cardCount(); c++) made.add(townCard(c, -1));
        list.addView(spacer(), -1, 2 * scale);
        grid(made);
    }

    // Patients: the service, then every hero's card with its fee or why it needs none; the first tap
    // aims a card, the second takes it.
    private void buildPatients() {
        cardWord = 0;
        itemHeading("", false);
        ArrayList<View> made = new ArrayList<>();
        for (int i = 0; i < now.rowCount(); i++) {
            View card = townCard(now.cardOf(now.row(i, State.KEY)), i);
            made.add(card);
            rowViews[i] = cardViews[i] = card;
        }
        grid(made);
    }

    // The inn's offer (every hero's card) or a donation (the patient's card): the question with its
    // price, the cards, then Yes and No.
    private void buildTownConfirm() {
        cardWord = 0;
        String price = now.header(State.TOTAL) + " " + skin.coins;
        String question;
        if (now.header(State.ASKED) == State.STAY) question = skin.stayFor.replace("%s", price);
        else {
            String patient = now.heroName(now.cardOf(now.header(State.HERO)));
            String aid = now.item.isEmpty() ? patient : patient.isEmpty() ? now.item : now.item + " " + patient;
            int at = skin.donateFor.indexOf("%s");
            question = at < 0 ? skin.donateFor : skin.donateFor.substring(0, at) + aid +
                    skin.donateFor.substring(at + 2).replace("%s", price);
        }
        TextView line = text(false, scale);
        line.setPadding(2 * scale, 3 * scale, 2 * scale, 3 * scale);
        line.setAccessibilityHeading(true);
        say(line, question, true);
        list.addView(line, -1, -2);
        ArrayList<View> made = new ArrayList<>();
        for (int c = 0; c < now.cardCount(); c++) made.add(townCard(c, -1));
        grid(made);
        list.addView(spacer(), -1, 2 * scale);
        cells(list);
    }

    // An inn's or Sanctum's hero card: the portrait and name, then on Services each service the hero needs
    // with its fee, else HP and PP; "Downed" at HP 0 (the inn does not revive). On Patients (`row` >= 0) it
    // is that row: its fee or why it needs none, taken by a tap.
    private View townCard(int c, int row) {
        LinearLayout card = line();
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(2 * scale, 2 * scale, 2 * scale, 2 * scale);
        card.setBackground(skin.new Cell(8 * scale, false));
        int id = c >= 0 ? now.card(c, State.ID) : now.row(row, State.KEY);
        ImageView face = picture();
        draw(face, art == null ? null : art.portraits.get(id));
        card.addView(face, centred(CompanionBattlePanel.Art.PORTRAIT * cardScale, 1));
        LinearLayout values = column();
        values.setPadding(3 * scale, scale, scale, scale);
        card.addView(values, new LayoutParams(0, -2, 1));
        TextView name = text(false, cardScale);
        if (row >= 0) name.setTag("name");
        say(name, c >= 0 ? now.heroName(c) : now.label(row), false);
        values.addView(name, -1, -2);
        StringBuilder lines = new StringBuilder();
        if (c >= 0) {
            int hp = now.card(c, State.HP);
            if (now.page == State.SERVICES) {
                if (hp == 0) append(lines, skin.downed);
                for (int s = 0; s < 4 && s < now.rowCount(); s++) {
                    int fee = now.card(c, State.FEES + s);
                    // A no-break space keeps a fee on the line of its "coins" (CompanionSkin draws it as a space).
                    if (fee >= 0) append(lines, now.label(s) + " " + fee + "\u00a0" + skin.coins);
                }
            } else {
                // No-break spaces as the fee line's: "HP 177/177" stays on one line (CompanionSkin draws a space).
                append(lines, skin.hp + "\u00a0" + hp + "/" + now.card(c, State.MAX_HP));
                append(lines, skin.pp + "\u00a0" + now.card(c, State.PP) + "/" + now.card(c, State.MAX_PP));
                if (hp == 0) append(lines, skin.downed);
            }
        }
        boolean usable = row < 0 || now.row(row, State.REASON) == State.USABLE;
        if (row >= 0) append(lines, usable ? now.row(row, State.PRICE) + "\u00a0" + skin.coins : reason(now.row(row, State.REASON)));
        cardWord = Math.max(cardWord, longestWord(name.getText().toString()) * cardScale);
        cardWord = Math.max(cardWord, longestWord(lines.toString()) * cardScale);
        if (lines.length() > 0) {
            TextView body = text(false, cardScale);
            say(body, lines.toString(), false);
            values.addView(body, -1, -2);
        }
        card.setAlpha(usable ? 1f : .5f);
        card.setContentDescription(name.getText() + (lines.length() == 0 ? "" : ", " + lines.toString().replace('\n', ' ')));
        if (row >= 0) press(card, row, CompanionView.BATTLE_TAP);
        return card;
    }

    // Message: the choice it follows (its item and price, the chosen hero's card), at an inn or Sanctum
    // every hero's HP and PP, else every hero's card, then a framed Continue cell; a tap anywhere on the
    // page answers it, as in battle.
    private void buildMessage() {
        IntSupplier shown = () -> now.page == State.MESSAGE ? now.snapshot : 0;
        boolean busy = now.header(State.ASKED) == State.REPAIR; // the repair being made: nothing to tap until it ends
        if (!busy) CompanionTouch.hostPress(list, shown, null, seen -> request(seen, CompanionView.BATTLE_CONTINUE, 0), null);
        int total = now.header(State.TOTAL);
        itemHeading(total > 0 ? total + " " + skin.coins : "", now.cardOf(now.header(State.HERO)) >= 0);
        cardWord = 0;
        cardText = cardScale;
        ArrayList<View> made = new ArrayList<>();
        for (int c = 0; c < now.cardCount(); c++)
            made.add(now.town() ? townCard(c, -1) : heroCard(-1, c, cardLines(-1, c), null));
        if (now.town()) grid(made);
        else grid(made, (paneWidth - 8 * scale) / Math.max(1, 8 * scale + CompanionBattlePanel.Art.PORTRAIT * cardScale +
                cardNames() + 4 * scale));
        list.addView(spacer(), -1, 2 * scale);
        // The cell takes its own touch (a Button), so it answers as the rest of the page does, once per tap.
        // A busy message keeps the room empty, so the cards stay where the replies around it show them.
        TextView area = text(!busy, scale);
        if (!busy) {
            say(area, skin.tapToContinue, false);
            CompanionTouch.hostPress(area, shown, null, seen -> request(seen, CompanionView.BATTLE_CONTINUE, 0), null);
        }
        list.addView(area, -1, -2);
        fills.add(area);
    }

    // The widest card name and card line of the page, in pixels at the cards' scale.
    private int cardNames() {
        int widest = 0;
        for (int c = 0; c < now.cardCount(); c++) {
            widest = Math.max(widest, width(now.heroName(c)));
            for (String l : cardLines(-1, c).split("\n")) widest = Math.max(widest, width(l));
        }
        return widest * cardScale;
    }

    private View spacer() { return new Space(getContext()); }

    private LinearLayout line() { return CompanionKit.line(getContext()); }

    private LinearLayout column() { return CompanionKit.column(getContext()); }

    private TextView text(boolean control, int size) { return CompanionKit.text(skin, getContext(), size, control, touch); }

    private void say(TextView view, String value, boolean gold) { CompanionKit.say(skin, view, value, gold); }

    private void set(TextView view, String value, boolean gold) { CompanionKit.set(skin, view, value, gold); }

    private ImageView picture() { return CompanionKit.picture(getContext()); }

    private LayoutParams centred(int side) { return CompanionKit.centred(side, scale); }

    private LayoutParams centred(int side, int times) { return CompanionKit.centred(side, times); }

    private void draw(ImageView view, Bitmap picture) { CompanionKit.draw(view, picture); }
}
