package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Rect;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

// The Inn and Sanctum rows, shown on the Party tab while a service offers them, until 1.5 T3 moves
// them onto the Town panel (android_display.h android_set_shop). The shop has its own panel
// (CompanionTownPanel); every fee and choice here comes from native.
final class CompanionShopView extends CompanionScrollView {
    static final class ShopOffer {
        final int session, recipient;
        final String[] rows;
        final int[] townChoices;

        ShopOffer(int session, int recipient, String[] rows, int[] townChoices) {
            this.session = session;
            this.recipient = recipient;
            this.rows = rows;
            this.townChoices = townChoices;
        }
    }

    private final CompanionSkin skin;
    private final LinearLayout shopChoices;
    private ShopOffer shopOffer;

    private static native void requestTownChoice(int session, int choice);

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
    }

    private TextView choiceButton(String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, true);
        onTap(button, v -> { if (v.isShown()) action.run(); });
        return button;
    }

    // A snapshot: the heading, then each town choice, or a line of information.
    void show(ShopOffer offer) {
        if (shopOffer == offer) return;
        boolean entering = shopOffer == null || shopOffer.rows.length == 0;
        boolean moved = entering || offer.session != shopOffer.session || offer.recipient != shopOffer.recipient;
        shopOffer = offer;
        shopChoices.removeAllViews();
        if (offer.rows.length == 0) return;
        cancelTap();
        if (entering) scrollTo(0, 0);
        addListText(shopChoices, offer.rows[0]);
        for (int i = 0; i < offer.townChoices.length && i + 1 < offer.rows.length; i++) {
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
    }

    boolean shopping() {
        return shopOffer != null && shopOffer.rows.length != 0;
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
}
