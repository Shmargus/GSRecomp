package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;
import android.util.SparseArray;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;
import java.util.Arrays;
import java.util.function.IntConsumer;

// The whole battle on the companion. Native chooses the layout and answers the
// touches, so this view only draws the last snapshot and sends what was touched.
final class CompanionBattlePanel extends LinearLayout {
    // One snapshot from companion_battle_panel.h, which has the layouts and marks.
    static final class State {
        static final int CLOSED_LAYOUT = 0, ROUND = 1, OPENING = 2, COMMAND = 3, LIST = 4, ENEMY_TARGET = 5, STATUS = 6,
                ALLY_TARGET = 7, RESERVE = 8;
        static final int CURSOR = 1, AFFECTED = 2, AIMED = 4;
        static final int CONDITIONS = 8, ENEMY_WORDS = 4 + CONDITIONS, HERO_WORDS = 7 + CONDITIONS, ROW_WORDS = 9;
        // The state words' positions (android_companion.h CompanionBattleState).
        static final int LAYOUT_WORD = 0, OPENING_WORD = 1, MESSAGE_WORD = 2, BACK_WORD = 3, ACTOR_WORD = 4, CURSOR_WORD = 5,
                AIMED_WORD = 6, LIST_KIND_WORD = 7, STATE_WORDS = 8;
        // List kinds (state word 7), companion_battle_opening.h Kind.
        static final int PSYNERGY = 1, ITEM = 2, DJINN = 3, SUMMON = 4;
        // Row colours and flags.
        static final int WHITE = 0, RED = 1, YELLOW = 2;
        static final int EQUIPPED = 1, BROKEN = 2, REFUSED = 4, UNUSABLE = 8, SET = 16, STANDBY = 32, RECOVERING = 64,
                QUEUED = 128;
        static final State CLOSED = new State(new int[] {0, 0, 0, 0, -1, -1, 0, 0}, "", new String[0], new int[0],
                new String[0], new int[0], new String[0], new int[0], new String[0], new int[0], new String[0],
                new String[0], new int[0]);
        private final int[] state, icons, enemyValues, heroValues, rowValues, detail;
        private final String action;
        private final String[] commands, enemies, heroes, rows, texts, detailNames;

        State(int[] state, String action, String[] commands, int[] icons, String[] enemies, int[] enemyValues,
              String[] heroes, int[] heroValues, String[] rows, int[] rowValues, String[] texts,
              String[] detailNames, int[] detail) {
            this.state = state;
            this.action = action;
            this.commands = commands;
            this.icons = icons;
            this.enemies = enemies;
            this.enemyValues = enemyValues;
            this.heroes = heroes;
            this.heroValues = heroValues;
            this.rows = rows;
            this.rowValues = rowValues;
            this.texts = texts;
            this.detailNames = detailNames;
            this.detail = detail;
        }

        boolean active() { return layout() != CLOSED_LAYOUT; }
        boolean picker() { return opening() != 0 && !message(); }
        int layout() { return state[LAYOUT_WORD]; }
        int opening() { return state[OPENING_WORD]; }
        boolean message() { return state[MESSAGE_WORD] != 0; }
        boolean back() { return state[BACK_WORD] != 0; }
        int actor() { return state[ACTOR_WORD]; }
        int cursor() { return state[CURSOR_WORD]; }
        boolean aimed() { return state[AIMED_WORD] != 0; }
        int listKind() { return state[LIST_KIND_WORD]; }
        int enemy(int i, int word) { return enemyValues[i * ENEMY_WORDS + word]; }
        int[] enemyConditions(int i) { return conditions(enemyValues, i * ENEMY_WORDS + 4); }
        boolean hidesHp() { return enemyValues.length == 0 || enemy(0, 3) < 0; }
        int hero(int i, int word) { return heroValues[i * HERO_WORDS + word]; }
        int heroTarget(int i) { return hero(i, 5); }
        int heroMarks(int i) { return hero(i, 6); }
        int[] heroConditions(int i) { return conditions(heroValues, i * HERO_WORDS + 7); }
        // The acting hero's card, -1 none.
        int actorCard() {
            int card = -1;
            for (int i = 0; i < heroes.length; i++)
                if (hero(i, 0) == actor()) card = i;
            return card;
        }
        int rowCount() { return rows.length; }
        String rowName(int i) { return rows[i]; }
        String rowText(int i) { return texts[i]; }
        int row(int i, int word) { return rowValues[i * ROW_WORDS + word]; }
        int rowId(int i) { return row(i, 0); }
        int rowIcon(int i) { return row(i, 1); }
        int rowValue(int i) { return row(i, 2); }
        int rowColour(int i) { return row(i, 3); }
        int rowFlags(int i) { return row(i, 4); }
        // Summon: Djinn cost per element; Reserve: HP, maximum HP, PP, maximum PP.
        int rowExtra(int i, int word) { return row(i, 5 + word); }
        // Summon: standby Djinn per element. Djinn: row, then six stats before and six after.
        int[] detail() { return detail; }
        String[] detailNames() { return detailNames; }
        private static int[] conditions(int[] values, int from) {
            int count = 0;
            while (count < CONDITIONS && values[from + count] >= 0) count++;
            return Arrays.copyOfRange(values, from, from + count);
        }
        boolean sameRows(State other) {
            return (layout() == OPENING) == (other.layout() == OPENING) &&
                    Arrays.equals(commands, other.commands) && Arrays.equals(icons, other.icons);
        }
        boolean sameEnemies(State other) {
            return hidesHp() == other.hidesHp() && Arrays.equals(enemies, other.enemies);
        }
        // The rows' views stay while the picker shows the same rows.
        boolean sameList(State other) {
            return layout() == other.layout() && opening() == other.opening() && listKind() == other.listKind() &&
                    Arrays.equals(rows, other.rows) && Arrays.equals(rowValues, other.rowValues);
        }
        boolean sameHeroes(State other) {
            // Status cards are the heroes' tabs: the page shows their values.
            if ((layout() == STATUS) != (other.layout() == STATUS) || !Arrays.equals(heroes, other.heroes)) return false;
            for (int i = 0; i < heroes.length; i++)
                if (hero(i, 0) != other.hero(i, 0)) return false;
            return true;
        }
        boolean samePage(State other) {
            return actor() == other.actor() && Arrays.equals(detail, other.detail) &&
                    Arrays.equals(detailNames, other.detailNames) && Arrays.equals(heroValues, other.heroValues);
        }
    }

