package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

// The companion screen: the party, Djinn, items and save states of the game
// on the main screen, a Psynergy bar and quick buttons. Everything is drawn
// here; the data is the engine's JSON snapshot (companion_bridge.cpp,
// shared_game/companion_screen.h), polled ten times a second.
final class CompanionView extends View {
    interface Host {
        byte[] poll();                      // null until the engine is up
        void action(String kind, int arg);  // cast, heal, use, save, load, slot, ff, menu
        byte[] picture(String key);         // "GSRP" w h ARGB, or null
    }

    static final int BACKGROUND = 0xFF0A1620;
    private static final int PANEL = 0xFF13263A;
    private static final int PANEL_LIGHT = 0xFF1C3550;
    private static final int GOLD = 0xFFEDC24D;
    private static final int INK = 0xFFFFF4D6;
    private static final int DIM = 0xFF8EA3B8;
    private static final int HP = 0xFF4CC36B;
    private static final int HP_LOW = 0xFFE0563F;
    private static final int PP = 0xFF4F8FE0;
    private static final int[] ELEMENT = {0xFFD9A93F, 0xFF4FA3E0, 0xFFE0563F, 0xFFA86FD8};
    private static final String[] ELEMENT_NAME = {"Venus", "Mercury", "Mars", "Jupiter"};
    private static final String[] TABS = {"Party", "Djinn", "Items", "States"};
    private static final int TAB_PARTY = 0, TAB_DJINN = 1, TAB_ITEMS = 2, TAB_STATES = 3;
    private static final long POLL_MS = 100;

    // ---- the snapshot ----
    private static final class Item { String name; int id, count, slot; boolean eq, usable, all; }
    private static final class Hero {
        int id, lv, hp, mhp, pp, mpp;
        String name, cls, pic;
        int[][] dj = new int[4][2];
        List<Item> items = new ArrayList<>();
    }
    private static final class Djinni { int e, by; String name; boolean set; }
    private static final class Psy { int id, pp, by; String name; boolean ok, heal, all; String px; }
    private static final class Snapshot {
        boolean ff, menu, hasGame, field;
        int slot = 1, gen, coins, per = 7;
        long[] slots = new long[9];
        String[] thumbs = new String[9];
        int[] pal = new int[16];
        List<Hero> party = new ArrayList<>();
        List<Djinni> djinn = new ArrayList<>();
        List<Psy> psy = new ArrayList<>();
        List<Psy> heals = new ArrayList<>();
        int fxSeq = -1;
        boolean fxOk;
        String fxText = "";
    }

    private final Host host;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pixels = new Paint();
    private final RectF r = new RectF();
    private final Rect src = new Rect();
    private final int slop;

    private Snapshot snap;
    private byte[] lastBytes;
    private boolean polling;
    private int tab = TAB_PARTY;
    private int itemHero = -1;
    private float psyScroll, contentScroll;
    private float psyScrollMax, contentScrollMax;
    // Second-tap confirmations.
    private String armed = "";
    private long armedUntil;
    private String flash = "";
    private long flashUntil;

    private final Map<String, Bitmap> icons = new HashMap<>();
    private final Map<String, Bitmap> pictures = new HashMap<>();
    private final Map<String, Long> pictureTried = new HashMap<>();
    // The "who?" picker: a heal or an item waiting for its target.
    private String pickKind = "";   // "", "heal", "use"
    private int pickArg;            // heal: ability id; use: slot | user << 4 | item << 12
    private String pickTitle = "";
    private int lastFxSeq = -1;
    private boolean flashOk = true;
    private final Map<Integer, Bitmap> thumbs = new HashMap<>();
    private final long[] thumbTimes = new long[9];

    // Touch targets, rebuilt each draw.
    private static final class Hit {
        final RectF r; final String kind; final int arg;
        Hit(RectF r, String kind, int arg) { this.r = r; this.kind = kind; this.arg = arg; }
    }
    private final List<Hit> hits = new ArrayList<>();
    private RectF psyArea = new RectF(), contentArea = new RectF();
    private float downX, downY, lastX, lastY;
    private boolean dragging;
    private int dragRegion;  // 0 none, 1 psy bar, 2 content

    private final Runnable poller = new Runnable() {
        @Override public void run() {
            poll();
            if (polling) handler.postDelayed(this, POLL_MS);
        }
    };

    CompanionView(Context context, Host host) {
        super(context);
        this.host = host;
        slop = ViewConfiguration.get(context).getScaledTouchSlop();
        stroke.setStyle(Paint.Style.STROKE);
        pixels.setFilterBitmap(false);
        pixels.setAntiAlias(false);
        setHapticFeedbackEnabled(true);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        polling = true;
        handler.post(poller);
    }

    @Override protected void onDetachedFromWindow() {
        polling = false;
        handler.removeCallbacks(poller);
        super.onDetachedFromWindow();
    }

    private void poll() {
        byte[] bytes = host.poll();
        long now = System.currentTimeMillis();
        boolean timed = (!armed.isEmpty() && now > armedUntil) || (!flash.isEmpty() && now > flashUntil);
        if (timed) {
            if (now > armedUntil) armed = "";
            if (now > flashUntil) flash = "";
        }
        if (bytes == null) {
            if (snap != null) { snap = null; invalidate(); }
            else if (timed) invalidate();
            return;
        }
        if (lastBytes != null && Arrays.equals(bytes, lastBytes)) {
            if (timed) invalidate();
            return;
        }
        lastBytes = bytes;
        try {
            snap = parse(new JSONObject(new String(bytes, StandardCharsets.UTF_8)));
        } catch (Exception e) {
            return;
        }
        if (snap.hasGame && snap.fxSeq >= 0) {
            if (lastFxSeq >= 0 && snap.fxSeq != lastFxSeq && !snap.fxText.isEmpty()) say(snap.fxText, snap.fxOk);
            lastFxSeq = snap.fxSeq;
        }
        if (!snap.hasGame) pickKind = "";
        invalidate();
    }

