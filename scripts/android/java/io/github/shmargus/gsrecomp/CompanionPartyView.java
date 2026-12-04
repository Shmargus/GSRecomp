package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Rect;
import android.view.Gravity;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;
import java.util.Arrays;
import java.util.function.IntConsumer;

final class CompanionPartyView extends CompanionScrollView {
    static final class ShopOffer {
        final int session, recipient, inventorySession, owner, saleHero, slot;
        final String[] rows;
        final int artifact;
        final int[] artifactIds, townChoices;

        ShopOffer(int session, int recipient, String[] rows, int artifact, int[] artifactIds, int[] townChoices,
                  int inventorySession, int owner, int saleHero, int slot) {
            this.session = session;
            this.recipient = recipient;
            this.rows = rows;
            this.artifact = artifact;
            this.artifactIds = artifactIds;
            this.townChoices = townChoices;
            this.inventorySession = inventorySession;
            this.owner = owner;
            this.saleHero = saleHero;
            this.slot = slot;
        }
    }

    static final class Member {
        static final int INVENTORY_SLOTS = 15;
        private static final int ITEMS_OFFSET = 6;
        private static final int SPELLS_OFFSET = ITEMS_OFFSET + INVENTORY_SLOTS;
        private static final int GIVE_OFFSET = SPELLS_OFFSET + 32;
        private static final int RECIPIENTS = 8;
        private static final int GEAR_OFFSET = GIVE_OFFSET + INVENTORY_SLOTS * RECIPIENTS;
        private static final int RATINGS_OFFSET = GEAR_OFFSET + INVENTORY_SLOTS;
        private static final int SHOP_COSTS_OFFSET = RATINGS_OFFSET + INVENTORY_SLOTS;
        static final int FIXED_WORDS = SHOP_COSTS_OFFSET + INVENTORY_SLOTS + 1; // includes the Djinn count
        final int id;
        final int fieldTargets;
        final boolean down;
        final int[] fieldItems, shortcuts, shopCosts, djinn; // djinn: its words, for the record length
        final String[] bag, recoveryText;
        final String name, hp, pp, psynergy, status;

        Member(String name, int[] records, int at, int index, String[] bags, String psynergy, String status,
               String[] names, int firstDjinn, String descriptions) {
            recoveryText = descriptions.split("\n", -1);
            this.fieldItems = Arrays.copyOfRange(records, at + ITEMS_OFFSET, at + SPELLS_OFFSET);
            this.shortcuts = Arrays.copyOfRange(records, at + SPELLS_OFFSET, at + GIVE_OFFSET);
            shopCosts = Arrays.copyOfRange(records, at + SHOP_COSTS_OFFSET, at + SHOP_COSTS_OFFSET + INVENTORY_SLOTS);
            int count = records[at + FIXED_WORDS - 1];
            djinn = Arrays.copyOfRange(records, at + FIXED_WORDS, at + FIXED_WORDS + count);
            this.name = name;
            id = records[at];
            int currentHp = records[at + 1], maxHp = records[at + 2];
            hp = currentHp + "/" + maxHp;
            down = currentHp == 0;
            pp = records[at + 3] + "/" + records[at + 4];
            fieldTargets = records[at + 5];
            this.bag = Arrays.copyOfRange(bags, index * INVENTORY_SLOTS, (index + 1) * INVENTORY_SLOTS);
            this.psynergy = psynergy;
            this.status = status;
        }

        int itemWord(int slot) {
            return fieldItems[slot] & 0xFFFF;
        }

        boolean accepts(int target) {
            return (fieldTargets & target) != 0;
        }
    }

    private final CompanionSkin skin;
    private final IntConsumer selectMember;
    private final TextView empty, prompt, cancel, changeOrder;
    private final LinearLayout targetBar, giveChoices;
    private final LinearLayout shortcutPanel, repairs, shopChoices;
    private ShopOffer shopOffer;
    private final TextView[] shoulderButtons = new TextView[2];
    private int[] shortcutWords = {};
    private String[] shortcutNames = {};
    private int shoulder = -1;
    private boolean inBattle;
    private Member[] orderMembers; // Roster shown in the position picker, null when closed.
    private int orderSlot = -1;

    private static native void requestSwapPositions(int field, int member, int target, int slot, int targetSlot);
    private static native void requestTownChoice(int session, int choice);
    private static native void requestBuyer(int session, int member);
    private static native void requestArtifact(int session, int item);
    private static native void requestShopItem(int session, int member, int slot, int word);
    private Member[] members = {};
    private int selectedId = -1, field;
    // The poisoned bit of companion_party::FieldTarget, for the roster's Poisoned word.
    private static final int POISON_TARGET = 2;

