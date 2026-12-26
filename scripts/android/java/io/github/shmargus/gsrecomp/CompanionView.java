package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.function.IntConsumer;

// The second screen: the party, Djinn, items and savestates of the game on
// the main screen, a Psynergy bar and quick buttons. Everything is drawn
// here; the data is the engine's JSON snapshot (companion_bridge.cpp,
// shared_game/companion_screen.h), polled ten times a second and drawn again
// only when it changed.
final class CompanionView extends View {
    interface Host {
        byte[] poll();                      // null until the engine is up
        void action(String kind, int arg);  // cast, heal, use, save, load, slot, ff, menu
        byte[] picture(String key);         // "GSRP" w h ARGB, or null
        String text(String english);        // in the menu's language
    }

    static final int BACKGROUND = 0xFF0A1620;
    private static final int PANEL = 0xFF13263A;
    private static final int PANEL_LIGHT = 0xFF1C3550;
    private static final int INSET = 0xFF0D1B29;
    private static final int GOLD = 0xFFEDC24D;
    private static final int INK = 0xFFFFF4D6;
    private static final int DIM = 0xFF8EA3B8;
    private static final int HP = 0xFF4CC36B;
    private static final int HP_LOW = 0xFFE0563F;
    private static final int PP = 0xFF4F8FE0;
    private static final int[] ELEMENT = {0xFFD9A93F, 0xFF4FA3E0, 0xFFE0563F, 0xFFA86FD8};
    private static final String[] ELEMENT_NAME = {"Venus", "Mercury", "Mars", "Jupiter"};
    private static final String[] TABS = {"Party", "Djinn", "Items", "Savestates"};
    private static final int TAB_PARTY = 0, TAB_DJINN = 1, TAB_ITEMS = 2;
    private static final int SLOTS = 9;
    private static final long POLL_MS = 100;
    private static final int WHOLE_PARTY = 9;  // field_use.h kAllTargets

    // ---- the snapshot ----
    private static final class Item { String name; int id, count, slot; boolean equipped, usable, all; }
    private static final class Hero {
        int id, level, hp, maxHp, pp, maxPp;
        String name, className;
        final int[] set = new int[4], held = new int[4];
        final List<Item> items = new ArrayList<>();
    }
    private static final class Djinni { int element, by; String name; boolean set; }
    private static final class Spell { int id, pp; String name; boolean ok, heal, all; }
    private static final class Snapshot {
        boolean fast, menu, hasGame, field;
        int slot, coins, reportNumber;
        boolean reportOk;
        String report;
        final long[] slots = new long[SLOTS];
        final List<Hero> party = new ArrayList<>();
        final List<Djinni> djinn = new ArrayList<>();
        final List<Spell> spells = new ArrayList<>();
    }

    private static Snapshot parse(JSONObject o) throws JSONException {
        Snapshot s = new Snapshot();
        s.fast = o.getBoolean("ff");
        s.menu = o.getBoolean("menu");
        s.slot = o.getInt("slot");
        JSONArray slots = o.getJSONArray("slots");
        for (int i = 0; i < SLOTS; ++i) s.slots[i] = slots.optLong(i);
        JSONObject report = o.getJSONObject("report");
        s.reportNumber = report.getInt("n");
        s.reportOk = report.getBoolean("ok");
        s.report = report.getString("t");
        JSONObject g = o.optJSONObject("game");
        if (g == null) return s;
        s.hasGame = true;
        s.coins = g.getInt("coins");
        s.field = g.getBoolean("field");
        JSONArray djinn = g.getJSONArray("djinn");
        for (int i = 0; i < djinn.length(); ++i) {
            JSONObject d = djinn.getJSONObject(i);
            Djinni x = new Djinni();
            x.element = d.getInt("e");
            x.name = d.getString("n");
            x.by = d.getInt("by");
            x.set = d.getBoolean("set");
            s.djinn.add(x);
        }
        JSONArray party = g.getJSONArray("party");
        for (int i = 0; i < party.length(); ++i) {
            JSONObject h = party.getJSONObject(i);
            Hero hero = new Hero();
            hero.id = h.getInt("id");
            hero.name = h.getString("n");
            hero.className = h.getString("cls");
            hero.level = h.getInt("lv");
            hero.hp = h.getInt("hp");
            hero.maxHp = h.getInt("mhp");
            hero.pp = h.getInt("pp");
            hero.maxPp = h.getInt("mpp");
            for (Djinni d : s.djinn) {
                if (d.by != hero.id) continue;
                ++hero.held[d.element];
                if (d.set) ++hero.set[d.element];
            }
            JSONArray items = h.getJSONArray("items");
            for (int k = 0; k < items.length(); ++k) {
                JSONObject it = items.getJSONObject(k);
                Item item = new Item();
                item.name = it.getString("n");
                item.id = it.getInt("id");
                item.count = it.getInt("c");
                item.slot = it.getInt("s");
                item.equipped = it.getBoolean("eq");
                item.usable = it.getBoolean("use");
                item.all = it.getBoolean("all");
                hero.items.add(item);
            }
            s.party.add(hero);
        }
        JSONArray spells = g.getJSONArray("psy");
        for (int i = 0; i < spells.length(); ++i) {
            JSONObject p = spells.getJSONObject(i);
            Spell x = new Spell();
            x.id = p.getInt("id");
            x.name = p.getString("n");
            x.pp = p.getInt("pp");
            x.ok = p.getBoolean("ok");
            x.heal = p.getBoolean("heal");
            x.all = p.getBoolean("all");
            s.spells.add(x);
        }
        return s;
    }