    // A hero's picture from the engine, asked for again at most once a second
    // until it is there.
    private Bitmap picture(String key) {
        if (key == null || key.isEmpty()) return null;
        Bitmap bm = pictures.get(key);
        if (bm != null) return bm;
        long now = System.currentTimeMillis();
        Long tried = pictureTried.get(key);
        if (tried != null && now - tried < 1000) return null;
        pictureTried.put(key, now);
        byte[] d = host.picture(key);
        if (d == null || d.length < 8 || d[0] != 'G' || d[1] != 'S' || d[2] != 'R' || d[3] != 'P') return null;
        int w = (d[4] & 0xFF) | ((d[5] & 0xFF) << 8), h = (d[6] & 0xFF) | ((d[7] & 0xFF) << 8);
        if (w <= 0 || h <= 0 || d.length < 8 + w * h * 4) return null;
        int[] argb = new int[w * h];
        for (int i = 0, p = 8; i < argb.length; ++i, p += 4)
            argb[i] = (d[p] & 0xFF) | ((d[p + 1] & 0xFF) << 8) | ((d[p + 2] & 0xFF) << 16) | ((d[p + 3] & 0xFF) << 24);
        bm = Bitmap.createBitmap(argb, w, h, Bitmap.Config.ARGB_8888);
        pictures.put(key, bm);
        return bm;
    }

    // The picture's opaque area, so a figure fills its frame.
    private final Map<Bitmap, Rect> opaque = new HashMap<>();
    private Rect opaqueBounds(Bitmap bm) {
        Rect b = opaque.get(bm);
        if (b != null) return b;
        int w = bm.getWidth(), h = bm.getHeight(), l = w, t = h, rr = -1, bb = -1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if ((bm.getPixel(x, y) >>> 24) != 0) { l = Math.min(l, x); t = Math.min(t, y); rr = Math.max(rr, x); bb = Math.max(bb, y); }
        b = rr < 0 ? new Rect(0, 0, w, h) : new Rect(l, t, rr + 1, bb + 1);
        opaque.put(bm, b);
        return b;
    }

    // The hero's picture fitted into (l, t, rr, b), feet on the bottom edge.
    private void drawHero(Hero h, float l, float t, float rr, float b, boolean dim) {
        Bitmap bm = picture(h.pic);
        if (bm == null) {
            label(h.name.isEmpty() ? "?" : h.name.substring(0, 1), (l + rr) / 2, (t + b) / 2 + 20 * u, 56 * u, DIM, true,
                    Paint.Align.CENTER, 0);
            return;
        }
        Rect o = opaqueBounds(bm);
        float scale = Math.min((rr - l) / o.width(), (b - t) / o.height());
        scale = Math.max(1f, (float) Math.floor(scale * 2f) / 2f);
        float pw = o.width() * scale, ph = o.height() * scale;
        float px = (l + rr - pw) / 2, py = b - ph;
        r.set(px, py, px + pw, py + ph);
        pixels.setAlpha(dim ? 110 : 255);
        canvasRef.drawBitmap(bm, o, r, pixels);
        pixels.setAlpha(255);
    }

    private static Snapshot parse(JSONObject o) throws Exception {
        Snapshot s = new Snapshot();
        s.ff = o.optBoolean("ff");
        s.menu = o.optBoolean("menu");
        s.slot = o.optInt("slot", 1);
        s.gen = o.optInt("gen");
        JSONArray slots = o.optJSONArray("slots");
        JSONArray thumbs = o.optJSONArray("thumbs");
        for (int i = 0; i < 9; ++i) {
            s.slots[i] = slots != null ? slots.optLong(i) : 0;
            s.thumbs[i] = thumbs != null ? thumbs.optString(i, "") : "";
        }
        JSONObject g = o.optJSONObject("game");
        if (g == null) return s;
        s.hasGame = true;
        s.coins = g.optInt("coins");
        s.field = g.optBoolean("field");
        s.per = g.optInt("per", 7);
        JSONArray party = g.optJSONArray("party");
        for (int i = 0; party != null && i < party.length(); ++i) {
            JSONObject h = party.getJSONObject(i);
            Hero hero = new Hero();
            hero.id = h.optInt("id");
            hero.name = h.optString("n");
            hero.cls = h.optString("cls");
            hero.lv = h.optInt("lv");
            hero.hp = h.optInt("hp");
            hero.mhp = h.optInt("mhp");
            hero.pp = h.optInt("pp");
            hero.mpp = h.optInt("mpp");
            hero.pic = h.optString("pic", "");
            JSONArray dj = h.optJSONArray("dj");
            for (int e = 0; dj != null && e < 4 && e < dj.length(); ++e) {
                JSONArray pair = dj.getJSONArray(e);
                hero.dj[e][0] = pair.optInt(0);
                hero.dj[e][1] = pair.optInt(1);
            }
            JSONArray items = h.optJSONArray("items");
            for (int k = 0; items != null && k < items.length(); ++k) {
                JSONObject it = items.getJSONObject(k);
                Item item = new Item();
                item.name = it.optString("n");
                item.id = it.optInt("id");
                item.count = it.optInt("c", 1);
                item.eq = it.optBoolean("eq");
                item.slot = it.optInt("s", -1);
                item.usable = it.optBoolean("u") && item.slot >= 0;
                item.all = it.optBoolean("all");
                hero.items.add(item);
            }
            s.party.add(hero);
        }
        JSONArray djinn = g.optJSONArray("djinn");
        for (int i = 0; djinn != null && i < djinn.length(); ++i) {
            JSONObject d = djinn.getJSONObject(i);
            Djinni x = new Djinni();
            x.e = d.optInt("e");
            x.name = d.optString("n");
            x.by = d.optInt("by");
            x.set = d.optBoolean("set");
            s.djinn.add(x);
        }
        JSONArray pal = g.optJSONArray("pal");
        for (int i = 0; pal != null && i < 16 && i < pal.length(); ++i) {
            int c = pal.optInt(i);
            int rr = c & 31, gg = (c >> 5) & 31, bb = (c >> 10) & 31;
            s.pal[i] = Color.rgb((rr << 3) | (rr >> 2), (gg << 3) | (gg >> 2), (bb << 3) | (bb >> 2));
        }
        for (int list = 0; list < 2; ++list) {
            JSONArray psy = g.optJSONArray(list == 0 ? "psy" : "heal");
            for (int i = 0; psy != null && i < psy.length(); ++i) {
                JSONObject p = psy.getJSONObject(i);
                Psy x = new Psy();
                x.id = p.optInt("id");
                x.name = p.optString("n");
                x.pp = p.optInt("pp");
                x.ok = p.optBoolean("ok");
                x.by = p.optInt("by", -1);
                x.px = p.optString("px");
                x.heal = list == 1;
                x.all = p.optBoolean("all");
                (list == 0 ? s.psy : s.heals).add(x);
            }
        }
        JSONObject fx = g.optJSONObject("fx");
        if (fx != null) {
            s.fxSeq = fx.optInt("n", -1);
            s.fxOk = fx.optBoolean("ok");
            s.fxText = fx.optString("t", "");
        }
        return s;
    }