    // Pictures from the player's cartridge, one for each ID.
    static final class Art {
        static final int PORTRAIT = 32, ICON = 24, SMALL_ICON = 16;
        final SparseArray<Bitmap> portraits, icons, items, psynergy, conditions;
        final int[] orbColours; // null when unknown

        Art(int[] heroes, short[] portraits, int[] commands, short[] icons, int[] itemIds, short[] items,
            int[] psynergyIds, short[] psynergy, int[] conditionIds, short[] conditions, short[] orbColours) {
            int[] orbs = orbColours.length == 16 ? CompanionSkin.colors(orbColours) : null;
            // Index 14 is the orb tiles' background: the row shows through it, as through 0.
            if (orbs != null) orbs[0] = orbs[14] = 0;
            this.orbColours = orbs;
            this.portraits = cut(heroes, portraits, PORTRAIT);
            this.icons = cut(commands, icons, ICON);
            this.items = cut(itemIds, items, SMALL_ICON);
            this.psynergy = cut(psynergyIds, psynergy, SMALL_ICON);
            this.conditions = cut(conditionIds, conditions, SMALL_ICON);
        }

        static SparseArray<Bitmap> cut(int[] ids, short[] raw, int side) {
            int[] colors = CompanionSkin.colors(raw);
            for (int i = 0; i < raw.length; i++)
                if (raw[i] >= 0) colors[i] = 0; // bit 15 marks an opaque pixel
            SparseArray<Bitmap> result = new SparseArray<>();
            for (int i = 0; i < ids.length; i++)
                result.put(ids[i], Bitmap.createBitmap(colors, i * side * side, side, side, side, Bitmap.Config.ARGB_8888));
            return result;
        }
    }

    private static final int GAP = 10;
    // The top bar's height, and the side of its square buttons (the Town stepper's too).
    static final int BAR = 36;
    private final CompanionSkin skin;
    private final Runnable showTabs;
    private Art art;
    private State now = State.CLOSED, drawn;
    private int scale, paneWidth, paneHeight;
    private boolean heroesAcross, headHp;
    // A short pane's hero cards: the values beside the portrait (two lines), as the cards not across have them.
    private boolean heroesBeside;
    // A short pane's command pad: the enemies give way to it (enemiesShown).
    private boolean enemiesGiveWay;
    private LinearLayout bar, enemies, middle, commands, heroes;
    private View corner;
    private TextView back, actorName, actorLine, title, hint;
    private ImageView actorFace;
    private CompanionScrollView scroll;
    // List and Reserve rows, the Status page, and the List's description below the scroll.
    private LinearLayout list, page, strip, compare, standby;
    private TextView described;
    private final TextView[] stats = new TextView[6];
    private final int[] statMarks = new int[6];
    private int[] standbyShown = {};
    private TextView[][] rowTexts = {};
    private int[] rowInks = {};
    private int revealed = -1;
    // The panel's own gesture, which answers a message. Its request carries the opening seen at its start.
    private int seen;
    private boolean alive, fingerDown;
    private float downX, downY;

    CompanionBattlePanel(Context context, CompanionSkin skin, Runnable showTabs) {
        super(context);
        this.skin = skin;
        this.showTabs = showTabs;
        setOrientation(VERTICAL);
        setMotionEventSplittingEnabled(false);
        setBackgroundColor(skin.palette[7]);
        // Accessibility clicks. Touches are answered below.
        setOnClickListener(v -> {
            if (now.layout() == State.ROUND && now.message())
                CompanionView.requestBattle(now.opening(), CompanionView.BATTLE_CONTINUE, 0);
        });
    }

    void art(Art pictures) {
        art = pictures;
        if (scale != 0) build();
    }

    void show(State state) {
        // A new battle takes the short-pane rule afresh (its enemies may fit where the last one's did not).
        if (!now.active() && state.active() && (heroesBeside || enemiesGiveWay) && scale != 0) {
            heroesBeside = enemiesGiveWay = false;
            build();
        }
        now = state;
        if (scale != 0 && state.active()) refresh();
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
        int fit = CompanionKit.fit(width, height);
        if (fit != scale || width != paneWidth || height != paneHeight) {
            scale = fit;
            paneWidth = width;
            paneHeight = height;
            heroesBeside = enemiesGiveWay = false;
            build();
        }
        super.onMeasure(widthSpec, heightSpec);
        // The pane's one rule for short panes, taken once per pane so nothing changes form through the battle: while
        // the bar, a row of enemies, two rows of commands and the hero cards would not fit, first the cards put their
        // values beside the portrait, then the enemies give way to the command pad (the top screen shows them; they
        // come back to be targeted).
        if (heroes.getChildCount() > 0 && now.layout() != State.STATUS && !enemiesGiveWay) {
            if (!heroesBeside && heroesAcross && padNeed() > height) {
                heroesBeside = true;
                buildHeroes();
                if (now.active()) showHeroes();
                super.onMeasure(widthSpec, heightSpec);
            }
            if (padNeed() > height) {
                enemiesGiveWay = true;
                enemies.setVisibility(enemiesShown(now.layout()) ? VISIBLE : GONE);
                super.onMeasure(widthSpec, heightSpec);
            }
        }
    }

    // The command pad's page: the bar, a row of enemies, two rows of commands and the hero cards as measured.
    private int padNeed() {
        int row = CompanionSkin.dp(getContext(), 48), enemyRow = Math.max(row, 28 * scale);
        return bar.getMeasuredHeight() + Math.max(enemyRow, enemies.getVisibility() == GONE ? 0 : enemies.getMeasuredHeight()) +
                2 * row + heroes.getMeasuredHeight();
    }

