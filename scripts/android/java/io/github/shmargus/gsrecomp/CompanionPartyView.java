package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;
import java.util.Arrays;
import java.util.function.IntConsumer;

final class CompanionPartyView extends ScrollView {
    static final class Member {
        static final int INVENTORY_SLOTS = 15;
        private static final int HERBS_OFFSET = 7;
        private static final int SPELLS_OFFSET = HERBS_OFFSET + INVENTORY_SLOTS;
        private static final int RECORD_SIZE = SPELLS_OFFSET + 32;
        final int id, cureIndex;
        final boolean canReceiveHeal, canCastCure;
        final int[] herbs, shortcuts;
        final String herbName;
        final String[] bag;
        final String name, hp, pp, psynergy;

        Member(String name, int[] records, int index, String[] bags, String psynergy, String herbName) {
            int at = index * RECORD_SIZE;
            this.herbs = Arrays.copyOfRange(records, at + HERBS_OFFSET, at + SPELLS_OFFSET);
            this.shortcuts = Arrays.copyOfRange(records, at + SPELLS_OFFSET, at + RECORD_SIZE);
            this.herbName = herbName;
            this.name = name;
            id = records[at];
            int currentHp = records[at + 1], maxHp = records[at + 2];
            hp = currentHp + "/" + maxHp;
            canReceiveHeal = currentHp > 0 && currentHp < maxHp;
            int currentPp = records[at + 3], cureCost = records[at + 6];
            pp = currentPp + "/" + records[at + 4];
            cureIndex = records[at + 5];
            canCastCure = cureIndex >= 0 && cureCost >= 0 && currentPp >= cureCost;
            this.bag = Arrays.copyOfRange(bags, index * INVENTORY_SLOTS, (index + 1) * INVENTORY_SLOTS);
            this.psynergy = psynergy;
        }
    }

    private final CompanionSkin skin;
    private final IntConsumer selectMember;
    private final TextView empty, prompt;
    private final LinearLayout targetBar;
    private final int touchSlop;
    private float downX, downY;
    private boolean dragged;
    private Member[] members = {};
    private int selectedId = -1, field;
    private Member targeting;
    private static final int CURE = -1;
    private int herbSlot;
    private static native void requestAction(int field, int member, int target, int herbSlot, int count);
    private static native void requestFieldSpell(int field, int member, int spell);
    private final TableLayout table;

    CompanionPartyView(Context context, CompanionSkin skin, IntConsumer selectMember) {
        super(context);
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();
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
        targetBar = new LinearLayout(context);
        targetBar.setGravity(Gravity.CENTER_VERTICAL);
        prompt = skin.label(context, 18, false);
        targetBar.addView(prompt, new LinearLayout.LayoutParams(0, -2, 1));
        TextView cancel = skin.label(context, 18, true);
        skin.text(cancel, skin.cancel, false);
        onTap(cancel, v -> endTargeting());
        targetBar.addView(cancel);
        targetBar.setVisibility(GONE);
        panel.addView(targetBar);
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
        onTap(row, v -> {
            int id = (Integer) v.getTag();
            if (targeting == null) selectMember.accept(id);
            else {
                int count = herbSlot == CURE ? 0 : targeting.herbs[herbSlot];
                requestAction(field, targeting.id, id, herbSlot, count);
                endTargeting();
            }
        });
        // Show both lists from the first line, including when a character has many equipped items.
        TableRow details = new TableRow(c);
        details.setGravity(Gravity.TOP);
        int inset = CompanionSkin.dp(c, 8);
        LinearLayout items = new LinearLayout(c);
        items.setOrientation(LinearLayout.VERTICAL);
        items.setPadding(inset, inset, inset, inset);
        details.addView(items);
        LinearLayout spells = new LinearLayout(c);
        spells.setOrientation(LinearLayout.VERTICAL);
        spells.setPadding(inset, inset, inset, inset);
        TableRow.LayoutParams cell = new TableRow.LayoutParams();
        cell.span = 2;
        details.addView(spells, cell);
        table.addView(details);
    }

