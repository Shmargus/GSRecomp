package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.Gravity;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;

final class CompanionPartyView extends ScrollView {
    private final CompanionSkin skin;
    private final TextView empty;
    private final TableLayout table;

    CompanionPartyView(Context context, CompanionSkin skin) {
        super(context);
        this.skin = skin;
        LinearLayout panel = new LinearLayout(context);
        panel.setOrientation(LinearLayout.VERTICAL);
        int inset = CompanionSkin.dp(context, 8);
        panel.setPadding(inset, inset, inset, inset);
        addView(panel);
        empty = skin.label(context, 18, false);
        skin.text(empty, skin.noParty, false);
        panel.addView(empty);
        // Keep whole names and stat pairs readable when a hinge leaves a narrow pane.
        HorizontalScrollView columns = new HorizontalScrollView(context);
        columns.setFillViewport(true);
        panel.addView(columns);
        table = new TableLayout(context);
        table.setStretchAllColumns(true);
        columns.addView(table);
        TableRow header = addRow();
        skin.text((TextView) header.getChildAt(1), skin.hp, true);
        skin.text((TextView) header.getChildAt(2), skin.pp, true);
        header.setAccessibilityHeading(true);
    }

    private TableRow addRow() {
        Context c = getContext();
        TableRow row = new TableRow(c);
        int pad = CompanionSkin.dp(c, 4);
        for (int i = 0; i < 3; i++) {
            TextView label = skin.label(c, 18, false);
            label.setPadding(pad, pad, pad, pad);
            if (i > 0) label.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            row.addView(label);
        }
        table.addView(row);
        return row;
    }

    void show(String[] names, int[] stats) {
        empty.setVisibility(names.length == 0 ? VISIBLE : GONE);
        table.setVisibility(names.length == 0 ? GONE : VISIBLE);
        while (table.getChildCount() > names.length + 1) table.removeViewAt(table.getChildCount() - 1);
        for (int i = 0; i < names.length; i++) {
            TableRow row = i + 1 == table.getChildCount() ? addRow() : (TableRow) table.getChildAt(i + 1);
            int at = 4 * i;
            setCell(row, 0, names[i]);
            setCell(row, 1, stats[at] + "/" + stats[at + 1]);
            setCell(row, 2, stats[at + 2] + "/" + stats[at + 3]);
        }
    }

    private void setCell(TableRow row, int column, String value) {
        TextView label = (TextView) row.getChildAt(column);
        if (!value.contentEquals(label.getText())) skin.text(label, value, false);
    }
}
