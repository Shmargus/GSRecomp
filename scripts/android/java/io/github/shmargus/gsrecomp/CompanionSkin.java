package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.style.ReplacementSpan;
import android.text.style.ScaleXSpan;
import android.view.Gravity;
import android.widget.Button;
import android.widget.TextView;

// The same indexed tiles and proportional advances supplied to the host menu.
// One atlas per game. TextViews retain plain text for wrapping and accessibility.
final class CompanionSkin {
    static final int GOLD = 0xffedc24d;
    final int[] palette;
    final String map, journal, settings, volume, mute, party, hp, pp, noParty;
    final String settingsMenu, display, back, companionScreen, showFps, sharpPixels, vsync, viewSize, aspectRatio;
    final String djinn, treasure, items, none, psynergy, chooseTarget, cancel, monsters, summon, chooseHero, hpRecovery, revive, curePoison, poisoned;
    final String give, howMany, swapFor, equipItem, yes, no, equip, remove, replaces, locked, locksWhenEquipped;
    final String set, standby, recovering, trade;
    final String changeOrder, choosePair, swapWith, frontLine, reserves, done, psynergyShortcuts, cast;
    final String recover, wounded, downed, ppRecovery, oneAlly, use, noRecovery;
    final String tapToContinue, tapToConfirm, agility, luck, broken, giveTo, status;
    final String liveMap, browseDoorways, showAll, equipment, attack, defense, repair, coins, fieldPuzzleHints;
    // The Town panel's tab, row reasons (CompanionTownPanel's REASON order from Bag full), verdicts and questions,
    // and Repair's line for a hero with nothing broken; the Sanctum's reason, the inn's and a donation's questions.
    final String town, bagFull, tooFewCoins, refused, undamaged, unrepairable, cannotEquip, canEquip, stillWant,
            equipNow, sellFor, repairFor, carried, ok, nothingToRepair, carryMore, needsNoHealing, stayFor, donateFor;
    // A party card's level prefix, and the Map's three chart controls (spoken descriptions).
    final String level, centerOnParty, zoomOut, zoomIn;
    final String[] elements;
    // Text inks: white, the cursor's gold and the game's red 0x001F and yellow 0x03FF.
    static final int WHITE = 0, GOLDEN = 1, RED = 2, YELLOW = 3;
    private final Bitmap atlas, gold, red, yellow;
    private final byte[] advances, tiles;
    private final boolean[] printable = new boolean[256];
    // "→", which the ROM's menu font lacks: drawn in the skin as tile 256, the atlases' extra row, at the
    // text's own pixel scale and in its ink, so it never falls to the TextView's font. ARROW_INK: the stroke (ink 1),
    // its shadow (ink 3) one pixel down and right as the font's '-' and '>' have it.
    static final char ARROW = '\u2192';
    private static final int ARROW_TILE = 256, ARROW_ADVANCE = 8;
    private static final String[] ARROW_INK = {"", "...1", "....1", "111111", "....1", "...1"};
    private final Paint pixels = new Paint();

    static int[] colors(short[] raw) {
        int[] result = new int[raw.length];
        for (int i = 0; i < raw.length; i++) {
            int c = raw[i];
            int r = ((c & 31) * 255 + 15) / 31;
            int g = (((c >> 5) & 31) * 255 + 15) / 31;
            int b = (((c >> 10) & 31) * 255 + 15) / 31;
            result[i] = 0xff000000 | r << 16 | g << 8 | b;
        }
        return result;
    }

    // A label's text: native's translation of the English key for the cartridge's language, or the key.
    private static String text(String english) { return CompanionGame.translate(english); }

