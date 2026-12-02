package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.ScrollView;

class CompanionScrollView extends ScrollView {
    private final int touchSlop;
    private float downX, downY;
    private boolean dragged, left;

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