    private final Host host;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final TextPaint text = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pixels = new Paint();  // unsmoothed game pictures
    private final RectF box = new RectF();
    private final int slop;
    private Canvas canvas;
    private float u;  // one unit: 1/1080 of the shorter side

    private Snapshot snap;
    private byte[] lastBytes;
    private int tab = TAB_PARTY;
    private int itemHero = -1;
    // The Psynergy bar scrolls sideways, the Djinn list up and down.
    private float spellScroll, spellScrollMax, djinnScroll, djinnScrollMax;
    private final RectF spellArea = new RectF(), contentArea = new RectF();
    // A line of news for a moment: how a tap went.
    private String news = "";
    private boolean newsOk;
    private long newsUntil;

    // What covers the screen until it is answered: "Cure: Who?" over the
    // party (pick), or a question about a savestate (question).
    private String title;
    private IntConsumer pick;
    private String question, confirm;
    private Runnable confirmed;

    // Touch targets, rebuilt each draw.
    private static final class Hit {
        final RectF area;
        final Runnable act;
        Hit(RectF area, Runnable act) { this.area = area; this.act = act; }
    }
    private final List<Hit> hits = new ArrayList<>();
    private float downX, downY, lastX, lastY;
    private boolean dragging;
    private RectF dragArea;

    private final Runnable poller = new Runnable() {
        @Override public void run() {
            poll();
            handler.postDelayed(this, POLL_MS);
        }
    };

    CompanionView(Context context, Host host) {
        super(context);
        this.host = host;
        slop = ViewConfiguration.get(context).getScaledTouchSlop();
        stroke.setStyle(Paint.Style.STROKE);
        pixels.setFilterBitmap(false);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        handler.post(poller);
    }

    @Override protected void onDetachedFromWindow() {
        handler.removeCallbacks(poller);
        super.onDetachedFromWindow();
    }

    private void poll() {
        if (!news.isEmpty() && SystemClock.uptimeMillis() > newsUntil) {
            news = "";
            invalidate();
        }
        byte[] bytes = host.poll();
        if (bytes == null || Arrays.equals(bytes, lastBytes)) return;
        lastBytes = bytes;
        Snapshot before = snap;
        try {
            snap = parse(new JSONObject(new String(bytes, StandardCharsets.UTF_8)));
        } catch (JSONException e) {
            return;
        }
        if (before != null && snap.reportNumber != before.reportNumber) say(snap.report, snap.reportOk);
        if (!snap.hasGame && pick != null) closeOverlay();
        invalidate();
    }

    private void say(String message, boolean ok) {
        news = message;
        newsOk = ok;
        newsUntil = SystemClock.uptimeMillis() + 2000;
        invalidate();
    }

    // ---- text ----
    private final Map<String, String> translations = new HashMap<>();
    private String tr(String english) {
        String s = translations.get(english);
        if (s == null) translations.put(english, s = host.text(english));
        return s;
    }

    // The Chinese ROMs draw their own letters: private-use codes, each a
    // 12x12 picture kept by the engine.
    private static boolean romLetter(char c) { return c >= 0xE000 && c <= 0xF8FF; }

    // Calls back per stretch of ordinary text and per ROM letter. Returns the
    // width.
    private float eachRun(String s, boolean draw, float x, float y) {
        float start = x, size = text.getTextSize();
        for (int i = 0; i < s.length(); ) {
            if (romLetter(s.charAt(i))) {
                if (draw) drawRomLetter(s.charAt(i), x, y, size);
                x += size;
                ++i;
                continue;
            }
            int end = i + 1;
            while (end < s.length() && !romLetter(s.charAt(end))) ++end;
            if (draw) canvas.drawText(s, i, end, x, y, text);
            x += text.measureText(s, i, end);
            i = end;
        }
        return x - start;
    }