    CompanionSkin(byte[] tiles, byte[] widths, short[] raw) {
        map = text("Map");
        journal = text("Journal");
        settings = text("Settings");
        volume = text("Volume");
        mute = text("Mute");
        party = text("Party");
        hp = text("HP");
        pp = text("PP");
        noParty = text("No party members");
        settingsMenu = text("Settings Menu");
        display = text("Display");
        back = text("< Back");
        companionScreen = text("Companion screen");
        showFps = text("Show FPS");
        sharpPixels = text("Sharp pixels");
        vsync = text("V-Sync");
        viewSize = text("View size");
        aspectRatio = text("Aspect ratio");
        djinn = text("Djinn");
        treasure = text("Treasure");
        items = text("Items") + "   [E] " + text("equipped");
        none = text("(none)");
        psynergy = text("Psynergy");
        chooseTarget = text("Use it on whom?");
        cancel = text("Cancel");
        monsters = text("Monsters");
        summon = text("Summon");
        chooseHero = text("Choose your hero.");
        hpRecovery = text("HP recovery");
        revive = text("Revive");
        curePoison = text("Cure poison");
        poisoned = text("Poisoned");
        give = text("Give");
        howMany = text("How many?");
        swapFor = text("Swap it for what?");
        equipItem = text("Equip this item?");
        yes = text("Yes");
        no = text("No");
        equip = text("Equip");
        remove = text("Remove");
        replaces = text("Replaces %s");
        locked = text("Locked");
        locksWhenEquipped = text("Locks when equipped");
        set = text("Set");
        standby = text("Standby");
        recovering = text("Recovering");
        elements = new String[]{text("Venus"), text("Mercury"), text("Mars"), text("Jupiter")};
        trade = text("Trade");
        changeOrder = text("Change order");
        choosePair = text("Choose two members to swap.");
        swapWith = text("Swap %s with whom?");
        frontLine = text("Front line");
        reserves = text("Reserves");
        done = text("Done");
        psynergyShortcuts = text("Psynergy shortcuts");
        cast = text("Cast");
        recover = text("Recover");
        wounded = text("Wounded");
        downed = text("Downed");
        ppRecovery = text("PP recovery");
        oneAlly = text("One ally");
        use = text("Use");
        noRecovery = text("No recovery available");
        liveMap = text("Live map");
        browseDoorways = text("Browse doorways");
        showAll = text("Show all");
        equipment = text("Equipment");
        attack = text("Attack");
        defense = text("Defense");
        repair = text("Repair");
        coins = text("Coins");
        fieldPuzzleHints = text("Field puzzle hints");
        tapToContinue = text("Tap to continue");
        tapToConfirm = text("Tap again to confirm");
        agility = text("Agility");
        luck = text("Luck");
        broken = text("Broken");
        giveTo = text("Give it to whom?");
        status = text("Status");
        town = text("Town");
        bagFull = text("Bag full");
        tooFewCoins = text("Not enough coins");
        refused = text("We don't buy those");
        undamaged = text("Not damaged");
        unrepairable = text("Can't be repaired");
        cannotEquip = text("Can't equip");
        canEquip = text("Can equip");
        stillWant = text("Still want it?");
        equipNow = text("Equip it now?");
        sellFor = text("Sell for %s?");
        repairFor = text("Repair for %s?");
        carried = text("Carried: %s");
        ok = text("OK");
        nothingToRepair = text("Nothing to repair");
        carryMore = text("Can't carry more");
        needsNoHealing = text("Needs no healing");
        stayFor = text("Stay the night for %s?");
        donateFor = text("%s for %s?");
        level = text("Lv");
        centerOnParty = text("Center on party");
        zoomOut = text("Zoom out");
        zoomIn = text("Zoom in");
        palette = colors(raw);
        advances = widths;
        this.tiles = tiles;
        int[] normal = new int[128 * 136], selected = new int[normal.length]; // was 128 * 128: + the arrow's row
        int[] reds = new int[normal.length], yellows = new int[normal.length];
        int[] inks = colors(new short[] {0x001F, 0x03FF});
        for (int tile = 0; tile <= ARROW_TILE; tile++) {
            for (int p = 0; p < 64; p++) {
                int ink = tile == ARROW_TILE ? arrowInk(p % 8, p / 8) : (tiles[tile * 32 + p / 2] >> ((p & 1) * 4)) & 15;
                if (ink == 0 || (tile >= 32 && ink != 1 && ink != 3)) continue;
                int at = ((tile / 16) * 8 + p / 8) * 128 + (tile % 16) * 8 + p % 8;
                normal[at] = palette[ink];
                selected[at] = ink == 1 ? GOLD : palette[ink];
                reds[at] = ink == 1 ? inks[0] : palette[ink];
                yellows[at] = ink == 1 ? inks[1] : palette[ink];
                if (tile < 256) printable[tile] = true;
            }
        }
        printable[' '] = true;
        atlas = Bitmap.createBitmap(normal, 128, 136, Bitmap.Config.ARGB_8888);
        gold = Bitmap.createBitmap(selected, 128, 136, Bitmap.Config.ARGB_8888);
        red = Bitmap.createBitmap(reds, 128, 136, Bitmap.Config.ARGB_8888);
        yellow = Bitmap.createBitmap(yellows, 128, 136, Bitmap.Config.ARGB_8888);
        pixels.setFilterBitmap(false);
    }

    // The arrow tile's ink at (x, y): 1 on the stroke, 3 on its shadow, else 0.
    private static int arrowInk(int x, int y) {
        if (on(x, y)) return 1;
        return x > 0 && y > 0 && on(x - 1, y - 1) ? 3 : 0;
    }

    private static boolean on(int x, int y) { return y < ARROW_INK.length && x < ARROW_INK[y].length() && ARROW_INK[y].charAt(x) == '1'; }