    // ---- drawing helpers ----
    private float u;  // one unit: 1/1080 of the shorter side

    private void panel(float l, float t, float rr, float b, int color, float radius) {
        r.set(l, t, rr, b);
        fill.setColor(color);
        fill.setStyle(Paint.Style.FILL);
        canvasRef.drawRoundRect(r, radius, radius, fill);
    }

    private void outline(float l, float t, float rr, float b, int color, float radius, float width) {
        r.set(l, t, rr, b);
        stroke.setColor(color);
        stroke.setStrokeWidth(width);
        canvasRef.drawRoundRect(r, radius, radius, stroke);
    }

    private void label(String s, float x, float y, float size, int color, boolean bold, Paint.Align align,
                       float maxWidth) {
        text.setTextSize(size);
        text.setColor(color);
        text.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        text.setTextAlign(align);
        if (maxWidth > 0 && text.measureText(s) > maxWidth) {
            int n = text.breakText(s, true, maxWidth - text.measureText("…"), null);
            s = s.substring(0, Math.max(0, n)) + "…";
        }
        canvasRef.drawText(s, x, y, text);
    }

    private void hit(float l, float t, float rr, float b, String kind, int arg) {
        hits.add(new Hit(new RectF(l, t, rr, b), kind, arg));
    }

    private void button(float l, float t, float rr, float b, String caption, String kind, int arg,
                        boolean on, boolean enabled) {
        float radius = (b - t) * 0.28f;
        panel(l, t, rr, b, on ? GOLD : (enabled ? PANEL_LIGHT : PANEL), radius);
        if (!on) outline(l, t, rr, b, enabled ? 0x55EDC24D : 0x22FFFFFF, radius, 2 * u);
        float size = Math.min((b - t) * 0.42f, 34 * u);
        label(caption, (l + rr) / 2, (t + b) / 2 + size * 0.36f, size,
                on ? BACKGROUND : (enabled ? INK : 0x66FFFFFF), true, Paint.Align.CENTER, rr - l - 12 * u);
        if (enabled) hit(l, t, rr, b, kind, arg);
    }

    private void bar(float l, float t, float rr, float b, int value, int max, int color) {
        panel(l, t, rr, b, 0xFF07111B, (b - t) / 2);
        if (max > 0 && value > 0) {
            float w = (rr - l) * Math.min(1f, value / (float) max);
            panel(l, t, l + Math.max(w, b - t), b, color, (b - t) / 2);
        }
    }

    private Canvas canvasRef;