    private void drawRomLetter(char c, float x, float y, float size) {
        Picture p = picture("letter:" + (int) c);
        if (p == null) {
            canvas.drawText("?", x, y, text);
            return;
        }
        box.set(x, y - size * 0.86f, x + size, y + size * 0.14f);
        pixels.setColorFilter(new PorterDuffColorFilter(text.getColor(), PorterDuff.Mode.SRC_IN));
        canvas.drawBitmap(p.bitmap, null, box, pixels);
        pixels.setColorFilter(null);
    }

    // One line; `align` 0 starts at x, 0.5 centres on it, 1 ends there. Wider
    // than `max` (0 = no limit): smaller letters first, then cut off.
    // Returns its width.
    private float label(String s, float x, float y, float size, int color, boolean bold, float align, float max) {
        text.setTextSize(size);
        text.setColor(color);
        text.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        float width = eachRun(s, false, 0, 0);
        if (max > 0 && width > max) {
            text.setTextSize(size * Math.max(0.7f, max / width));
            width = eachRun(s, false, 0, 0);
            for (int n = s.length() - 1; width > max && n > 0; --n) {
                s = s.substring(0, n) + "…";
                width = eachRun(s, false, 0, 0);
            }
        }
        eachRun(s, true, x - width * align, y);
        return width;
    }

    // ---- pictures ----
    private static final class Picture {
        Bitmap bitmap;
        Rect figure;  // the part that is not clear
    }
    private final Map<String, Picture> pictures = new HashMap<>();

    // The engine has a picture before the snapshot that names it, so one that
    // is missing stays missing (null).
    private Picture picture(String key) {
        if (!pictures.containsKey(key)) pictures.put(key, unpack(host.picture(key)));
        return pictures.get(key);
    }

    private static Picture unpack(byte[] d) {
        if (d == null || d.length < 8) return null;
        int w = (d[4] & 0xFF) | (d[5] & 0xFF) << 8, h = (d[6] & 0xFF) | (d[7] & 0xFF) << 8;
        if (w == 0 || h == 0 || d.length != 8 + w * h * 4) return null;
        int[] argb = new int[w * h];
        Rect figure = new Rect();
        for (int i = 0, p = 8; i < argb.length; ++i, p += 4) {
            argb[i] = (d[p] & 0xFF) | (d[p + 1] & 0xFF) << 8 | (d[p + 2] & 0xFF) << 16 | d[p + 3] << 24;
            if (argb[i] != 0) figure.union(i % w, i / w, i % w + 1, i / w + 1);
        }
        Picture p = new Picture();
        p.bitmap = Bitmap.createBitmap(argb, w, h, Bitmap.Config.ARGB_8888);
        p.figure = figure;
        return p;
    }

    // The hero's picture fitted into the area, feet on the bottom edge.
    private void drawHero(Hero h, float l, float t, float r, float b) {
        Picture p = picture("hero:" + h.id);
        if (p == null || p.figure.isEmpty()) {
            label(h.name.isEmpty() ? "?" : h.name.substring(0, 1), (l + r) / 2, (t + b) / 2 + 20 * u, 56 * u, DIM,
                    true, 0.5f, 0);
            return;
        }
        // Whole and half steps keep the pixels even.
        float scale = Math.min((r - l) / p.figure.width(), (b - t) / p.figure.height());
        scale = Math.max(1f, (float) Math.floor(scale * 2f) / 2f);
        float w = p.figure.width() * scale;
        box.set((l + r - w) / 2, b - p.figure.height() * scale, (l + r + w) / 2, b);
        pixels.setAlpha(h.hp == 0 ? 110 : 255);
        canvas.drawBitmap(p.bitmap, p.figure, box, pixels);
        pixels.setAlpha(255);
    }

    // ---- drawing helpers ----
    private void panel(float l, float t, float r, float b, int color, float radius) {
        box.set(l, t, r, b);
        fill.setColor(color);
        canvas.drawRoundRect(box, radius, radius, fill);
    }

    private void outline(float l, float t, float r, float b, int color, float radius, float width) {
        box.set(l, t, r, b);
        stroke.setColor(color);
        stroke.setStrokeWidth(width);
        canvas.drawRoundRect(box, radius, radius, stroke);
    }

    private void dot(float x, float y, float radius, int color) {
        fill.setColor(color);
        canvas.drawCircle(x, y, radius, fill);
    }

    private void hit(float l, float t, float r, float b, Runnable act) {
        hits.add(new Hit(new RectF(l, t, r, b), act));
    }