    static int dp(Context c, int n) {
        return Math.round(c.getResources().getDisplayMetrics().density * n);
    }

    private void tile(Canvas c, Bitmap source, int code, Rect from, Rect to) {
        int x = (code % 16) * 8, y = (code / 16) * 8;
        from.set(x, y, x + 8, y + 8);
        c.drawBitmap(source, from, to, pixels);
    }

    // One 8x8 tile of the font, such as an element's orb (1 + element), in `colours`
    // by index (16, 0 transparent) or else the window's.
    Bitmap glyph(int code, int[] colours) {
        if (colours == null) return Bitmap.createBitmap(atlas, (code % 16) * 8, (code / 16) * 8, 8, 8);
        int[] picture = new int[64];
        for (int p = 0; p < 64; p++) picture[p] = colours[(tiles[code * 32 + p / 2] >> ((p & 1) * 4)) & 15];
        return Bitmap.createBitmap(picture, 8, 8, Bitmap.Config.ARGB_8888);
    }

    // The longest word's width, in the font's own pixels.
    int wordWidth(String value) {
        int longest = 0, width = 0;
        for (int i = 0; i < value.length(); i++) {
            char code = value.charAt(i);
            if (code == ' ') width = 0;
            else if (code == '\u00a0') width += advances[0] & 255; // a no-break space joins its word
            else width += hasGlyph(code) ? advance(code) : 8;
            longest = Math.max(longest, width);
        }
        return longest;
    }

    // A cell of the battle panel. Its owner sets how it is marked.
    final class Cell extends Drawable {
        private final int edge;
        private final boolean border;
        private final Rect src = new Rect(), dst = new Rect();
        private boolean chosen, framed, underlined;
        Cell(int edge, boolean border) {
            this.edge = edge;
            this.border = border;
        }
        void mark(boolean chosen, boolean framed, boolean underlined) {
            if (this.chosen == chosen && this.framed == framed && this.underlined == underlined) return;
            this.chosen = chosen;
            this.framed = framed;
            this.underlined = underlined;
            invalidateSelf();
        }
        @Override public void draw(Canvas c) {
            boolean pressed = false;
            for (int state : getState()) pressed |= state == android.R.attr.state_pressed;
            drawFrame(c, getBounds(), palette[pressed || chosen ? 10 : 7], border || framed || pressed, edge, src, dst);
            if (!underlined) return;
            Rect b = getBounds();
            pixels.setColor(GOLD);
            c.drawRect(b.left + edge / 2f, b.bottom - edge / 2f, b.right - edge / 2f, b.bottom - edge / 4f, pixels);
            pixels.setColor(0xffffffff);
        }
        @Override public boolean isStateful() { return true; }
        @Override protected boolean onStateChange(int[] state) { invalidateSelf(); return true; }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter filter) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    private void piece(Canvas c, int n, int l, int t, int r, int b, Rect src, Rect dst) {
        dst.set(l, t, r, b);
        tile(c, atlas, n, src, dst);
    }

    private void drawFrame(Canvas c, Rect b, int face, boolean border, int edge, Rect src, Rect dst) {
        pixels.setColor(face);
        c.drawRect(b, pixels);
        pixels.setColor(0xffffffff);
        if (!border) return;
        int e = Math.min(edge, Math.min(b.width(), b.height()) / 2);
        int l = b.left, t = b.top, r = b.right, bottom = b.bottom;
        piece(c,16,l,t,l+e,t+e,src,dst);
        piece(c,18,r-e,t,r,t+e,src,dst);
        piece(c,19,l,bottom-e,l+e,bottom,src,dst);
        piece(c,21,r-e,bottom-e,r,bottom,src,dst);
        piece(c,17,l+e,t,r-e,t+e,src,dst);
        piece(c,20,l+e,bottom-e,r-e,bottom,src,dst);
        piece(c,22,l,t+e,l+e,bottom-e,src,dst);
        piece(c,23,r-e,t+e,r,bottom-e,src,dst);
    }

    Drawable frame(Context context, boolean selectable) {
        int edge = Math.max(1, dp(context, 1)) * 8;
        return new Drawable() {
            final Rect src = new Rect(), dst = new Rect();
            @Override public void draw(Canvas c) {
                Rect b = getBounds();
                int face = palette[7];
                boolean border = true;
                if (selectable) {
                    border = false;
                    for (int state : getState()) {
                        if (state == android.R.attr.state_selected || state == android.R.attr.state_focused) {
                            face = palette[state == android.R.attr.state_selected ? 10 : 4];
                            border = true;
                        }
                        if (state == android.R.attr.state_pressed) {
                            face = palette[10];
                            border = true;
                            break;
                        }
                    }
                }
                drawFrame(c, b, face, border, edge, src, dst);
            }
            @Override public boolean isStateful() { return selectable; }
            @Override protected boolean onStateChange(int[] state) { invalidateSelf(); return true; }
            @Override public void setAlpha(int alpha) {}
            @Override public void setColorFilter(ColorFilter filter) {}
            @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
        };
    }

