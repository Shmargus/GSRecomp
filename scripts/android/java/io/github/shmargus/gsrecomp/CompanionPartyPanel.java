package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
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
// eligibility; each row's state and targets say what a touch may do.
final class CompanionPartyPanel extends LinearLayout {
    // One snapshot from companion_party.h; the layout is CompanionPartyPanel in android_display.h.
    static final class State {
        static final int CONDITIONS = 8, HERO_WORDS = 7 + CONDITIONS, ROW_WORDS = 10;
        // Row kinds, flags, targets, groups and states.
        static final int PSYNERGY = 1, ITEM = 2;
        static final int EQUIPPED = 1, BROKEN = 2;
        static final int DISPLAY = 0, ONE_HERO = 1, WHOLE_PARTY = 2, FIELD = 3;
        static final int NO_GROUP = 0, REVIVE = 1, CURE_POISON = 2, HP_ONE = 3, HP_PARTY = 4, PP = 5, OTHER_ALLY = 6;
        static final int USABLE = 0, LOW_PP = 1, NOBODY = 2, FIELD_CLOSED = 3;
        // Request targets beside hero IDs.
        static final int TARGET_PARTY = 8, TARGET_FIELD = 9;
        static final State EMPTY = new State(0, 0, new String[0], new int[0], new String[0], new String[0], new int[0]);
        final int snapshot, field;
        private final String[] names, labels, descriptions;
        private final int[] heroes, rows;

        State(int snapshot, int field, String[] names, int[] heroes, String[] labels, String[] descriptions, int[] rows) {
            this.snapshot = snapshot;
            this.field = field;
            this.names = names;
            this.heroes = heroes;
            this.labels = labels;
            this.descriptions = descriptions;
            this.rows = rows;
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
    }

    // Pages, and the old view's pages the panel opens.
    static final int PSYNERGY_PAGE = 0, ITEMS_PAGE = 1, RECOVER_PAGE = 2;
    static final int EQUIPMENT = 0, DJINN = 1;

    // The activity keeps the chosen hero and page across a rebuild.
    interface Choice { void chose(int hero, int page); }

    // The smallest pane the panel is drawn for, in the game's pixels, as in the battle panel.
    private static final int GRID_WIDTH = 248, GRID_HEIGHT = 200;
    private final CompanionSkin skin;
    private final Consumer<CompanionView.Tab> selectTab;
    private final Choice choice;
    private final IntConsumer openOld;
    private CompanionBattlePanel.Art art;
    private State now = State.EMPTY;
    private int scale, small, touch, paneWidth, paneHeight;
    private boolean inBattle, reserveLabels, rosterScrolls;
    // The chosen hero ID and page, an armed row, the hero it aims at and the row held for its description.
    private int hero = -1, page = PSYNERGY_PAGE, armed = -1, aimed = -1, held = -1;
    // A row press: the snapshot and host turn at finger-down.
    private int rowSeen, rowTurn;
    // The arm a card was pressed under: its release does nothing once that arm has ended.
    private int cardArm;
    private boolean cardDown;
    private String listKey = "", heroKey = "", listPlace = "";

    private TextView mapButton, described, hint, cancel;
    private LinearLayout roster, reserves, list, hintLine;
    private CompanionScrollView scroll;
    private final TextView[] pages = new TextView[5];
    private final ArrayList<View> cards = new ArrayList<>();

    CompanionPartyPanel(Context context, CompanionSkin skin, Consumer<CompanionView.Tab> selectTab, Choice choice,
                        IntConsumer openOld) {
        super(context);
        this.skin = skin;
        this.selectTab = selectTab;
        this.choice = choice;
        this.openOld = openOld;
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
        if (mapButton != null) say(mapButton, inBattle ? skin.monsters : skin.map, false);
        if (scale != 0) refresh(false);
    }

    void show(State state) {
        // A row native no longer offers (its field closed, its PP or targets gone) ends its arm too.
        if (state.snapshot != now.snapshot) disarm();
        else if (armed >= 0 && state.state(armed) != State.USABLE) armed = aimed = -1; // a held row stays held
        else if (aimed >= 0 && (state.targets(armed) & 1 << aimed) == 0) aimed = -1;
        now = state;
        if (scale != 0) refresh(false);
    }