    @Override protected void onDraw(Canvas canvas) {
        canvasRef = canvas;
        hits.clear();
        final float w = getWidth(), h = getHeight();
        u = Math.min(w, h) / 1080f;
        canvas.drawColor(BACKGROUND);
        final float pad = 18 * u;
        if (snap == null || !snap.hasGame) {
            label("Golden Sun Recompiled", w / 2, h / 2 - 20 * u, 56 * u, GOLD, true, Paint.Align.CENTER, w);
            label(snap == null ? "Waiting for the game…" : "Load a file to see your party here.",
                    w / 2, h / 2 + 50 * u, 34 * u, DIM, false, Paint.Align.CENTER, w);
            if (snap != null) drawQuickBar(pad, h - 116 * u, w - pad, h - pad);
            return;
        }
        // Header: tabs and coins.
        float headerB = pad + 84 * u;
        float infoW = 260 * u;
        float tabW = (w - 2 * pad - infoW - 3 * 12 * u) / 4f;
        for (int i = 0; i < 4; ++i) {
            float l = pad + i * (tabW + 12 * u);
            button(l, pad, l + tabW, headerB, TABS[i], "tab", i, tab == i, true);
        }
        label(String.format(Locale.US, "%,d", snap.coins) + " coins", w - pad, pad + 54 * u, 32 * u, GOLD, true,
                Paint.Align.RIGHT, infoW - 10 * u);

        float quickT = h - pad - 98 * u;
        float psyT = quickT - 16 * u - 212 * u;
        drawQuickBar(pad, quickT, w - pad, h - pad);
        drawPsynergy(pad, psyT, w - pad, quickT - 16 * u);
        contentArea.set(pad, headerB + 16 * u, w - pad, psyT - 16 * u);
        canvas.save();
        canvas.clipRect(contentArea);
        contentScrollMax = 0;
        switch (tab) {
            case TAB_PARTY: drawParty(contentArea); break;
            case TAB_DJINN: drawDjinn(contentArea); break;
            case TAB_ITEMS: drawItems(contentArea); break;
            default: drawStates(contentArea); break;
        }
        canvas.restore();
        if (!pickKind.isEmpty()) drawPicker(w, h);
        if (!flash.isEmpty()) {
            text.setTextSize(30 * u);
            float tw = text.measureText(flash) + 40 * u;
            float cx = w / 2, cy = contentArea.bottom - 40 * u;
            panel(cx - tw / 2, cy - 30 * u, cx + tw / 2, cy + 22 * u, 0xEE0A1620, 26 * u);
            outline(cx - tw / 2, cy - 30 * u, cx + tw / 2, cy + 22 * u, flashOk ? GOLD : HP_LOW, 26 * u, 2 * u);
            label(flash, cx, cy + 4 * u, 30 * u, INK, true, Paint.Align.CENTER, 0);
            if (!flashOk) outline(cx - tw / 2, cy - 30 * u, cx + tw / 2, cy + 22 * u, HP_LOW, 26 * u, 3 * u);
        }
    }

    // "Cure: who?" over everything: a tile per hero, then Cancel.
    private void drawPicker(float w, float h) {
        hits.clear();  // only the picker answers taps while it is open
        fill.setColor(0xD8060D14);
        canvasRef.drawRect(0, 0, w, h, fill);
        float pad = 40 * u;
        label(pickTitle, w / 2, pad + 50 * u, 40 * u, GOLD, true, Paint.Align.CENTER, w - 2 * pad);
        int n = snap.party.size();
        int cols = Math.min(4, Math.max(1, n)), rows = (n + cols - 1) / cols;
        float gap = 18 * u, top = pad + 90 * u, bottom = h - pad - 120 * u;
        float tw = Math.min(260 * u, (w - 2 * pad - gap * (cols - 1)) / cols);
        float th = Math.min(330 * u, (bottom - top - gap * (rows - 1)) / Math.max(1, rows));
        float left = (w - (tw * cols + gap * (cols - 1))) / 2;
        for (int i = 0; i < n; ++i) {
            Hero hero = snap.party.get(i);
            float l = left + (i % cols) * (tw + gap), t = top + (i / cols) * (th + gap);
            panel(l, t, l + tw, t + th, PANEL_LIGHT, 22 * u);
            outline(l, t, l + tw, t + th, GOLD, 22 * u, 3 * u);
            float pic = Math.min(tw - 40 * u, th - 120 * u);
            drawHero(hero, l + (tw - pic) / 2, t + 14 * u, l + (tw + pic) / 2, t + 14 * u + pic, hero.hp == 0);
            float y = t + 14 * u + pic + 40 * u;
            label(hero.name, l + tw / 2, y, 30 * u, INK, true, Paint.Align.CENTER, tw - 16 * u);
            y += 34 * u;
            label((hero.hp == 0 ? "Down" : hero.hp + "/" + hero.mhp + " HP") + "   " + hero.pp + "/" + hero.mpp + " PP",
                    l + tw / 2, y, 21 * u, hero.hp == 0 ? HP_LOW : DIM, false, Paint.Align.CENTER, tw - 12 * u);
            hit(l, t, l + tw, t + th, "pick", hero.id);
        }
        float bw = 320 * u, bt = h - pad - 96 * u;
        button(w / 2 - bw / 2, bt, w / 2 + bw / 2, bt + 84 * u, "Cancel", "pickcancel", 0, false, true);
    }

    private void drawQuickBar(float l, float t, float rr, float b) {
        int slot = snap.slot;
        boolean has = slot >= 1 && slot <= 9 && snap.slots[slot - 1] > 0;
        float gap = 12 * u;
        float[] weights = {1.25f, 1.25f, 0.55f, 0.55f, 1f, 1f};
        float total = 0;
        for (float x : weights) total += x;
        float unit = (rr - l - gap * (weights.length - 1)) / total;
        float x = l;
        String loadArm = "quickload";
        float[] edges = new float[weights.length + 1];
        for (int i = 0; i < weights.length; ++i) { edges[i] = x; x += weights[i] * unit + gap; }
        edges[weights.length] = rr + gap;
        button(edges[0], t, edges[1] - gap, b, "Save  slot " + slot, "save", slot, false, true);
        button(edges[1], t, edges[2] - gap, b, armed.equals(loadArm) ? "Load now?" : "Load  slot " + slot,
                "quickload", slot, armed.equals(loadArm), has);
        button(edges[2], t, edges[3] - gap, b, "◀", "slot", slot <= 1 ? 9 : slot - 1, false, true);
        button(edges[3], t, edges[4] - gap, b, "▶", "slot", slot >= 9 ? 1 : slot + 1, false, true);
        button(edges[4], t, edges[5] - gap, b, snap.ff ? "Fast: on" : "Fast", "ff", 0, snap.ff, true);
        button(edges[5], t, edges[6] - gap, b, "Menu", "menu", 0, snap.menu, true);
    }