    private void button(float l, float t, float r, float b, String caption, boolean on, boolean enabled,
                        Runnable act) {
        float radius = (b - t) * 0.28f, size = Math.min((b - t) * 0.42f, 34 * u);
        panel(l, t, r, b, on ? GOLD : enabled ? PANEL_LIGHT : PANEL, radius);
        if (!on) outline(l, t, r, b, enabled ? 0x55EDC24D : 0x22FFFFFF, radius, 2 * u);
        label(caption, (l + r) / 2, (t + b) / 2 + size * 0.36f, size,
                on ? BACKGROUND : enabled ? INK : 0x66FFFFFF, true, 0.5f, r - l - 20 * u);
        if (enabled) hit(l, t, r, b, act);
    }

    private void bar(float l, float t, float r, float b, int value, int max, int color) {
        float round = (b - t) / 2;
        panel(l, t, r, b, 0xFF07111B, round);
        if (max > 0 && value > 0)
            panel(l, t, l + Math.max(b - t, (r - l) * Math.min(1f, value / (float) max)), b, color, round);
    }

    // ---- the screen ----
    @Override protected void onDraw(Canvas target) {
        canvas = target;
        hits.clear();
        canvas.drawColor(BACKGROUND);
        if (snap == null) return;
        final float w = getWidth(), h = getHeight();
        u = Math.min(w, h) / 1080f;
        final float pad = 18 * u, quickTop = h - pad - 98 * u;
        spellArea.setEmpty();
        contentArea.setEmpty();
        djinnScrollMax = 0;
        if (snap.hasGame) {
            // Header: tabs and coins.
            float headerBottom = pad + 84 * u, coinsW = 270 * u, gap = 12 * u;
            float tabW = (w - 2 * pad - coinsW - TABS.length * gap) / TABS.length;
            for (int i = 0; i < TABS.length; ++i) {
                final int each = i;
                float l = pad + i * (tabW + gap);
                button(l, pad, l + tabW, headerBottom, tr(TABS[i]), tab == i, true, () -> tab = each);
            }
            label(tr("Coins") + ": " + snap.coins, w - pad, pad + 54 * u, 32 * u, GOLD, true, 1f, coinsW);

            spellArea.set(pad, quickTop - 228 * u, w - pad, quickTop - 16 * u);
            drawSpells(spellArea);
            contentArea.set(pad, headerBottom + 16 * u, w - pad, spellArea.top - 16 * u);
        } else {
            label("Golden Sun Recompiled", w / 2, h / 2 - 20 * u, 56 * u, GOLD, true, 0.5f, w - 2 * pad);
            label(tr("Load a file to see your party here."), w / 2, h / 2 + 50 * u, 34 * u, DIM, false, 0.5f,
                    w - 2 * pad);
        }
        drawQuickBar(pad, quickTop, w - pad, h - pad);
        if (snap.hasGame) {
            canvas.save();
            canvas.clipRect(contentArea);
            if (tab == TAB_PARTY) drawParty(contentArea);
            else if (tab == TAB_DJINN) drawDjinn(contentArea);
            else if (tab == TAB_ITEMS) drawItems(contentArea);
            else drawSavestates(contentArea);
            canvas.restore();
        }
        if (title != null) drawOverlay(w, h);
        if (!news.isEmpty()) {
            text.setTypeface(Typeface.DEFAULT_BOLD);
            text.setTextSize(30 * u);
            float half = Math.min(eachRun(news, false, 0, 0) / 2, w / 2 - 2 * pad - 20 * u), y = quickTop - 268 * u;
            panel(w / 2 - half - 20 * u, y - 34 * u, w / 2 + half + 20 * u, y + 22 * u, 0xEE0A1620, 26 * u);
            outline(w / 2 - half - 20 * u, y - 34 * u, w / 2 + half + 20 * u, y + 22 * u, newsOk ? GOLD : HP_LOW,
                    26 * u, 3 * u);
            label(news, w / 2, y + 4 * u, 30 * u, INK, true, 0.5f, 2 * half);
        }
    }

    private void drawQuickBar(float l, float t, float r, float b) {
        final int slot = snap.slot;
        float gap = 12 * u;
        float[] weights = {1.1f, 1.1f, 0.5f, 0.5f, 1.4f, 1.4f};
        float total = 0;
        for (float x : weights) total += x;
        float unit = (r - l - gap * (weights.length - 1)) / total;
        String[] captions = {tr("Save") + " " + slot, tr("Load") + " " + slot, "‹", "›", tr("Fast Forward"),
                tr("Settings")};
        Runnable[] acts = {() -> save(slot), () -> load(slot),
                () -> host.action("slot", slot == 1 ? SLOTS : slot - 1),
                () -> host.action("slot", slot == SLOTS ? 1 : slot + 1),
                () -> host.action("ff", 0), () -> host.action("menu", 0)};
        for (int i = 0; i < weights.length; ++i) {
            float width = weights[i] * unit;
            button(l, t, l + width, b, captions[i], i == 4 && snap.fast || i == 5 && snap.menu,
                    i != 1 || snap.slots[slot - 1] > 0, acts[i]);
            l += width + gap;
        }
    }

