package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.widget.LinearLayout;
import android.view.Gravity;
import android.widget.TextView;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

final class CompanionJournalView extends LinearLayout {
    enum Page { Djinn, Treasure }

    static final class Treasure {
        final int location, selected;
        final String area, progress;
        final String[] labels;
        final int[] keys;

        Treasure(int location, String area, String progress, String[] labels, int[] keys, int selected) {
            this.location = location;
            this.area = area;
            this.progress = progress;
            this.labels = labels;
            this.keys = keys;
            this.selected = selected;
        }
    }

    private static native void browseTreasure(boolean visible);

    private final CompanionSkin skin;
    private final TextView djinnButton, treasureButton, area, progress;
    private final DjinnTrackerView djinn;
    private final CompanionScrollView treasure;
    private final LinearLayout rows;

    CompanionJournalView(Context context, CompanionSkin skin, Consumer<Page> select, IntConsumer slot) {
        super(context);
        this.skin = skin;
        setOrientation(VERTICAL);
        LinearLayout choices = new LinearLayout(context);
        addView(choices, -1, -2);
        djinnButton = skin.label(context, 16, true);
        treasureButton = skin.label(context, 16, true);
        choices.addView(djinnButton, new LayoutParams(0, -2, 1));
        choices.addView(treasureButton, new LayoutParams(0, -2, 1));
        djinnButton.setOnClickListener(v -> select.accept(Page.Djinn));
        treasureButton.setOnClickListener(v -> select.accept(Page.Treasure));
        djinn = new DjinnTrackerView(context, skin, slot);
        addView(djinn, -1, -1);
        treasure = new CompanionScrollView(context) {
            @Override public void onVisibilityAggregated(boolean visible) {
                super.onVisibilityAggregated(visible);
                browseTreasure(visible);
            }
        };
        addView(treasure, -1, -1);
        LinearLayout list = new LinearLayout(context);
        list.setOrientation(VERTICAL);
        int inset = CompanionSkin.dp(context, 12);
        list.setPadding(inset, inset, inset, inset);
        treasure.addView(list);
        area = skin.label(context, 22, false);
        area.setAccessibilityHeading(true);
        list.addView(area);
        progress = skin.label(context, 17, false);
        progress.setPadding(0, 0, 0, inset);
        list.addView(progress);
        rows = new LinearLayout(context);
        rows.setOrientation(VERTICAL);
        list.addView(rows);
    }

    void page(Page page) {
        boolean showDjinn = page == Page.Djinn;
        djinnButton.setSelected(showDjinn);
        treasureButton.setSelected(!showDjinn);
        skin.text(djinnButton, skin.djinn, showDjinn);
        skin.text(treasureButton, skin.treasure, !showDjinn);
        djinn.setVisibility(showDjinn ? VISIBLE : GONE);
        treasure.setVisibility(showDjinn ? GONE : VISIBLE);
    }

    void djinn(DjinnTrackerView.Snapshot data, int slot) {
        djinn.show(data, slot);
    }

    void treasure(Treasure data) {
        if (data == null) return;
        if (!data.area.contentEquals(area.getText())) treasure.scrollTo(0, 0);
        skin.text(area, data.area, true);
        skin.text(progress, data.progress, false);
        rows.removeAllViews();
        for (int i = 0; i < data.keys.length; i++) {
            int key = data.keys[i];
            boolean chosen = key != 0 && Math.abs(key) == data.selected;
            TextView row = skin.label(getContext(), 16, key > 0);
            String label = data.labels[i];
            if (key > 0) {
                label += "  (" + skin.map + ")";
                row.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                // The row names the Map snapshot its finger went down on, as the Map's own rows do.
                int[] touched = {0, 0};
                treasure.onTap(row, () -> {
                    touched[0] = CompanionView.mapSnapshot;
                    touched[1] = CompanionTouch.hostTurn();
                }, () -> touched[0] = 0, v -> {
                    boolean pressed = touched[0] != 0;
                    int seen = pressed ? touched[0] : CompanionView.mapSnapshot; // a screen reader's click
                    touched[0] = 0;
                    if (seen != 0 && !CompanionTouch.hostOwnsInput() && (!pressed || CompanionTouch.sameHostTurn(touched[1])))
                        CompanionView.requestMap(seen, data.location, key);
                });
            } else {
                int inset = CompanionSkin.dp(getContext(), 6);
                row.setPadding(0, key == 0 ? inset : 0, 0, inset);
                row.setAccessibilityHeading(key == 0);
            }
            row.setSelected(chosen);
            if (label.startsWith(CompanionSkin.DONE)) skin.row(row, label, chosen);
            else skin.text(row, label, chosen || key > 0);
            rows.addView(row);
        }
    }

    void revealTreasure() {
        treasure.scrollTo(0, 0);
    }
}
