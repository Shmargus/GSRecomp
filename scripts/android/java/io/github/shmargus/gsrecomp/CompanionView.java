package io.github.shmargus.gsrecomp;

import android.content.Context;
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
    private final Consumer<Boolean> selectTab;
    private final IntConsumer selectElement;
    private CompanionSkin skin;
    private TextView mapTab, journalTab, area;
    private LinearLayout exploration;
    private DjinnTrackerView journal;
    private Chart chart;

    CompanionView(Context context, Consumer<Boolean> tab, IntConsumer element) {
        super(context);
        selectTab = tab;
        selectElement = element;
        setOrientation(VERTICAL);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        setClickable(true); // consume touches even in the empty space around the chart
    }

    void skin(CompanionSkin art) {
        if (art == null || art == skin) return;
        skin = art;
        removeAllViews();
        Context c = getContext();
        setBackground(skin.frame(c, false));
        int inset = CompanionSkin.dp(c, 12);
        setPadding(inset, inset, inset, inset);
        HorizontalScrollView strip = new HorizontalScrollView(c);
        strip.setHorizontalScrollBarEnabled(false);
        LinearLayout tabs = new LinearLayout(c);
        strip.addView(tabs);
        addView(strip, -1, -2);
        mapTab = skin.label(c, 18, true);
        journalTab = skin.label(c, 18, true);
        for (TextView tab : new TextView[]{mapTab, journalTab}) {
            tab.setMinWidth(CompanionSkin.dp(c, 80));
            tabs.addView(tab);
            tab.setOnClickListener(v -> selectTab.accept(tab == journalTab));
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
        journal = new DjinnTrackerView(c, skin, selectElement);
        addView(journal, -1, -1);
    }

    void tab(boolean inJournal) {
        if (skin == null) return;
        mapTab.setSelected(!inJournal);
        journalTab.setSelected(inJournal);
        skin.text(mapTab, skin.map, !inJournal);
        skin.text(journalTab, skin.journal, inJournal);
        exploration.setVisibility(inJournal ? GONE : VISIBLE);
        journal.setVisibility(inJournal ? VISIBLE : GONE);
    }

    void map(String name, Bitmap art, int x, int y) {
        if (skin == null) return;
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        chart.show(art, x, y);
    }

    void djinn(DjinnTrackerView.Snapshot data, int element) {
        if (journal != null) journal.show(data, element);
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