    // ScrollView only intercepts when its content can move. A drag on a short
    // target list must cancel the child click even when the panel is already at its end.
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            downX = e.getX();
            downY = e.getY();
            dragged = false;
        } else {
            for (int i = 0; i < e.getHistorySize(); i++)
                dragged |= moved(e.getHistoricalX(i), e.getHistoricalY(i));
            dragged |= e.getPointerCount() > 1 || moved(e.getX(), e.getY());
        }
        return super.dispatchTouchEvent(e);
    }

    private void onTap(View view, OnClickListener listener) {
        view.setOnClickListener(listener);
        view.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() != MotionEvent.ACTION_UP || !dragged) return false;
            // Cancel only a child that still owns the gesture. Scroll containers
            // receive their regular release, including fling velocity.
            MotionEvent cancelEvent = MotionEvent.obtain(e);
            cancelEvent.setAction(MotionEvent.ACTION_CANCEL);
            v.onTouchEvent(cancelEvent);
            cancelEvent.recycle();
            return true;
        });
    }

    private boolean moved(float x, float y) {
        return Math.abs(x - downX) > touchSlop || Math.abs(y - downY) > touchSlop;
    }

    private void endTargeting() {
        targeting = null;
        show(members, selectedId, field);
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE && targeting != null && targetBar != null) endTargeting();
    }

    private TextView actionButton(Member member, String label, int slot) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        onTap(button, v -> {
            if (!isShown() || field == 0 || selectedId != member.id) return;
            targeting = member;
            herbSlot = slot;
            skin.text(prompt, (slot == CURE ? label : member.herbName) + "   " + skin.chooseTarget, true);
            show(members, selectedId, field);
            scrollTo(0, 0);
        });
        return button;
    }

    private void showItems(LinearLayout items, Member member, boolean hasHealTarget) {
        // A stat change between touch-down and release must preserve the button.
        String key = member.id + "/" + field + "/" + hasHealTarget + "/" + Arrays.toString(member.herbs) + Arrays.toString(member.bag);
        if (key.equals(items.getTag())) return;
        items.setTag(key);
        items.removeAllViews();
        addListText(items, skin.items);
        for (int slot = 0; slot < member.bag.length; slot++) {
            String label = member.bag[slot];
            if (label.isEmpty()) continue;
            if (field != 0 && member.herbs[slot] > 0) {
                TextView herb = actionButton(member, label, slot);
                setAvailable(herb, hasHealTarget);
                items.addView(herb);
            } else addListText(items, label);
        }
        if (items.getChildCount() == 1) addListText(items, skin.none);
    }

    private TextView fieldSpellButton(Member member, String label, int spell) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        int session = field;
        onTap(button, v -> {
            if (v.isShown() && field == session && selectedId == member.id) requestFieldSpell(session, member.id, spell);
        });
        setAvailable(button, spell > 0);
        return button;
    }

    private void showSpells(LinearLayout list, Member member, boolean hasHealTarget) {
        boolean canChoose = field != 0;
        boolean cureAvailable = member.canCastCure && hasHealTarget;
        // Reuse controls across HP/PP updates so an in-progress touch keeps its owner.
        String key = member.id + "/" + field + "/" + member.cureIndex + "/" + cureAvailable + "/" +
                Arrays.toString(member.shortcuts) + member.psynergy;
        if (key.equals(list.getTag())) return;
        list.setTag(key);
        list.removeAllViews();
        String[] spells = member.psynergy.split("\n");
        StringBuilder text = new StringBuilder(skin.psynergy);
        for (int i = 0; i < spells.length; i++) {
            if (canChoose && (i == member.cureIndex || member.shortcuts[i] != 0)) {
                if (text.length() > 0) addListText(list, text.toString());
                text.setLength(0);
                if (i == member.cureIndex) {
                    TextView cure = actionButton(member, spells[i], CURE);
                    setAvailable(cure, cureAvailable);
                    list.addView(cure);
                } else {
                    list.addView(fieldSpellButton(member, spells[i], member.shortcuts[i]));
                }
            } else {
                if (text.length() > 0) text.append('\n');
                text.append(spells[i].isEmpty() ? skin.none : spells[i]);
            }
        }
        if (text.length() > 0) addListText(list, text.toString());
    }

    private void addListText(LinearLayout list, String value) {
        TextView label = skin.label(getContext(), 18, false);
        skin.text(label, value, false);
        list.addView(label);
    }

    void show(Member[] members, int selectedId, int field) {
        if (this.field != field || this.selectedId != selectedId) {
            dragged = true;
            targeting = null;
        }
        this.members = members;
        this.selectedId = selectedId;
        this.field = field;
        boolean hasHealTarget = false;
        for (Member member : members) hasHealTarget |= member.canReceiveHeal;
        if (targeting != null) {
            boolean available = false;
            for (Member m : members) {
                if (m.id == targeting.id)
                    available = herbSlot == CURE ? m.canCastCure :
                            m.herbs[herbSlot] == targeting.herbs[herbSlot];
            }
            if (!available || !hasHealTarget) {
                targeting = null;
                dragged = true;
            }
        }
        targetBar.setVisibility(targeting != null ? VISIBLE : GONE);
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
            if (!Integer.valueOf(member.id).equals(row.getTag())) dragged = true;
            row.setTag(member.id);
            row.setSelected(selected);
            setAvailable(row, targeting == null || member.canReceiveHeal);
            setText((TextView) row.getChildAt(0), member.name, selected);
            setText((TextView) row.getChildAt(1), member.hp, false);
            setText((TextView) row.getChildAt(2), member.pp, false);
            boolean expanded = selected && targeting == null;
            details.setVisibility(expanded ? VISIBLE : GONE);
            if (expanded) {
                showItems((LinearLayout) details.getChildAt(0), member, hasHealTarget);
                showSpells((LinearLayout) details.getChildAt(1), member, hasHealTarget);
            }
        }
    }

    private static void setAvailable(View view, boolean available) {
        view.setEnabled(available);
        view.setAlpha(available ? 1f : .5f);
    }

    private void setText(TextView label, String value, boolean gold) {
        if (gold != label.isActivated() || !value.contentEquals(label.getText())) {
            label.setActivated(gold);
            skin.text(label, value, gold);
        }
    }
}
