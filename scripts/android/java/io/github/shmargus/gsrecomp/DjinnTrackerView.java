package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Rect;
import android.view.Gravity;
import android.widget.CheckBox;
import android.widget.GridLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.function.IntConsumer;

final class DjinnTrackerView extends LinearLayout {
    private static native void requestShowAll(boolean enabled);

    static final class Snapshot {
        final String title;
        final String[] elements, choices, details, locations;
        final boolean showAll;
        final int perElement;

        Snapshot(String title, String[] elements, String[] choices, String[] details, String[] locations, boolean showAll) {
            this.title = title;
            this.elements = elements;
            this.choices = choices;
            this.details = details;
            this.locations = locations;
            this.showAll = showAll;
            perElement = choices.length / elements.length;
        }
    }

    private final CompanionSkin skin;
    private final IntConsumer select;
    private final TextView heading, name, location;
    private final CheckBox showAll;
    private final GridLayout elements, entries;
    private final CompanionScrollView list;
    private Snapshot data;
    private int selected, columns;
    private boolean revealClue;

    DjinnTrackerView(Context context, CompanionSkin skin, IntConsumer select) {
        super(context);
        this.skin = skin;
        this.select = select;
        setOrientation(VERTICAL);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);

        // Keep the clue in sight while browsing the grid. On a shallow pane
        // the header can scroll too, leaving room to choose another Djinni.
        ScrollView controls = new ScrollView(context) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                if (MeasureSpec.getMode(heightSpec) == MeasureSpec.AT_MOST)
                    heightSpec = MeasureSpec.makeMeasureSpec(MeasureSpec.getSize(heightSpec) * 2 / 3,
                            MeasureSpec.AT_MOST);
                super.onMeasure(widthSpec, heightSpec);
            }

            @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
                super.onLayout(changed, l, t, r, b);
                if (revealClue) {
                    scrollTo(0, name.getTop());
                    revealClue = false;
                }
            }
        };
        controls.setFocusable(false);
        addView(controls, -1, -2);
        LinearLayout header = new LinearLayout(context);
        header.setOrientation(VERTICAL);
        int inset = CompanionSkin.dp(context, 8);
        header.setPadding(inset, 0, inset, inset);
        controls.addView(header);
        LinearLayout summary = new LinearLayout(context);
        summary.setGravity(Gravity.CENTER_VERTICAL);
        header.addView(summary);
        heading = skin.label(context, 20, false);
        heading.setAccessibilityHeading(true);
        summary.addView(heading, new LayoutParams(0, -2, 1));
        showAll = new CheckBox(context);
        showAll.setFocusable(false);
        showAll.setTextSize(16);
        showAll.setTextColor(skin.palette[1]);
        showAll.setButtonTintList(ColorStateList.valueOf(skin.palette[1]));
        showAll.setMinHeight(CompanionSkin.dp(context, 48));
        skin.text(showAll, skin.showAll, false);
        showAll.setEnabled(false);
        showAll.setOnClickListener(v -> requestShowAll(showAll.isChecked()));
        summary.addView(showAll);
        elements = new GridLayout(context);
        header.addView(elements);
        name = skin.label(context, 18, false);
        name.setAccessibilityHeading(true);
        name.setPadding(inset, inset, inset, 0);
        header.addView(name);
        location = skin.label(context, 16, false);
        location.setPadding(inset, 0, inset, 0);
        header.addView(location);
        list = new CompanionScrollView(context);
        list.setFocusable(false);
        entries = new GridLayout(context);
        entries.setPadding(inset, 0, inset, inset);
        list.addView(entries);
        addView(list, new LayoutParams(-1, 0, 1));
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        // Element names, counts and the Djinn share equal-width touch targets.
        int width = MeasureSpec.getSize(widthSpec) - entries.getPaddingLeft() - entries.getPaddingRight();
        int cell = Math.round(104 * getResources().getDisplayMetrics().scaledDensity);
        int count = Math.max(1, Math.min(4, width / Math.max(1, cell)));
        if (columns != count) {
            columns = count;
            buildChoices();
        }
        super.onMeasure(widthSpec, heightSpec);
    }

    private TextView button(GridLayout grid, int index) {
        TextView button = skin.label(getContext(), 16, true);
        int across = grid.getColumnCount();
        GridLayout.LayoutParams cell = new GridLayout.LayoutParams(
                GridLayout.spec(index / across), GridLayout.spec(index % across, GridLayout.FILL, 1f));
        cell.width = 0;
        grid.addView(button, cell);
        return button;
    }

    private void buildChoices() {
        if (columns == 0 || data == null) return;
        elements.removeAllViews();
        entries.removeAllViews();
        revealClue = true;
        elements.setColumnCount(columns >= 3 ? 4 : columns);
        entries.setColumnCount(columns);
        for (int i = 0; i < data.elements.length; i++) {
            final int element = i;
            button(elements, i).setOnClickListener(v -> {
                if (selected / data.perElement != element) select.accept(element * data.perElement);
            });
        }
        for (int i = 0; i < data.perElement; i++) {
            final int index = i;
            list.onTap(button(entries, i), v -> select.accept(selected - selected % data.perElement + index));
        }
        renderChoices(true);
    }

    void show(Snapshot next, int slot) {
        if (next == null) return;
        boolean rebuild = data == null || data.perElement != next.perElement;
        boolean moved = slot != selected;
        if (data != next) {
            skin.text(heading, next.title, false);
            showAll.setEnabled(true);
            showAll.setChecked(next.showAll);
        }
        data = next;
        selected = slot;
        revealClue |= moved || !CompanionSkin.shown(data.details[slot]).contentEquals(name.getText())
                || !data.locations[slot].contentEquals(location.getText());
        skin.row(name, data.details[slot], true);
        skin.text(location, data.locations[slot], false);
        if (rebuild) buildChoices();
        else renderChoices(moved);
    }

    private void renderChoices(boolean reveal) {
        if (entries.getChildCount() == 0) return;
        int element = selected / data.perElement;
        for (int i = 0; i < data.elements.length; i++) {
            TextView button = (TextView)elements.getChildAt(i);
            button.setSelected(i == element);
            skin.text(button, data.elements[i], i == element);
        }
        for (int i = 0; i < data.perElement; i++) {
            int slot = element * data.perElement + i;
            TextView button = (TextView)entries.getChildAt(i);
            button.setContentDescription((i + 1) + ". " + data.details[slot]);
            button.setSelected(slot == selected);
            skin.row(button, data.choices[slot], slot == selected);
        }
        if (!reveal) return;
        TextView chosen = (TextView)entries.getChildAt(selected % data.perElement);
        chosen.post(() -> {
            if (chosen.isShown() && chosen.isSelected())
                chosen.requestRectangleOnScreen(new Rect(0, 0, chosen.getWidth(), chosen.getHeight()), true);
        });
    }
}
