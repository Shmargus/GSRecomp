package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Space;
import java.util.ArrayList;
import java.util.List;
import java.util.function.IntConsumer;
import java.util.function.IntSupplier;

class CompanionScrollView extends ScrollView {
    private final int touchSlop;
    private float downX, downY;
    private boolean dragged, left;
    // The row a finger went down on, with the snapshot and host turn then (tap).
    private View pressView;
    private int pressSeen, pressTurn;
    // Whole rows (rows()): the cue's skin and game-pixel scale (0: off), and the band trimmed off the viewport.
    private CompanionSkin skin;
    private int cueScale, trim;
    private final Paint ink = new Paint();
    // The band's least height in game pixels: a 4-pixel arrow, its shadow and a margin.
    private static final int CUE = 8;
    // Row spans (rowSpans) at the last layout; a finger is down (held); a gesture's scroll waits to settle.
    private final List<Integer> tops = new ArrayList<>();
    private boolean held, settling, coasting;
    // The space added under the content's last row (bottom padding past its own) so the end rests on a row top: the
    // content it was added to and the padding set there. Padding leaves the rows where they lay (a minimum height
    // would stretch weighted or centred content); a caller's own padding reset drops it.
    private View padded;
    private int extra, paddedTo;
    private final Runnable settler = this::settle;
    // No scroll for this long after a finger lifts: the fling has stopped.
    private static final int REST_MS = 80;

    CompanionScrollView(Context context) {
        super(context);
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();
    }

    // A list that ends on a whole row (Battle, Party, Town, Map): while its rows overflow, the viewport stops at the
    // last row that shows whole at the top of the scroll (a row: a shown child of the content's vertical
    // LinearLayouts that is not one itself, so a line of cells is one row), and the band below it shows the DS arrow
    // of each edge with rows past it, `scale` game pixels in the skin's ink. A drag or fling comes to rest on a row
    // top (settle), and scrolled to the end the top row and the last row show whole, any space left below the last.
    // At any scroll the drawing stops at the last row that ends inside the viewport, and the band from there down
    // holds the arrows (wholeEnd), so mixed row heights never leave a part row. A finger going down in the band
    // presses no hidden row; it still drags.
    void rows(CompanionSkin skin, int scale) {
        this.skin = skin;
        cueScale = scale;
        requestLayout();
    }

    // The height rows show in: the scroll's less its padding, the trimmed band included.
    int viewport() { return getHeight() - getPaddingTop() - getPaddingBottom(); }

    // The content's measured height without the space added for the end's rest: a fit ladder's measure of the page.
    int rowsHeight() {
        if (getChildCount() == 0) return 0;
        View content = getChildAt(0);
        return content.getMeasuredHeight() - content.getPaddingBottom() + ownPadding(content);
    }

    // The content's own bottom padding (the added space dropped when it is another view or the padding was reset).
    private int ownPadding(View content) {
        if (content != padded || content.getPaddingBottom() != paddedTo) {
            padded = content;
            extra = 0;
            paddedTo = content.getPaddingBottom();
        }
        return paddedTo - extra;
    }

