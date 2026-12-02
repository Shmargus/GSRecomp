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
import java.util.ArrayList;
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
        final int[] fieldItems, shortcuts, giveOptions, gear, ratings, shopCosts, djinn;
        final String[] bag, djinnNames, recoveryText;
        final String name, hp, pp, psynergy, status;

        Member(String name, int[] records, int at, int index, String[] bags, String psynergy, String status,
               String[] names, int firstDjinn, String descriptions) {
            recoveryText = descriptions.split("\n", -1);
            this.fieldItems = Arrays.copyOfRange(records, at + ITEMS_OFFSET, at + SPELLS_OFFSET);
            this.shortcuts = Arrays.copyOfRange(records, at + SPELLS_OFFSET, at + GIVE_OFFSET);
            giveOptions = Arrays.copyOfRange(records, at + GIVE_OFFSET, at + GEAR_OFFSET);
            gear = Arrays.copyOfRange(records, at + GEAR_OFFSET, at + RATINGS_OFFSET);
            ratings = Arrays.copyOfRange(records, at + RATINGS_OFFSET, at + SHOP_COSTS_OFFSET);
            shopCosts = Arrays.copyOfRange(records, at + SHOP_COSTS_OFFSET, at + SHOP_COSTS_OFFSET + INVENTORY_SLOTS);
            int count = records[at + FIXED_WORDS - 1];
            djinn = Arrays.copyOfRange(records, at + FIXED_WORDS, at + FIXED_WORDS + count);
            djinnNames = Arrays.copyOfRange(names, firstDjinn, firstDjinn + count);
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

        int spellTarget(int slot) {
            return Math.abs(shortcuts[slot]) >>> 16;
        }

        int spellId(int slot) {
            return Math.abs(shortcuts[slot]) & 0xffff;
        }

        int itemTarget(int slot) {
            return fieldItems[slot] >>> 16;
        }

        int itemWord(int slot) {
            return fieldItems[slot] & 0xFFFF;
        }

        int giveOptions(int slot, int recipient) {
            return giveOptions[slot * RECIPIENTS + recipient] & ((1 << 21) - 1);
        }

        int wornSlot(int slot, int recipient) {
            return (giveOptions[slot * RECIPIENTS + recipient] >>> 21) - 1;
        }

        boolean looseGear(int slot) {
            return ratings[slot] != 0 && (itemWord(slot) & 0x200) == 0;
        }

        boolean canGive(int slot) {
            for (int id = 0; id < RECIPIENTS; id++)
                if (giveOptions(slot, id) != 0) return true;
            return false;
        }

        boolean accepts(int target) {
            return (fieldTargets & target) != 0;
        }
    }

    private final CompanionSkin skin;
    private final IntConsumer selectMember;
    private final TextView empty, prompt, cast, cancel, changeOrder, recover, equipment, recentGear;
    private final LinearLayout targetBar, giveChoices;
    private final LinearLayout shortcutPanel, repairs, shopChoices;
    private ShopOffer shopOffer;
    private final TextView[] shoulderButtons = new TextView[2];
    private int[] shortcutWords = {};
    private String[] shortcutNames = {};
    private int shoulder = -1;
    private boolean inBattle, recoveryOpen;
    private int recoveryFilter;
    private Member[] shownRecoveryMembers, shownEquipmentMembers;
    private boolean equipmentOpen;
    private Member recentOwner;
    private int recentSlot;
    private Gift gift;
    private DjinnTransfer transfer;
    private Member[] orderMembers; // Roster shown in the position picker, null when closed.
    private int orderSlot = -1;
    private static int nextTicket;

    private static final class DjinnTransfer {
        final Member sender;
        final int slot;
        Member recipient;
        int returnedSlot, ticket;

        DjinnTransfer(Member sender, int slot) {
            this.sender = sender;
            this.slot = slot;
        }

        private boolean current(Member expected, Member[] party) {
            if (expected == null) return true;
            for (Member m : party)
                if (m.id == expected.id)
                    return Arrays.equals(m.djinn, expected.djinn) && m.status.equals(expected.status) &&
                            m.hp.equals(expected.hp) && m.pp.equals(expected.pp) && m.psynergy.equals(expected.psynergy);
            return false;
        }

        boolean current(Member[] party) {
            return current(sender, party) && current(recipient, party);
        }

        void request(int field, boolean confirm) {
            int back = returnedSlot < 0 ? -1 : recipient.djinn[returnedSlot];
            requestDjinnTransfer(field, sender.id, recipient.id, sender.djinn[slot], back, ticket, confirm);
        }
    }


    private static final class Gift {
        final Member sender;
        final int slot;
        Member recipient;
        int quantity, swap = -1;

        Gift(Member sender, int slot) {
            this.sender = sender;
            this.slot = slot;
        }

        boolean current(Member[] members) {
            boolean foundSender = false, foundRecipient = recipient == null;
            for (Member member : members) {
                if (member.id == sender.id) {
                    foundSender = member.itemWord(slot) == sender.itemWord(slot) &&
                            Arrays.equals(member.giveOptions, sender.giveOptions) &&
                            member.ratings[slot] == sender.ratings[slot] && member.gear[slot] == sender.gear[slot];
                }
                if (recipient != null && member.id == recipient.id)
                    foundRecipient = Arrays.equals(member.fieldItems, recipient.fieldItems);
            }
            return foundSender && foundRecipient;
        }
    }
    private static native void requestSwapPositions(int field, int member, int target, int slot, int targetSlot);
    private static native void requestDjinnTransfer(int field, int member, int target, int offered, int returned,
                                                    int ticket, boolean confirm);
    private static native void requestDjinni(int field, int member, int djinni, boolean set);
    private static native void requestTownChoice(int session, int choice);
    private static native void requestBuyer(int session, int member);
    private static native void requestArtifact(int session, int item);
    private static native void requestShopItem(int session, int member, int slot, int word);
    private static native void requestGear(int field, int member, int slot, int word, int oldSlot, int oldWord);
    private static native void requestGive(int field, int member, int target, int slot, int word,
                                           int quantity, int swapSlot, int swapWord, boolean equip, int wornWord);
    private Member[] members = {};
    private int selectedId = -1, field;
    private Member targeting;
    private final CompanionBattleChoices battleList;
    private final CompanionBattleView enemies;
    private int listActor = -1, listCursor = -1, listOpening;
    private int[] listMembers = {};
    private int allyCursor = -1, healTargets;
    // Single-target modes in companion_battle::Recovery.
    private static final int CURE_POISON = 3, REVIVE = 5;
    private int recovery;
    private int allyTargets, targetOpening;
    // Bit values from companion_party::FieldTarget.
    private static final int HEAL_TARGET = 1, POISON_TARGET = 2, REVIVE_TARGET = 4,
            PP_TARGET = 8, HEAL_PARTY = 32, USE_IN_FIELD = 64;
    // Field destinations after the eight character IDs, shared with CompanionPartyRequest.
    private static final int WHOLE_PARTY = 8, FIELD = 9;

    private static final int SHORTCUT_L = 11, SHORTCUT_R = 12;

    private int actionSlot, targetedSpell; // Bag slot when targetedSpell is zero, otherwise a Psynergy slot.
    private static native void requestFieldItem(int field, int member, int target, int itemSlot, int itemWord);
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
        enemies = new CompanionBattleView(this, skin);
        enemies.setVisibility(GONE);
        panel.addView(enemies);
        shopChoices = new LinearLayout(context);
        shopChoices.setOrientation(LinearLayout.VERTICAL);
        panel.addView(shopChoices);
        repairs = new LinearLayout(context);
        repairs.setOrientation(LinearLayout.VERTICAL);
        panel.addView(repairs);
        recover = choiceButton(skin.recover, () -> {
            recoveryOpen = true;
            recoveryFilter = 0;
            shownRecoveryMembers = null;
            show(members, selectedId, field);
            scrollTo(0, 0);
        });
        recentGear = choiceButton("", () -> {
            if (recentOwner != null) {
                gift = new Gift(recentOwner, recentSlot);
                equipmentOpen = true;
                shownEquipmentMembers = null;
                show(members, selectedId, field);
                scrollTo(0, 0);
            }
        });
        panel.addView(recentGear);
        equipment = choiceButton(skin.equipment, () -> {
            equipmentOpen = true;
            shownEquipmentMembers = null;
            show(members, selectedId, field);
            scrollTo(0, 0);
        });
        LinearLayout fieldActions = new LinearLayout(context);
        panel.addView(fieldActions);
        fieldActions.addView(recover, new LinearLayout.LayoutParams(0, -2, 1));
        fieldActions.addView(equipment, new LinearLayout.LayoutParams(0, -2, 1));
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
        cast = choiceButton(skin.cast, () -> {
            if (targeting == null) return;
            if (targetedSpell != 0) requestFieldSpell(field, targeting.id, targetedSpell, WHOLE_PARTY);
            else requestFieldItem(field, targeting.id, WHOLE_PARTY, actionSlot, targeting.itemWord(actionSlot));
            endTargeting();
        });
        targetBar.addView(cast);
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
        battleList = new CompanionBattleChoices(this, skin);
        panel.addView(battleList);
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
        // The click can run after a picker update: it sends only for the member and opening touched.
        // A screen reader's click has no touch (member NO_TOUCH) and uses what is shown.
        final int NO_TOUCH = -2;
        int[] touched = {NO_TOUCH, 0, 0}; // member, list opening, target opening
        onTap(row, () -> {
            touched[0] = row.getTag() instanceof Integer ? (Integer) row.getTag() : -1;
            touched[1] = listOpening;
            touched[2] = targetOpening;
        }, () -> touched[0] = NO_TOUCH, v -> {
            int down = touched[0];
            touched[0] = NO_TOUCH;
            if (healTargets != 0 || (listActor >= 0 && listMembers.length == 0)) return;
            int id = (Integer) v.getTag();
            boolean same = down == NO_TOUCH || down == id;
            if (listMembers.length > 0) {
                int index = memberListIndex(id);
                if (index >= 0 && same && (down == NO_TOUCH || listOpening == touched[1]))
                    CompanionView.requestBattle(listOpening, CompanionView.BATTLE_AIM, index);
            } else if (allyCursor >= 0) {
                if ((allyTargets & (1 << id)) != 0 && same && (down == NO_TOUCH || targetOpening == touched[2]))
                    CompanionView.requestBattle(targetOpening, CompanionView.BATTLE_AIM, id);
            } else if (transfer != null) {
                for (Member member : members)
                    if (member.id == id) chooseDjinnRecipient(member);
            } else if (gift != null) {
                for (Member member : members)
                    if (member.id == id) chooseRecipient(member);
            } else if (targeting == null) {
                selectMember.accept(id);
                if (field != 0 && selectedId == id) revealMember(id);
            } else {
                if (targetedSpell != 0) requestFieldSpell(field, targeting.id, targetedSpell, id);
                else requestFieldItem(field, targeting.id, id, actionSlot, targeting.itemWord(actionSlot));
                endTargeting();
            }
        });
        table.addView(new MemberDetails(c));
    }

    // Span the roster so long gear names wrap without moving HP, PP or the spells off screen.
    private final class MemberDetails extends TableRow {
        final TextView status;
        final LinearLayout djinn, items, spells;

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
            djinn = new LinearLayout(c);
            djinn.setOrientation(LinearLayout.VERTICAL);
            inventory.addView(djinn);
            items = new LinearLayout(c);
            items.setOrientation(LinearLayout.VERTICAL);
            items.setPadding(0, inset, 0, 0);
            inventory.addView(items);
            spells = new LinearLayout(c);
            spells.setOrientation(LinearLayout.VERTICAL);
            spells.setPadding(0, inset, 0, 0);
            lists.addView(spells, new LinearLayout.LayoutParams(0, -2, 2));
        }
    }

    private void endTargeting() {
        if (targeting == null) recoveryOpen = false;
        equipmentOpen = false;
        shownEquipmentMembers = null;
        shownRecoveryMembers = null;
        shoulder = -1;
        orderMembers = null;
        transfer = null;
        gift = null;
        targeting = null;
        show(members, selectedId, field);
    }

    @Override protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE && targetBar != null &&
                (equipmentOpen || recoveryOpen || targeting != null || gift != null || transfer != null || orderMembers != null || shoulder >= 0)) {
            recoveryOpen = false;
            endTargeting();
        }
        if (visibility == VISIBLE) revealBattleTarget();
    }

    private TextView actionButton(Member member, String label, int slot, int spell) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        int session = field;
        onTap(button, v -> {
            if (!v.isShown() || field != session || (!recoveryOpen && selectedId != member.id)) return;
            int mode = spell == 0 ? member.itemTarget(slot) : 0;
            if ((!recoveryOpen && mode == HEAL_PARTY) || mode == USE_IN_FIELD) {
                int target = mode == HEAL_PARTY ? WHOLE_PARTY : FIELD;
                requestFieldItem(field, member.id, target, slot, member.itemWord(slot));
                return;
            }
            targeting = member;
            actionSlot = slot;
            targetedSpell = spell;
            String hint = (spell == 0 ? mode : member.spellTarget(slot)) == HEAL_PARTY ? skin.hpRecovery : skin.chooseTarget;
            skin.text(prompt, label + "   " + hint, true);
            show(members, selectedId, field);
            scrollTo(0, 0);
        });
        return button;
    }

    private TextView choiceButton(String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        onTap(button, v -> { if (v.isShown()) action.run(); });
        return button;
    }

    private void showRecovery(int availableTargets) {
        shownRecoveryMembers = members;
        cancelTap();
        setText(prompt, skin.recover, true);
        giveChoices.removeAllViews();
        int supplied = 0, woundedCount = 0;
        StringBuilder wounds = new StringBuilder(), poison = new StringBuilder(), down = new StringBuilder();
        StringBuilder lowPp = new StringBuilder();
        for (Member member : members) {
            if (member.accepts(HEAL_TARGET)) {
                appendName(wounds, member.name + " " + member.hp);
                woundedCount++;
            }
            if (member.accepts(POISON_TARGET)) appendName(poison, member.name);
            if (member.down) appendName(down, member.name);
            if (member.accepts(PP_TARGET)) appendName(lowPp, member.name + " " + member.pp);
            for (int i = 0; i < member.bag.length; i++) supplied |= member.itemTarget(i);
            for (int i = 0; i < member.shortcuts.length; i++)
                if (member.shortcuts[i] > 0) supplied |= member.spellTarget(i);
        }
        if (down.length() > 0) addListText(giveChoices, skin.downed + "   " + down);
        if (poison.length() > 0) addListText(giveChoices, skin.poisoned + "   " + poison);
        if (wounds.length() > 0) addListText(giveChoices, skin.wounded + "   " + wounds);
        boolean healthy = down.length() == 0 && poison.length() == 0 && wounds.length() == 0;
        if (healthy && lowPp.length() == 0) {
            addListText(giveChoices, "✓ " + skin.hp + "     ✓ " + skin.pp);
            return;
        }

        int available = availableTargets & supplied;
        boolean bothRanges = (available & HEAL_TARGET) != 0 && (available & HEAL_PARTY) != 0;
        int[] effects = {REVIVE_TARGET, POISON_TARGET, HEAL_TARGET, HEAL_PARTY, PP_TARGET};
        String[] labels = {skin.revive, skin.curePoison, bothRanges ? skin.hp + " · " + skin.oneAlly : skin.hpRecovery,
                bothRanges ? skin.hp + " · " + skin.party : skin.hpRecovery, skin.ppRecovery};
        if ((available & recoveryFilter) == 0) {
            recoveryFilter = 0;
            for (int effect : effects) {
                if ((available & effect) != 0) {
                    recoveryFilter = effect;
                    break;
                }
            }
            if (recoveryFilter == HEAL_TARGET && bothRanges && woundedCount > 1) recoveryFilter = HEAL_PARTY;
        }
        if (lowPp.length() > 0 && (healthy || recoveryFilter == PP_TARGET))
            addListText(giveChoices, skin.pp + "   " + lowPp);
        // Show only relevant effects. Within each effect compare the entire roster's supplies and PP.
        int width = getWidth();
        int columns = width >= CompanionSkin.dp(getContext(), 420) ? 2 : 1;
        LinearLayout row = null;
        int count = 0;
        for (int i = 0; i < effects.length; i++) {
            int effect = effects[i];
            if ((available & effect) == 0) continue;
            if (count++ % columns == 0) row = newRecoveryRow();
            TextView filter = choiceButton(labels[i], () -> {
                recoveryFilter = effect;
                showRecovery(availableTargets);
            });
            filter.setSelected(effect == recoveryFilter);
            row.addView(filter, new LinearLayout.LayoutParams(0, -2, 1));
        }

        ArrayList<TextView> spells = new ArrayList<>(), items = new ArrayList<>();
        for (Member member : members) {
            String[] names = member.psynergy.split("\n");
            for (int slot = 0; slot < names.length; slot++) {
                if (member.shortcuts[slot] > 0 && (member.spellTarget(slot) & recoveryFilter) != 0)
                    spells.add(recoveryButton(member, names[slot], slot, member.spellId(slot)));
            }
            for (int slot = 0; slot < member.bag.length; slot++) {
                if ((member.itemTarget(slot) & recoveryFilter) != 0)
                    items.add(recoveryButton(member, member.bag[slot] + " (−1)", slot, 0));
            }
        }
        if (spells.isEmpty() && items.isEmpty()) addListText(giveChoices, skin.noRecovery);
        // Pair a carried remedy with a spell, even when one owner knows many healing tiers.
        for (int i = 0; i < Math.max(spells.size(), items.size()); i++) {
            row = newRecoveryRow();
            if (i < spells.size()) row.addView(spells.get(i), new LinearLayout.LayoutParams(0, -2, 1));
            if (i < items.size()) {
                if (columns == 1 && i < spells.size()) row = newRecoveryRow();
                row.addView(items.get(i), new LinearLayout.LayoutParams(0, -2, 1));
            }
        }
    }

    private TextView recoveryButton(Member member, String name, int slot, int spell) {
        String label = member.name + " · " + name;
        TextView choice = actionButton(member, label, slot, spell);
        String effect = member.recoveryText[spell == 0 ? slot : member.bag.length + slot];
        if (effect.isEmpty()) {
            int target = spell == 0 ? member.itemTarget(slot) : member.spellTarget(slot);
            effect = target == HEAL_PARTY ? skin.party : skin.oneAlly;
        }
        skin.text(choice, label + "\n" + effect, true);
        return choice;
    }

    private static void appendName(StringBuilder names, String name) {
        if (names.length() > 0) names.append(", ");
        names.append(name);
    }

    private LinearLayout newRecoveryRow() {
        LinearLayout row = new LinearLayout(getContext());
        giveChoices.addView(row);
        return row;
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
        if (recoveryOpen && targeting == null && w != oldWidth) {
            shownRecoveryMembers = null;
            show(members, selectedId, field);
        }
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

    private void updateRecentGear(Member[] members) {
        Member pickedUpBy = null;
        int pickedUpSlot = -1;
        for (Member member : members) {
            for (int slot = 0; slot < member.ratings.length; slot++)
                if ((member.ratings[slot] & (1 << 26)) != 0) {
                    pickedUpBy = member;
                    pickedUpSlot = slot;
                }
        }
        if (pickedUpBy != null) {
            if (recentOwner == null || pickedUpBy.id != recentOwner.id || pickedUpSlot != recentSlot ||
                    pickedUpBy.itemWord(pickedUpSlot) != recentOwner.itemWord(recentSlot)) {
                cancelTap();
                if (!isShown()) scrollTo(0, 0);
            }
            setText(recentGear, skin.equip + " " + pickedUpBy.bag[pickedUpSlot], true);
        }
        recentOwner = pickedUpBy;
        recentSlot = pickedUpSlot;
    }

    private String ratedItem(Member owner, int slot) {
        int rating = owner.ratings[slot];
        int attack = (short) rating, defense = (rating >>> 16) & 255;
        String label = owner.bag[slot];
        if (attack != 0) label += " · " + skin.attack + " " + attack;
        if (defense != 0) label += " · " + skin.defense + " " + defense;
        return label;
    }

    private String ratingChange(String stat, int worn, int incoming) {
        return worn == incoming ? "" : " · " + stat + " " + worn + " → " + incoming;
    }

    private void showEquipment() {
        shownEquipmentMembers = members;
        giveChoices.removeAllViews();
        cancelTap();
        if (gift == null) {
            setText(prompt, skin.equipment, true);
            // Worn battle items can break during the fight. Show their condition
            // together above the loose pieces the player can compare and equip.
            for (Member owner : members) {
                for (int i = 0; i < owner.bag.length; i++) {
                    if ((owner.ratings[i] & (1 << 27)) != 0)
                        addListText(giveChoices, owner.name + " · " + owner.bag[i]);
                }
            }
            for (Member owner : members) {
                for (int i = 0; i < owner.bag.length; i++) {
                    if (!owner.looseGear(i)) continue;
                    int slot = i;
                    giveChoices.addView(choiceButton(owner.bag[i] + " · " + owner.name, () -> {
                        gift = new Gift(owner, slot);
                        showEquipment();
                        scrollTo(0, 0);
                    }));
                }
            }
            if (giveChoices.getChildCount() == 0) addListText(giveChoices, skin.none);
            return;
        }
        Member owner = gift.sender;
        int slot = gift.slot;
        String label = ratedItem(owner, slot);
        String effect = owner.recoveryText[slot];
        if (!effect.isEmpty()) label += "\n" + effect;
        if ((owner.ratings[slot] & (1 << 25)) != 0) label += "\n" + skin.locksWhenEquipped;
        setText(prompt, label, true);
        for (Member hero : members) {
            boolean own = hero.id == owner.id;
            int old = owner.wornSlot(slot, hero.id);
            boolean canEquip = own ? (owner.gear[slot] & 15) == GEAR_EQUIP :
                    (owner.giveOptions(slot, hero.id) & 32) != 0;
            String title = hero.name + " · " + (old < 0 ? skin.none : hero.bag[old]);
            if (canEquip) {
                int current = old < 0 ? 0 : hero.ratings[old], incoming = owner.ratings[slot];
                title += "\n" + skin.equip + ratingChange(skin.attack, (short) current, (short) incoming) +
                        ratingChange(skin.defense, (current >>> 16) & 255, (incoming >>> 16) & 255);
            } else if (old >= 0 && (hero.gear[old] & 15) == GEAR_LOCKED) title += "\n" + skin.locked;
            TextView button = choiceButton(title, () -> {
                if (own) {
                    requestGear(field, owner.id, slot, owner.itemWord(slot), old, old < 0 ? 0 : hero.itemWord(old));
                    showWearer(hero.id);
                } else {
                    chooseRecipient(hero);
                }
            });
            setAvailable(button, canEquip);
            giveChoices.addView(button);
        }
    }

    private void showWearer(int id) {
        endTargeting();
        if (selectedId != id) selectMember.accept(id);
        revealMember(id);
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

    private void finishGive(boolean equip) {
        int back = gift.swap < 0 ? 0 : gift.recipient.itemWord(gift.swap);
        int id = gift.recipient.id;
        int worn = gift.sender.wornSlot(gift.slot, id);
        requestGive(field, gift.sender.id, id, gift.slot, gift.sender.itemWord(gift.slot),
                gift.quantity, gift.swap, back, equip, worn < 0 ? 0 : gift.recipient.itemWord(worn));
        if (equipmentOpen) showWearer(id);
        else endTargeting();
    }

    private void givePrompt(String question) {
        String label = gift.sender.bag[gift.slot];
        if (gift.recipient == null) label = skin.give + " " + label;
        if (gift.recipient != null) label += " → " + gift.recipient.name;
        skin.text(prompt, label + "   " + question, true);
        giveChoices.removeAllViews();
        scrollTo(0, 0);
    }

    private void chooseQuantity(int quantity) {
        gift.quantity = quantity;
        if (equipmentOpen) {
            finishGive(true);
            return;
        }
        if ((gift.sender.giveOptions(gift.slot, gift.recipient.id) & 32) == 0) {
            finishGive(false);
            return;
        }
        givePrompt(skin.equipItem);
        giveChoices.addView(choiceButton(skin.yes, () -> finishGive(true)));
        giveChoices.addView(choiceButton(skin.no, () -> finishGive(false)));
    }

    private void chooseRecipient(Member recipient) {
        int options = gift.sender.giveOptions(gift.slot, recipient.id);
        if (options == 0) return;
        gift.recipient = recipient;
        int maximum = options & 31;
        show(members, selectedId, field);
        if (maximum == 0) {
            givePrompt(skin.swapFor);
            for (int i = 0; i < recipient.bag.length; i++) {
                if (recipient.bag[i].isEmpty()) continue;
                int slot = i;
                TextView button = choiceButton(recipient.bag[i], () -> {
                    gift.swap = slot;
                    chooseQuantity((gift.sender.itemWord(gift.slot) >>> 11) + 1);
                });
                setAvailable(button, (options & (1 << (6 + i))) != 0);
                giveChoices.addView(button);
            }
        } else if (maximum == 1) chooseQuantity(1);
        else {
            givePrompt(skin.howMany);
            // Every legal quantity takes one tap, including the entire stack.
            int columns = Math.max(1, Math.min(5, getWidth() / CompanionSkin.dp(getContext(), 56)));
            for (int first = 1; first <= maximum; first += columns) {
                LinearLayout row = new LinearLayout(getContext());
                giveChoices.addView(row);
                for (int i = first; i < first + columns && i <= maximum; i++) {
                    int count = i;
                    row.addView(choiceButton(String.valueOf(i), () -> chooseQuantity(count)),
                            new LinearLayout.LayoutParams(0, -2, 1));
                }
            }
        }
    }

    // GearChoice in companion_party_give.h. Each button describes the change it submits.
    private static final int GEAR_EQUIP = 1, GEAR_REMOVE = 2, GEAR_LOCKED = 3;

    private TextView gearButton(Member member, int slot) {
        int choice = member.gear[slot];
        int action = choice & 15, old = ((choice >>> 4) & 15) - 1;
        String label = member.bag[slot];
        if (action == GEAR_EQUIP) {
            label = skin.equip + " " + label;
            if (old >= 0) label += "\n" + String.format(skin.replaces, member.bag[old]);
            if ((choice & 256) != 0) label += "\n" + skin.locksWhenEquipped;
        } else if (action == GEAR_REMOVE) label = skin.remove + " " + label;
        else label += "\n" + skin.locked + (old >= 0 ? " · " + member.bag[old] : "");

        int session = field;
        TextView button = choiceButton(label, () -> {
            if (field == session && selectedId == member.id)
                requestGear(session, member.id, slot, member.itemWord(slot), old, old < 0 ? 0 : member.itemWord(old));
        });
        setAvailable(button, action != GEAR_LOCKED);
        return button;
    }

    private void showDjinn(LinearLayout list, Member member) {
        int session = field;
        String key = member.id + "/" + session + "/" + members.length + "/" + Arrays.toString(member.djinn);
        if (key.equals(list.getTag())) return;
        list.setTag(key);
        list.removeAllViews();
        if (member.djinn.length == 0) {
            addListText(list, skin.djinn + "\n" + skin.none);
            return;
        }
        int lastElement = -1;
        for (int i = 0; i < member.djinn.length; i++) {
            int id = member.djinn[i] >>> 2, state = member.djinn[i] & 3;
            int element = id / 20;
            if (element != lastElement) {
                addListText(list, skin.djinn + " · " + skin.elements[element]);
                lastElement = element;
            }
            String name = member.djinnNames[i];
            String status = state == 2 ? skin.recovering : (state == 1 ? skin.set : skin.standby);
            addListText(list, name + " · " + status);
            if (state == 2 || session == 0) continue;
            LinearLayout row = new LinearLayout(getContext());
            list.addView(row);
            String action = state == 0 ? skin.set : skin.standby;
            TextView button = choiceButton(action, () -> {
                if (field == session && selectedId == member.id) requestDjinni(session, member.id, id, state == 0);
            });
            button.setContentDescription(action + " " + name);
            row.addView(button, new LinearLayout.LayoutParams(0, -2, 1));
            if (members.length > 1) {
                int slot = i;
                String move = skin.give + " / " + skin.trade;
                TextView transferButton = choiceButton(move, () -> {
                    if (field != session || selectedId != member.id) return;
                    // The cached Djinn buttons can outlive an HP or class update.
                    for (Member live : members)
                        if (live.id == member.id) transfer = new DjinnTransfer(live, slot);
                    skin.text(prompt, name + "   " + skin.chooseHero, true);
                    show(members, selectedId, field);
                    scrollTo(0, 0);
                });
                transferButton.setContentDescription(move + " " + name);
                row.addView(transferButton, new LinearLayout.LayoutParams(0, -2, 1));
            }
        }
    }

    private void chooseDjinnRecipient(Member member) {
        DjinnTransfer move = transfer;
        move.recipient = member;
        String name = move.sender.djinnNames[move.slot];
        skin.text(prompt, name + " → " + member.name, true);
        giveChoices.removeAllViews();
        boolean giftAllowed = move.sender.djinn.length > member.djinn.length;
        if (giftAllowed)
            giveChoices.addView(choiceButton(skin.give + " " + name, () -> previewTransfer(-1)));
        for (int i = 0; i < member.djinn.length; i++) {
            int slot = i, state = member.djinn[i] & 3;
            String status = state == 2 ? skin.recovering : state == 1 ? skin.set : skin.standby;
            TextView choice = choiceButton(skin.trade + " · " + member.djinnNames[i] + " · " + status,
                                           () -> previewTransfer(slot));
            setAvailable(choice, state != 2);
            giveChoices.addView(choice);
        }
        show(members, selectedId, field);
        scrollTo(0, 0);
        if (member.djinn.length == 0) previewTransfer(-1);
        else if (!giftAllowed && member.djinn.length == 1 && (member.djinn[0] & 3) != 2) previewTransfer(0);
    }

    private void previewTransfer(int slot) {
        transfer.returnedSlot = slot;
        nextTicket = nextTicket % 0xfffff + 1;
        transfer.ticket = nextTicket;
        transfer.request(field, false);
    }

    void setDjinnPreview(int session, int ticket, String[] changes) {
        DjinnTransfer move = transfer;
        if (session != field || move == null || move.ticket != ticket) return;
        if (changes.length != 2) {
            endTargeting();
            return;
        }
        String offered = move.sender.djinnNames[move.slot];
        String action = move.returnedSlot < 0 ? skin.give : skin.trade;
        String route = move.returnedSlot < 0 ? offered + " → " + move.recipient.name :
                offered + " ⇄ " + move.recipient.djinnNames[move.returnedSlot];
        skin.text(prompt, route, true);
        cancelTap();
        giveChoices.removeAllViews();
        Context context = getContext();
        LinearLayout comparison = new LinearLayout(context);
        boolean sideBySide = getWidth() >= CompanionSkin.dp(context, 420);
        comparison.setOrientation(sideBySide ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        giveChoices.addView(comparison);
        int inset = CompanionSkin.dp(context, 8);
        for (int i = 0; i < changes.length; i++) {
            LinearLayout card = new LinearLayout(context);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setPadding(inset, inset, inset, inset);
            card.setBackground(skin.frame(context, false));
            LinearLayout.LayoutParams size = sideBySide ? new LinearLayout.LayoutParams(0, -2, 1) :
                    new LinearLayout.LayoutParams(-1, -2);
            comparison.addView(card, size);
            TextView name = skin.label(context, 18, false);
            skin.text(name, i == 0 ? move.sender.name : move.recipient.name, true);
            name.setAccessibilityHeading(true);
            card.addView(name);
            TextView status = skin.label(context, 16, false);
            skin.text(status, changes[i], false);
            card.addView(status);
        }
        giveChoices.addView(choiceButton(action, () -> {
            if (transfer != move || move.ticket != ticket || session != field) return;
            move.request(field, true);
            endTargeting();
        }));
        scrollTo(0, 0);
    }

    private void showItems(LinearLayout items, Member member, int availableTargets) {
        // A stat change between touch-down and release must preserve the button.
        String key = member.id + "/" + field + "/" + availableTargets + "/" +
                Arrays.toString(member.fieldItems) + Arrays.toString(member.bag) +
                Arrays.toString(member.giveOptions) + Arrays.toString(member.gear);
        if (key.equals(items.getTag())) return;
        items.setTag(key);
        items.removeAllViews();
        addListText(items, skin.items);
        for (int slot = 0; slot < member.bag.length; slot++) {
            String label = member.bag[slot];
            if (label.isEmpty()) continue;
            if (field == 0) {
                addListText(items, label);
                continue;
            }
            int giveSlot = slot;
            int session = field;
            TextView give = choiceButton(skin.give, () -> {
                if (field != session || selectedId != member.id) return;
                gift = new Gift(member, giveSlot);
                givePrompt(skin.chooseHero);
                show(members, selectedId, field);
            });
            give.setContentDescription(skin.give + " " + label);
            setAvailable(give, member.canGive(slot));
            LinearLayout row = new LinearLayout(getContext());
            row.setGravity(Gravity.CENTER_VERTICAL);
            items.addView(row);
            if (member.itemTarget(slot) != 0) {
                TextView use = actionButton(member, label, slot, 0);
                setAvailable(use, (availableTargets & member.itemTarget(slot)) != 0);
                row.addView(use);
            }
            if (member.gear[slot] != 0) row.addView(gearButton(member, slot));
            if (row.getChildCount() == 0) addListText(row, label);
            row.getChildAt(0).setLayoutParams(new LinearLayout.LayoutParams(-2, -2, 1));
            row.addView(give);
        }
        if (items.getChildCount() == 1) addListText(items, skin.none);
    }

    private TextView fieldSpellButton(Member member, String label, int spell) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        int session = field;
        onTap(button, v -> {
            if (v.isShown() && field == session && selectedId == member.id) requestFieldSpell(session, member.id, spell, -1);
        });
        setAvailable(button, spell > 0);
        return button;
    }

    private void showSpells(LinearLayout list, Member member, int availableTargets) {
        boolean canChoose = field != 0;
        // Reuse controls across HP/PP updates so an in-progress touch keeps its owner.
        String key = member.id + "/" + field + "/" + availableTargets + "/" +
                Arrays.toString(member.shortcuts) + member.psynergy;
        if (key.equals(list.getTag())) return;
        list.setTag(key);
        list.removeAllViews();
        String[] spells = member.psynergy.split("\n");
        StringBuilder text = new StringBuilder(skin.psynergy);
        for (int i = 0; i < spells.length; i++) {
            int shortcut = member.shortcuts[i];
            if (canChoose && shortcut != 0) {
                if (text.length() > 0) addListText(list, text.toString());
                text.setLength(0);
                int spell = member.spellId(i);
                int target = member.spellTarget(i);
                if (target != 0) {
                    TextView cure = actionButton(member, spells[i], i, spell);
                    setAvailable(cure, shortcut > 0 && (availableTargets & target) != 0);
                    list.addView(cure);
                } else {
                    list.addView(fieldSpellButton(member, spells[i], shortcut));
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

    private int memberListIndex(int id) {
        for (int i = 0; i < listMembers.length; i++)
            if (listMembers[i] == id) return i;
        return -1;
    }

    void setBattleList(int kind, int actor, int cursor, int opening, String[] names, int[] listMembers) {
        if (opening != listOpening) {
            listOpening = opening;
            // Put encounter-wide choices above the browsable roster. An actor's list follows their row.
            if (kind == CompanionBattleChoices.COMMAND && actor < 0) columns.bringToFront();
            else battleList.bringToFront();
        }
        battleList.show(kind, cursor, opening, names);
        battleList.heading("");
        listActor = actor;
        listCursor = cursor;
        this.listMembers = listMembers;
        if (cursor >= 0) targeting = null;
        show(members, selectedId, field);
        if (cursor >= 0) revealBattleTarget();
    }

    void battleTargets(boolean active, int opening, int cursor, int targets, int healTargets, int recovery) {
        boolean changedPicker = this.recovery != recovery || this.healTargets != healTargets || allyTargets != targets || targetOpening != opening;
        if (cursor == allyCursor && !changedPicker && active == inBattle) return;
        if (inBattle && !active) scrollTo(0, 0); // Bring Recover back into reach after victory.
        inBattle = active;
        if (changedPicker) cancelTap();
        allyCursor = cursor;
        allyTargets = targets;
        targetOpening = opening;
        this.healTargets = healTargets;
        this.recovery = recovery;
        if (cursor >= 0 || healTargets != 0) targeting = null;
        show(members, selectedId, field);
        if (healTargets != 0) scrollTo(0, 0);
    }

    void enemyTargets(boolean active, int opening, String[] names, int cursor, int affected, int[] targets, int[] hp) {
        // A whole-formation spell has range markers without a movable center.
        boolean picking = active && (cursor >= 0 || affected != 0);
        if (picking != (enemies.getVisibility() == VISIBLE)) {
            cancelTap();
            enemies.setVisibility(picking ? VISIBLE : GONE);
            if (picking) scrollTo(0, 0);
        }
        if (picking) enemies.show(opening, names, cursor, affected, targets, hp);
    }

    void show(Member[] members, int selectedId, int field) {
        boolean battleChoice = listCursor >= 0 || allyCursor >= 0 || healTargets != 0;
        if (this.field != field || this.selectedId != selectedId ||
                ((shoulder >= 0 || recoveryOpen || equipmentOpen) && (inBattle || battleChoice)) ||
                (orderMembers != null && (battleChoice || members.length < 2)) ||
                (transfer != null && (battleChoice || !transfer.current(members))) ||
                (gift != null && (battleChoice || !gift.current(members)))) {
            gift = null;
            transfer = null;
            orderMembers = null;
            equipmentOpen = false;
            shownEquipmentMembers = null;
            shoulder = -1;
            recoveryOpen = false;
            shownRecoveryMembers = null;
            cancelTap();
            targeting = null;
        }
        if (this.members != members) {
            updateRecentGear(members);
            if (shopOffer == null || shopOffer.saleHero < 0) showRepairs(members);
        }
        this.members = members;
        this.selectedId = selectedId;
        this.field = field;
        if (orderMembers != null && !sameOrder(orderMembers, members)) {
            orderMembers = members;
            orderSlot = -1;
            cancelTap();
            showPositions();
        }
        int availableTargets = 0;
        for (Member member : members) availableTargets |= member.fieldTargets;
        int requiredTarget = 0;
        if (targeting != null) {
            requiredTarget = targetedSpell != 0 ? targeting.spellTarget(actionSlot) : targeting.itemTarget(actionSlot);
            boolean available = false;
            for (Member m : members) {
                if (m.id == targeting.id)
                    available = targetedSpell != 0 ? m.shortcuts[actionSlot] == targeting.shortcuts[actionSlot] :
                            m.fieldItems[actionSlot] == targeting.fieldItems[actionSlot];
            }
            if (!available || (availableTargets & requiredTarget) == 0) {
                targeting = null;
                cancelTap();
            }
        }
        boolean choosingMember = listMembers.length > 0;
        boolean choosingAction = listActor >= 0 && !choosingMember;
        boolean switching = listActor >= 0 && choosingMember;
        boolean aiming = listCursor < 0 && allyCursor >= 0;
        boolean previewHeal = listCursor < 0 && healTargets != 0;
        boolean fieldHeal = targeting != null && requiredTarget == HEAL_PARTY;
        if (fieldHeal) setText(cast, targetedSpell == 0 ? skin.use : skin.cast, true);
        cast.setVisibility(fieldHeal ? VISIBLE : GONE);
        boolean previewRecovery = aiming && (recovery == REVIVE || recovery == CURE_POISON);
        if (aiming && !previewRecovery) setText(prompt, skin.chooseHero, true);
        boolean recoveryList = recoveryOpen && targeting == null;
        setText(cancel, orderMembers != null || recoveryList ? skin.done : skin.cancel, false);
        cancel.setVisibility(aiming || switching || previewHeal ? GONE : VISIBLE);
        boolean fieldChoice = equipmentOpen || recoveryOpen || targeting != null || gift != null || transfer != null || orderMembers != null;
        boolean shopping = shopOffer != null && shopOffer.rows.length != 0;
        repairs.setVisibility(!shopping && !inBattle && !battleChoice && !fieldChoice && shoulder < 0 ? VISIBLE : GONE);
        shortcutPanel.setVisibility(!shopping && members.length != 0 && !inBattle && !battleChoice && !fieldChoice ? VISIBLE : GONE);
        boolean canAssign = field != 0 && shortcutWords.length > 2;
        for (int i = 0; i < shoulderButtons.length && i < shortcutNames.length; i++) {
            String name = shortcutNames[i].isEmpty() ? skin.none : shortcutNames[i];
            setText(shoulderButtons[i], shoulderName(i) + "   " + name, canAssign);
            shoulderButtons[i].setSelected(i == shoulder);
            shoulderButtons[i].setEnabled(canAssign);
        }
        fieldChoice |= shoulder >= 0;
        recover.setVisibility(field != 0 && members.length > 0 && !inBattle && !battleChoice && !fieldChoice ? VISIBLE : GONE);
        equipment.setVisibility(recover.getVisibility());
        recentGear.setVisibility(recentOwner == null ? GONE : recover.getVisibility());
        targetBar.setVisibility(aiming || switching || previewHeal || fieldChoice ? VISIBLE : GONE);
        // Keep the first header cell so HP and PP stay over their values when order is locked.
        changeOrder.setVisibility(field != 0 && members.length >= 2 && !battleChoice && !fieldChoice ? VISIBLE : INVISIBLE);
        empty.setVisibility(members.length == 0 ? VISIBLE : GONE);
        boolean givingToMember = (gift != null && gift.recipient != null) || (transfer != null && transfer.recipient != null);
        if (recoveryList && shownRecoveryMembers != members) showRecovery(availableTargets);
        if (equipmentOpen && !givingToMember && shownEquipmentMembers != members) showEquipment();
        boolean choosingDetails = equipmentOpen || recoveryList || givingToMember || orderMembers != null || shoulder >= 0;
        giveChoices.setVisibility(choosingDetails ? VISIBLE : GONE);
        table.setVisibility(shopping || members.length == 0 || choosingDetails ? GONE : VISIBLE);
        int childCount = 1 + 2 * members.length; // header, then a row and details for each member
        while (table.getChildCount() < childCount) addMember();
        if (table.getChildCount() > childCount)
            table.removeViews(childCount, table.getChildCount() - childCount);
        int highlightedId = aiming ? allyCursor : selectedId;
        if (choosingMember) highlightedId = listMembers[listCursor];
        if (choosingAction) highlightedId = listActor;
        String outgoing = "", incoming = "";
        boolean anyRecovery = false;
        // The whole-party recovery preview is read-only. Let its rows fit the text, including reserves.
        int rowHeight = fieldHeal ? 0 : CompanionSkin.dp(getContext(), 48);
        for (int i = 0; i < members.length; i++) {
            Member member = members[i];
            TableRow row = (TableRow) table.getChildAt(1 + 2 * i);
            MemberDetails details = (MemberDetails) table.getChildAt(2 + 2 * i);
            boolean listed = !choosingMember || memberListIndex(member.id) >= 0;
            // Keep the swap preview and its waiting list together, including the last reserve.
            boolean visible = choosingAction ? member.id == listActor : !switching || listed;
            if (recoveryOpen && targeting != null) visible = member.accepts(requiredTarget);
            row.setVisibility(visible ? VISIBLE : GONE);
            if (row.getMinimumHeight() != rowHeight) row.setMinimumHeight(rowHeight);
            row.setClickable(!choosingAction && !previewHeal && !fieldHeal);
            boolean selected = !previewHeal && !fieldHeal && member.id == highlightedId;
            boolean recovers = previewHeal && (healTargets & (1 << member.id)) != 0 && member.accepts(HEAL_TARGET);
            if (fieldHeal) recovers = member.accepts(HEAL_PARTY);
            if (previewRecovery) recovers = (allyTargets & (1 << member.id)) != 0;
            anyRecovery |= recovers;
            if (switching) {
                if (member.id == listActor) outgoing = member.name;
                if (selected) incoming = member.name;
            }
            if (!Integer.valueOf(member.id).equals(row.getTag())) cancelTap();
            row.setTag(member.id);
            row.setSelected(selected);
            boolean available = aiming ? (allyTargets & (1 << member.id)) != 0 : targeting == null || member.accepts(requiredTarget);
            if (transfer != null) available = member.id != transfer.sender.id;
            if (gift != null) available = gift.sender.giveOptions(gift.slot, member.id) != 0;
            setAvailable(row, listed && available);
            String name = member.accepts(POISON_TARGET) ? member.name + "\n" + skin.poisoned : member.name;
            setText((TextView) row.getChildAt(0), recovers ? "✓ " + name : name, selected || recovers);
            setText((TextView) row.getChildAt(1), member.hp, false);
            setText((TextView) row.getChildAt(2), member.pp, false);
            boolean expanded = selected && !choosingAction && !aiming && !choosingMember && targeting == null && gift == null && transfer == null;
            details.setVisibility(expanded ? VISIBLE : GONE);
            if (expanded) {
                setText(details.status, member.status, false);
                showDjinn(details.djinn, member);
                showItems(details.items, member, availableTargets);
                showSpells(details.spells, member, availableTargets);
            }
        }
        if (switching) setText(prompt, outgoing + " → " + incoming, true);
        if (previewHeal || previewRecovery) {
            String label = previewHeal ? skin.hpRecovery : recovery == REVIVE ? skin.revive : skin.curePoison;
            setText(prompt, anyRecovery ? label : label + "   " + skin.none, true);
        }
        if (aiming) revealBattleTarget();
    }

    private void revealBattleTarget() {
        if (table == null || !isShown()) return;
        View row;
        if (listMembers.length > 0) row = table.findViewWithTag(listMembers[listCursor]);
        else if (listCursor >= 0) {
            battleList.reveal(listCursor);
            return;
        } else if (allyCursor >= 0) row = table.findViewWithTag(allyCursor);
        else return;
        if (row != null) revealSelectedRow(row);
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
