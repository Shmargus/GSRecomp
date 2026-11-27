package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.Gravity;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;
import java.util.function.IntConsumer;

final class CompanionPartyView extends ScrollView {
    static final class Member {
        final int id;
        final String name, hp, pp, equipment, psynergy;

        Member(String name, int[] records, int at, String equipment, String psynergy) {
            this.name = name;
            id = records[at];
            hp = records[at + 1] + "/" + records[at + 2];
            pp = records[at + 3] + "/" + records[at + 4];
            this.equipment = equipment;
            this.psynergy = psynergy;
        }
    }

    private final CompanionSkin skin;
    private final IntConsumer selectMember;
    private final TextView empty;
    private final TableLayout table;

    CompanionPartyView(Context context, CompanionSkin skin, IntConsumer selectMember) {
        super(context);
        this.skin = skin;
        this.selectMember = selectMember;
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
        int pad = CompanionSkin.dp(c, 8);
        for (int i = 0; i < 3; i++) {
            TextView label = skin.label(c, 18, false);
            label.setPadding(pad, pad, pad, pad);
            if (i > 0) label.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            row.addView(label);
        }
        table.addView(row);
        return row;
    }

    private void addMember() {
        Context c = getContext();
        TableRow row = addRow();
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(CompanionSkin.dp(c, 48));
        row.setBackground(skin.frame(c, true));
        row.setOnClickListener(v -> selectMember.accept((Integer) v.getTag()));
        // Show both lists from the first line, including when a character has many equipped items.
        TableRow details = new TableRow(c);
        details.setGravity(Gravity.TOP);
        int inset = CompanionSkin.dp(c, 8);
        for (int span = 1; span <= 2; span++) {
            TextView list = skin.label(c, 18, false);
            list.setPadding(inset, inset, inset, inset);
            TableRow.LayoutParams cell = new TableRow.LayoutParams();
            cell.span = span; // Equipment under the name, Psynergy across HP and PP.
            details.addView(list, cell);
        }
        table.addView(details);
    }

    void show(Member[] members, int selectedId) {
        empty.setVisibility(members.length == 0 ? VISIBLE : GONE);
        table.setVisibility(members.length == 0 ? GONE : VISIBLE);
        int childCount = 1 + 2 * members.length; // header, then a row and details for each member
        while (table.getChildCount() < childCount) addMember();
        if (table.getChildCount() > childCount)
            table.removeViews(childCount, table.getChildCount() - childCount);
        for (int i = 0; i < members.length; i++) {
            Member member = members[i];
            TableRow row = (TableRow) table.getChildAt(1 + 2 * i);
            TableRow details = (TableRow) table.getChildAt(2 + 2 * i);
            boolean selected = member.id == selectedId;
            row.setTag(member.id);
            row.setSelected(selected);
            setText((TextView) row.getChildAt(0), member.name, selected);
            setText((TextView) row.getChildAt(1), member.hp, false);
            setText((TextView) row.getChildAt(2), member.pp, false);
            details.setVisibility(selected ? VISIBLE : GONE);
            if (selected) {
                setText((TextView) details.getChildAt(0), skin.equipment + "\n" +
                        (member.equipment.isEmpty() ? skin.none : member.equipment), false);
                setText((TextView) details.getChildAt(1), skin.psynergy + "\n" +
                        (member.psynergy.isEmpty() ? skin.none : member.psynergy), false);
            }
        }
    }

    private void setText(TextView label, String value, boolean gold) {
        if (gold != label.isActivated() || !value.contentEquals(label.getText())) {
            label.setActivated(gold);
            skin.text(label, value, gold);
        }
    }
}