    // ---- savestates: the same questions as F1 > Savestates ----
    private String slotName(int slot) { return tr("Slot") + " " + slot; }

    private String savedAt(int slot) {
        long time = snap.slots[slot - 1];
        return time > 0 ? new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(new Date(time * 1000L))
                : tr("Empty");
    }

    private void save(int slot) {
        if (snap.slots[slot - 1] <= 0) host.action("save", slot);
        else ask(slot, "Replace this savestate? The old one is lost.", "Replace", "save");
    }

    private void load(int slot) {
        ask(slot, "Load this savestate? The game goes back to that moment, and so does your in-game save.", "Load",
                "load");
    }

    private void ask(int slot, String english, String button, String action) {
        title = slotName(slot) + "   " + savedAt(slot);
        question = tr(english);
        confirm = tr(button);
        confirmed = () -> host.action(action, slot);
    }

    private void drawSavestates(RectF area) {
        float gap = 14 * u, inner = 8 * u;
        float w = (area.width() - gap * 2) / 3, h = (area.height() - gap * 2) / 3;
        for (int i = 0; i < SLOTS; ++i) {
            final int slot = i + 1;
            float l = area.left + (i % 3) * (w + gap), t = area.top + (i / 3) * (h + gap), r = l + w, b = t + h;
            boolean used = snap.slots[i] > 0;
            panel(l, t, r, b, PANEL, 16 * u);
            if (snap.slot == slot) outline(l, t, r, b, GOLD, 16 * u, 4 * u);
            float buttons = b - inner - Math.min(66 * u, h * 0.4f), middle = (t + buttons) / 2;
            label(slotName(slot), (l + r) / 2, middle - 6 * u, 30 * u, snap.slot == slot ? GOLD : INK, true, 0.5f,
                    w - 24 * u);
            label(savedAt(slot), (l + r) / 2, middle + 32 * u, 24 * u, DIM, false, 0.5f, w - 24 * u);
            hit(l, t, r, buttons, () -> host.action("slot", slot));
            float half = (w - 3 * inner) / 2;
            button(l + inner, buttons, l + inner + half, b - inner, tr("Save"), false, true, () -> save(slot));
            button(r - inner - half, buttons, r - inner, b - inner, tr("Load"), false, used, () -> load(slot));
        }
    }

    // ---- what covers the rest until answered ----
    private void closeOverlay() {
        title = question = confirm = null;
        pick = null;
        confirmed = null;
    }

    private void drawOverlay(float w, float h) {
        hits.clear();  // nothing below it answers
        fill.setColor(0xF0060D14);
        canvas.drawRect(0, 0, w, h, fill);
        float pad = 40 * u, buttonTop = h - pad - 96 * u, buttonW = 340 * u;
        label(title, w / 2, pad + 50 * u, 40 * u, GOLD, true, 0.5f, w - 2 * pad);
        if (pick != null) {
            drawPicker(pad, pad + 90 * u, w - pad, buttonTop - 24 * u);
            button((w - buttonW) / 2, buttonTop, (w + buttonW) / 2, h - pad, tr("Cancel"), false, true,
                    this::closeOverlay);
            return;
        }
        text.setTextSize(36 * u);
        text.setColor(INK);
        text.setTypeface(Typeface.DEFAULT);
        int width = (int) Math.min(w - 2 * pad, 1000 * u);
        StaticLayout lines = StaticLayout.Builder.obtain(question, 0, question.length(), text, width)
                .setAlignment(Layout.Alignment.ALIGN_CENTER).build();
        canvas.save();
        canvas.translate((w - width) / 2, (h - lines.getHeight()) / 2);
        lines.draw(canvas);
        canvas.restore();
        button(w / 2 - buttonW - 12 * u, buttonTop, w / 2 - 12 * u, h - pad, confirm, true, true, () -> {
            confirmed.run();
            closeOverlay();
        });
        button(w / 2 + 12 * u, buttonTop, w / 2 + buttonW + 12 * u, h - pad, tr("Cancel"), false, true,
                this::closeOverlay);
    }