    private static final int SHORTCUT_L = 11, SHORTCUT_R = 12;

    private static native void requestFieldSpell(int field, int member, int spell, int target);
    private final TableLayout table;
    private final HorizontalScrollView columns;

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
        shopChoices = new LinearLayout(context);
        shopChoices.setOrientation(LinearLayout.VERTICAL);
        panel.addView(shopChoices);
        repairs = new LinearLayout(context);
        repairs.setOrientation(LinearLayout.VERTICAL);
        panel.addView(repairs);
        shortcutPanel = new LinearLayout(context);
        shortcutPanel.setOrientation(LinearLayout.VERTICAL);
        addListText(shortcutPanel, skin.psynergyShortcuts);
        LinearLayout shoulders = new LinearLayout(context);
        shortcutPanel.addView(shoulders);
        for (int i = 0; i < shoulderButtons.length; i++) {
            final int side = i;
            shoulderButtons[i] = choiceButton(shoulderName(i), () -> {
                shoulder = side;
                showShortcutChoices();
                show(members, selectedId, field);
                scrollTo(0, 0);
            });
            shoulders.addView(shoulderButtons[i], new LinearLayout.LayoutParams(0, -2, 1));
        }
        shortcutPanel.setVisibility(GONE);
        panel.addView(shortcutPanel);
        targetBar = new LinearLayout(context);
        targetBar.setGravity(Gravity.CENTER_VERTICAL);
        prompt = skin.label(context, 18, false);
        targetBar.addView(prompt, new LinearLayout.LayoutParams(0, -2, 1));
        cancel = skin.label(context, 18, true);
        skin.text(cancel, skin.cancel, false);
        onTap(cancel, v -> endTargeting());
        targetBar.addView(cancel);
        targetBar.setVisibility(GONE);
        panel.addView(targetBar);
        giveChoices = new LinearLayout(context);
        giveChoices.setOrientation(LinearLayout.VERTICAL);
        giveChoices.setVisibility(GONE);
        panel.addView(giveChoices);
        // Keep whole names and stat pairs readable when a hinge leaves a narrow pane.
        columns = new HorizontalScrollView(context);
        columns.setFillViewport(true);
        panel.addView(columns);
        table = new TableLayout(context);
        table.setStretchAllColumns(true);
        columns.addView(table);
        TableRow header = addRow();
        changeOrder = choiceButton(skin.changeOrder, () -> {
            orderMembers = members;
            orderSlot = -1;
            showPositions();
            show(members, selectedId, field);
            scrollTo(0, 0);
        });
        header.removeViewAt(0);
        header.addView(changeOrder, 0);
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
        row.setBackground(skin.frame(c, true));
        onTap(row, v -> {
            int id = (Integer) v.getTag();
            selectMember.accept(id);
            if (field != 0 && selectedId == id) revealMember(id);
        });
        table.addView(new MemberDetails(c));
    }

    // Span the roster so long gear names wrap without moving HP, PP or the spells off screen.
    private final class MemberDetails extends TableRow {
        final TextView status;
        final LinearLayout items, spells;

        MemberDetails(Context c) {
            super(c);
            int inset = CompanionSkin.dp(c, 8);
            LinearLayout panel = new LinearLayout(c);
            panel.setOrientation(LinearLayout.VERTICAL);
            panel.setPadding(inset, inset, inset, inset);
            TableRow.LayoutParams cell = new TableRow.LayoutParams();
            cell.span = 3;
            addView(panel, cell);
            status = skin.label(c, 16, false);
            panel.addView(status);
            LinearLayout lists = new LinearLayout(c);
            panel.addView(lists);
            LinearLayout inventory = new LinearLayout(c);
            inventory.setOrientation(LinearLayout.VERTICAL);
            inventory.setPadding(0, inset, inset, 0);
            lists.addView(inventory, new LinearLayout.LayoutParams(0, -2, 3));
            items = new LinearLayout(c);
            items.setOrientation(LinearLayout.VERTICAL);
            inventory.addView(items);
            spells = new LinearLayout(c);
            spells.setOrientation(LinearLayout.VERTICAL);
            spells.setPadding(0, inset, 0, 0);
            lists.addView(spells, new LinearLayout.LayoutParams(0, -2, 2));
        }
    }

    private void endTargeting() {
        shoulder = -1;
        orderMembers = null;
        show(members, selectedId, field);
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE && targetBar != null && (orderMembers != null || shoulder >= 0)) {
            endTargeting();
        }
    }

    private TextView choiceButton(String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        onTap(button, v -> { if (v.isShown()) action.run(); });
        return button;
    }

    private static String shoulderName(int side) {
        return side == 0 ? "L" : "R";
    }

    void setShortcuts(int[] words, String[] names) {
        if (Arrays.equals(shortcutWords, words) && Arrays.equals(shortcutNames, names)) return;
        shortcutWords = words;
        shortcutNames = names;
        if (shoulder >= 0) {
            cancelTap();
            showShortcutChoices();
        }
    }

    private void showShortcutChoices() {
        setText(prompt, skin.psynergy + " → " + shoulderName(shoulder), true);
        giveChoices.removeAllViews();
        int session = field, side = shoulder;
        boolean twoColumns = getWidth() >= CompanionSkin.dp(getContext(), 420);
        LinearLayout row = giveChoices;
        for (int i = 2; i < shortcutWords.length; i++) {
            if (twoColumns && i % 2 == 0) {
                row = new LinearLayout(getContext());
                giveChoices.addView(row);
            }
            int word = shortcutWords[i];
            TextView choice = choiceButton(shortcutNames[i], () -> {
                if (field != session || shoulder != side) return;
                requestFieldSpell(session, word >>> 10, word & 0x3ff, side == 0 ? SHORTCUT_L : SHORTCUT_R);
                endTargeting();
                scrollTo(0, 0);
            });
            choice.setSelected(word == shortcutWords[shoulder]);
            if (twoColumns) row.addView(choice, new LinearLayout.LayoutParams(0, -2, 1));
            else row.addView(choice);
        }
    }

    private static boolean sameOrder(Member[] before, Member[] after) {
        if (before.length != after.length) return false;
        for (int i = 0; i < before.length; i++) {
            if (before[i].id != after[i].id || !before[i].name.equals(after[i].name)) return false;
        }
        return true;
    }

    private void choosePosition(int slot) {
        if (orderSlot < 0) {
            orderSlot = slot;
        } else {
            if (orderSlot != slot)
                requestSwapPositions(field, orderMembers[orderSlot].id, orderMembers[slot].id, orderSlot, slot);
            orderSlot = -1;
        }
        showPositions();
    }

    private void showPositions() {
        setText(prompt, orderSlot < 0 ? skin.choosePair : String.format(skin.swapWith, orderMembers[orderSlot].name), true);
        giveChoices.removeAllViews();
        Context context = getContext();
        LinearLayout groups = new LinearLayout(context);
        boolean sideBySide = getWidth() >= CompanionSkin.dp(context, 320);
        groups.setOrientation(sideBySide ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        giveChoices.addView(groups);
        for (int first = 0; first < orderMembers.length; first += 4) {
            LinearLayout group = new LinearLayout(context);
            group.setOrientation(LinearLayout.VERTICAL);
            groups.addView(group, sideBySide ? new LinearLayout.LayoutParams(0, -2, 1) :
                    new LinearLayout.LayoutParams(-1, -2));
            addListText(group, first == 0 ? skin.frontLine : skin.reserves);
            for (int i = first; i < Math.min(first + 4, orderMembers.length); i++) {
                int slot = i;
                TextView button = choiceButton((i + 1) + ". " + orderMembers[i].name, () -> choosePosition(slot));
                button.setSelected(i == orderSlot);
                group.addView(button);
            }
        }
    }

    @Override protected void onSizeChanged(int w, int h, int oldWidth, int oldHeight) {
        super.onSizeChanged(w, h, oldWidth, oldHeight);
        if (orderMembers != null && w != oldWidth) {
            cancelTap();
            showPositions();
        }
    }

    void setShopOffer(ShopOffer offer, Member[] party) {
        if (shopOffer == offer) return;
        boolean entering = shopOffer == null || shopOffer.rows.length == 0;
        boolean moved = entering || offer.session != shopOffer.session || offer.recipient != shopOffer.recipient ||
                offer.saleHero != shopOffer.saleHero || offer.slot != shopOffer.slot || offer.owner != shopOffer.owner ||
                offer.artifact != shopOffer.artifact;
        if (offer.inventorySession != 0 && (shopOffer == null || shopOffer.inventorySession == 0) && offer.owner < 0) {
            cancelTap();
            scrollTo(0, 0);
        }
        shopOffer = offer;
        shopChoices.removeAllViews();
        if (offer.rows.length == 0) return;
        cancelTap();
        if (entering) scrollTo(0, 0);
        addListText(shopChoices, offer.rows[0]);
        if (offer.townChoices.length != 0) {
            for (int i = 0; i < offer.townChoices.length; i++) {
                int choice = offer.townChoices[i];
                String label = offer.rows[i + 1];
                if (choice < 0) {
                    addListText(shopChoices, label);
                    continue;
                }
                TextView row = choiceButton(label, () -> requestTownChoice(offer.session, choice));
                row.setSelected(choice == offer.recipient);
                shopChoices.addView(row);
                if (moved && row.isSelected()) revealSelectedRow(row);
            }
            return;
        }
        if (offer.artifact != 0) {
            addListText(shopChoices, "A · " + skin.chooseHero);
            for (int i = 0; i < offer.artifactIds.length; i++) {
                int item = offer.artifactIds[i];
                TextView row = choiceButton(offer.rows[i + 1], () -> requestArtifact(offer.session, item));
                row.setSelected(item == offer.artifact);
                shopChoices.addView(row);
                if (moved && row.isSelected()) revealSelectedRow(row);
            }
            return;
        }
        if (offer.saleHero >= 0) {
            for (Member member : party) {
                if (offer.owner >= 0 && offer.owner != member.id) continue;
                for (int i = 0; i < member.bag.length; i++) {
                    int slot = i, word = member.itemWord(i), price = member.shopCosts[i];
                    if (word == 0) continue;
                    String label = member.name + " · #" + (slot + 1) + " · " + member.bag[i] + "\n" +
                            (price == 0 ? skin.locked : price + " " + skin.coins + ((word >>> 11) != 0 ? " / 1" : ""));
                    TextView row = choiceButton(label, () -> requestShopItem(offer.inventorySession, member.id, slot, word));
                    setAvailable(row, price != 0);
                    row.setSelected(offer.saleHero == member.id && offer.slot == slot);
                    shopChoices.addView(row);
                    if (moved && row.isSelected()) revealSelectedRow(row);
                }
            }
            return;
        }
        if (offer.session == 0) addListText(shopChoices, "A · " + skin.chooseHero);
        for (int i = 0; i < party.length; i++) {
            String label = offer.rows[i + 1];
            if (label.isEmpty()) continue;
            if (offer.session == 0) {
                addListText(shopChoices, label);
            } else {
                int hero = party[i].id;
                TextView row = choiceButton(label, () -> requestBuyer(offer.session, hero));
                row.setSelected(hero == offer.recipient);
                shopChoices.addView(row);
                if (moved && row.isSelected()) revealSelectedRow(row);
            }
        }
    }

    private void showRepairs(Member[] party) {
        repairs.removeAllViews();
        for (Member member : party) {
            for (int i = 0; i < member.bag.length; i++) {
                int word = member.itemWord(i);
                if ((word & 0x400) == 0) continue;
                int slot = i, cost = member.shopCosts[i];
                String label = member.name + " · " + member.bag[i] + "\n" + skin.repair + " · " +
                        (cost < 0 ? skin.locked : cost + " " + skin.coins);
                if (cost >= 0 && shopOffer != null && shopOffer.inventorySession != 0 && (shopOffer.owner < 0 || shopOffer.owner == member.id)) {
                    int session = shopOffer.inventorySession;
                    repairs.addView(choiceButton(label, () -> requestShopItem(session, member.id, slot, word)));
                } else {
                    addListText(repairs, label);
                }
            }
        }
    }

    // The Party panel's Change order button: the hero's details, with Change order and the shortcuts.
    void openMember(int id) {
        if (id < 0) return;
        endTargeting();
        if (selectedId != id) selectMember.accept(id);
        revealMember(id);
    }

    boolean shopping() {
        return shopOffer != null && (shopOffer.rows.length != 0 || shopOffer.inventorySession != 0);
    }

    private void revealMember(int id) {
        View row = table.findViewWithTag(id);
        if (row != null) row.post(() -> {
            if (selectedId != id || !row.isShown()) return;
            Rect bounds = new Rect();
            row.getDrawingRect(bounds);
            offsetDescendantRectToMyCoords(row, bounds);
            scrollTo(getScrollX(), bounds.top);
        });
    }

    // The Party panel gives, equips and uses; here the bag is listed.
    private void showItems(LinearLayout items, Member member) {
        String key = member.id + "/" + Arrays.toString(member.bag);
        if (key.equals(items.getTag())) return;
        items.setTag(key);
        items.removeAllViews();
        addListText(items, skin.items);
        for (String label : member.bag)
            if (!label.isEmpty()) addListText(items, label);
        if (items.getChildCount() == 1) addListText(items, skin.none);
    }

    // The Party panel uses and casts; here the Psynergy is listed.
    private void showSpells(LinearLayout list, Member member) {
        String key = member.id + "/" + member.psynergy;
        if (key.equals(list.getTag())) return;
        list.setTag(key);
        list.removeAllViews();
        StringBuilder text = new StringBuilder(skin.psynergy);
        for (String spell : member.psynergy.split("\n"))
            text.append('\n').append(spell.isEmpty() ? skin.none : spell);
        addListText(list, text.toString());
    }

    private void addListText(LinearLayout list, String value) {
        TextView label = skin.label(getContext(), 18, false);
        skin.text(label, value, false);
        list.addView(label);
    }

    // The roster is read-only in battle: the battle panel takes the picks.
    void battle(boolean active) {
        if (active == inBattle) return;
        if (inBattle) scrollTo(0, 0);
        inBattle = active;
        show(members, selectedId, field);
    }

    void show(Member[] members, int selectedId, int field) {
        if (this.field != field || this.selectedId != selectedId ||
                (shoulder >= 0 && inBattle) ||
                (orderMembers != null && members.length < 2)) {
            orderMembers = null;
            shoulder = -1;
            cancelTap();
        }
        if (this.members != members && (shopOffer == null || shopOffer.saleHero < 0)) showRepairs(members);
        this.members = members;
        this.selectedId = selectedId;
        this.field = field;
        if (orderMembers != null && !sameOrder(orderMembers, members)) {
            orderMembers = members;
            orderSlot = -1;
            cancelTap();
            showPositions();
        }
        setText(cancel, orderMembers != null ? skin.done : skin.cancel, false);
        cancel.setVisibility(VISIBLE);
        boolean fieldChoice = orderMembers != null;
        boolean shopping = shopOffer != null && shopOffer.rows.length != 0;
        repairs.setVisibility(!shopping && !inBattle && !fieldChoice && shoulder < 0 ? VISIBLE : GONE);
        shortcutPanel.setVisibility(!shopping && members.length != 0 && !inBattle && !fieldChoice ? VISIBLE : GONE);
        boolean canAssign = field != 0 && shortcutWords.length > 2;
        for (int i = 0; i < shoulderButtons.length && i < shortcutNames.length; i++) {
            String name = shortcutNames[i].isEmpty() ? skin.none : shortcutNames[i];
            setText(shoulderButtons[i], shoulderName(i) + "   " + name, canAssign);
            shoulderButtons[i].setSelected(i == shoulder);
            shoulderButtons[i].setEnabled(canAssign);
        }
        fieldChoice |= shoulder >= 0;
        targetBar.setVisibility(fieldChoice ? VISIBLE : GONE);
        // Keep the first header cell so HP and PP stay over their values when order is locked.
        changeOrder.setVisibility(field != 0 && members.length >= 2 && !fieldChoice ? VISIBLE : INVISIBLE);
        empty.setVisibility(members.length == 0 ? VISIBLE : GONE);
        boolean choosingDetails = orderMembers != null || shoulder >= 0;
        giveChoices.setVisibility(choosingDetails ? VISIBLE : GONE);
        table.setVisibility(shopping || members.length == 0 || choosingDetails ? GONE : VISIBLE);
        int childCount = 1 + 2 * members.length; // header, then a row and details for each member
        while (table.getChildCount() < childCount) addMember();
        if (table.getChildCount() > childCount)
            table.removeViews(childCount, table.getChildCount() - childCount);
        int rowHeight = CompanionSkin.dp(getContext(), 48);
        for (int i = 0; i < members.length; i++) {
            Member member = members[i];
            TableRow row = (TableRow) table.getChildAt(1 + 2 * i);
            MemberDetails details = (MemberDetails) table.getChildAt(2 + 2 * i);
            if (row.getMinimumHeight() != rowHeight) row.setMinimumHeight(rowHeight);
            boolean selected = member.id == selectedId;
            if (!Integer.valueOf(member.id).equals(row.getTag())) cancelTap();
            row.setTag(member.id);
            row.setSelected(selected);
            String name = member.accepts(POISON_TARGET) ? member.name + "\n" + skin.poisoned : member.name;
            setText((TextView) row.getChildAt(0), name, selected);
            setText((TextView) row.getChildAt(1), member.hp, false);
            setText((TextView) row.getChildAt(2), member.pp, false);
            details.setVisibility(selected ? VISIBLE : GONE);
            if (selected) {
                setText(details.status, member.status, false);
                showItems(details.items, member);
                showSpells(details.spells, member);
            }
        }
    }

    private static void revealSelectedRow(View row) {
        row.post(() -> {
            if (row.isSelected() && row.isShown())
                row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true);
        });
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
