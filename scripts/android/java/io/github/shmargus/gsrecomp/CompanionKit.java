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

// The drawing helpers the battle, Party and Town panels share: lines, text in the game font at the
// panel's integer scale, pictures drawn without filtering, and rows of equal cells.
final class CompanionKit {
    private CompanionKit() {}

    static LinearLayout line(Context c) {
        LinearLayout view = new LinearLayout(c);
        view.setBaselineAligned(false);
        view.setMotionEventSplittingEnabled(false);
        return view;
    }

    static LinearLayout column(Context c) {
        LinearLayout view = line(c);
        view.setOrientation(LinearLayout.VERTICAL);
        return view;
    }

    // Game-font text at `size` times the font's 8 pixels; a control is a framed cell at least `touch` high.
    static TextView text(CompanionSkin skin, Context c, int size, boolean control, int touch) {
        TextView view = skin.label(c, 8, control);
        view.setTextSize(TypedValue.COMPLEX_UNIT_PX, 8 * size);
        if (control) {
            view.setBackground(skin.new Cell(8 * size, true));
            view.setPadding(6 * size, 2 * size, 6 * size, 2 * size);
            view.setMinHeight(touch);
        }
        return view;
    }

    static void say(CompanionSkin skin, TextView view, String value, boolean gold) {
        skin.text(view, value, gold);
        view.setActivated(gold);
    }

    // As say(), skipped when the view already shows it.
    static void set(CompanionSkin skin, TextView view, String value, boolean gold) {
        if (view.isActivated() == gold && value.contentEquals(view.getText())) return;
        say(skin, view, value, gold);
    }

    static ImageView picture(Context c) {
        ImageView view = new ImageView(c);
        view.setScaleType(ImageView.ScaleType.FIT_XY);
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); // its name is beside it
        return view;
    }

    static LinearLayout.LayoutParams centred(int side, int scale) {
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(side * scale, side * scale);
        size.gravity = Gravity.CENTER;
        return size;
    }

    static void draw(ImageView view, Bitmap picture) {
        BitmapDrawable shown = (BitmapDrawable) view.getDrawable();
        if ((shown == null ? null : shown.getBitmap()) == picture) return;
        BitmapDrawable next = picture == null ? null : new BitmapDrawable(view.getResources(), picture);
        if (next != null) next.setFilterBitmap(false);
        view.setImageDrawable(next);
    }

    // Rows of equal cells in order, each row as tall as its content or (`stretch`) an equal share.
    // A Space is a gap `gap` pixels wide. A short last row's cells keep the size of the others.
    static void fill(LinearLayout group, View[] cells, int columns, boolean stretch, int gap) {
        group.removeAllViews();
        LinearLayout row = null;
        for (int i = 0; i < cells.length; i++) {
            if (i % columns == 0) {
                row = line(group.getContext());
                group.addView(row, stretch ? new LinearLayout.LayoutParams(-1, 0, 1) : new LinearLayout.LayoutParams(-1, -2));
            }
            boolean space = cells[i] instanceof Space;
            row.addView(cells[i], space ? new LinearLayout.LayoutParams(gap, -1) : new LinearLayout.LayoutParams(0, -1, 1));
        }
        for (int i = cells.length; row != null && i % columns != 0; i++)
            row.addView(new Space(group.getContext()), new LinearLayout.LayoutParams(0, -1, 1));
    }
}