    // "Cure: Who?": a tile per hero.
    private void drawPicker(float left, float top, float right, float bottom) {
        int n = snap.party.size(), cols = Math.min(4, n), rows = (n + cols - 1) / cols;
        float gap = 18 * u;
        float w = Math.min(270 * u, (right - left - gap * (cols - 1)) / cols);
        float h = Math.min(330 * u, (bottom - top - gap * (rows - 1)) / rows);
        left = (left + right - w * cols - gap * (cols - 1)) / 2;
        for (int i = 0; i < n; ++i) {
            Hero hero = snap.party.get(i);
            float l = left + (i % cols) * (w + gap), t = top + (i / cols) * (h + gap), middle = l + w / 2;
            panel(l, t, l + w, t + h, PANEL_LIGHT, 22 * u);
            outline(l, t, l + w, t + h, GOLD, 22 * u, 3 * u);
            drawHero(hero, l + 20 * u, t + 14 * u, l + w - 20 * u, t + h - 124 * u);
            label(hero.name, middle, t + h - 84 * u, 30 * u, INK, true, 0.5f, w - 16 * u);
            label(tr("HP") + " " + hero.hp + "/" + hero.maxHp, middle, t + h - 50 * u, 24 * u,
                    hero.hp * 4 <= hero.maxHp ? HP_LOW : INK, false, 0.5f, w - 16 * u);
            label(tr("PP") + " " + hero.pp + "/" + hero.maxPp, middle, t + h - 18 * u, 24 * u, DIM, false, 0.5f,
                    w - 16 * u);
            hit(l, t, l + w, t + h, () -> {
                pick.accept(hero.id);
                closeOverlay();
            });
        }
    }

    // ---- Psynergy ----
    // Casts, heals and items work where the L/R shortcuts do.
    private boolean canAct() { return snap.field && !snap.menu; }

    private boolean refused(boolean enoughPp, String name) {
        if (!canAct()) say(tr("Wait until you can walk around."), false);
        else if (!enoughPp) say(name + ": " + tr("Nobody has enough PP."), false);
        else return false;
        return true;
    }

    private void cast(Spell p) {
        if (refused(p.ok, p.name)) return;
        if (!p.heal) host.action("cast", p.id);
        else if (p.all) host.action("heal", p.id | WHOLE_PARTY << 16);
        else {
            title = p.name + ": " + tr("Who?");
            pick = hero -> host.action("heal", p.id | hero << 16);
        }
    }

    private void drawSpells(RectF area) {
        panel(area.left, area.top, area.right, area.bottom, PANEL, 22 * u);
        float edge = 12 * u, cell = 150 * u, icon = 96 * u, top = area.top + 56 * u;
        float named = label(tr("Psynergy"), area.left + 22 * u, area.top + 40 * u, 28 * u, GOLD, true, 0, 0);
        String hint = snap.spells.isEmpty() ? tr("(none)") : canAct() ? "" : tr("Wait until you can walk around.");
        label(hint, area.right - 22 * u, area.top + 40 * u, 24 * u, DIM, false, 1f, area.width() - named - 70 * u);
        spellScrollMax = Math.max(0, snap.spells.size() * cell - (area.width() - 2 * edge));
        spellScroll = Math.min(spellScroll, spellScrollMax);
        canvas.save();
        canvas.clipRect(area.left + edge, area.top, area.right - edge, area.bottom);
        for (int i = 0; i < snap.spells.size(); ++i) {
            Spell p = snap.spells.get(i);
            float l = area.left + edge + i * cell - spellScroll, middle = l + cell / 2;
            if (l + cell < area.left || l > area.right) continue;
            boolean usable = canAct() && p.ok;
            float il = middle - icon / 2, ib = top + icon;
            panel(il, top, il + icon, ib, !usable ? INSET : p.heal ? 0xFF1B3B2E : PANEL_LIGHT, 16 * u);
            outline(il, top, il + icon, ib, !usable ? 0x33FFFFFF : p.heal ? HP : GOLD, 16 * u, 2.5f * u);
            Picture picture = picture("psy:" + p.id);
            if (picture != null) {
                box.set(il + edge, top + edge, il + icon - edge, ib - edge);
                pixels.setAlpha(usable ? 255 : 90);
                canvas.drawBitmap(picture.bitmap, null, box, pixels);
                pixels.setAlpha(255);
            }
            label(p.name, middle, ib + 28 * u, 23 * u, usable ? INK : DIM, false, 0.5f, cell - 8 * u);
            label(p.pp + " " + tr("PP"), middle, ib + 54 * u, 21 * u, p.ok ? 0xFF8FC1FF : HP_LOW, false, 0.5f, 0);
            hit(l, top, l + cell, area.bottom, () -> cast(p));
        }
        canvas.restore();
    }

