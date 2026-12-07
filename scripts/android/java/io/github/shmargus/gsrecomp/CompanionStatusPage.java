package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;

// One hero's Status page, as the stock page shows it, drawn into a column by the battle panel's
// Status list and the Party panel's Status page. The words and names are companion_party.h
// status_page and status_names; HP, PP and conditions come with the caller's hero.
final class CompanionStatusPage {
    // The page's words before its Psynergy, Djinn and Items, and a Djinni's states.
    static final int WORDS = 30, DJINNI_SET = 0, DJINNI_STANDBY = 1, DJINNI_RECOVERING = 2;
    static final int EQUIPPED = 1, BROKEN = 2;

    private final LinearLayout page;
    private final Context context;
    private final CompanionSkin skin;
    private final CompanionBattlePanel.Art art;
    private final int scale;

    private CompanionStatusPage(LinearLayout page, CompanionSkin skin, int scale, CompanionBattlePanel.Art art) {
        this.page = page;
        this.context = page.getContext();
        this.skin = skin;
        this.scale = scale;
        this.art = art;
    }

    // Lv and Exp, HP and PP, the four stats, per element Lv, Power, Resist and Djinn, the conditions,
    // then The Lost Age's Psynergy, Djinn and Items pages in the same column.
    static void build(LinearLayout page, CompanionSkin skin, int scale, CompanionBattlePanel.Art art, int[] d,
                      String[] names, int hp, int maxHp, int pp, int maxPp, int[] icons) {
        new CompanionStatusPage(page, skin, scale, art).build(d, names, hp, maxHp, pp, maxPp, icons);
    }

    private void build(int[] d, String[] names, int hp, int maxHp, int pp, int maxPp, int[] icons) {
        if (d.length < WORDS || names.length < 12) return;
        // names after the class: Attack, Defense, Agility, Luck, Lv, Power, Resist, Djinn, Exp, Normal, Unable to fight.
        pair(names[5] + " " + d[1], names[9] + " " + d[2]);
        pair(CompanionKit.meter(skin.hp, hp, maxHp), CompanionKit.meter(skin.pp, pp, maxPp));
        pair(names[1] + " " + d[3], names[2] + " " + d[4]);
        pair(names[3] + " " + d[5], names[4] + " " + d[6]);
        // A column per element under its orb; Lv and Djinn rows only when known and drawn.
        LinearLayout orbs = line();
        orbs.setPadding(0, 4 * scale, 0, 0);
        orbs.addView(new Space(context), new LinearLayout.LayoutParams(0, 1, 2));
        for (int e = 0; e < 4; e++) {
            LinearLayout cell = line();
            cell.setGravity(Gravity.CENTER);
            ImageView picture = picture();
            draw(picture, orb(e));
            cell.addView(picture, new LinearLayout.LayoutParams(8 * scale, 8 * scale));
            orbs.addView(cell, new LinearLayout.LayoutParams(0, -2, 1));
        }
        page.addView(orbs, -1, -2);
        for (int row = 0; row < 4; row++) {
            String[] cells = new String[4];
            boolean any = false;
            for (int e = 0; e < 4; e++) {
                int at = 7 + 5 * e, value = d[at + row];
                boolean shown = row == 1 || row == 2 || value >= 0;
                cells[e] = !shown ? "" : row == 3 ? value + "/" + d[at + 4] : String.valueOf(value);
                any |= shown;
            }
            if (!any) continue;
            LinearLayout line = line();
            TextView label = text(Gravity.START);
            set(label, names[5 + row], false);
            line.addView(label, new LinearLayout.LayoutParams(0, -2, 2));
            for (int e = 0; e < 4; e++) {
                TextView value = text(Gravity.CENTER);
                set(value, cells[e], false);
                value.setContentDescription(skin.elements[e] + " " + cells[e]); // the orb above is not read
                line.addView(value, new LinearLayout.LayoutParams(0, -2, 1));
            }
            page.addView(line, -1, -2);
        }
        // The conditions' icons, as the stock page; Normal without any. Unable to fight stands for
        // the down icon (16) where the cartridge's icons are not read.
        boolean down = CompanionBattlePanel.Conditions.downWord(art, hp, true);
        LinearLayout state = line();
        state.setGravity(Gravity.CENTER_VERTICAL);
        state.setPadding(0, 4 * scale, 0, 0);
        if (down || icons.length == 0) {
            TextView word = text(Gravity.START);
            set(word, down ? names[11] : names[10], false);
            word.setPadding(0, 0, 4 * scale, 0);
            state.addView(word, -2, -2);
        }
        if (icons.length > 0) {
            CompanionBattlePanel.Conditions view = new CompanionBattlePanel.Conditions(context, scale, art);
            view.show(icons);
            state.addView(view, -2, -2);
        }
        page.addView(state, -1, -2);
        int psynergy = d[WORDS - 3], djinn = d[WORDS - 2], items = d[WORDS - 1];
        if (psynergy < 0 || djinn < 0 || items < 0 || d.length < WORDS + 3 * psynergy + 2 * djinn + 4 * items ||
                names.length < 12 + psynergy + djinn + items) return;
        int at = WORDS, name = 12;
        heading(skin.psynergy, psynergy);
        for (int i = 0; i < psynergy; i++, at += 3)
            entry(art == null ? null : art.psynergy.get(d[at + 1]), false, names[name++],
                    d[at + 2] < 0 ? "" : d[at + 2] + " " + skin.pp, CompanionSkin.WHITE, false);
        heading(skin.djinn, djinn);
        for (int i = 0; i < djinn; i++, at += 2) {
            int element = d[at] / 20, kind = d[at + 1];
            entry(orb(element), true, names[name++], kind == DJINNI_SET ? skin.set :
                    kind == DJINNI_STANDBY ? skin.standby : skin.recovering, kind == DJINNI_SET ?
                    CompanionSkin.WHITE : kind == DJINNI_STANDBY ? CompanionSkin.RED : CompanionSkin.YELLOW, false);
        }
        heading(skin.items, items);
        for (int i = 0; i < items; i++, at += 4) {
            int flags = d[at + 3];
            String count = String.valueOf(d[at + 2]);
            entry(art == null ? null : art.items.get(d[at + 1]), false, names[name++],
                    (flags & EQUIPPED) != 0 ? count + " [E]" : count, CompanionSkin.WHITE, (flags & BROKEN) != 0);
        }
    }

