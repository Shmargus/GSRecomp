package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Rect;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

// Both battle tabs move the same stock menu cursor. A new menu gets a fresh opening.
final class CompanionBattleChoices extends LinearLayout {
    static final int COMMAND = 5;
    private final CompanionSkin skin;
    private final CompanionScrollView scroll;
    private final TextView heading;
    private int opening, kind;

    CompanionBattleChoices(CompanionScrollView scroll, CompanionSkin skin) {
        super(scroll.getContext());
        this.scroll = scroll;
        this.skin = skin;
        setOrientation(VERTICAL);
        heading = skin.label(getContext(), 18, false);
        heading.setAccessibilityHeading(true);
        addView(heading);
        setVisibility(GONE);
    }

    void heading(String actor) {
        // Values from companion_battle_list::Kind.
        String label;
        switch (kind) {
            case 1: label = skin.psynergy; break;
            case 2: label = skin.items; break;
            case 3: label = skin.djinn; break;
            case 4: label = skin.summon; break;
            default: label = "";
        }
        if (!actor.isEmpty()) label = label.isEmpty() ? actor : actor + " · " + label;
        heading.setVisibility(label.isEmpty() ? GONE : VISIBLE);
        if (!label.contentEquals(heading.getText())) skin.text(heading, label, false);
    }

    void show(int kind, int cursor, int opening, String[] names) {
        this.kind = kind;
        if (opening != this.opening) {
            scroll.cancelTap();
            this.opening = opening;
            removeViews(1, getChildCount() - 1);
            Context c = getContext();
            for (int i = 0; i < names.length; i++) {
                TextView row = skin.label(c, 18, true);
                int index = i;
                int action = kind == COMMAND ? CompanionView.BATTLE_ACCEPT : CompanionView.BATTLE_AIM;
                scroll.onTap(row, v -> {
                    if (this.opening == opening && v.isShown()) CompanionView.requestBattle(opening, action, index);
                });
                addView(row);
            }
        }
        setVisibility(cursor >= 0 && names.length > 0 ? VISIBLE : GONE);
        for (int i = 0; i < names.length; ++i) {
            TextView row = (TextView) getChildAt(i + 1);
            boolean selected = i == cursor;
            if (row.isSelected() != selected || !names[i].contentEquals(row.getText())) {
                row.setSelected(selected);
                skin.text(row, names[i], selected);
            }
        }
    }

    void reveal(int cursor) {
        View row = getChildAt(1 + cursor);
        if (row != null && isShown()) row.post(() -> {
            if (row.isSelected() && row.isShown())
                row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true);
        });
    }
}
