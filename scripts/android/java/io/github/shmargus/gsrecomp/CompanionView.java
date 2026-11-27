package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// Placement and selection belong to GameActivity. This view can be rebuilt
// at the new display's density from its activity's last complete snapshot.
final class CompanionView extends LinearLayout {
    enum Tab { Map, Party, Journal, Settings }

    private final Consumer<Tab> selectTab;
    private final IntConsumer selectMember;
    private final IntConsumer selectElement;
    private final Consumer<CompanionJournalView.Page> selectJournal;
    private final Consumer<CompanionSettingsView.Page> selectPage;
    private final Runnable chooseScreen;
    private final Consumer<CompanionView> restore;
    private CompanionSkin skin;
    private int densityDpi;
    private final TextView[] tabs = new TextView[Tab.values().length];
    private TextView area;
    private CompanionPartyView party;
    private CompanionSettingsView settings;
    private LinearLayout exploration;
    private CompanionJournalView journal;
    private Chart chart;

    CompanionView(Context context, Consumer<Tab> tab, IntConsumer member, IntConsumer element,
                  Consumer<CompanionJournalView.Page> journalPage, Consumer<CompanionSettingsView.Page> page,
                  Runnable chooseScreen, Consumer<CompanionView> restore) {
        super(context);
        selectTab = tab;
        selectMember = member;
        selectElement = element;
        selectJournal = journalPage;
        selectPage = page;
        this.chooseScreen = chooseScreen;
        this.restore = restore;
        setOrientation(VERTICAL);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        setClickable(true); // consume touches even in the empty space around the chart
    }

    @Override protected void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        if (skin != null && densityDpi != getResources().getConfiguration().densityDpi) {
            // Frames, glyphs and touch targets were sized in pixels for this display.
            skin = null;
            restore.accept(this);
        }
    }

    void skin(CompanionSkin art) {
        if (art == null || art == skin) return;
        skin = art;
        densityDpi = getResources().getConfiguration().densityDpi;
        removeAllViews();
        Context c = getContext();
        setBackground(skin.frame(c, false));
        int inset = CompanionSkin.dp(c, 12);
        setPadding(inset, inset, inset, inset);
        HorizontalScrollView strip = new HorizontalScrollView(c);
        strip.setHorizontalScrollBarEnabled(false);
        LinearLayout row = new LinearLayout(c);
        strip.addView(row);
        addView(strip, -1, -2);
        for (Tab tab : Tab.values()) {
            TextView button = skin.label(c, 18, true);
            tabs[tab.ordinal()] = button;
            button.setMinWidth(CompanionSkin.dp(c, 80));
            row.addView(button);
            button.setOnClickListener(v -> selectTab.accept(tab));
        }
        exploration = new LinearLayout(c);
        exploration.setOrientation(VERTICAL);
        addView(exploration, -1, -1);
        area = skin.label(c, 22, false);
        area.setPadding(inset, inset, inset, inset);
        area.setAccessibilityHeading(true);
        ScrollView names = new ScrollView(c);
        names.addView(area);
        exploration.addView(names, -1, -2);
        chart = new Chart(c);
        exploration.addView(chart, new LayoutParams(-1, 0, 1));
        party = new CompanionPartyView(c, skin, selectMember);
        addView(party, -1, -1);
        journal = new CompanionJournalView(c, skin, selectJournal, selectElement);
        addView(journal, -1, -1);
        settings = new CompanionSettingsView(c, skin, selectPage, chooseScreen);
        addView(settings, -1, -1);
    }

    void tab(Tab selected) {
        if (skin == null) return;
        String[] labels = {skin.map, skin.party, skin.journal, skin.settings};
        for (Tab tab : Tab.values()) {
            TextView button = tabs[tab.ordinal()];
            button.setSelected(tab == selected);
            skin.text(button, labels[tab.ordinal()], tab == selected);
        }
        TextView active = tabs[selected.ordinal()];
        active.post(() -> active.requestRectangleOnScreen(
                new Rect(0, 0, active.getWidth(), active.getHeight()), true));
        exploration.setVisibility(selected == Tab.Map ? VISIBLE : GONE);
        party.setVisibility(selected == Tab.Party ? VISIBLE : GONE);
        journal.setVisibility(selected == Tab.Journal ? VISIBLE : GONE);
        settings.setVisibility(selected == Tab.Settings ? VISIBLE : GONE);
    }

    void party(CompanionPartyView.Member[] members, int selectedId, int field) {
        if (party != null) party.show(members, selectedId, field);
    }

    void display(CompanionSettingsView.DisplayState state) {
        if (settings != null) settings.showDisplay(state);
    }

    void settingsPage(CompanionSettingsView.Page page) {
        if (settings != null) settings.page(page);
    }

    void audio(int volume, boolean mute, int maxVolume) {
        if (settings != null) settings.show(volume, mute, maxVolume);
    }

    void map(String name, Bitmap art, int x, int y) {
        if (skin == null) return;
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        chart.show(art, x, y);
    }

    void djinn(DjinnTrackerView.Snapshot data, int element) {
        if (journal != null) journal.djinn(data, element);
    }

    void journalPage(CompanionJournalView.Page page) {
        if (journal != null) journal.page(page);
    }

    void treasure(String area, String progress, String[] rows) {
        if (journal != null) journal.treasure(area, progress, rows);
    }

    static Bitmap chart(int width, int height, byte[] tiles, short[] raw) {
        int[] palette = CompanionSkin.colors(raw);
        int[] argb = new int[width * height];
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                int tile = (y / 8) * (width / 8) + x / 8;
                int ink = tiles[tile * 64 + (y & 7) * 8 + (x & 7)] & 255;
                if (ink >= palette.length) return null;
                argb[y * width + x] = palette[ink];
            }
        }
        return Bitmap.createBitmap(argb, width, height, Bitmap.Config.ARGB_8888);
    }

    private static final class Chart extends View {
        private final Rect bounds = new Rect();
        private final Paint paint = new Paint();
        private Bitmap image;
        private int x, y;
        Chart(Context c) { super(c); paint.setFilterBitmap(false); }
        void show(Bitmap art, int mx, int my) {
            if (image == art && mx == x && my == y) return;
            image = art;
            x = mx;
            y = my;
            invalidate();
        }
        @Override protected void onDraw(Canvas c) {
            if (image == null || x < 0 || y < 0) return;
            int w = image.getWidth(), h = image.getHeight();
            float fit = Math.min((float)getWidth() / w, (float)getHeight() / h);
            int dw = Math.round(fit * w), dh = Math.round(fit * h);
            int left = (getWidth() - dw) / 2, top = (getHeight() - dh) / 2;
            bounds.set(left, top, left + dw, top + dh);
            paint.setColor(0xffffffff);
            c.drawBitmap(image, null, bounds, paint);
            float mx = left + (x + .5f) * fit, my = top + (y + .5f) * fit;
            float unit = Math.max(1, fit);
            paint.setColor(0xff000000);
            c.drawCircle(mx, my, 3 * unit, paint);
            paint.setColor(0xffffdf80);
            c.drawCircle(mx, my, 2 * unit, paint);
            paint.setColor(0xffffffff);
            c.drawCircle(mx, my, unit, paint);
        }
    }
}