    // A List and the Status page need the room, as the command pad does on a short pane; the enemies stay in view on
    // the top screen.
    private boolean enemiesShown(int layout) {
        boolean pad = layout == State.OPENING || layout == State.COMMAND;
        return !(layout == State.LIST || layout == State.STATUS || enemiesGiveWay && pad);
    }

    private void build() {
        removeAllViews();
        Context c = getContext();
        int touch = Math.max(CompanionSkin.dp(c, 48), BAR * scale);
        bar = line();
        bar.setMinimumHeight(touch);
        addView(bar, -1, -2);
        back = text(Gravity.CENTER);
        back.setBackground(skin.new Cell(8 * scale, true));
        back.setPadding(6 * scale, 4 * scale, 6 * scale, 4 * scale);
        back.setMinWidth(touch);
        set(back, skin.back, false);
        touch(back, null, opening -> CompanionView.requestBattle(opening, CompanionView.BATTLE_BACK, 0));
        bar.addView(back, new LayoutParams(-2, -1));
        actorFace = picture();
        bar.addView(actorFace, centred(Art.PORTRAIT));
        LinearLayout about = column();
        about.setGravity(Gravity.CENTER_VERTICAL);
        actorName = text(Gravity.START);
        actorLine = text(Gravity.START);
        about.setPadding(4 * scale, 0, 4 * scale, 0);
        about.addView(actorName);
        about.addView(actorLine);
        bar.addView(about, new LayoutParams(0, -1, 1));
        corner = new View(c) {
            private final Paint ink = new Paint();
            @Override protected void onDraw(Canvas canvas) {
                ink.setColor(skin.palette[1]);
                float x = getWidth() / 2f - 6 * scale, y = getHeight() / 2f - 5 * scale;
                for (int i = 0; i < 3; i++) canvas.drawRect(x, y + 4 * i * scale, x + 12 * scale, y + (4 * i + 2) * scale, ink);
            }
        };
        corner.setBackground(skin.new Cell(8 * scale, true));
        corner.setContentDescription(skin.party + ", " + skin.journal + ", " + skin.settings);
        corner.setOnClickListener(v -> showTabs.run());
        bar.addView(corner, new LayoutParams(touch, touch));

        enemies = column();
        addView(enemies, -1, -2);
        scroll = new CompanionScrollView(c);
        scroll.setFillViewport(true);
        scroll.setFocusable(false);
        scroll.rows(skin, scale); // the list ends on a whole row above the strip
        addView(scroll, new LayoutParams(-1, 0, 1));
        middle = column();
        middle.setGravity(Gravity.CENTER_VERTICAL);
        scroll.addView(middle, -1, -2);
        commands = column();
        middle.addView(commands, new LayoutParams(-1, 0, 1));
        title = text(Gravity.CENTER);
        hint = text(Gravity.CENTER);
        hint.setPadding(0, 6 * scale, 0, 0);
        middle.addView(title, -1, -2);
        middle.addView(hint, -1, -2);
        list = column();
        list.setPadding(4 * scale, 0, 4 * scale, 0);
        middle.addView(list, -1, -2);
        page = column();
        page.setPadding(6 * scale, 2 * scale, 6 * scale, 2 * scale);
        middle.addView(page, -1, -2);
        rowTexts = new TextView[0][];
        // The cursor row's description: never scrolled, it wraps in full.
        strip = column();
        strip.setPadding(4 * scale, 2 * scale, 4 * scale, 2 * scale);
        described = text(Gravity.START);
        strip.addView(described, -1, -2);
        compare = column();
        for (int i = 0; i < 3; i++) {
            LinearLayout pair = line();
            for (int side = 0; side < 2; side++) {
                TextView stat = text(Gravity.START);
                stat.setCompoundDrawablePadding(2 * scale);
                stats[side * 3 + i] = stat; // HP, PP, Attack, then Defense, Agility, Luck
                pair.addView(stat, new LayoutParams(0, -2, 1));
            }
            compare.addView(pair, -1, -2);
        }
        strip.addView(compare, -1, -2);
        standby = line();
        standby.setGravity(Gravity.CENTER_VERTICAL);
        strip.addView(standby, -1, -2);
        Arrays.fill(statMarks, 2);
        standbyShown = new int[0];
        addView(strip, -1, -2);
        heroes = column();
        addView(heroes, -1, -2);
        drawn = null;
        if (now.active()) refresh();
    }

    private void refresh() {
        int layout = now.layout();
        boolean fresh = drawn == null, moved = fresh || drawn.layout() != layout;
        if (fresh || !drawn.sameEnemies(now)) buildEnemies();
        if (fresh || !drawn.sameHeroes(now)) buildHeroes();
        if (layout == State.OPENING || layout == State.COMMAND) {
            if (moved || !drawn.sameRows(now)) buildCommands();
        }
        boolean listed = layout == State.LIST || layout == State.RESERVE;
        if (listed && (moved || !drawn.sameList(now))) buildRows();
        boolean status = layout == State.STATUS;
        if (status && (moved || drawn.actor() != now.actor())) scroll.scrollTo(0, 0);
        if (status && (moved || !drawn.samePage(now))) buildPage();
        drawn = now;
        if (moved) {
            enemies.setVisibility(enemiesShown(layout) ? VISIBLE : GONE);
            page.setVisibility(status ? VISIBLE : GONE);
            boolean buttons = layout == State.OPENING || layout == State.COMMAND;
            commands.setVisibility(buttons ? VISIBLE : GONE);
            list.setVisibility(listed ? VISIBLE : GONE);
            scroll.scrollTo(0, 0);
        }
        if (listed) showRows();
        strip.setVisibility(layout == State.LIST && now.rowCount() > 0 ? VISIBLE : GONE);
        if (layout == State.LIST) showStrip();
        showBar(layout);
        showMessage(layout);
        showEnemies();
        showHeroes();
        if (layout == State.OPENING || layout == State.COMMAND)
            for (int i = 0; i < now.commands.length; i++) {
                View button = commands.findViewWithTag(i);
                boolean chosen = i == now.cursor();
                ((CompanionSkin.Cell) button.getBackground()).mark(chosen, false, false);
                TextView caption = button.findViewWithTag("name");
                set(caption, now.commands[i], chosen);
            }
    }