    @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
        super.onLayout(changed, l, t, r, b);
        if (cueScale == 0 || getChildCount() == 0) return;
        View content = getChildAt(0);
        tops.clear();
        int base = getPaddingBottom() - trim, room = getHeight() - getPaddingTop() - base, band = 0;
        int own = ownPadding(content), last = rowSpans(content, 0, tops) - extra, floor = 0; // its height less the space
        int rowsEnd = 0; // the last row's bottom: padding below it may be cut, so a list whose rows fit is not trimmed
        for (int i = 1; i < tops.size(); i += 2) rowsEnd = Math.max(rowsEnd, tops.get(i));
        if (rowsEnd > room) {
            int limit = room - CUE * cueScale, end = 0;
            for (int i = 0; i < tops.size(); i += 2) if (tops.get(i + 1) <= limit) end = Math.max(end, tops.get(i + 1));
            band = room - (end > 0 ? end : limit); // a first row taller than the room shows cut, above the cue
            // The scroll reaches the first row top from which the rest shows whole, so the end rests on whole rows.
            int view = room - band, rest = 0;
            for (int i = tops.size() - 2; i >= 0; i -= 2) if (last - tops.get(i) <= view) rest = tops.get(i);
            floor = rest + view;
        }
        int want = Math.max(0, floor - last);
        if (want != extra) {
            extra = want;
            paddedTo = own + want;
            content.setPadding(content.getPaddingLeft(), content.getPaddingTop(), content.getPaddingRight(), paddedTo);
        }
        // A pass that moved the range (a strip coming or going) may leave the scroll clamped between stops: it settles.
        if (!held && !tops.isEmpty()) {
            settling = true;
            removeCallbacks(settler);
            postDelayed(settler, REST_MS);
        }
        if (band == trim) return;
        trim = band; // the next layout pass (the padding's request) clamps the scroll to the new range
        setPadding(getPaddingLeft(), getPaddingTop(), getPaddingRight(), base + trim);
    }

    // Each row's top and bottom (content pixels, `top`: the view's own top there) into `spans`, pairwise; returns
    // the view's bottom (a column's padding and margins included). A framed column (a card) is one row.
    private static int rowSpans(View view, int top, List<Integer> spans) {
        int bottom = top + view.getHeight();
        if (!(view instanceof LinearLayout) || ((LinearLayout) view).getOrientation() != LinearLayout.VERTICAL
                || view.getBackground() instanceof CompanionSkin.Cell) {
            spans.add(top);
            spans.add(bottom);
            return bottom;
        }
        ViewGroup column = (ViewGroup) view;
        for (int i = 0; i < column.getChildCount(); i++) {
            View child = column.getChildAt(i);
            if (child.getVisibility() == GONE || child.getHeight() == 0 || child instanceof Space) continue; // gaps are no rows
            rowSpans(child, top + child.getTop(), spans);
        }
        return bottom;
    }

    // The bottom (content pixels) of the last row that ends inside the viewport at the current scroll; the
    // viewport's end when no row starting below the top ends inside it, or a row taller than the viewport runs past
    // its end (that row never shows whole; its part shows).
    private int wholeEnd() {
        int y = getScrollY(), view = viewport(), end = y + view, whole = 0;
        for (int i = 0; i < tops.size(); i += 2) {
            int top = tops.get(i), bottom = tops.get(i + 1);
            if (bottom - top > view && top < end && bottom > end) return end;
            if (bottom <= end) whole = Math.max(whole, bottom);
        }
        return whole > y ? whole : end;
    }

    // Children draw down to the last whole row only (wholeEnd); the band below is the cue's.
    @Override protected void dispatchDraw(Canvas canvas) {
        if (trim == 0 || skin == null) {
            super.dispatchDraw(canvas);
            return;
        }
        canvas.save();
        canvas.clipRect(getScrollX(), getScrollY(), getScrollX() + getWidth(), getPaddingTop() + wholeEnd());
        super.dispatchDraw(canvas);
        canvas.restore();
    }

    // At rest after a finger's drag or fling, the scroll settles on the nearest row top (or the start), so the top
    // row shows whole; inside a row taller than the viewport it rests where it stopped, so all of that row is reachable.
    // The snap stays pending until it arrives, so a finger stopping it settles again on lifting.
    private void settle() {
        if (!settling || held || tops.isEmpty()) return;
        settling = false;
        int y = getScrollY(), view = viewport(), most = Math.max(0, getChildAt(0).getHeight() - view), best = 0;
        for (int i = 0; i < tops.size(); i += 2) {
            int top = tops.get(i), bottom = tops.get(i + 1);
            if (bottom - top > view && top < y && y < bottom) return;
            if (top <= most && Math.abs(top - y) < Math.abs(best - y)) best = top;
        }
        if (best == y) return;
        settling = true;
        smoothScrollTo(0, best);
    }

    // A scroll by other means than a finger (a screen reader's page, a mouse wheel) settles the same way.
    private boolean settleAfter(boolean scrolled) {
        if (scrolled && cueScale != 0 && !held) {
            settling = true;
            removeCallbacks(settler);
            postDelayed(settler, REST_MS);
        }
        return scrolled;
    }

    @Override public boolean performAccessibilityAction(int action, android.os.Bundle arguments) {
        boolean scrolled = super.performAccessibilityAction(action, arguments);
        return action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD
                || action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD
                ? settleAfter(scrolled) : scrolled;
    }

    @Override public boolean onGenericMotionEvent(MotionEvent e) {
        return settleAfter(super.onGenericMotionEvent(e));
    }

    @Override protected void onScrollChanged(int l, int t, int oldl, int oldt) {
        super.onScrollChanged(l, t, oldl, oldt);
        if (!settling) return;
        removeCallbacks(settler);
        postDelayed(settler, REST_MS);
    }

    // The arrows in the band (from the last whole row to the viewport's end and the trim below it): up while rows
    // lie above the viewport, down while rows lie below, side by side.
    @Override public void draw(Canvas canvas) {
        super.draw(canvas);
        if (trim == 0 || skin == null || getChildCount() == 0) return;
        int y = getScrollY(), range = getChildAt(0).getHeight() - viewport();
        boolean up = y > 0, down = y < range;
        if (!up && !down) return;
        int u = cueScale, bandTop = getPaddingTop() + wholeEnd(), band = y + getPaddingTop() + viewport() + trim - bandTop;
        int arrowTop = bandTop + (band - 5 * u) / 2, middle = getWidth() / 2;
        if (up) arrow(canvas, down ? middle - 6 * u : middle, arrowTop, true);
        if (down) arrow(canvas, up ? middle + 6 * u : middle, arrowTop, false);
    }

    // A 7-pixel-wide, 4-high triangle centred on x, its shadow one pixel down and right as the font draws its strokes.
    private void arrow(Canvas canvas, int x, int top, boolean up) {
        int u = cueScale;
        for (int shade = 1; shade >= 0; shade--) {
            ink.setColor(skin.palette[shade == 1 ? 3 : 1]);
            for (int row = 0; row < 4; row++) {
                int half = up ? row : 3 - row, at = top + (row + shade) * u, left = x - u / 2 - half * u + shade * u;
                canvas.drawRect(left, at, left + (2 * half + 1) * u, at + u, ink);
            }
        }
    }

    @Override public boolean onInterceptTouchEvent(MotionEvent e) {
        boolean taken = super.onInterceptTouchEvent(e);
        if (trim > 0 && e.getActionMasked() == MotionEvent.ACTION_DOWN
                && e.getY() >= getPaddingTop() + wholeEnd() - getScrollY())
            return true;
        return taken;
    }

    // The scroll that shows content pixels top..bottom (a row, a cursor's target): unmoved while they show; below,
    // the first row top from which they show whole (their own top when taller than the viewport), so the top row
    // stays whole too; above, their top. A reveal (a cursor's move) takes over from a snap pending or under way.
    int revealTo(int top, int bottom) {
        if (getChildCount() == 0) return 0;
        if (settling) {
            settling = false;
            removeCallbacks(settler);
            smoothScrollBy(0, 0); // stops the snap's animation
        }
        int y = getScrollY(), view = viewport(), to = y;
        if (bottom > y + view && top > y) {
            to = Math.min(top, bottom - view);
            int whole = Integer.MAX_VALUE;
            for (int i = 0; i < tops.size(); i += 2) {
                int t = tops.get(i);
                if (t >= bottom - view && t <= top) whole = Math.min(whole, t);
            }
            if (whole != Integer.MAX_VALUE) to = whole;
        } else if (top < y) {
            to = top;
        }
        return Math.max(0, Math.min(to, Math.max(0, getChildAt(0).getHeight() - view)));
    }

    // Brings a row into the trimmed viewport on a row top (revealTo), as ScrollView does into the whole height.
    @Override protected int computeScrollDeltaToGetChildRectOnScreen(Rect rect) {
        if (trim == 0 || getChildCount() == 0) return super.computeScrollDeltaToGetChildRectOnScreen(rect);
        int at = getChildAt(0).getTop();
        return revealTo(rect.top - at, rect.bottom - at) - getScrollY();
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
        held = action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_CANCEL;
        // A finger that stops a fling before its settle still settles on lifting, though it did not drag.
        if (action == MotionEvent.ACTION_DOWN) coasting = settling;
        removeCallbacks(settler);
        settling = !held && (dragged || coasting);
        if (settling) postDelayed(settler, REST_MS);
        return super.dispatchTouchEvent(e);
    }

    final void cancelTap() {
        dragged = true;
        pressView = null;
        pressSeen = 0;
    }

    // The snapshot a finger on a row went down on, until it lifts or the press is cancelled (0 none).
    final int pressSeen() { return pressSeen; }

    // A row's press, the scroll twin of CompanionTouch.press: finger-down takes the snapshot (`seen`, 0: nothing
    // to press) and runs `down(seen)`; a lift on the row with no drag sends `up(seen)`; any other end runs
    // `cancel`. A screen reader's click is a press and lift at once on the snapshot now. `up` checks whether its
    // own state still holds. `down` and `cancel` may be null.
    final void tap(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel) {
        tap(view, snapshot, down, up, cancel, false);
    }

    // As CompanionTouch.hostPress: also refused when the quit prompt or Settings menu owns input at finger-down
    // (no `down` then), or took it since.
    final void hostTap(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel) {
        tap(view, snapshot, down, up, cancel, true);
    }

    private void tap(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel, boolean host) {
        onTap(view, () -> {
            pressView = view;
            pressSeen = snapshot.getAsInt();
            pressTurn = CompanionTouch.hostTurn();
            if (pressSeen != 0 && !(host && CompanionTouch.hostOwnsInput()) && down != null) down.accept(pressSeen);
        }, () -> {
            pressView = null;
            pressSeen = 0;
            if (cancel != null) cancel.run();
        }, v -> {
            boolean touched = pressView == v;
            int seen = touched ? pressSeen : snapshot.getAsInt();
            pressView = null;
            pressSeen = 0;
            boolean free = !host || (touched ? CompanionTouch.sameHostTurn(pressTurn) : !CompanionTouch.hostOwnsInput());
            if (seen == 0 || !v.isShown() || !free) {
                if (cancel != null) cancel.run();
                return;
            }
            if (!touched && down != null) down.accept(seen);
            up.accept(seen);
        });
    }

    final void onTap(View view, OnClickListener listener) {
        onTap(view, null, null, listener);
    }

    // `down` runs at touch-down, for a click that must match what was touched,
    // and `cancel` when that touch will not click.
    final void onTap(View view, Runnable down, Runnable cancel, OnClickListener listener) {
        view.setOnClickListener(listener);
        view.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                left = false;
                if (down != null) down.run();
            } else {
                // Stacked rows: a finger lifted on the next one does not take this one.
                for (int i = 0; i < e.getHistorySize(); i++)
                    left |= outside(v, e.getHistoricalX(i), e.getHistoricalY(i));
                left |= outside(v, e.getX(), e.getY());
            }
            if (e.getActionMasked() == MotionEvent.ACTION_CANCEL && cancel != null) cancel.run();
            if (e.getActionMasked() != MotionEvent.ACTION_UP || !(dragged || left)) return false;
            if (cancel != null) cancel.run();
            // Cancel only a child that still owns the gesture. Scroll containers
            // receive their regular release, including fling velocity.
            MotionEvent cancelEvent = MotionEvent.obtain(e);
            cancelEvent.setAction(MotionEvent.ACTION_CANCEL);
            v.onTouchEvent(cancelEvent);
            cancelEvent.recycle();
            return true;
        });
    }

    private static boolean outside(View v, float x, float y) {
        return x < 0 || y < 0 || x >= v.getWidth() || y >= v.getHeight();
    }

    private boolean moved(float x, float y) {
        return Math.abs(x - downX) > touchSlop || Math.abs(y - downY) > touchSlop;
    }
}