    private Bitmap icon(Psy p) {
        String key = p.px + Arrays.hashCode(snap.pal);
        Bitmap bm = icons.get(key);
        if (bm != null) return bm;
        if (p.px.length() < 256) return null;
        int[] argb = new int[256];
        for (int i = 0; i < 256; ++i) {
            int index = Character.digit(p.px.charAt(i), 16);
            argb[i] = index <= 0 ? 0 : snap.pal[index];
        }
        bm = Bitmap.createBitmap(argb, 16, 16, Bitmap.Config.ARGB_8888);
        icons.put(key, bm);
        return bm;
    }

    private void drawPsynergy(float l, float t, float rr, float b) {
        panel(l, t, rr, b, PANEL, 22 * u);
        psyArea.set(l, t, rr, b);
        List<Psy> all = new ArrayList<>(snap.psy);
        all.addAll(snap.heals);
        label("Psynergy", l + 22 * u, t + 40 * u, 28 * u, GOLD, true, Paint.Align.LEFT, 0);
        String hint = all.isEmpty() ? "No field Psynergy yet"
                : (snap.field ? "Tap to cast, heals ask who" : "Cast when you can walk around");
        label(hint, rr - 22 * u, t + 40 * u, 24 * u, DIM, false, Paint.Align.RIGHT, 0);
        float cellW = 150 * u, top = t + 56 * u;
        float inner = rr - l - 24 * u;
        psyScrollMax = Math.max(0, all.size() * cellW - inner);
        psyScroll = Math.max(0, Math.min(psyScroll, psyScrollMax));
        canvasRef.save();
        canvasRef.clipRect(l + 12 * u, t, rr - 12 * u, b);
        for (int i = 0; i < all.size(); ++i) {
            Psy p = all.get(i);
            float cl = l + 12 * u + i * cellW - psyScroll;
            if (cl + cellW < l || cl > rr) continue;
            boolean usable = snap.field && p.ok;
            float box = 96 * u;
            float bl = cl + (cellW - box) / 2, bt = top;
            panel(bl, bt, bl + box, bt + box, usable ? (p.heal ? 0xFF1B3B2E : PANEL_LIGHT) : 0xFF0D1B29, 16 * u);
            outline(bl, bt, bl + box, bt + box, usable ? (p.heal ? HP : GOLD) : 0x33FFFFFF, 16 * u, 2.5f * u);
            Bitmap bm = icon(p);
            if (bm != null) {
                src.set(0, 0, 16, 16);
                r.set(bl + 12 * u, bt + 12 * u, bl + box - 12 * u, bt + box - 12 * u);
                pixels.setAlpha(usable ? 255 : 90);
                canvasRef.drawBitmap(bm, src, r, pixels);
                pixels.setAlpha(255);
            }
            if (p.heal && p.all) label("ALL", bl + box - 8 * u, bt + 24 * u, 18 * u, HP, true, Paint.Align.RIGHT, 0);
            label(p.name, cl + cellW / 2, bt + box + 30 * u, 23 * u, usable ? INK : DIM, false,
                    Paint.Align.CENTER, cellW - 8 * u);
            label(p.pp + " PP", cl + cellW / 2, bt + box + 56 * u, 21 * u, p.ok ? 0xFF8FC1FF : HP_LOW, false,
                    Paint.Align.CENTER, 0);
            hit(cl, bt, cl + cellW, b, p.heal ? "heal" : "cast", p.id);
        }
        canvasRef.restore();
    }

    private Hero hero(int id) {
        for (Hero h : snap.party) if (h.id == id) return h;
        return null;
    }

