package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.View;
import android.widget.Button;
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

    private static final int PARCHMENT = 0xfff5ead1;
    private static final int GOLD = 0xffffd787;
    private static final int[] ELEMENT_COLORS = {0xffdfbd66, 0xff80c9e7, 0xfff3957b, 0xffc5aff1};
    private final TextView heading;
    private final Button[] elements = new Button[ELEMENT_COLORS.length];
    private final ScrollView list;
    private final LinearLayout entries;
    private int displayedElement = -1;

    DjinnTrackerView(Context context, IntConsumer select) {
        super(context);
        setOrientation(VERTICAL);
        setFocusable(false);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        setBackgroundColor(0xff182131);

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
        heading = label(22, GOLD, true);
        heading.setText("Djinn");
        heading.setAccessibilityHeading(true);
        choices.addView(heading);

        for (int first = 0; first < elements.length; first += 2) {
            LinearLayout row = new LinearLayout(context);
            choices.addView(row);
            for (int col = 0; col < 2; ++col) {
                final int element = first + col;
                Button button = new Button(context);
                button.setFocusable(false);
                button.setAllCaps(false);
                button.setTextSize(16);
                button.setTextColor(PARCHMENT);
                button.setMinWidth(0);
                button.setMinHeight(dp(48));
                button.setPadding(dp(6), dp(4), dp(6), dp(4));
                StateListDrawable states = new StateListDrawable();
                states.addState(new int[]{android.R.attr.state_selected}, surface(0xff38475d, ELEMENT_COLORS[element]));
                states.addState(new int[0], surface(0xff263347, 0xff506079));
                button.setBackground(new RippleDrawable(ColorStateList.valueOf(0x55ffffff), states, null));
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
        heading.setText(data.title);
        for (int i = 0; i < elements.length; ++i) {
            Button button = elements[i];
            button.setVisibility(VISIBLE);
            button.setText(data.elements[i]);
            button.setSelected(i == selected);
        }
        entries.removeAllViews();
        if (selected < 0) return;
        int perElement = data.names.length / elements.length;
        for (int i = selected * perElement; i < (selected + 1) * perElement; ++i) {
            TextView name = label(17, ELEMENT_COLORS[selected], true);
            name.setPadding(0, dp(12), 0, 0);
            name.setText(data.names[i]);
            entries.addView(name);
            TextView location = label(15, PARCHMENT, false);
            location.setText(data.locations[i]);
            location.setPadding(0, dp(2), 0, dp(10));
            entries.addView(location);
            View divider = new View(getContext());
            divider.setBackgroundColor(0xff364357);
            entries.addView(divider, -1, dp(1));
        }
        if (displayedElement != selected) list.scrollTo(0, 0);
        displayedElement = selected;
    }

    private int dp(int value) {
        return Math.round(getResources().getDisplayMetrics().density * value);
    }

    private TextView label(int sp, int color, boolean bold) {
        TextView view = new TextView(getContext());
        view.setTextSize(sp);
        view.setTextColor(color);
        if (bold) view.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        return view;
    }

    private GradientDrawable surface(int color, int outline) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(dp(6));
        shape.setStroke(dp(2), outline);
        return shape;
    }
}