    // ---- the tabs ----
    private Hero hero(int id) {
        for (Hero h : snap.party) if (h.id == id) return h;
        return null;
    }

    private void drawParty(RectF area) {
        int n = snap.party.size(), cols = Math.min(4, n), rows = (n + cols - 1) / cols;
        float gap = 14 * u;
        float w = (area.width() - gap * (cols - 1)) / cols;
        float h = Math.min((area.height() - gap * (rows - 1)) / rows, 400 * u);
        boolean small = rows > 1;
        for (int i = 0; i < n; ++i) {
            Hero hero = snap.party.get(i);
            float l = area.left + (i % cols) * (w + gap), t = area.top + (i / cols) * (h + gap), r = l + w;
            panel(l, t, r, t + h, PANEL, 20 * u);
            // Picture on the left; name, level and class beside it.
            float picture = (small ? 104 : 136) * u, x = l + 24 * u + picture, textW = r - x - 14 * u;
            panel(l + 12 * u, t + 12 * u, l + 12 * u + picture, t + 12 * u + picture, INSET, 16 * u);
            drawHero(hero, l + 16 * u, t + 16 * u, l + 8 * u + picture, t + 8 * u + picture);
            float y = t + (small ? 44 : 52) * u;
            label(hero.name, x, y, (small ? 30 : 36) * u, INK, true, 0, textW);
            y += (small ? 34 : 42) * u;
            label(tr("Lv") + " " + hero.level, x, y, (small ? 24 : 28) * u, GOLD, true, 0, textW);
            y += (small ? 30 : 36) * u;
            label(hero.className, x, y, (small ? 21 : 24) * u, DIM, false, 0, textW);
            // HP and PP across the card.
            float left = l + 20 * u, right = r - 20 * u, thick = (small ? 12 : 16) * u;
            boolean low = hero.hp * 4 <= hero.maxHp;
            y = t + 12 * u + picture + (small ? 30 : 40) * u;
            label(tr("HP"), left, y, 22 * u, DIM, true, 0, 0);
            label(hero.hp + "/" + hero.maxHp, right, y, 22 * u, low ? HP_LOW : INK, false, 1f, 0);
            y += 8 * u;
            bar(left, y, right, y + thick, hero.hp, hero.maxHp, low ? HP_LOW : HP);
            y += thick + (small ? 26 : 32) * u;
            label(tr("PP"), left, y, 22 * u, DIM, true, 0, 0);
            label(hero.pp + "/" + hero.maxPp, right, y, 22 * u, INK, false, 1f, 0);
            y += 8 * u;
            bar(left, y, right, y + thick, hero.pp, hero.maxPp, PP);
            // Djinn set / held per element.
            y += thick + (small ? 30 : 44) * u;
            float each = (right - left) / 4;
            for (int e = 0; y < t + h - 6 * u && e < 4; ++e) {
                dot(left + each * e + 10 * u, y - 8 * u, 10 * u, ELEMENT[e]);
                label(hero.set[e] + "/" + hero.held[e], left + each * e + 24 * u, y, 22 * u, INK, false, 0,
                        each - 26 * u);
            }
            hit(l, t, r, t + h, () -> {
                itemHero = hero.id;
                tab = TAB_ITEMS;
            });
        }
    }

    private void drawDjinn(RectF area) {
        float gap = 14 * u, w = (area.width() - gap * 3) / 4, row = 50 * u, head = 74 * u;
        int[] count = new int[4];
        for (Djinni d : snap.djinn) ++count[d.element];
        int most = Math.max(Math.max(count[0], count[1]), Math.max(count[2], count[3]));
        djinnScrollMax = Math.max(0, head + most * row - area.height());
        djinnScroll = Math.min(djinnScroll, djinnScrollMax);
        for (int e = 0; e < 4; ++e) {
            float l = area.left + e * (w + gap), r = l + w, top = area.top - djinnScroll, y = top + head;
            int set = 0;
            for (Djinni d : snap.djinn) {
                if (d.element != e) continue;
                if (d.set) ++set;
                panel(l, y, r, y + row - 6 * u, d.set ? PANEL_LIGHT : PANEL, 12 * u);
                dot(l + 22 * u, y + row / 2 - 3 * u, 9 * u, d.set ? ELEMENT[e] : 0x55FFFFFF);
                Hero by = hero(d.by);
                float side = label(d.set ? by == null ? "" : by.name : tr("Standby"), r - 12 * u, y + 31 * u, 20 * u,
                        d.set ? DIM : 0xFFE0A050, false, 1f, w * 0.38f);
                label(d.name, l + 40 * u, y + 32 * u, 24 * u, d.set ? INK : DIM, d.set, 0, w - side - 62 * u);
                y += row;
            }
            if (count[e] == 0) label(tr("(none)"), l + 16 * u, y + 34 * u, 24 * u, DIM, false, 0, w - 32 * u);
            panel(l, top, r, top + head - 10 * u, ELEMENT[e], 16 * u);
            label(tr(ELEMENT_NAME[e]), l + 16 * u, top + 42 * u, 28 * u, BACKGROUND, true, 0, w - 110 * u);
            label(set + "/" + count[e], r - 16 * u, top + 42 * u, 26 * u, BACKGROUND, true, 1f, 0);
        }
    }