    private void drawParty(RectF area) {
        int n = snap.party.size();
        if (n == 0) {
            label("No party yet", area.centerX(), area.centerY(), 34 * u, DIM, false, Paint.Align.CENTER, 0);
            return;
        }
        int cols = Math.min(4, n), rows = (n + cols - 1) / cols;
        float gap = 14 * u;
        float cw = (area.width() - gap * (cols - 1)) / cols;
        float ch = Math.min((area.height() - gap * (rows - 1)) / rows, 400 * u);
        boolean compact = rows > 1;
        for (int i = 0; i < n; ++i) {
            Hero h = snap.party.get(i);
            float l = area.left + (i % cols) * (cw + gap), t = area.top + (i / cols) * (ch + gap);
            float rr = l + cw, b = t + ch;
            panel(l, t, rr, b, PANEL, 20 * u);
            if (i < 4 && n > 4) outline(l, t, rr, b, 0x55EDC24D, 20 * u, 2 * u);
            boolean down = h.hp == 0;
            // Picture on the left, name, level and class beside it.
            float pic = compact ? 104 * u : 136 * u;
            panel(l + 12 * u, t + 12 * u, l + 12 * u + pic, t + 12 * u + pic, 0xFF0D1B29, 16 * u);
            drawHero(h, l + 16 * u, t + 16 * u, l + 8 * u + pic, t + 8 * u + pic, down);
            float x = l + 24 * u + pic, iw = rr - x - 16 * u;
            float y = t + (compact ? 44 : 52) * u;
            label(h.name, x, y, (compact ? 30 : 36) * u, INK, true, Paint.Align.LEFT, iw);
            y += (compact ? 34 : 42) * u;
            label("Lv " + h.lv, x, y, (compact ? 24 : 28) * u, GOLD, true, Paint.Align.LEFT, 0);
            y += (compact ? 30 : 36) * u;
            label(h.cls, x, y, (compact ? 21 : 24) * u, DIM, false, Paint.Align.LEFT, iw);
            // HP and PP across the card.
            float bx = l + 20 * u, bw = rr - 20 * u;
            float barH = (compact ? 12 : 16) * u;
            y = t + 12 * u + pic + (compact ? 30 : 40) * u;
            label(down ? "Down" : "HP", bx, y, 22 * u, down ? HP_LOW : DIM, true, Paint.Align.LEFT, 0);
            label(h.hp + "/" + h.mhp, bw, y, 22 * u, INK, false, Paint.Align.RIGHT, 0);
            y += 8 * u;
            bar(bx, y, bw, y + barH, h.hp, h.mhp, h.hp * 4 <= h.mhp ? HP_LOW : HP);
            y += barH + (compact ? 26 : 32) * u;
            label("PP", bx, y, 22 * u, DIM, true, Paint.Align.LEFT, 0);
            label(h.pp + "/" + h.mpp, bw, y, 22 * u, INK, false, Paint.Align.RIGHT, 0);
            y += 8 * u;
            bar(bx, y, bw, y + barH, h.pp, h.mpp, PP);
            // Djinn set per element.
            y += barH + (compact ? 30 : 44) * u;
            if (y < b - 6 * u) {
                float dw = (bw - bx) / 4;
                for (int e = 0; e < 4; ++e) {
                    float cx = bx + dw * e + dw / 2;
                    fill.setColor(ELEMENT[e]);
                    canvasRef.drawCircle(cx - 22 * u, y - 9 * u, 11 * u, fill);
                    label(h.dj[e][0] + "/" + h.dj[e][1], cx + 2 * u, y, 22 * u, INK, false, Paint.Align.LEFT, 0);
                }
            }
            hit(l, t, rr, b, "hero", h.id);
        }
    }

    private void drawDjinn(RectF area) {
        float gap = 14 * u;
        float cw = (area.width() - gap * 3) / 4;
        float rowH = 50 * u;
        float headH = 64 * u;
        float tallest = 0;
        for (int e = 0; e < 4; ++e) {
            float l = area.left + e * (cw + gap), rr = l + cw;
            int set = 0, held = 0;
            List<Djinni> list = new ArrayList<>();
            for (Djinni d : snap.djinn) if (d.e == e) { list.add(d); ++held; if (d.set) ++set; }
            float t = area.top - contentScroll;
            panel(l, t, rr, t + headH, ELEMENT[e], 16 * u);
            label(ELEMENT_NAME[e], l + 16 * u, t + 42 * u, 28 * u, BACKGROUND, true, Paint.Align.LEFT, cw * 0.6f);
            label(set + "/" + held, rr - 16 * u, t + 42 * u, 26 * u, BACKGROUND, true, Paint.Align.RIGHT, 0);
            float y = t + headH + 10 * u;
            if (list.isEmpty()) label("None yet", l + 16 * u, y + 34 * u, 24 * u, DIM, false, Paint.Align.LEFT, 0);
            for (Djinni d : list) {
                panel(l, y, rr, y + rowH - 6 * u, d.set ? PANEL_LIGHT : PANEL, 12 * u);
                fill.setColor(d.set ? ELEMENT[e] : 0x55FFFFFF);
                canvasRef.drawCircle(l + 22 * u, y + rowH / 2 - 3 * u, 9 * u, fill);
                label(d.name, l + 40 * u, y + 32 * u, 24 * u, d.set ? INK : DIM, d.set, Paint.Align.LEFT,
                        cw - 40 * u - 70 * u);
                Hero h = hero(d.by);
                String who = h != null && h.name.length() > 0 ? h.name.substring(0, Math.min(3, h.name.length())) : "";
                label(d.set ? who : "Stby", rr - 12 * u, y + 32 * u, 20 * u, d.set ? DIM : 0xFFE0A050, false,
                        Paint.Align.RIGHT, 0);
                y += rowH;
            }
            tallest = Math.max(tallest, y + contentScroll - area.top);
        }
        contentScrollMax = Math.max(0, tallest - area.height());
    }