    // A send, Cancel, a new snapshot, a page or tab change and host input end an arm and its aim.
    void disarm() {
        boolean was = armed >= 0 || held >= 0;
        armed = aimed = held = -1;
        if (was && scale != 0) {
            scroll.cancelTap();
            showMarks();
        }
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE) disarm();
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = Math.max(1, Math.min(width / GRID_WIDTH, height / GRID_HEIGHT));
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            rosterScrolls = false;
            build();
        }
        super.onMeasure(widthSpec, heightSpec);
        // A pane too short to leave the list one row scrolls the heroes and page buttons with the rows.
        if (!rosterScrolls && scroll.getMeasuredHeight() < touch) {
            rosterScrolls = true;
            build();
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    private void build() {
        removeAllViews();
        Context c = getContext();
        small = Math.max(1, scale - 1);
        touch = Math.max(CompanionSkin.dp(c, 48), 12 * scale);
        // The caption row, as the Map's: Party, then the other tabs.
        LinearLayout caption = line();
        caption.setGravity(Gravity.CENTER_VERTICAL);
        caption.setMinimumHeight(touch);
        caption.setPadding(4 * scale, 0, 0, 0);
        addView(caption, -1, -2);
        TextView title = text(false, scale);
        title.setAccessibilityHeading(true);
        say(title, skin.party, false);
        caption.addView(title, new LayoutParams(0, -2, 1));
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
        // Psynergy, Items and Recover are pages here; Equipment and Djinn open the old view.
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
                if (index == 3 && (inBattle || now.field == 0)) { // the old view opens equipment only on the field
                    return;
                } else if (index >= 3) { // Equipment or Djinn
                    disarm();
                    openOld.accept(index - 3);
                } else if (index != page) {
                    page = index;
                    disarm();
                    choice.chose(hero, page);
                    refresh(true);
                }
            }, null);
            pages[i] = button;
            tabsLine.addView(button, new LayoutParams(0, touch, 1));
        }
        addView(scroll, new LayoutParams(-1, 0, 1));
        list = column();
        list.setPadding(4 * scale, 0, 4 * scale, 0);
        content.addView(list, -1, -2);
        // The held or armed row's description, three lines tall so nothing above it moves: two lines of
        // description, then the armed row's hint, with Cancel at the right while armed.
        hintLine = line();
        hintLine.setGravity(Gravity.CENTER_VERTICAL);
        hintLine.setPadding(4 * scale, 2 * scale, scale, 2 * scale);
        addView(hintLine, -1, -2);
        LinearLayout words = column();
        hintLine.addView(words, new LayoutParams(0, -2, 1));
        // Heights in the game font's 9-pixel lines: an empty line measured by Android would be taller.
        described = text(false, small);
        words.addView(described, -1, 2 * 9 * small);
        hint = text(false, small);
        words.addView(hint, -1, 9 * small);
        cancel = text(true, small);
        say(cancel, skin.cancel, false);
        CompanionTouch.hostPress(cancel, () -> 1, null, seen -> disarm(), null);
        hintLine.addView(cancel, new LayoutParams(-2, touch));
        listKey = heroKey = "";
        refresh(true);
    }

    // Front heroes and reserves in snapshot order.
    private int heroIndex(int id) {
        for (int i = 0; i < now.heroCount(); i++)
            if (now.heroId(i) == id) return i;
        return -1;
    }

    private void refresh(boolean rebuildList) {
        if (heroIndex(hero) < 0 && now.heroCount() > 0) {
            hero = now.heroId(0);
            choice.chose(hero, page);
        }
        String key = Arrays.toString(heroIds()) + scale + (art == null ? "" : art.hashCode());
        for (int i = 0; i < now.heroCount(); i++) key += now.name(i);
        if (!key.equals(heroKey)) {
            heroKey = key;
            buildRoster();
        }
        showHeroes();
        int[] shown = pageRows();
        StringBuilder rows = new StringBuilder().append(page).append('/').append(hero).append(':');
        for (int i : shown) {
            rows.append(i).append(now.label(i)).append(Arrays.toString(rowWords(i)));
            if (page == RECOVER_PAGE) rows.append(now.name(now.rowHero(i)));
        }
        // New values on the same snapshot wait while a finger is on a row, so the press is not cancelled.
        if (rebuildList || rowSeen != now.snapshot && !rows.toString().equals(listKey)) {
            listKey = rows.toString();
            // A used row's new values keep the list where it was; another page or hero starts at the top.
            String place = page + "/" + hero + "/" + scale;
            buildRows(shown, !place.equals(listPlace));
            listPlace = place;
        }
        for (int i = 0; i < pages.length; i++) {
            boolean on = i == page;
            ((CompanionSkin.Cell) pages[i].getBackground()).mark(on, false, false);
            set(pages[i], pageName(i), on);
            pages[i].setSelected(on);
            pages[i].setAlpha(i == 3 && (inBattle || now.field == 0) ? .5f : 1f);
        }
        showMarks();
    }

    private String pageName(int button) {
        // The Items string carries the old view's legend after a wide gap.
        String items = skin.items.split("   ")[0];
        return new String[] {skin.psynergy, items, skin.recover, skin.equipment, skin.djinn}[button];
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

    // The page's rows: the chosen hero's Psynergy or Items, or every hero's recovery by group, then snapshot order.
    private int[] pageRows() {
        ArrayList<Integer> rows = new ArrayList<>();
        int at = heroIndex(hero);
        for (int i = 0; i < now.rowCount(); i++) {
            if (page == RECOVER_PAGE ? now.group(i) != State.NO_GROUP :
                    now.rowHero(i) == at && now.kind(i) == (page == ITEMS_PAGE ? State.ITEM : State.PSYNERGY))
                rows.add(i);
        }
        if (page == RECOVER_PAGE) rows.sort((a, b) -> now.group(a) != now.group(b) ?
                Integer.compare(now.group(a), now.group(b)) : Integer.compare(a, b));
        return rows.stream().mapToInt(Integer::intValue).toArray();
    }

    private void buildRoster() {
        cards.clear();
        ArrayList<View> front = new ArrayList<>(), back = new ArrayList<>();
        // A card is the portrait with the values beside it, as battle's two-column cards.
        int word = width(skin.hp + " 9999/9999"), words = 0;
        for (int i = 0; i < now.heroCount(); i++) {
            if (now.reserve(i)) continue;
            words++;
            word = Math.max(word, width(now.name(i) + " Lv 99"));
        }
        word += CompanionBattlePanel.Art.PORTRAIT + 8;
        boolean across = words <= 1 || paneWidth / words >= word * scale;
        for (int i = 0; i < now.heroCount(); i++) {
            View card = now.reserve(i) ? reserveCard(i) : heroCard(i);
            card.setTag(now.heroId(i));
            int id = now.heroId(i);
            CompanionTouch.hostPress(card, () -> now.snapshot == 0 ? 1 : now.snapshot, seen -> {
                cardArm = armed;
                cardDown = true;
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
        reserveLabels = Math.min(4, back.size()) * (need * small + 5 * scale) <= paneWidth;
        fill(reserves, back.toArray(new View[0]), Math.max(1, Math.min(4, back.size())));
    }

    // A line's width in game pixels: its words and a space between them.
    private int width(String line) {
        int total = 0;
        for (String word : line.split(" ")) total += skin.wordWidth(word) + 4;
        return total;
    }

    private View heroCard(int i) {
        LinearLayout card = line();
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(2 * scale, scale, scale, scale);
        card.setBackground(skin.new Cell(8 * scale, false));
        ImageView face = picture();
        face.setTag("face");
        card.addView(face, centred(CompanionBattlePanel.Art.PORTRAIT));
        LinearLayout values = column();
        values.setPadding(3 * scale, 0, 0, 0);
        card.addView(values, new LayoutParams(0, -2, 1));
        // The name, level and condition icons on one line; HP and PP; the Downed or Poisoned word when shown.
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
        CompanionBattlePanel.Conditions icons = new CompanionBattlePanel.Conditions(getContext(), small, art);
        icons.setTag("conditions");
        title.addView(icons, -2, -2);
        TextView stats = text(false, scale);
        stats.setTag("stats");
        values.addView(stats, -1, -2);
        TextView status = text(false, scale);
        status.setTag("status");
        values.addView(status, -1, -2);
        return card;
    }

    private View reserveCard(int i) {
        LinearLayout card = column();
        card.setPadding(3 * scale, 2 * scale, 2 * scale, 2 * scale);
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
            boolean bare = card.findViewWithTag("face") == null && !reserveLabels;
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
            // Languages without the status icons keep the Poisoned word, as in battle.
            boolean poisonWord = !down && Arrays.stream(conditions).anyMatch(icon ->
                    (icon == 1 || icon == 2) && (art == null || art.conditions.get(icon) == null));
            TextView status = card.findViewWithTag("status");
            status.setVisibility(down || poisonWord ? VISIBLE : GONE);
            set(status, down ? skin.downed : poisonWord ? skin.poisoned : "", false);
            // The Downed text stands for the down icon (16).
            ((CompanionBattlePanel.Conditions) card.findViewWithTag("conditions")).show(down ?
                    Arrays.stream(conditions).filter(icon -> icon != 16).toArray() : conditions);
        }
    }

    // Marks: the chosen hero when nothing is armed; the affected heroes of a whole-party row; the aimed hero.
    private void showMarks() {
        boolean party = armed >= 0 && now.target(armed) == State.WHOLE_PARTY;
        for (View card : cards) {
            int id = (Integer) card.getTag();
            boolean chosen = armed < 0 && id == hero, aim = armed >= 0 && id == aimed;
            boolean affected = party && (now.targets(armed) & 1 << id) != 0;
            ((CompanionSkin.Cell) card.getBackground()).mark(chosen || aim, aim, affected);
            card.setSelected(chosen || aim);
            set(card.findViewWithTag("name"), nameOf(id), chosen || aim);
        }
        for (int i = 0; i < list.getChildCount(); i++) {
            View row = list.getChildAt(i);
            if (row.getBackground() instanceof CompanionSkin.Cell)
                ((CompanionSkin.Cell) row.getBackground()).mark(Integer.valueOf(armed).equals(row.getTag()), false, false);
        }
        String text = "";
        if (held >= 0 && held < now.rowCount()) {
            text = now.description(held);
        } else if (armed >= 0) {
            text = now.description(armed);
            int at = heroIndex(aimed);
            if (at >= 0) text += "\n" + now.name(at) + "  " + skin.hp + " " + now.hp(at) + "/" + now.maxHp(at) +
                    "  " + skin.pp + " " + now.pp(at) + "/" + now.maxPp(at);
        }
        set(described, text, false);
        // Cancel keeps its place while hidden, so arming never reflows the strip.
        cancel.setVisibility(armed >= 0 ? VISIBLE : INVISIBLE);
        set(hint, armed < 0 ? "" : party || aimed >= 0 ? skin.tapToConfirm : skin.chooseTarget, false);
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
        int nameWidth = 0;
        if (page == RECOVER_PAGE)
            for (int i = 0; i < now.heroCount(); i++) nameWidth = Math.max(nameWidth, width(now.name(i)));
        for (int i : shown) {
            int target = now.target(i), state = now.state(i);
            LinearLayout row = line();
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setMinimumHeight(CompanionSkin.dp(getContext(), 48));
            row.setPadding(6 * scale, 3 * scale, 6 * scale, 3 * scale);
            row.setBackground(skin.new Cell(8 * scale, target != State.DISPLAY));
            if (page == RECOVER_PAGE) {
                TextView owner = text(false, scale);
                owner.setMinWidth((nameWidth + 4) * scale);
                say(owner, now.name(now.rowHero(i)), false);
                row.addView(owner, -2, -2);
            }
            ImageView picture = picture();
            int icon = now.icon(i);
            boolean item = now.kind(i) == State.ITEM, broken = (now.flags(i) & State.BROKEN) != 0;
            if (art != null && icon >= 0) draw(picture, (item ? art.items : art.psynergy).get(icon));
            if (broken) picture.setForeground(new CompanionBattlePanel.Broken(scale));
            row.addView(picture, centred(CompanionBattlePanel.Art.SMALL_ICON));
            TextView name = text(false, scale);
            name.setPadding(4 * scale, 0, 4 * scale, 0);
            say(name, now.label(i), false);
            if (broken) name.setContentDescription(now.label(i) + ", " + skin.broken);
            row.addView(name, new LayoutParams(0, -2, 1));
            String end = "";
            if (!item && now.cost(i) >= 0) end = now.cost(i) + " " + skin.pp;
            if (item && now.count(i) > 1) end = String.valueOf(now.count(i));
            if ((now.flags(i) & State.EQUIPPED) != 0) end = end.isEmpty() ? "[E]" : end + " [E]";
            TextView value = text(false, scale);
            say(value, end, false);
            row.addView(value, -2, -2);
            boolean dimmed = state == State.LOW_PP || state == State.NOBODY || state == State.FIELD_CLOSED;
            row.setAlpha(dimmed ? .5f : 1f);
            // Every row shows its description while held; a display-only or closed row then does nothing.
            boolean acts = target != State.DISPLAY && state != State.FIELD_CLOSED;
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
                        CompanionTouch.hostOwnsInput()) || !acts || now.state(index) != State.USABLE) {
                    refresh(false);
                    return;
                }
                confirm(index, seen);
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
            row.setContentDescription((page == RECOVER_PAGE ? now.name(now.rowHero(i)) + ", " : "") +
                    (broken ? now.label(i) + ", " + skin.broken : now.label(i)) + (end.isEmpty() ? "" : ", " + end) +
                    (now.description(i).isEmpty() ? "" : ", " + now.description(i)));
            row.setTag(i);
            list.addView(row, -1, -2);
        }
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

    // A card with nothing armed chooses the hero for the pages; with a row armed it aims, then sends.
    private void tapHero(int seen, int id) {
        boolean pressed = cardDown; // a screen reader's click has no finger down
        cardDown = false;
        if (pressed && cardArm != armed) return;
        if (armed < 0) {
            if (id == hero) return;
            hero = id;
            choice.chose(hero, page);
            refresh(true);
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
