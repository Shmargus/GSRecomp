package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.ScrollView;
import java.util.function.IntConsumer;
import java.util.function.IntSupplier;

class CompanionScrollView extends ScrollView {
    private final int touchSlop;
    private float downX, downY;
    private boolean dragged, left;
    // The row a finger went down on, with the snapshot and host turn then (tap).
    private View pressView;
    private int pressSeen, pressTurn;

    CompanionScrollView(Context context) {
        super(context);
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();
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