    private void showBar(int layout) {
        back.setVisibility(now.back() ? VISIBLE : INVISIBLE);
        int hero = layout != State.ROUND && layout != State.OPENING ? now.actorCard() : -1;
        Bitmap face = hero < 0 ? null : portrait(hero);
        String name = hero < 0 ? "" : now.heroes[hero];
        String values = hero < 0 ? "" : CompanionKit.meter(skin.hp, now.hero(hero, 1), now.hero(hero, 2)) + "\n" +
                CompanionKit.meter(skin.pp, now.hero(hero, 3), now.hero(hero, 4));
        if (layout == State.RESERVE) {
            // The Lost Age previews the waiting row in the outgoing hero's place: native names who leaves.
            int cursor = now.cursor();
            face = art == null ? null : art.portraits.get(now.actor());
            name = now.action;
            values = cursor >= 0 && cursor < now.rowCount() ? "→ " + now.rowName(cursor) : "";
        }
        draw(actorFace, face);
        set(actorName, name, true);
        // A Djinn comparison's class change takes the HP/PP line, which the actor's card below shows.
        String change = !comparing() || now.detailNames().length == 0 ? "" : now.detailNames().length == 1 ?
                now.detailNames()[0] : now.detailNames()[0] + " → " + now.detailNames()[1];
        // Status: the class, whose page shows the values.
        if (layout == State.STATUS) values = now.detailNames().length > 0 ? now.detailNames()[0] : "";
        set(actorLine, !change.isEmpty() ? change : values, false);
        actorFace.setVisibility(face == null ? GONE : VISIBLE);
    }

    private void showMessage(int layout) {
        boolean target = layout == State.ENEMY_TARGET || layout == State.ALLY_TARGET, round = layout == State.ROUND;
        boolean empty = layout == State.LIST && now.rowCount() == 0;
        if (target) {
            set(title, now.action, true);
            // A recovery nobody can take (Revive with everyone standing): only Back.
            boolean none = layout == State.ALLY_TARGET;
            for (int i = 0; none && i < now.heroes.length; i++) none = now.heroTarget(i) < 0;
            set(hint, none ? skin.none : now.aimed() ? skin.tapToConfirm : skin.chooseTarget, false);
        } else if (round) {
            set(title, skin.tapToContinue, now.message());
        } else if (empty) {
            set(title, skin.none, false);
        }
        title.setVisibility(target || round || empty ? VISIBLE : GONE);
        hint.setVisibility(target ? VISIBLE : GONE);
    }

    private void buildEnemies() {
        int count = now.enemies.length, living = 0, word = 0;
        for (String name : now.enemies) {
            if (name.isEmpty()) continue;
            living++;
            word = Math.max(word, skin.wordWidth(name));
        }
        int gaps = (count - living) * GAP * scale;
        boolean across = living <= 1 || (paneWidth - gaps) / living >= (word + 4) * scale;
        View[] cells = new View[count];
        for (int i = 0; i < count; i++) {
            if (now.enemies[i].isEmpty()) {
                cells[i] = new Space(getContext());
                cells[i].setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
                continue;
            }
            LinearLayout cell = column();
            cell.setGravity(Gravity.CENTER);
            cell.setMinimumHeight(Math.max(CompanionSkin.dp(getContext(), 48), 28 * scale));
            cell.setPadding(2 * scale, 2 * scale, 2 * scale, 2 * scale);
            cell.setBackground(skin.new Cell(8 * scale, false));
            TextView name = text(Gravity.CENTER);
            name.setTag("name");
            cell.addView(name, -1, -2);
            if (!now.hidesHp()) {
                TextView hp = text(Gravity.CENTER);
                hp.setTag("hp");
                cell.addView(hp, -1, -2);
            }
            Conditions icons = new Conditions(getContext(), scale, art);
            icons.setTag("conditions");
            cell.addView(icons, -1, -2);
            int row = i;
            touch(cell, null, opening -> {
                if (now.opening() == opening && row < now.enemies.length && now.enemy(row, 0) != 0)
                    CompanionView.requestBattle(opening, CompanionView.BATTLE_TAP, now.enemy(row, 0));
            });
            cells[i] = cell;
        }
        int columns = across ? Math.max(1, count) : (count + 1) / 2;
        fill(enemies, cells, columns, false);
        // A lone enemy is centred: the fallen ones' gaps would push it aside.
        for (int i = 0; living == 1 && i < count; i++)
            if (cells[i] instanceof Space) cells[i].getLayoutParams().width = 0;
        // The heading gives way when it would take a line of its own.
        int widest = 0;
        for (int i = 0; i < count && !now.hidesHp(); i++)
            widest = Math.max(widest, skin.wordWidth(skin.hp) + 6 + skin.wordWidth(now.enemy(i, 3) + "/" + now.enemy(i, 3)));
        int share = across ? Math.max(1, living) : columns;
        headHp = (paneWidth - (across ? gaps : 0)) / share >= (widest + 4) * scale;
    }