    private void drawItems(RectF area) {
        if (snap.party.isEmpty()) {
            label("No party yet", area.centerX(), area.centerY(), 34 * u, DIM, false, Paint.Align.CENTER, 0);
            return;
        }
        if (hero(itemHero) == null) itemHero = snap.party.get(0).id;
        float chipH = 64 * u, gap = 12 * u;
        int n = snap.party.size();
        float chipW = Math.min(240 * u, (area.width() - gap * (n - 1)) / n);
        for (int i = 0; i < n; ++i) {
            Hero h = snap.party.get(i);
            float l = area.left + i * (chipW + gap);
            button(l, area.top, l + chipW, area.top + chipH, h.name, "itemhero", h.id, h.id == itemHero, true);
        }
        Hero h = hero(itemHero);
        float top = area.top + chipH + 16 * u;
        float colW = (area.width() - gap) / 2, rowH = 58 * u;
        int perCol = (h.items.size() + 1) / 2;
        if (h.items.isEmpty())
            label("No items", area.left + 16 * u, top + 40 * u, 26 * u, DIM, false, Paint.Align.LEFT, 0);
        // The list scrolls under the hero chips, not over them.
        canvasRef.save();
        canvasRef.clipRect(area.left, top - 8 * u, area.right, area.bottom);
        for (int k = 0; k < h.items.size(); ++k) {
            Item it = h.items.get(k);
            int col = k / Math.max(1, perCol), row = k % Math.max(1, perCol);
            float l = area.left + col * (colW + gap), t = top + row * rowH - contentScroll;
            panel(l, t, l + colW, t + rowH - 8 * u, it.eq ? PANEL_LIGHT : PANEL, 12 * u);
            float x = l + 18 * u;
            if (it.eq) {
                panel(x, t + 10 * u, x + 34 * u, t + rowH - 18 * u, GOLD, 8 * u);
                label("E", x + 17 * u, t + 36 * u, 22 * u, BACKGROUND, true, Paint.Align.CENTER, 0);
                x += 46 * u;
            }
            float right = l + colW - 16 * u;
            if (it.usable) {
                float pw = 74 * u;
                panel(right - pw, t + 9 * u, right, t + rowH - 17 * u, snap.field ? HP : 0xFF2A4A3A, 14 * u);
                label("Use", right - pw / 2, t + 34 * u, 22 * u, snap.field ? BACKGROUND : DIM, true,
                        Paint.Align.CENTER, 0);
                right -= pw + 10 * u;
                // Only rows inside the list take taps (it scrolls under the chips).
                if (t + rowH - 8 * u > top - 8 * u && t < area.bottom)
                    hit(l, Math.max(t, top - 8 * u), l + colW, Math.min(t + rowH - 8 * u, area.bottom), "item",
                            it.slot | (h.id << 4) | (it.id << 12) | (it.all ? 1 << 22 : 0));
            }
            label(it.name, x, t + 35 * u, 26 * u, INK, false, Paint.Align.LEFT, right - x - 56 * u);
            if (it.count > 1)
                label("×" + it.count, right, t + 35 * u, 24 * u, GOLD, true, Paint.Align.RIGHT, 0);
        }
        canvasRef.restore();
        contentScrollMax = Math.max(0, top + perCol * rowH - area.bottom);
    }

    private Bitmap thumb(int slot) {
        long time = snap.slots[slot - 1];
        if (time <= 0) return null;
        // The engine bumps gen after the picture is written, so a poll that
        // saw the new state before its picture looks again.
        long key = time * 1000003L + snap.gen;
        if (thumbTimes[slot - 1] == key && thumbs.containsKey(slot)) return thumbs.get(slot);
        thumbTimes[slot - 1] = key;
        Bitmap bm = null;
        String path = snap.thumbs[slot - 1];
        if (path != null && !path.isEmpty()) bm = readThumb(new File(path));
        thumbs.put(slot, bm);
        return bm;
    }

    private static Bitmap readThumb(File file) {
        if (!file.isFile() || file.length() > 4 << 20) return null;
        byte[] data = new byte[(int) file.length()];
        try (FileInputStream in = new FileInputStream(file)) {
            int at = 0;
            while (at < data.length) {
                int n = in.read(data, at, data.length - at);
                if (n < 0) break;
                at += n;
            }
        } catch (IOException e) {
            return null;
        }
        if (data.length < 8 || data[0] != 'G' || data[1] != 'S' || data[2] != 'R' || data[3] != 'T') return null;
        int w = (data[4] & 0xFF) | ((data[5] & 0xFF) << 8), h = (data[6] & 0xFF) | ((data[7] & 0xFF) << 8);
        if (w <= 0 || h <= 0 || data.length < 8 + w * h * 3) return null;
        int[] argb = new int[w * h];
        boolean flat = true;
        for (int i = 0, p = 8; i < argb.length; ++i, p += 3) {
            argb[i] = 0xFF000000 | ((data[p] & 0xFF) << 16) | ((data[p + 1] & 0xFF) << 8) | (data[p + 2] & 0xFF);
            flat &= argb[i] == argb[0];
        }
        // One flat colour says nothing: older engines wrote all-black ones,
        // and magenta ones from frames the graphics card refused.
        if (flat) return null;
        return Bitmap.createBitmap(argb, w, h, Bitmap.Config.ARGB_8888);
    }

