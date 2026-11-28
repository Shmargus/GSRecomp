package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Rect;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

// The game owns targeting. These rows follow its cursor without taking input focus.
final class CompanionBattleView extends CompanionScrollView {
    private final CompanionSkin skin;
    private final LinearLayout rows;
    private static native void requestTarget(int target);

    CompanionBattleView(Context context, CompanionSkin skin) {
        super(context);
        this.skin = skin;
        rows = new LinearLayout(context);
        rows.setOrientation(LinearLayout.VERTICAL);
        int inset = CompanionSkin.dp(context, 8);
        rows.setPadding(inset, inset, inset, inset);
        addView(rows);
    }

    void show(String[] names, int cursor, int affected, int[] targets, int[] hp) {
        Context c = getContext();
        int pad = CompanionSkin.dp(c, 8);
        rows.removeAllViews();
        if (names.length == 0) {
            TextView empty = skin.label(c, 18, false);
            skin.text(empty, skin.none, false);
            rows.addView(empty);
        }
        for (int i = 0; i < names.length; i++) {
            boolean selected = i == cursor;
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setMinimumHeight(CompanionSkin.dp(c, 48));
            row.setPadding(2 * pad, pad, 2 * pad, pad);
            row.setBackground(skin.frame(c, true));
            row.setSelected(selected);
            int target = targets[i];
            if (target != 0) onTap(row, v -> requestTarget(target));
            rows.addView(row);

            LinearLayout line = new LinearLayout(c);
            line.setGravity(Gravity.CENTER_VERTICAL);
            row.addView(line);
            if (affected != 0) {
                TextView mark = skin.label(c, 18, false);
                mark.setText("✓");
                mark.setPadding(0, 0, pad, 0);
                mark.setVisibility((affected & (1 << i)) != 0 ? VISIBLE : INVISIBLE);
                line.addView(mark);
            }
            TextView name = skin.label(c, 18, false);
            skin.text(name, names[i], selected);
            name.setSelected(selected);
            line.addView(name, new LinearLayout.LayoutParams(0, -2, 1));
            if (hp.length == 2 * names.length) {
                int current = hp[2 * i], maximum = hp[2 * i + 1];
                TextView number = skin.label(c, 16, false);
                number.setPadding(pad, 0, 0, 0);
                skin.text(number, skin.hp + " " + current + "/" + maximum, false);
                line.addView(number);
                ProgressBar bar = new ProgressBar(c, null, android.R.attr.progressBarStyleHorizontal);
                bar.setProgressTintList(ColorStateList.valueOf(0xffde5145));
                bar.setProgressBackgroundTintList(ColorStateList.valueOf(skin.palette[11]));
                bar.setMax(maximum);
                bar.setProgress(current);
                bar.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
                row.addView(bar, -1, CompanionSkin.dp(c, 6));
            }
            if (selected) row.post(() -> {
                if (row.isShown()) row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true);
            });
        }
    }
}