    private void showEnemies() {
        for (int i = 0; i < now.enemies.length; i++) {
            if (now.enemies[i].isEmpty()) continue;
            View cell = enemies.findViewWithTag(i);
            boolean target = now.enemy(i, 0) != 0;
            if (!target) cell.setPressed(false);
            cell.setEnabled(target);
            int marks = now.enemy(i, 1);
            boolean cursor = (marks & State.CURSOR) != 0;
            ((CompanionSkin.Cell) cell.getBackground()).mark(cursor, (marks & State.AIMED) != 0, (marks & State.AFFECTED) != 0);
            cell.setSelected(cursor); // for a screen reader
            set(cell.findViewWithTag("name"), now.enemies[i], cursor);
            TextView hp = cell.findViewWithTag("hp");
            if (hp != null) set(hp, (headHp ? skin.hp + " " : "") + now.enemy(i, 2) + "/" + now.enemy(i, 3), false);
            int[] conditions = now.enemyConditions(i);
            ((Conditions) cell.findViewWithTag("conditions")).show(conditions);
            // Down from its icon (16): a hidden HP reads 0.
            cell.setContentDescription(describe(now.enemies[i], hp == null ? "" : skin.hp + " " + now.enemy(i, 2) +
                    "/" + now.enemy(i, 3), Arrays.stream(conditions).anyMatch(icon -> icon == 16), conditions));
        }
    }

    private void buildHeroes() {
        int count = now.heroes.length, word = 0;
        for (String name : now.heroes) word = Math.max(word, skin.wordWidth(name));
        // Status: each card is a tab with the hero's name and portrait, four to a line.
        boolean tab = now.layout() == State.STATUS;
        if (tab) word = Math.max(word, Art.PORTRAIT);
        boolean across = count <= 1 || paneWidth / count >= (word + 4) * scale;
        heroesAcross = across;
        View[] cells = new View[count];
        for (int i = 0; i < count; i++) {
            LinearLayout card = column();
            card.setGravity(Gravity.CENTER_HORIZONTAL);
            card.setPadding(0, 2 * scale, 0, scale);
            card.setBackground(skin.new Cell(8 * scale, false));
            TextView name = text(Gravity.CENTER);
            name.setTag("name");
            card.addView(name, -1, -2);
            LinearLayout body = line();
            body.setGravity(Gravity.CENTER);
            body.setPadding(0, 0, scale, 0);
            ImageView face = picture();
            face.setTag("face");
            body.addView(face, centred(Art.PORTRAIT));
            boolean stacked = across && !heroesBeside;
            TextView stats = text(stacked ? Gravity.END : Gravity.START);
            stats.setTag("stats");
            // The Downed text, then the condition icons in the game's order.
            LinearLayout status = line();
            status.setGravity(stacked ? Gravity.CENTER : Gravity.START | Gravity.CENTER_VERTICAL);
            TextView downed = text(Gravity.CENTER);
            downed.setTag("status");
            status.addView(downed, -2, -2);
            Conditions icons = new Conditions(getContext(), scale, art);
            icons.setTag("conditions");
            status.addView(icons, -2, -2);
            card.addView(body, -1, -2);
            int row = i;
            touch(card, null, opening -> {
                // Status takes the row as a list does; the game moves its cursor without an A.
                if (now.opening() == opening && row < now.heroes.length && now.heroTarget(row) >= 0)
                    CompanionView.requestBattle(opening, now.layout() == State.STATUS ? CompanionView.BATTLE_ACCEPT :
                            CompanionView.BATTLE_TAP, now.heroTarget(row));
            });
            if (tab) {
                body.setPadding(0, 0, 0, 0);
            } else if (across && !heroesBeside) {
                stats.setMinWidth(28 * scale); // four digits
                body.addView(stats);
                card.addView(status, -1, -2);
            } else {
                LinearLayout values = column();
                values.setPadding(4 * scale, 0, 0, 0);
                values.setMinimumWidth(50 * scale); // the cards' columns line up
                values.addView(stats);
                values.addView(status);
                body.addView(values);
            }
            cells[i] = card;
        }
        fill(heroes, cells, across ? Math.max(1, count) : tab ? 4 : 2, false);
    }

    private void showHeroes() {
        String gap = heroesAcross && !heroesBeside ? "\n" : " ";
        int actor = now.actorCard();
        for (int i = 0; i < now.heroes.length; i++) {
            View card = heroes.findViewWithTag(i);
            boolean pick = now.layout() == State.ALLY_TARGET || now.layout() == State.STATUS;
            boolean target = pick && now.heroTarget(i) >= 0;
            boolean acting = !pick && now.layout() != State.ROUND && now.layout() != State.OPENING && i == actor;
            boolean down = now.hero(i, 1) == 0;
            // An ally pick marks the heroes as the enemy cells are; one it cannot take looks the same.
            int marks = pick ? now.heroMarks(i) : acting ? State.CURSOR : 0;
            boolean cursor = (marks & State.CURSOR) != 0;
            if (!target) card.setPressed(false);
            card.setEnabled(target);
            ((CompanionSkin.Cell) card.getBackground()).mark(cursor, (marks & State.AIMED) != 0, (marks & State.AFFECTED) != 0);
            card.setSelected(pick && cursor); // for a screen reader
            set(card.findViewWithTag("name"), now.heroes[i], cursor);
            ImageView face = card.findViewWithTag("face");
            Bitmap portrait = portrait(i);
            draw(face, portrait);
            face.setVisibility(portrait == null ? GONE : VISIBLE);
            face.setAlpha(down ? .5f : 1f);
            if (card.findViewWithTag("stats") == null) { // a Status tab
                card.setContentDescription(now.heroes[i]);
                continue;
            }
            set(card.findViewWithTag("stats"), skin.hp + gap + now.hero(i, 1) + "\n" + skin.pp + gap + now.hero(i, 3), false);
            int[] conditions = now.heroConditions(i);
            // The Downed text stands for the down icon (16), so the card keeps one line (Conditions.word).
            String word = Conditions.word(skin, art, now.hero(i, 1), conditions, false);
            TextView downed = card.findViewWithTag("status");
            downed.setVisibility(word.isEmpty() ? GONE : VISIBLE);
            set(downed, word, false);
            ((Conditions) card.findViewWithTag("conditions")).show(Conditions.shown(art, now.hero(i, 1), conditions, false));
            card.setContentDescription(describe(now.heroes[i], CompanionKit.meter(skin.hp, now.hero(i, 1), now.hero(i, 2)) +
                    ", " + CompanionKit.meter(skin.pp, now.hero(i, 3), now.hero(i, 4)), down, conditions));
        }
    }