    private void use(Hero holder, Item it) {
        if (refused(true, it.name)) return;
        // The engine checks that the slot still holds this item.
        int arg = it.slot | holder.id << 4 | it.id << 12;
        if (it.all) host.action("use", arg | WHOLE_PARTY << 8);
        else {
            title = it.name + ": " + tr("Who?");
            pick = hero -> host.action("use", arg | hero << 8);
        }
    }

    private void drawItems(RectF area) {
        if (hero(itemHero) == null) itemHero = snap.party.get(0).id;
        float gap = 12 * u, chipH = 64 * u;
        int n = snap.party.size();
        float chipW = Math.min(240 * u, (area.width() - gap * (n - 1)) / n);
        for (int i = 0; i < n; ++i) {
            Hero h = snap.party.get(i);
            float l = area.left + i * (chipW + gap);
            button(l, area.top, l + chipW, area.top + chipH, h.name, h.id == itemHero, true,
                    () -> itemHero = h.id);
        }
        Hero h = hero(itemHero);
        float top = area.top + chipH + 16 * u, w = (area.width() - gap) / 2;
        int rows = (h.items.size() + 1) / 2;
        // Fifteen items at most: eight rows, made to fit.
        float row = Math.min(58 * u, (area.bottom - top) / 8), inside = row - 8 * u;
        if (rows == 0) label(tr("(none)"), area.left + 16 * u, top + 40 * u, 26 * u, DIM, false, 0, 0);
        for (int k = 0; k < h.items.size(); ++k) {
            Item it = h.items.get(k);
            float l = area.left + k / rows * (w + gap), t = top + k % rows * row, b = t + inside;
            float x = l + 18 * u, right = l + w - 16 * u, y = (t + b) / 2 + 9 * u;
            panel(l, t, l + w, b, it.equipped ? PANEL_LIGHT : PANEL, 12 * u);
            if (it.equipped) {
                panel(x, t + 8 * u, x + 34 * u, b - 8 * u, GOLD, 8 * u);
                label("E", x + 17 * u, y, 22 * u, BACKGROUND, true, 0.5f, 0);
                x += 46 * u;
            }
            if (it.usable) {
                float use = 104 * u;
                panel(right - use, t + 6 * u, right, b - 6 * u, canAct() ? HP : 0xFF2A4A3A, 14 * u);
                label(tr("Use"), right - use / 2, y, 22 * u, canAct() ? BACKGROUND : DIM, true, 0.5f, use - 12 * u);
                right -= use + 12 * u;
                hit(l, t, l + w, b, () -> use(h, it));
            }
            if (it.count > 1) right -= label("×" + it.count, right, y, 24 * u, GOLD, true, 1f, 0) + 12 * u;
            label(it.name, x, y, 26 * u, INK, false, 0, right - x);
        }
    }

    // ---- touch ----
    @Override public boolean onTouchEvent(MotionEvent e) {
        float x = e.getX(), y = e.getY();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                downX = lastX = x;
                downY = lastY = y;
                dragging = false;
                dragArea = title != null ? null : spellArea.contains(x, y) ? spellArea
                        : contentArea.contains(x, y) ? contentArea : null;
                break;
            case MotionEvent.ACTION_MOVE:
                if (Math.hypot(x - downX, y - downY) > slop) dragging = true;
                if (dragging && dragArea == spellArea)
                    spellScroll = Math.max(0, Math.min(spellScrollMax, spellScroll - (x - lastX)));
                else if (dragging && dragArea == contentArea)
                    djinnScroll = Math.max(0, Math.min(djinnScrollMax, djinnScroll - (y - lastY)));
                lastX = x;
                lastY = y;
                invalidate();
                break;
            case MotionEvent.ACTION_UP:
                if (!dragging) tap(x, y);
                break;
            default:
                break;
        }
        return true;
    }

    private void tap(float x, float y) {
        for (int i = hits.size() - 1; i >= 0; --i) {
            if (!hits.get(i).area.contains(x, y)) continue;
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            hits.get(i).act.run();
            invalidate();
            return;
        }
    }
}
