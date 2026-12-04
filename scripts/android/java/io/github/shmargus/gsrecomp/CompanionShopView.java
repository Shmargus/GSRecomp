package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Rect;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.Arrays;

// The shop, Inn and Sanctum rows, shown on the Party tab while a service is open, until 1.5 gives
// them their own snapshot (android_display.h android_set_shop). Their price and repair rules stay here until then.
final class CompanionShopView extends CompanionScrollView {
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

    // A hero in game order: its bag's labels, item words and sale prices or repair costs.
    static final class Member {
        static final int INVENTORY_SLOTS = 15, WORDS = 1 + 2 * INVENTORY_SLOTS;
        final int id;
        final int[] items, shopCosts;
        final String[] bag;
        final String name;

        Member(String name, int[] records, int index, String[] bags) {
            int at = index * WORDS;
            this.name = name;
            id = records[at];
            items = Arrays.copyOfRange(records, at + 1, at + 1 + INVENTORY_SLOTS);
            shopCosts = Arrays.copyOfRange(records, at + 1 + INVENTORY_SLOTS, at + WORDS);
            bag = Arrays.copyOfRange(bags, index * INVENTORY_SLOTS, (index + 1) * INVENTORY_SLOTS);
        }
    }

    private final CompanionSkin skin;
    private final LinearLayout repairs, shopChoices;
    private ShopOffer shopOffer;

    private static native void requestTownChoice(int session, int choice);
    private static native void requestBuyer(int session, int member);
    private static native void requestArtifact(int session, int item);
    private static native void requestShopItem(int session, int member, int slot, int word);

    CompanionShopView(Context context, CompanionSkin skin) {
        super(context);
        this.skin = skin;
        LinearLayout panel = new LinearLayout(context);
        panel.setOrientation(LinearLayout.VERTICAL);
        int inset = CompanionSkin.dp(context, 8);
        panel.setPadding(inset, inset, inset, inset);
        addView(panel);
        shopChoices = new LinearLayout(context);
        shopChoices.setOrientation(LinearLayout.VERTICAL);
        panel.addView(shopChoices);
        repairs = new LinearLayout(context);
        repairs.setOrientation(LinearLayout.VERTICAL);
        panel.addView(repairs);
    }

    private TextView choiceButton(String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        onTap(button, v -> { if (v.isShown()) action.run(); });
        return button;
    }

    // A snapshot: the offer's rows, and the Repair picker's rows while it is open.
    void show(ShopOffer offer, Member[] party) {
        setShopOffer(offer, party);
        showRepairs(party);
    }

    private void setShopOffer(ShopOffer offer, Member[] party) {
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
                    int slot = i, word = member.items[i], price = member.shopCosts[i];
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

    // The Repair picker's rows (a hero's bag open, not selling), from each snapshot; none elsewhere.
    private void showRepairs(Member[] party) {
        repairs.removeAllViews();
        if (shopOffer == null || shopOffer.inventorySession == 0 || shopOffer.saleHero >= 0) return;
        for (Member member : party) {
            for (int i = 0; i < member.bag.length; i++) {
                int word = member.items[i];
                if ((word & 0x400) == 0) continue;
                int slot = i, cost = member.shopCosts[i];
                String label = member.name + " · " + member.bag[i] + "\n" + skin.repair + " · " +
                        (cost < 0 ? skin.locked : cost + " " + skin.coins);
                if (cost >= 0 && (shopOffer.owner < 0 || shopOffer.owner == member.id)) {
                    int session = shopOffer.inventorySession;
                    repairs.addView(choiceButton(label, () -> requestShopItem(session, member.id, slot, word)));
                } else {
                    addListText(repairs, label);
                }
            }
        }
        if (repairs.getChildCount() == 0) addListText(repairs, skin.none); // the last one repaired
    }

    boolean shopping() {
        return shopOffer != null && (shopOffer.rows.length != 0 || shopOffer.inventorySession != 0);
    }

    private void addListText(LinearLayout list, String value) {
        TextView label = skin.label(getContext(), 18, false);
        skin.text(label, value, false);
        list.addView(label);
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
}