    private void drawStates(RectF area) {
        float gap = 14 * u;
        float tw = (area.width() - gap * 2) / 3, th = (area.height() - gap * 2) / 3;
        SimpleDateFormat format = new SimpleDateFormat("d MMM HH:mm", Locale.getDefault());
        for (int i = 0; i < 9; ++i) {
            int slot = i + 1;
            float l = area.left + (i % 3) * (tw + gap), t = area.top + (i / 3) * (th + gap);
            float rr = l + tw, b = t + th;
            boolean marked = snap.slot == slot;
            long time = snap.slots[i];
            panel(l, t, rr, b, PANEL, 16 * u);
            Bitmap bm = thumb(slot);
            float btnH = Math.min(58 * u, th * 0.3f);
            if (bm != null) {
                // Fit the picture above the buttons.
                float ah = b - t - btnH - 16 * u, aw = rr - l - 16 * u;
                float scale = Math.min(aw / bm.getWidth(), ah / bm.getHeight());
                float pw = bm.getWidth() * scale, ph = bm.getHeight() * scale;
                float px = l + (rr - l - pw) / 2, py = t + 8 * u + (ah - ph) / 2;
                src.set(0, 0, bm.getWidth(), bm.getHeight());
                r.set(px, py, px + pw, py + ph);
                pixels.setAlpha(255);
                canvasRef.drawBitmap(bm, src, r, pixels);
                panel(l + 8 * u, t + 8 * u, l + 8 * u + 230 * u, t + 50 * u, 0xCC0A1620, 10 * u);
            }
            String head = "Slot " + slot + (time > 0 ? "  " + format.format(new Date(time * 1000L)) : "");
            label(head, l + 18 * u, t + 38 * u, 24 * u, marked ? GOLD : INK, true, Paint.Align.LEFT, rr - l - 30 * u);
            if (time <= 0)
                label("Empty", (l + rr) / 2, (t + b - btnH) / 2 + 14 * u, 28 * u, DIM, false, Paint.Align.CENTER, 0);
            if (marked) outline(l, t, rr, b, GOLD, 16 * u, 4 * u);
            hit(l, t, rr, b - btnH - 8 * u, "slot", slot);
            float bw = (rr - l - 3 * 8 * u) / 2, bt = b - btnH - 8 * u;
            String saveKey = "save" + slot, loadKey = "load" + slot;
            button(l + 8 * u, bt, l + 8 * u + bw, b - 8 * u, armed.equals(saveKey) ? "Overwrite?" : "Save",
                    "slotsave", slot, armed.equals(saveKey), true);
            button(rr - 8 * u - bw, bt, rr - 8 * u, b - 8 * u, armed.equals(loadKey) ? "Load now?" : "Load",
                    "slotload", slot, armed.equals(loadKey), time > 0);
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
                dragRegion = psyArea.contains(x, y) ? 1 : contentArea.contains(x, y) ? 2 : 0;
                return true;
            case MotionEvent.ACTION_MOVE:
                if (!dragging && Math.hypot(x - downX, y - downY) > slop) dragging = true;
                if (dragging) {
                    if (dragRegion == 1) {
                        psyScroll = Math.max(0, Math.min(psyScrollMax, psyScroll - (x - lastX)));
                        invalidate();
                    } else if (dragRegion == 2) {
                        contentScroll = Math.max(0, Math.min(contentScrollMax, contentScroll - (y - lastY)));
                        invalidate();
                    }
                }
                lastX = x;
                lastY = y;
                return true;
            case MotionEvent.ACTION_UP:
                if (!dragging) tap(x, y);
                return true;
            default:
                return true;
        }
    }

    private void tap(float x, float y) {
        Hit found = null;
        for (int i = hits.size() - 1; i >= 0; --i)
            if (hits.get(i).r.contains(x, y)) { found = hits.get(i); break; }
        if (found == null || snap == null) return;
        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        long now = System.currentTimeMillis();
        String armKey = "";
        switch (found.kind) {
            case "tab":
                tab = found.arg;
                contentScroll = 0;
                break;
            case "hero":
                itemHero = found.arg;
                tab = TAB_ITEMS;
                contentScroll = 0;
                break;
            case "itemhero":
                itemHero = found.arg;
                contentScroll = 0;
                break;
            case "cast":
                if (!snap.field) { say("Cast when you can walk around"); break; }
                host.action("cast", found.arg);
                break;
            case "heal": {
                Psy p = null;
                for (Psy each : snap.heals) if (each.id == found.arg) p = each;
                if (p == null) break;
                if (!snap.field) { say("Heal when you can walk around", false); break; }
                if (!p.ok) { say("Nobody has the PP for " + p.name, false); break; }
                if (p.all) { host.action("heal", p.id | (9 << 16)); break; }
                pickKind = "heal";
                pickArg = p.id;
                pickTitle = p.name + ": who?";
                break;
            }
            case "item": {
                if (!snap.field) { say("Use items when you can walk around", false); break; }
                int slot = found.arg & 0xF, user = (found.arg >> 4) & 0xF, item = (found.arg >> 12) & 0x1FF;
                String name = "Item";
                Hero holder = hero(user);
                if (holder != null) for (Item it : holder.items) if (it.slot == slot) name = it.name;
                if ((found.arg & (1 << 22)) != 0) {
                    host.action("use", slot | (user << 4) | (9 << 8) | (item << 12));
                    break;
                }
                pickKind = "use";
                pickArg = slot | (user << 4) | (item << 12);
                pickTitle = name + ": who?";
                break;
            }
            case "pick":
                if (pickKind.equals("heal")) host.action("heal", pickArg | (found.arg << 16));
                else if (pickKind.equals("use")) host.action("use", pickArg | (found.arg << 8));
                pickKind = "";
                break;
            case "pickcancel":
                pickKind = "";
                break;
            case "save":
                host.action("save", found.arg);
                say("Saving slot " + found.arg);
                break;
            case "quickload":
                if (armed.equals("quickload")) { host.action("load", found.arg); say("Loading slot " + found.arg); }
                else armKey = "quickload";
                break;
            case "slot":
                host.action("slot", found.arg);
                break;
            case "slotsave":
                if (snap.slots[found.arg - 1] > 0 && !armed.equals("save" + found.arg)) {
                    armKey = "save" + found.arg;
                } else {
                    host.action("save", found.arg);
                    host.action("slot", found.arg);
                    say("Saving slot " + found.arg);
                }
                break;
            case "slotload":
                if (armed.equals("load" + found.arg)) {
                    host.action("load", found.arg);
                    host.action("slot", found.arg);
                    say("Loading slot " + found.arg);
                } else {
                    armKey = "load" + found.arg;
                }
                break;
            case "ff":
                host.action("ff", 0);
                break;
            case "menu":
                host.action("menu", 0);
                break;
            default:
                break;
        }
        armed = armKey;
        armedUntil = armKey.isEmpty() ? 0 : now + 3000;
        invalidate();
    }

    private void say(String message) { say(message, true); }

    private void say(String message, boolean ok) {
        flash = message;
        flashOk = ok;
        flashUntil = System.currentTimeMillis() + (ok ? 1800 : 2400);
    }
}
