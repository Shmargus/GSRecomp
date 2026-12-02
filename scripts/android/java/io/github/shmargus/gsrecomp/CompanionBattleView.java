package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Rect;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

// Formation positions follow the game's range calculation, even after an enemy falls.
final class CompanionBattleView extends LinearLayout {
    private final CompanionSkin skin;
    private final CompanionScrollView scroll;
    private int cellWidth;

    CompanionBattleView(CompanionScrollView scroll, CompanionSkin skin) {
        super(scroll.getContext());
        this.skin = skin;
        this.scroll = scroll;
        setGravity(Gravity.CENTER_VERTICAL);
        setBaselineAligned(false);
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        // Keep the left/right order when the longest name and HP label fit in each slot.
        int width = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight();
        boolean across = getChildCount() * cellWidth <= width;
        setOrientation(across ? HORIZONTAL : VERTICAL);
        for (int i = 0; i < getChildCount(); i++) {
            LayoutParams slot = (LayoutParams) getChildAt(i).getLayoutParams();
            slot.width = across ? 0 : LayoutParams.MATCH_PARENT;
            slot.weight = across ? 1 : 0;
        }
        super.onMeasure(widthSpec, heightSpec);
    }

    void show(int opening, String[] names, int cursor, int affected, int[] targets, int[] hp) {
        Context c = getContext();
        int pad = CompanionSkin.dp(c, 8);
        removeAllViews();
        cellWidth = CompanionSkin.dp(c, 48);
        boolean hasEnemy = false;
        for (int i = 0; i < names.length; i++) {
            if (names[i].isEmpty()) {
                TextView gap = skin.label(c, 18, false);
                gap.setText("—");
                gap.setGravity(Gravity.CENTER);
                gap.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
                addView(gap);
                continue;
            }
            hasEnemy = true;
            boolean selected = i == cursor;
            LinearLayout slot = new LinearLayout(c);
            slot.setOrientation(VERTICAL);
            slot.setGravity(Gravity.CENTER);
            slot.setMinimumHeight(CompanionSkin.dp(c, 48));
            slot.setPadding(pad, pad, pad, pad);
            slot.setBackground(skin.frame(c, true));
            slot.setSelected(selected);
            int target = targets[i];
            if (target != 0) scroll.onTap(slot, v -> CompanionView.requestBattle(opening, CompanionView.BATTLE_AIM, target));
            addView(slot);

            // Put the range marker above the name so it never displaces a target
            // or forces a three-enemy formation into a list just to fit a check.
            if (affected != 0) {
                TextView mark = skin.label(c, 16, false);
                mark.setGravity(Gravity.CENTER);
                mark.setText("✓");
                mark.setVisibility((affected & (1 << i)) != 0 ? VISIBLE : INVISIBLE);
                slot.addView(mark);
            }
            TextView name = skin.label(c, 18, false);
            name.setGravity(Gravity.CENTER);
            skin.text(name, names[i], selected);
            name.setSelected(selected);
            slot.addView(name);
            if (hp.length == 2 * names.length) {
                int current = hp[2 * i], maximum = hp[2 * i + 1];
                TextView number = skin.label(c, 16, false);
                number.setGravity(Gravity.CENTER);
                skin.text(number, skin.hp + " " + current + "/" + maximum, false);
                slot.addView(number);
                ProgressBar bar = new ProgressBar(c, null, android.R.attr.progressBarStyleHorizontal);
                bar.setProgressTintList(ColorStateList.valueOf(0xffde5145));
                bar.setProgressBackgroundTintList(ColorStateList.valueOf(skin.palette[11]));
                bar.setMax(maximum);
                bar.setProgress(current);
                bar.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
                slot.addView(bar, -1, CompanionSkin.dp(c, 6));
            }
            slot.measure(MeasureSpec.UNSPECIFIED, MeasureSpec.UNSPECIFIED);
            cellWidth = Math.max(cellWidth, slot.getMeasuredWidth());
            if (selected) slot.post(() -> {
                if (slot.isShown()) slot.requestRectangleOnScreen(new Rect(0, 0, slot.getWidth(), slot.getHeight()), true);
            });
        }
        if (!hasEnemy) {
            removeAllViews();
            TextView empty = skin.label(c, 18, false);
            skin.text(empty, skin.none, false);
            addView(empty);
        }
    }
}
