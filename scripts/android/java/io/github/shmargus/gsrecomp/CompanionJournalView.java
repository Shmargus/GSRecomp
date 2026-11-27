package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

final class CompanionJournalView extends LinearLayout {
    enum Page { Djinn, Treasure }

    private final CompanionSkin skin;
    private final TextView djinnButton, treasureButton, area, progress;
    private final DjinnTrackerView djinn;
    private final ScrollView treasure;
    private final LinearLayout rows;

    CompanionJournalView(Context context, CompanionSkin skin, Consumer<Page> select, IntConsumer element) {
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
        djinn = new DjinnTrackerView(context, skin, element);
        addView(djinn, -1, -1);
        treasure = new ScrollView(context);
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

    void djinn(DjinnTrackerView.Snapshot data, int element) {
        djinn.show(data, element);
    }

    void treasure(String name, String count, String[] labels) {
        if (!name.contentEquals(area.getText())) treasure.scrollTo(0, 0);
        skin.text(area, name, true);
        skin.text(progress, count, false);
        rows.removeAllViews();
        for (String label : labels) {
            TextView row = skin.label(getContext(), 16, false);
            skin.text(row, label, false);
            row.setPadding(0, 0, 0, CompanionSkin.dp(getContext(), 6));
            rows.addView(row);
        }
    }
}