    // List rows or the Switch reserve's cards. A finger down aims at a row and
    // lifting it on the same row takes it; sliding off or scrolling sends nothing more.
    private void buildRows() {
        scroll.cancelTap();
        list.removeAllViews();
        int count = now.rowCount();
        boolean reserve = now.layout() == State.RESERVE;
        rowTexts = new TextView[count][];
        rowInks = new int[count];
        Arrays.fill(rowInks, -1);
        for (int i = 0; i < count; i++) {
            LinearLayout row = CompanionKit.itemRow(skin, getContext(), scale, true);
            rowTexts[i] = reserve ? reserveCard(row, i) : listRow(row, i);
            int index = i;
            // A screen reader's click aims first too (tap's down).
            scroll.tap(row, () -> now.opening(), opening -> CompanionView.requestBattle(opening, CompanionView.BATTLE_AIM, index),
                    opening -> CompanionView.requestBattle(opening, CompanionView.BATTLE_ACCEPT, index), null);
            list.addView(row, -1, -2);
        }
        revealed = -1;
        scroll.scrollTo(0, 0);
    }

    private TextView[] listRow(LinearLayout row, int i) {
        int kind = now.listKind(), icon = now.rowIcon(i), flags = now.rowFlags(i);
        ImageView picture = picture();
        Bitmap face = null;
        if (kind == State.DJINN && icon >= 0) {
            face = orb(icon);
            picture.setPadding(4 * scale, 4 * scale, 4 * scale, 4 * scale);
        } else if (art != null && icon >= 0) {
            face = (kind == State.ITEM ? art.items : art.psynergy).get(icon);
        }
        draw(picture, face);
        if ((flags & State.BROKEN) != 0) picture.setForeground(new Broken(scale));
        row.addView(picture, centred(Art.SMALL_ICON));
        TextView name = CompanionKit.itemName(skin, getContext(), scale);
        name.setGravity(Gravity.START);
        name.setText(now.rowName(i));
        // The stroke on the icon is not read.
        if ((flags & State.BROKEN) != 0) name.setContentDescription(now.rowName(i) + ", " + skin.broken);
        row.addView(name, new LayoutParams(0, -2, 1));
        if (kind == State.SUMMON) {
            // The Djinn the summon needs, by element.
            TextView[] texts = {name, null, null, null, null};
            for (int e = 0; e < 4; e++) {
                int cost = now.rowExtra(i, e);
                if (cost <= 0) continue;
                texts[1 + e] = orb(row, e, cost);
            }
            return texts;
        }
        int value = now.rowValue(i);
        String shown = value < 0 ? "" : kind == State.PSYNERGY ? value + " " + skin.pp : String.valueOf(value);
        if ((flags & State.EQUIPPED) != 0) shown = shown.isEmpty() ? "[E]" : shown + " [E]";
        TextView end = text(Gravity.END);
        end.setText(shown);
        row.addView(end, -2, -2);
        return new TextView[] {name, end};
    }

    private TextView[] reserveCard(LinearLayout row, int i) {
        ImageView face = picture();
        draw(face, art == null ? null : art.portraits.get(now.rowId(i)));
        row.addView(face, centred(Art.PORTRAIT));
        LinearLayout about = column();
        about.setPadding(4 * scale, 0, 0, 0);
        TextView name = text(Gravity.START);
        name.setText(now.rowName(i));
        TextView values = text(Gravity.START);
        values.setText(CompanionKit.meter(skin.hp, now.rowExtra(i, 0), now.rowExtra(i, 1)) + "\n" +
                CompanionKit.meter(skin.pp, now.rowExtra(i, 2), now.rowExtra(i, 3)));
        about.addView(name);
        about.addView(values);
        row.addView(about, new LayoutParams(0, -2, 1));
        return new TextView[] {name, values};
    }

    // An element's orb and a number after it.
    // The element's orb from the font, in the game's colours when they are known.
    private Bitmap orb(int element) {
        return skin.glyph(1 + element, art == null ? null : art.orbColours);
    }

    private TextView orb(LinearLayout group, int element, int count) {
        ImageView picture = picture();
        draw(picture, orb(element));
        LayoutParams size = new LayoutParams(8 * scale, 8 * scale);
        size.gravity = Gravity.CENTER_VERTICAL;
        size.leftMargin = 2 * scale;
        group.addView(picture, size);
        TextView number = text(Gravity.START);
        number.setText(String.valueOf(count));
        number.setContentDescription(count + " " + skin.elements[element]); // the orb beside it is not read
        number.setPadding(scale, 0, 0, 0);
        group.addView(number, -2, -2);
        return number;
    }

