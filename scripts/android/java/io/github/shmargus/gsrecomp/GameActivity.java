package io.github.shmargus.gsrecomp;

import android.app.Presentation;
import android.content.pm.ApplicationInfo;
import android.content.res.Configuration;
import android.hardware.display.DisplayManager;
import android.util.Log;
import android.view.Display;
import android.view.MotionEvent;
import android.view.WindowManager;
import android.widget.Button;

import androidx.core.util.Consumer;
import androidx.window.java.layout.WindowInfoTrackerCallbackAdapter;
import androidx.window.layout.DisplayFeature;
import androidx.window.layout.FoldingFeature;
import androidx.window.layout.WindowInfoTracker;
import androidx.window.layout.WindowLayoutInfo;

import java.util.ArrayList;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends GsrActivity implements DisplayManager.DisplayListener {
    private static final String TAG = "GSRecomp";
    // Non-null only while the debug probe is resumed. All callbacks run on the UI thread.
    private DisplayManager displays;
    private Presentation companion;
    private int taps;

    private WindowInfoTrackerCallbackAdapter windowTracker;
    private final Consumer<WindowLayoutInfo> layoutListener = GameActivity::logWindowLayout;

    private static void logWindowLayout(WindowLayoutInfo layout) {
        for (DisplayFeature feature : layout.getDisplayFeatures()) {
            if (feature instanceof FoldingFeature) {
                FoldingFeature fold = (FoldingFeature) feature;
                if (fold.isSeparating()) {
                    Log.i(TAG, "Game separating hinge bounds=" + fold.getBounds().toShortString()
                            + " orientation=" + fold.getOrientation());
                    return;
                }
            }
        }
        Log.i(TAG, "Game separating hinge absent");
    }

    @Override
    protected void onStart() {
        super.onStart();
        windowTracker = new WindowInfoTrackerCallbackAdapter(WindowInfoTracker.getOrCreate(this));
        windowTracker.addWindowLayoutInfoListener(this, getMainExecutor(), layoutListener);
    }

    @Override
    protected void onStop() {
        windowTracker.removeWindowLayoutInfoListener(layoutListener);
        super.onStop();
    }

    @Override
    protected String part() { return "game"; }

    @Override
    protected void onResume() {
        super.onResume();
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        displays = getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, null);
        reconcileDisplays();
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        reconcileDisplays();
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        reconcileDisplays();
    }

    @Override public void onDisplayAdded(int id) { reconcileDisplays(); }
    @Override public void onDisplayChanged(int id) { reconcileDisplays(); }
    @Override public void onDisplayRemoved(int id) { reconcileDisplays(); }

    private void reconcileDisplays() {
        if (displays == null) return;
        Display host = getWindow().getDecorView().getDisplay();
        if (host == null) return; // Initial resume can precede decor attachment.

        ArrayList<Integer> candidates = new ArrayList<>();
        Display target = null;
        for (Display display : displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) {
            if (display.getDisplayId() != host.getDisplayId() && display.isValid()
                    && display.getState() == Display.STATE_ON) {
                candidates.add(display.getDisplayId());
                target = display;
            }
        }
        Log.d(TAG, "Game host=" + host.getDisplayId() + " eligible companions=" + candidates);
        if (candidates.size() != 1) {
            dismissCompanion();
            return;
        }
        if (companion != null && companion.isShowing()
                && companion.getDisplay().getDisplayId() == target.getDisplayId()) return;
        dismissCompanion();
        try {
            showCompanion(target);
        } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException e) {
            Log.w(TAG, "Cannot show companion on display=" + target.getDisplayId(), e);
        }
    }

    private void showCompanion(Display display) {
        Presentation window = new Presentation(this, display);
        window.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        Button button = new Button(window.getContext());
        button.setAllCaps(false);
        button.setTextSize(32);
        button.setText("Taps " + taps);
        button.setOnTouchListener((view, event) -> {
            traceTouch("Companion", view.getDisplay(), event);
            return false; // Let the Button recognize the click.
        });
        button.setOnClickListener(view -> {
            ++taps;
            button.setText("Taps " + taps);
            Log.i(TAG, "Companion click display=" + display.getDisplayId() + " taps=" + taps);
        });
        window.setContentView(button);
        window.setOnDismissListener(dialog -> {
            if (companion == window) companion = null;
            Log.i(TAG, "Companion dismissed display=" + display.getDisplayId());
        });
        window.show();
        companion = window;
        Log.i(TAG, "Companion attached display=" + display.getDisplayId() + " taps=" + taps);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (displays != null) traceTouch("Game", getWindow().getDecorView().getDisplay(), event);
        return super.dispatchTouchEvent(event);
    }

    private static void traceTouch(String receiver, Display display, MotionEvent event) {
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_MOVE) return;
        int index = event.getActionIndex();
        Log.d(TAG, receiver + " touch " + MotionEvent.actionToString(event.getAction())
                + " display=" + (display == null ? "detached" : display.getDisplayId())
                + " x=" + event.getX(index) + " y=" + event.getY(index));
    }

    private void dismissCompanion() {
        if (companion != null) {
            companion.dismiss();
            companion = null;
        }
    }

    private void stopProbe() {
        if (displays == null) return;
        DisplayManager manager = displays;
        displays = null;
        manager.unregisterDisplayListener(this);
        dismissCompanion();
    }

    @Override
    protected void onPause() {
        stopProbe();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        stopProbe();
        super.onDestroy();
    }
}
