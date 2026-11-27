package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.function.IntConsumer;

// Both placements display the same game-session snapshot, using the target's density and theme.
final class DjinnTrackerView extends LinearLayout {
    static final class Snapshot {
        final String title;
        final String[] elements, names, locations;

        Snapshot(String title, String[] elements, String[] names, String[] locations) {
            this.title = title;
            this.elements = elements;
            this.names = names;
            this.locations = locations;
        }
    }

    private final CompanionSkin skin;
    private final TextView heading;
    private final TextView[] elements = new TextView[4];
    private final ScrollView list;
    private final LinearLayout entries;
    private int displayedElement = -1;

    DjinnTrackerView(Context context, CompanionSkin skin, IntConsumer select) {
        super(context);
        this.skin = skin;
        setOrientation(VERTICAL);
        setFocusable(false);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);

        // Keep the element choices reachable at the end of a long list. On a
        // shallow pane (or with large text), the controls can scroll as well.
        ScrollView controls = new ScrollView(context) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                if (displayedElement >= 0 && MeasureSpec.getMode(heightSpec) == MeasureSpec.AT_MOST) {
                    heightSpec = MeasureSpec.makeMeasureSpec(MeasureSpec.getSize(heightSpec) / 2,
                            MeasureSpec.AT_MOST);
                }
                super.onMeasure(widthSpec, heightSpec);
            }
        };
        controls.setFocusable(false);
        addView(controls, LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        LinearLayout choices = new LinearLayout(context);
        choices.setOrientation(VERTICAL);
        int margin = dp(16);
        choices.setPadding(margin, margin, margin, dp(4));
        controls.addView(choices);
        heading = skin.label(context, 22, false);
        heading.setAccessibilityHeading(true);
        choices.addView(heading);

        for (int first = 0; first < elements.length; first += 2) {
            LinearLayout row = new LinearLayout(context);
            choices.addView(row);
            for (int col = 0; col < 2; ++col) {
                final int element = first + col;
                TextView button = skin.label(context, 16, true);
                LinearLayout.LayoutParams cell = new LinearLayout.LayoutParams(0, -2, 1);
                cell.topMargin = dp(6);
                if (col > 0) cell.setMarginStart(dp(8));
                row.addView(button, cell);
                button.setVisibility(INVISIBLE);
                elements[element] = button;
                button.setOnClickListener(v -> {
                    if (isAttachedToWindow()) select.accept(element);
                });
            }
        }
        entries = new LinearLayout(context);
        entries.setOrientation(LinearLayout.VERTICAL);
        entries.setPadding(margin, 0, margin, margin);
        list = new ScrollView(context);
        list.setFocusable(false);
        list.addView(entries);
        addView(list, new LayoutParams(LayoutParams.MATCH_PARENT, 0, 1));
    }

    void show(Snapshot data, int selected) {
        if (data == null) return;
        skin.text(heading, data.title, false);
        for (int i = 0; i < elements.length; ++i) {
            TextView button = elements[i];
            button.setVisibility(VISIBLE);
            skin.text(button, data.elements[i], i == selected);
            button.setSelected(i == selected);
        }
        entries.removeAllViews();
        if (selected < 0) return;
        int perElement = data.names.length / elements.length;
        for (int i = selected * perElement; i < (selected + 1) * perElement; ++i) {
            TextView name = skin.label(getContext(), 17, false);
            name.setPadding(0, dp(12), 0, 0);
            skin.text(name, data.names[i], true);
            entries.addView(name);
            TextView location = skin.label(getContext(), 15, false);
            skin.text(location, data.locations[i], false);
            location.setPadding(0, dp(2), 0, dp(10));
            entries.addView(location);
            View divider = new View(getContext());
            divider.setBackgroundColor(skin.palette[4]);
            entries.addView(divider, -1, dp(1));
        }
        if (displayedElement != selected) list.scrollTo(0, 0);
        displayedElement = selected;
    }

    private int dp(int value) {
        return Math.round(getResources().getDisplayMetrics().density * value);
    }
}