    private void showRows() {
        int cursor = now.cursor();
        for (int i = 0; i < rowTexts.length; i++) {
            View row = list.getChildAt(i);
            boolean chosen = i == cursor;
            ((CompanionSkin.Cell) row.getBackground()).mark(chosen, false, false);
            row.setSelected(chosen); // for a screen reader
            int colour = now.rowColour(i);
            // A warning colour stays on the cursor row, whose cell is marked.
            int ink = colour == State.RED ? CompanionSkin.RED : colour == State.YELLOW ? CompanionSkin.YELLOW :
                    chosen ? CompanionSkin.GOLDEN : CompanionSkin.WHITE;
            if (ink == rowInks[i]) continue;
            rowInks[i] = ink;
            for (TextView text : rowTexts[i])
                if (text != null) skin.text(text, text.getText().toString(), ink);
        }
        // Follow a cursor the buttons moved. One a finger moved is already under it.
        if (cursor == revealed || cursor < 0 || cursor >= rowTexts.length) return;
        revealed = cursor;
        if (fingerDown) return;
        View row = list.getChildAt(cursor);
        row.post(() -> {
            if (row.isShown() && revealed == list.indexOfChild(row))
                row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true);
        });
    }

    // The game has compared the Djinn under the List's cursor.
    private boolean comparing() {
        int cursor = now.cursor();
        return now.layout() == State.LIST && now.listKind() == State.DJINN && cursor >= 0 && cursor < now.rowCount() &&
                now.detail().length >= 13 && now.detail()[0] == cursor;
    }

    private void showStrip() {
        int cursor = now.cursor(), kind = now.listKind();
        boolean has = cursor >= 0 && cursor < now.rowCount();
        set(described, has ? now.rowText(cursor) : "", false);
        int[] detail = now.detail();
        // Djinn: the stats before and after (the class is on the bar), once the game has compared the cursor row.
        boolean djinn = comparing();
        compare.setVisibility(djinn ? VISIBLE : GONE);
        String[] labels = {skin.hp, skin.pp, skin.attack, skin.defense, skin.agility, skin.luck};
        for (int i = 0; djinn && i < 6; i++) {
            int before = detail[1 + i], after = detail[7 + i];
            set(stats[i], labels[i] + " " + before + " → " + after, false);
            int mark = after > before ? 1 : after < before ? -1 : 0;
            if (mark == statMarks[i]) continue;
            statMarks[i] = mark;
            stats[i].setCompoundDrawablesRelative(null, null, mark == 0 ? null : new Rise(mark > 0), null);
        }
        // Summon: the actor's Djinn on standby per element.
        int[] counts = kind == State.SUMMON && detail.length >= 4 ? Arrays.copyOf(detail, 4) : new int[0];
        if (!Arrays.equals(counts, standbyShown)) {
            standbyShown = counts;
            standby.removeAllViews();
            boolean any = false;
            for (int e = 0; e < counts.length; e++) {
                if (counts[e] < 0) continue;
                if (!any) {
                    TextView label = text(Gravity.START);
                    set(label, skin.standby, false);
                    standby.addView(label, -2, -2);
                    any = true;
                }
                TextView number = orb(standby, e, counts[e]);
                skin.text(number, number.getText().toString(), false);
            }
            standby.setVisibility(any ? VISIBLE : GONE);
        }
    }

    // The Status page of the cursor hero (companion_battle_panel.h has the words), drawn by CompanionStatusPage.
    private void buildPage() {
        page.removeAllViews();
        int hero = now.actorCard();
        if (hero < 0) return;
        CompanionStatusPage.build(page, skin, scale, art, now.detail(), now.detailNames(), now.hero(hero, 1),
                now.hero(hero, 2), now.hero(hero, 3), now.hero(hero, 4), now.heroConditions(hero));
    }

    // What a screen reader says for a hero or enemy: the conditions shown as icons are named where the skin has a word.
    private String describe(String name, String values, boolean down, int[] conditions) {
        StringBuilder said = new StringBuilder(name);
        if (!values.isEmpty()) said.append(", ").append(values);
        if (down) said.append(", ").append(skin.downed);
        for (int icon : conditions)
            if (icon == 1 || icon == 2) {
                said.append(", ").append(skin.poisoned);
                break;
            }
        return said.toString();
    }

    // The condition icons in order, as many to a line as fit; one line is kept when there are none.
    // The Party panel draws its cards' icons with it too, in one row (never wrapped) on a name line.
    static final class Conditions extends View {
        private final Paint paint = new Paint();
        private final Rect to = new Rect();
        private final int scale;
        private final Art art;
        private final boolean oneRow;
        private int[] icons = new int[0];

        Conditions(Context context, int scale, Art art) {
            this(context, scale, art, false);
        }

        // The one rule for a hero's condition word and icons, from its HP and icon ids. Languages without the
        // status icons keep the Poisoned word. `downIcon` (Party): the down icon (16) stands for Downed where the
        // cartridge has it, the word where not, and only the icons the cartridge has are drawn. Else (battle) the
        // Downed word always stands for icon 16, which is dropped; the other icons keep their places.
        static String word(CompanionSkin skin, Art art, int hp, int[] icons, boolean downIcon) {
            if (hp == 0) return downWord(art, hp, downIcon) ? skin.downed : "";
            for (int icon : icons) if ((icon == 1 || icon == 2) && missing(art, icon)) return skin.poisoned;
            return "";
        }

        static boolean downWord(Art art, int hp, boolean downIcon) { return hp == 0 && (!downIcon || missing(art, 16)); }

        static int[] shown(Art art, int hp, int[] icons, boolean downIcon) {
            return Arrays.stream(icons).filter(icon -> downIcon ? !missing(art, icon) : hp != 0 || icon != 16).toArray();
        }

        private static boolean missing(Art art, int icon) { return art == null || art.conditions.get(icon) == null; }

        Conditions(Context context, int scale, Art art, boolean oneRow) {
            super(context);
            this.scale = scale;
            this.art = art;
            this.oneRow = oneRow;
            paint.setFilterBitmap(false);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        void show(int[] next) {
            if (Arrays.equals(icons, next)) return;
            icons = next;
            requestLayout();
            invalidate();
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int side = Art.SMALL_ICON * scale, wanted = Math.max(1, icons.length) * side;
            int mode = MeasureSpec.getMode(widthSpec), size = MeasureSpec.getSize(widthSpec);
            if (oneRow) mode = MeasureSpec.UNSPECIFIED; // the whole row, whatever the line leaves it
            int width = mode == MeasureSpec.EXACTLY ? size : mode == MeasureSpec.AT_MOST ? Math.min(size, wanted) : wanted;
            int across = Math.max(1, width / side), lines = Math.max(1, (icons.length + across - 1) / across);
            setMeasuredDimension(width, lines * side);
        }

        @Override protected void onDraw(Canvas canvas) {
            if (art == null) return;
            int side = Art.SMALL_ICON * scale, across = Math.max(1, oneRow ? icons.length : getWidth() / side);
            for (int i = 0; i < icons.length; i++) {
                Bitmap icon = art.conditions.get(icons[i]);
                if (icon == null) continue;
                int line = i / across, inLine = Math.min(across, icons.length - line * across);
                int left = (getWidth() - inLine * side) / 2 + (i % across) * side, top = line * side;
                to.set(left, top, left + side, top + side);
                canvas.drawBitmap(icon, null, to, paint);
            }
        }
    }

    // A stat that the Djinn raises or lowers: a small triangle after the value.
    private final class Rise extends Drawable {
        private final boolean up;
        private final Paint ink = new Paint();
        private final Path shape = new Path();

        Rise(boolean up) {
            this.up = up;
            ink.setColor(skin.palette[1]);
            setBounds(0, 0, 6 * scale, 8 * scale);
        }

        @Override public void draw(Canvas c) {
            Rect b = getBounds();
            float top = b.top + 2 * scale, bottom = b.bottom - scale;
            shape.reset();
            shape.moveTo(b.left, up ? bottom : top);
            shape.lineTo(b.right, up ? bottom : top);
            shape.lineTo(b.exactCenterX(), up ? top : bottom);
            shape.close();
            c.drawPath(shape, ink);
        }
        @Override public int getIntrinsicWidth() { return 6 * scale; }
        @Override public int getIntrinsicHeight() { return 8 * scale; }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter filter) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    // A broken item: a red stroke across its icon.
    static final class Broken extends Drawable {
        private final Paint ink = new Paint();
        private final int scale;

        Broken(int scale) {
            this.scale = scale;
            ink.setColor(CompanionSkin.colors(new short[] {0x001F})[0]);
            ink.setStrokeWidth(2 * scale);
        }

        @Override public void draw(Canvas c) {
            Rect b = getBounds();
            c.drawLine(b.right - 2 * scale, b.top + 2 * scale, b.left + 2 * scale, b.bottom - 2 * scale, ink);
        }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter filter) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    private void buildCommands() {
        int count = now.commands.length, word = Art.ICON;
        for (String name : now.commands) word = Math.max(word, skin.wordWidth(name));
        boolean menu = now.layout() == State.OPENING;
        int columns = menu ? Math.max(1, count) : Math.min(3, Math.max(1, count));
        int beside = menu ? 0 : Art.ICON + 2;
        while (columns > 1 && paneWidth / columns < (beside + word + 8) * scale) --columns;
        View[] cells = new View[count];
        for (int i = 0; i < count; i++) {
            LinearLayout button = menu ? column() : line();
            button.setGravity(Gravity.CENTER);
            button.setMinimumHeight(CompanionSkin.dp(getContext(), 48));
            button.setPadding(4 * scale, scale, 4 * scale, scale);
            button.setBackground(skin.new Cell(8 * scale, true));
            Bitmap icon = art == null ? null : art.icons.get(now.icons[i]);
            if (icon != null) {
                ImageView view = picture();
                draw(view, icon);
                button.addView(view, centred(Art.ICON));
            }
            TextView caption = text(menu ? Gravity.CENTER : Gravity.START);
            caption.setTag("name");
            if (!menu) caption.setPadding(2 * scale, 0, 0, 0);
            button.addView(caption, menu ? -1 : -2, -2);
            int row = i;
            touch(button, opening -> CompanionView.requestBattle(opening, CompanionView.BATTLE_AIM, row),
                    opening -> CompanionView.requestBattle(opening, CompanionView.BATTLE_ACCEPT, row));
            cells[i] = button;
        }
        fill(commands, cells, columns, true);
    }

    // Rows of equal cells in order (CompanionKit). A Space is the gap of a fallen enemy.
    private void fill(LinearLayout group, View[] cells, int columns, boolean stretch) {
        for (int i = 0; i < cells.length; i++) cells[i].setTag(i);
        CompanionKit.fill(group, cells, columns, stretch, GAP * scale);
    }

    private LinearLayout line() { return CompanionKit.line(getContext()); }

    private LinearLayout column() { return CompanionKit.column(getContext()); }

    private TextView text(int gravity) {
        TextView view = CompanionKit.text(skin, getContext(), scale, false, 0);
        view.setGravity(gravity);
        return view;
    }

    private void set(TextView view, String value, boolean gold) { CompanionKit.set(skin, view, value, gold); }

    private Bitmap portrait(int hero) {
        return art == null ? null : art.portraits.get(now.hero(hero, 0));
    }

    private ImageView picture() { return CompanionKit.picture(getContext()); }

    private LayoutParams centred(int side) { return CompanionKit.centred(side, scale); }

    private void draw(ImageView view, Bitmap picture) { CompanionKit.draw(view, picture); }

    // Nothing more is sent once the finger leaves the view or a second one lands.
    private void touch(View view, IntConsumer down, IntConsumer up) {
        CompanionTouch.press(view, () -> now.opening(), down, up, null);
    }

    // A row under a finger is not scrolled to.
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) fingerDown = true;
        else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) fingerDown = false;
        return super.dispatchTouchEvent(e);
    }

    // A touch anywhere but on the corner button answers the message.
    @Override public boolean onInterceptTouchEvent(MotionEvent e) {
        if (e.getActionMasked() != MotionEvent.ACTION_DOWN || now.layout() != State.ROUND || corner == null) return false;
        return e.getX() < bar.getLeft() + corner.getLeft() || e.getY() >= bar.getBottom();
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            seen = now.layout() == State.ROUND && now.message() ? now.opening() : 0;
            alive = seen != 0;
            downX = e.getX();
            downY = e.getY();
        } else if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) {
            // A drag is not a tap: it never answers the message.
            int slop = ViewConfiguration.get(getContext()).getScaledTouchSlop();
            if (!CompanionTouch.stays(e, (x, y) -> Math.abs(x - downX) <= slop && Math.abs(y - downY) <= slop &&
                    CompanionTouch.inside(this, x, y)))
                alive = false;
            if (action == MotionEvent.ACTION_UP) {
                if (alive) CompanionView.requestBattle(seen, CompanionView.BATTLE_CONTINUE, 0);
                alive = false;
            }
        } else {
            alive = false;
        }
        return true;
    }
}
