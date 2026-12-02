package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.drawable.BitmapDrawable;
import android.util.SparseArray;
import android.util.TypedValue;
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
        static final int CLOSED_LAYOUT = 0, ROUND = 1, OPENING = 2, COMMAND = 3, LIST = 4, ENEMY_TARGET = 5, PARTY = 6;
        static final int CURSOR = 1, AFFECTED = 2, AIMED = 4;
        static final int ENEMY_WORDS = 4, HERO_WORDS = 6;
        static final State CLOSED = new State(new int[] {0, 0, 0, 0, -1, -1, 0}, "", new String[0], new int[0],
                new String[0], new int[0], new String[0], new int[0]);
        private final int[] state, icons, enemyValues, heroValues;
        private final String action;
        private final String[] commands, enemies, heroes;

        State(int[] state, String action, String[] commands, int[] icons, String[] enemies, int[] enemyValues,
              String[] heroes, int[] heroValues) {
            this.state = state;
            this.action = action;
            this.commands = commands;
            this.icons = icons;
            this.enemies = enemies;
            this.enemyValues = enemyValues;
            this.heroes = heroes;
            this.heroValues = heroValues;
        }

        boolean active() { return layout() != CLOSED_LAYOUT; }
        boolean picker() { return opening() != 0 && !message(); }
        int layout() { return state[0]; }
        int opening() { return state[1]; }
        boolean message() { return state[2] != 0; }
        boolean back() { return state[3] != 0; }
        int actor() { return state[4]; }
        int cursor() { return state[5]; }
        boolean aimed() { return state[6] != 0; }
        int enemy(int i, int word) { return enemyValues[i * ENEMY_WORDS + word]; }
        boolean hidesHp() { return enemyValues.length == 0 || enemy(0, 3) < 0; }
        int hero(int i, int word) { return heroValues[i * HERO_WORDS + word]; }
        boolean sameRows(State other) {
            return (layout() == OPENING) == (other.layout() == OPENING) &&
                    Arrays.equals(commands, other.commands) && Arrays.equals(icons, other.icons);
        }
        boolean sameEnemies(State other) {
            return hidesHp() == other.hidesHp() && Arrays.equals(enemies, other.enemies);
        }
        boolean sameHeroes(State other) {
            if (!Arrays.equals(heroes, other.heroes)) return false;
            for (int i = 0; i < heroes.length; i++)
                if (hero(i, 0) != other.hero(i, 0)) return false;
            return true;
        }
    }

    // Pictures from the player's cartridge, one for each ID.
    static final class Art {
        static final int PORTRAIT = 32, ICON = 24;
        final SparseArray<Bitmap> portraits, icons;

        Art(int[] heroes, short[] portraits, int[] commands, short[] icons) {
            this.portraits = cut(heroes, portraits, PORTRAIT);
            this.icons = cut(commands, icons, ICON);
        }

        private static SparseArray<Bitmap> cut(int[] ids, short[] raw, int side) {
            int[] colors = CompanionSkin.colors(raw);
            for (int i = 0; i < raw.length; i++)
                if (raw[i] >= 0) colors[i] = 0; // bit 15 marks an opaque pixel
            SparseArray<Bitmap> result = new SparseArray<>();
            for (int i = 0; i < ids.length; i++)
                result.put(ids[i], Bitmap.createBitmap(colors, i * side * side, side, side, side, Bitmap.Config.ARGB_8888));
            return result;
        }
    }

    // The smallest pane the layouts are drawn for, in the game's pixels.
    private static final int GRID_WIDTH = 248, GRID_HEIGHT = 200, GAP = 10, BAR = 36;
    private final CompanionSkin skin;
    private final Runnable showTabs;
    private Art art;
    private State now = State.CLOSED, drawn;
    private int scale, paneWidth;
    private boolean partyPage, heroesAcross, headHp;
    private LinearLayout bar, enemies, middle, commands, heroes;
    private View corner;
    private TextView back, actorName, actorLine, title, hint;
    private ImageView actorFace;
    private CompanionScrollView scroll;
    private CompanionBattleChoices choices;
    private int listKind, listCursor = -1, listOpening;
    private String[] listNames = {};
    // The gesture in progress. Its requests carry the opening seen at its start.
    private int seen;
    private boolean alive;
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

    boolean usesParty() { return partyPage; }

    void art(Art pictures) {
        art = pictures;
        if (scale != 0) build();
    }

    void show(State state) {
        now = state;
        if (state.active()) partyPage = state.layout() == State.PARTY;
        if (scale != 0 && state.active()) refresh();
    }

    // Other pickers and a closed list leave the last list alone until the layout changes.
    void list(int kind, int cursor, int opening, String[] names) {
        if (kind < 1 || kind > 4) return; // Psynergy to Summon in companion_battle_list::Kind
        listKind = kind;
        listCursor = cursor;
        listOpening = opening;
        listNames = names;
        if (drawn != null && drawn.layout() == State.LIST) showList();
    }

    private void showList() {
        choices.show(listKind, listCursor, listOpening, listNames);
        choices.heading("");
        if (listCursor >= 0) choices.reveal(listCursor);
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        int fit = Math.max(1, Math.min(width / GRID_WIDTH, MeasureSpec.getSize(heightSpec) / GRID_HEIGHT));
        if (fit != scale || width != paneWidth) {
            scale = fit;
            paneWidth = width;
            build();
        }
        super.onMeasure(widthSpec, heightSpec);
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
        choices = new CompanionBattleChoices(scroll, skin);
        choices.setPadding(4 * scale, 0, 4 * scale, 0);
        middle.addView(choices, -1, -2);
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
        drawn = now;
        if (moved) {
            partyPage = layout == State.PARTY;
            int rows = partyPage ? GONE : VISIBLE;
            enemies.setVisibility(rows);
            scroll.setVisibility(rows);
            heroes.setVisibility(rows);
            boolean buttons = layout == State.OPENING || layout == State.COMMAND;
            commands.setVisibility(buttons ? VISIBLE : GONE);
            scroll.scrollTo(0, 0);
        }
        if (layout == State.LIST) {
            if (moved) showList();
        } else {
            choices.setVisibility(GONE);
        }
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
        int hero = -1;
        if (layout != State.ROUND && layout != State.OPENING)
            for (int i = 0; i < now.heroes.length; i++)
                if (now.hero(i, 0) == now.actor()) hero = i;
        Bitmap face = hero < 0 ? null : portrait(hero);
        draw(actorFace, face);
        String values = hero < 0 ? "" : skin.hp + " " + now.hero(hero, 1) + "/" + now.hero(hero, 2) + "\n" +
                skin.pp + " " + now.hero(hero, 3) + "/" + now.hero(hero, 4);
        set(actorName, hero < 0 ? "" : now.heroes[hero], true);
        set(actorLine, layout == State.PARTY && !now.action.isEmpty() ? now.action : values, false);
        actorFace.setVisibility(face == null ? GONE : VISIBLE);
    }

    private void showMessage(int layout) {
        boolean target = layout == State.ENEMY_TARGET, round = layout == State.ROUND;
        boolean empty = layout == State.LIST && listNames.length == 0;
        if (target) {
            set(title, now.action, true);
            set(hint, now.aimed() ? skin.tapToConfirm : skin.chooseTarget, false);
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
            int row = i;
            touch(cell, null, opening -> {
                if (now.opening() == opening && row < now.enemies.length && now.enemy(row, 0) != 0)
                    CompanionView.requestBattle(opening, CompanionView.BATTLE_TAP, now.enemy(row, 0));
            });
            cells[i] = cell;
        }
        int columns = across ? Math.max(1, count) : (count + 1) / 2;
        fill(enemies, cells, columns, false);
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
            set(cell.findViewWithTag("name"), now.enemies[i], cursor);
            TextView hp = cell.findViewWithTag("hp");
            if (hp != null) set(hp, (headHp ? skin.hp + " " : "") + now.enemy(i, 2) + "/" + now.enemy(i, 3), false);
        }
    }

    private void buildHeroes() {
        int count = now.heroes.length, word = 0;
        for (String name : now.heroes) word = Math.max(word, skin.wordWidth(name));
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
            TextView stats = text(across ? Gravity.END : Gravity.START);
            stats.setTag("stats");
            TextView status = text(across ? Gravity.CENTER : Gravity.START);
            status.setTag("status");
            card.addView(body, -1, -2);
            if (across) {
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
        fill(heroes, cells, across ? Math.max(1, count) : 2, false);
    }

    private void showHeroes() {
        String gap = heroesAcross ? "\n" : " ";
        for (int i = 0; i < now.heroes.length; i++) {
            View card = heroes.findViewWithTag(i);
            boolean acting = now.layout() != State.ROUND && now.layout() != State.OPENING && now.hero(i, 0) == now.actor();
            boolean down = now.hero(i, 1) == 0;
            ((CompanionSkin.Cell) card.getBackground()).mark(acting, false, false);
            set(card.findViewWithTag("name"), now.heroes[i], acting);
            ImageView face = card.findViewWithTag("face");
            Bitmap portrait = portrait(i);
            draw(face, portrait);
            face.setVisibility(portrait == null ? GONE : VISIBLE);
            face.setAlpha(down ? .5f : 1f);
            set(card.findViewWithTag("stats"), skin.hp + gap + now.hero(i, 1) + "\n" + skin.pp + gap + now.hero(i, 3), false);
            // Keep the line, so a status does not move the panel.
            set(card.findViewWithTag("status"), down ? skin.downed : now.hero(i, 5) != 0 ? skin.poisoned : " ", false);
        }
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

    // Rows of equal cells in order. A Space is the gap of a fallen enemy.
    private void fill(LinearLayout group, View[] cells, int columns, boolean stretch) {
        group.removeAllViews();
        LinearLayout row = null;
        for (int i = 0; i < cells.length; i++) {
            if (i % columns == 0) {
                row = line();
                group.addView(row, stretch ? new LayoutParams(-1, 0, 1) : new LayoutParams(-1, -2));
            }
            boolean gap = cells[i] instanceof Space;
            cells[i].setTag(i);
            row.addView(cells[i], gap ? new LayoutParams(GAP * scale, -1) : new LayoutParams(0, -1, 1));
        }
        // Keep a short last row's cells the size of the others.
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

    private TextView text(int gravity) {
        TextView view = skin.label(getContext(), 8, false);
        view.setTextSize(TypedValue.COMPLEX_UNIT_PX, 8 * scale);
        view.setGravity(gravity);
        return view;
    }

    private void set(TextView view, String value, boolean gold) {
        if (view.isActivated() == gold && value.contentEquals(view.getText())) return;
        view.setActivated(gold);
        skin.text(view, value, gold);
    }

    private Bitmap portrait(int hero) {
        return art == null ? null : art.portraits.get(now.hero(hero, 0));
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
        BitmapDrawable shown = (BitmapDrawable) view.getDrawable();
        if ((shown == null ? null : shown.getBitmap()) == picture) return;
        BitmapDrawable next = picture == null ? null : new BitmapDrawable(getResources(), picture);
        if (next != null) next.setFilterBitmap(false);
        view.setImageDrawable(next);
    }

    private interface Area { boolean holds(float x, float y); }

    private static boolean inside(View view, float x, float y) {
        return x >= 0 && y >= 0 && x < view.getWidth() && y < view.getHeight();
    }

    // Android batches samples into one event: each of them, history first, stays in the area.
    private static boolean stays(MotionEvent e, Area area) {
        for (int i = 0; i < e.getHistorySize(); i++)
            if (!area.holds(e.getHistoricalX(i), e.getHistoricalY(i))) return false;
        return area.holds(e.getX(), e.getY());
    }

    // Nothing more is sent once the finger leaves the view or a second one lands.
    private void touch(View view, IntConsumer down, IntConsumer up) {
        view.setFocusable(false);
        view.setOnClickListener(v -> { // a screen reader's click
            if (now.opening() != 0) up.accept(now.opening());
        });
        view.setOnTouchListener((v, e) -> {
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                seen = now.opening();
                alive = seen != 0;
                v.setPressed(alive);
                if (alive && down != null) down.accept(seen);
            } else if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) {
                if (!stays(e, (x, y) -> inside(v, x, y))) alive = false;
                if (action == MotionEvent.ACTION_UP) {
                    if (alive) up.accept(seen);
                    alive = false;
                }
            } else {
                alive = false;
            }
            if (!alive) v.setPressed(false);
            return true;
        });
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
            if (!stays(e, (x, y) -> Math.abs(x - downX) <= slop && Math.abs(y - downY) <= slop && inside(this, x, y)))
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
