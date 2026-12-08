package io.github.shmargus.gsrecomp;

import android.view.MotionEvent;
import android.view.View;
import java.util.function.IntConsumer;
import java.util.function.IntSupplier;

// The touch rule of the battle and Map panels' buttons and rows: finger down marks the
// control, finger up over it confirms, and sliding off or a second finger cancels.
// Each request carries the snapshot seen when the finger went down; zero takes none.
final class CompanionTouch {
    private CompanionTouch() {}

    interface Area { boolean holds(float x, float y); }

    // The quit prompt or Settings menu owns input (UI thread). A press that overlaps it, at finger-down,
    // at lift or in between, confirms nothing, as the native side drops requests made then.
    private static boolean hostOwnsInput;
    private static int hostTurns; // counts each change of owner

    static void hostOwnsInput(boolean owned) {
        if (owned != hostOwnsInput) ++hostTurns;
        hostOwnsInput = owned;
    }

    static boolean hostOwnsInput() { return hostOwnsInput; }

    static int hostTurn() { return hostTurns; }

    // A press that went down at `turn` may confirm now.
    static boolean sameHostTurn(int turn) { return !hostOwnsInput && turn == hostTurns; }

    static boolean inside(View view, float x, float y) {
        return x >= 0 && y >= 0 && x < view.getWidth() && y < view.getHeight();
    }

    // Android batches samples into one event: each of them, history first, stays in the area.
    static boolean stays(MotionEvent e, Area area) {
        for (int i = 0; i < e.getHistorySize(); i++)
            if (!area.holds(e.getHistoricalX(i), e.getHistoricalY(i))) return false;
        return area.holds(e.getX(), e.getY());
    }

    // Nothing more is sent once the finger leaves the view or a second one lands.
    // `down` and `cancel` may be null; `cancel` runs when a marked press ends unconfirmed.
    static void press(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel) {
        press(view, snapshot, down, up, cancel, false);
    }

    // The Map and Party panels' press: also refused when the quit prompt or Settings menu took input
    // since finger-down. The battle panel keeps the plain press above.
    static void hostPress(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel) {
        press(view, snapshot, down, up, cancel, true);
    }

    // `host`: the press also needs the host not to have owned input since finger-down.
    private static void press(View view, IntSupplier snapshot, IntConsumer down, IntConsumer up, Runnable cancel, boolean host) {
        int[] seen = {0}, turn = {0};
        boolean[] alive = {false};
        view.setFocusable(false);
        view.setOnClickListener(v -> { // a screen reader's click
            int now = snapshot.getAsInt();
            if (now != 0 && !(host && hostOwnsInput)) up.accept(now);
        });
        view.setOnTouchListener((v, e) -> {
            int action = e.getActionMasked();
            boolean was = alive[0], confirmed = false;
            if (action == MotionEvent.ACTION_DOWN) {
                seen[0] = snapshot.getAsInt();
                turn[0] = hostTurns;
                alive[0] = seen[0] != 0;
                was = false;
                v.setPressed(alive[0]);
                if (alive[0] && down != null) down.accept(seen[0]);
            } else if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) {
                if (!stays(e, (x, y) -> inside(v, x, y)) || host && !sameHostTurn(turn[0])) alive[0] = false;
                if (action == MotionEvent.ACTION_UP) {
                    confirmed = alive[0];
                    if (confirmed) up.accept(seen[0]);
                    alive[0] = false;
                }
            } else {
                alive[0] = false;
            }
            if (!alive[0]) v.setPressed(false);
            if (was && !alive[0] && !confirmed && cancel != null) cancel.run();
            return true;
        });
    }
}