    TextView label(Context context, int sp, boolean control) {
        TextView v;
        if (control) {
            Button button = new Button(context);
            button.setAllCaps(false);
            button.setMinWidth(0);
            button.setStateListAnimator(null);
            button.setLetterSpacing(0);
            v = button;
        } else {
            v = new TextView(context);
        }
        v.setTextColor(palette[1]);
        v.setTextSize(sp);
        v.setIncludeFontPadding(false);
        v.setGravity(control ? Gravity.CENTER : Gravity.START | Gravity.CENTER_VERTICAL);
        if (control) {
            v.setFocusable(false);
            v.setMinHeight(dp(context, 48));
            v.setPadding(dp(context, 8), dp(context, 5), dp(context, 8), dp(context, 5));
            v.setBackground(frame(context, true));
        }
        return v;
    }

    void text(TextView view, String value, boolean selected) {
        text(view, value, selected ? GOLDEN : WHITE);
    }

    void text(TextView view, String value, int ink) {
        Bitmap face = ink == GOLDEN ? gold : ink == RED ? red : ink == YELLOW ? yellow : atlas;
        int scale = Math.max(1, Math.round(view.getTextSize() / 8f));
        SpannableString s = new SpannableString(value);
        float spaceScale = (advances[0] & 255) * scale / view.getPaint().measureText(" ");
        for (int i = 0; i < value.length();) {
            char code = value.charAt(i);
            if (code == ' ' || code == '\u00a0') {
                // Keep a real space (or no-break space) in Android's line breaker, with the game's advance.
                s.setSpan(new ScaleXSpan(spaceScale), i, i + 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                ++i;
            } else if (hasGlyph(code)) {
                int start = i++;
                while (i < value.length() && hasGlyph(value.charAt(i))) ++i;
                s.setSpan(new Word(scale, face), start, i, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            } else {
                ++i; // Let the TextView render an unsupported character or a line break.
            }
        }
        view.setText(s);
    }

    // Native rows mark a done or chosen entry with a leading check, which the game font
    // lacks. The row is drawn in the game's yellow instead, or gold while selected.
    static final String DONE = "✓ ";

    // The text a row shows for a native value: without the done mark.
    static String shown(String value) {
        return value.startsWith(DONE) ? value.substring(DONE.length()) : value;
    }

    void row(TextView view, String value, boolean selected) {
        boolean done = value.startsWith(DONE);
        text(view, done ? value.substring(DONE.length()) : value, selected ? GOLDEN : done ? YELLOW : WHITE);
        // A screen reader hears the done mark the ink stands for, unless the caller describes the row itself.
        CharSequence said = view.getContentDescription();
        if (done && (said == null || said.toString().startsWith(DONE))) view.setContentDescription(value);
        else if (!done && said != null && said.toString().startsWith(DONE)) view.setContentDescription(null);
    }

    private boolean hasGlyph(char code) {
        return code == ARROW || code > ' ' && code <= 255 && printable[code] && advances[code - 32] != 0;
    }

    // A glyph's tile in the atlases and its advance in the font's pixels.
    private static int tileOf(char code) { return code == ARROW ? ARROW_TILE : code; }

    private int advance(char code) { return code == ARROW ? ARROW_ADVANCE : advances[code - 32] & 255; }

    private final class Word extends ReplacementSpan {
        final int scale;
        final Bitmap face;
        final Rect src = new Rect(), dst = new Rect();
        Word(int scale, Bitmap face) {
            this.scale = scale;
            this.face = face;
        }
        @Override public int getSize(Paint paint, CharSequence s, int a, int b, Paint.FontMetricsInt fm) {
            if (fm != null) {
                fm.top = fm.ascent = -8 * scale;
                fm.descent = fm.bottom = scale;
            }
            int width = 0;
            for (int i = a; i < b; ++i) width += advance(s.charAt(i));
            return width * scale;
        }
        @Override public void draw(Canvas c, CharSequence s, int a, int b, float x,
                                   int top, int baseline, int bottom, Paint paint) {
            int left = Math.round(x);
            for (int i = a; i < b; ++i) {
                char code = s.charAt(i);
                dst.set(left, baseline - 8 * scale, left + 8 * scale, baseline);
                tile(c, face, tileOf(code), src, dst);
                left += advance(code) * scale;
            }
        }
    }
}