    // Two values side by side.
    private void pair(String left, String right) {
        LinearLayout line = line();
        for (String value : new String[] {left, right}) {
            TextView view = text(Gravity.START);
            set(view, value, false);
            line.addView(view, new LinearLayout.LayoutParams(0, -2, 1));
        }
        page.addView(line, -1, -2);
    }

    private void heading(String title, int count) {
        TextView view = text(Gravity.START);
        view.setPadding(0, 6 * scale, 0, 2 * scale);
        set(view, title, true);
        view.setAccessibilityHeading(true);
        page.addView(view, -1, -2);
        if (count != 0) return;
        TextView none = text(Gravity.START);
        set(none, skin.none, false);
        page.addView(none, -1, -2);
    }

    // A page row: its icon, the name, which wraps, and a value at the end.
    private void entry(Bitmap icon, boolean orb, String name, String value, int ink, boolean broken) {
        LinearLayout row = line();
        row.setGravity(Gravity.CENTER_VERTICAL);
        ImageView picture = picture();
        draw(picture, icon);
        if (orb) picture.setPadding(4 * scale, 4 * scale, 4 * scale, 4 * scale);
        if (broken) picture.setForeground(new CompanionBattlePanel.Broken(scale));
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(CompanionBattlePanel.Art.SMALL_ICON * scale,
                CompanionBattlePanel.Art.SMALL_ICON * scale);
        size.gravity = Gravity.CENTER;
        row.addView(picture, size);
        TextView label = text(Gravity.START);
        label.setPadding(4 * scale, 0, 4 * scale, 0);
        skin.text(label, name, ink);
        if (broken) label.setContentDescription(name + ", " + skin.broken); // the stroke on the icon is not read
        row.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
        TextView end = text(Gravity.END);
        skin.text(end, value, ink);
        row.addView(end, -2, -2);
        page.addView(row, -1, -2);
    }

    // The element's orb from the font, in the game's colours when they are known.
    private Bitmap orb(int element) {
        return skin.glyph(1 + element, art == null ? null : art.orbColours);
    }

    private LinearLayout line() {
        LinearLayout view = new LinearLayout(context);
        view.setBaselineAligned(false);
        view.setMotionEventSplittingEnabled(false);
        return view;
    }

    private TextView text(int gravity) {
        TextView view = skin.label(context, 8, false);
        view.setTextSize(TypedValue.COMPLEX_UNIT_PX, 8 * scale);
        view.setGravity(gravity);
        return view;
    }

    private void set(TextView view, String value, boolean gold) {
        if (view.isActivated() == gold && value.contentEquals(view.getText())) return;
        view.setActivated(gold);
        skin.text(view, value, gold);
    }

    private ImageView picture() {
        ImageView view = new ImageView(context);
        view.setScaleType(ImageView.ScaleType.FIT_XY);
        view.setImportantForAccessibility(ImageView.IMPORTANT_FOR_ACCESSIBILITY_NO); // its name is beside it
        return view;
    }

    private void draw(ImageView view, Bitmap picture) {
        BitmapDrawable next = picture == null ? null : new BitmapDrawable(context.getResources(), picture);
        if (next != null) next.setFilterBitmap(false);
        view.setImageDrawable(next);
    }
}
