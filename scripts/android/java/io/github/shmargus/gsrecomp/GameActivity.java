package io.github.shmargus.gsrecomp;

import android.app.Presentation;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.hardware.display.DisplayManager;
import android.util.Log;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.RelativeLayout;

import androidx.core.graphics.Insets;
import androidx.core.util.Consumer;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.window.java.layout.WindowInfoTrackerCallbackAdapter;
import androidx.window.layout.DisplayFeature;
import androidx.window.layout.FoldingFeature;
import androidx.window.layout.WindowInfoTracker;
import androidx.window.layout.WindowLayoutInfo;

import org.libsdl.app.SDLSurface;

import java.util.ArrayList;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends GsrActivity implements DisplayManager.DisplayListener {
    private static final String TAG = "GSRecomp";
    // Non-null only while the debug probe is resumed. All callbacks run on the UI thread.
    private DisplayManager displays;
    private Presentation companion;
    private Button paneButton;
    private ViewGroup.LayoutParams fullscreenParams;
    private int taps;

    private WindowInfoTrackerCallbackAdapter windowTracker;
    private FoldingFeature hinge;
    private final Consumer<WindowLayoutInfo> layoutListener = this::onWindowLayout;
    private final ViewTreeObserver.OnGlobalLayoutListener contentListener = () -> {
        if (hinge != null) reconcileDisplays();
    };

    private void onWindowLayout(WindowLayoutInfo layout) {
        hinge = null;
        for (DisplayFeature feature : layout.getDisplayFeatures()) {
            if (feature instanceof FoldingFeature) {
                FoldingFeature fold = (FoldingFeature) feature;
                if (fold.isSeparating()) {
                    hinge = fold;
                    break;
                }
            }
        }
        Log.i(TAG, hinge == null ? "Game separating hinge absent"
                : "Game separating hinge bounds=" + hinge.getBounds().toShortString()
                + " orientation=" + hinge.getOrientation());
        reconcileDisplays();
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
        hinge = null;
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
        if (mLayout != null) mLayout.getViewTreeObserver().addOnGlobalLayoutListener(contentListener);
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

        if (hinge != null && showPanes()) return;
        clearPanes();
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

    private boolean showPanes() {
        if (mLayout == null || !mLayout.isLaidOut()) return false;
        // FoldingFeature bounds are window-relative. Intersect the inset-safe
        // window with SDL's actual content before converting to parent coordinates.
        View decor = getWindow().getDecorView();
        WindowInsetsCompat windowInsets = ViewCompat.getRootWindowInsets(mLayout);
        Insets insets = windowInsets == null ? Insets.NONE : windowInsets.getInsets(
                WindowInsetsCompat.Type.systemBars() | WindowInsetsCompat.Type.displayCutout());
        int[] origin = new int[2];
        mLayout.getLocationInWindow(origin);
        Rect game = new Rect(insets.left, insets.top,
                decor.getWidth() - insets.right, decor.getHeight() - insets.bottom);
        if (!game.intersect(origin[0], origin[1], origin[0] + mLayout.getWidth(),
                origin[1] + mLayout.getHeight())) return false;
        game.offset(-origin[0], -origin[1]);
        Rect other = new Rect(game);
        Rect fold = new Rect(hinge.getBounds());
        fold.offset(-origin[0], -origin[1]);
        if (hinge.getOrientation() == FoldingFeature.Orientation.HORIZONTAL) {
            if (fold.left > game.left || fold.right < game.right) return false;
            game.bottom = fold.top;
            other.top = fold.bottom;
        } else {
            if (fold.top > game.top || fold.bottom < game.bottom) return false;
            if (mLayout.getLayoutDirection() == View.LAYOUT_DIRECTION_RTL) {
                game.left = fold.right;
                other.right = fold.left;
            } else {
                game.right = fold.left;
                other.left = fold.right;
            }
        }
        if (game.isEmpty() || other.isEmpty()) return false;
        if (paneButton == null) {
            dismissCompanion();
            fullscreenParams = mSurface.getLayoutParams();
            paneButton = createCounter(this);
            mLayout.addView(paneButton);
        }
        place(mSurface, game);
        place(paneButton, other);
        return true;
    }

    private static void place(View child, Rect pane) {
        RelativeLayout.LayoutParams current = (RelativeLayout.LayoutParams) child.getLayoutParams();
        if (current.width == pane.width() && current.height == pane.height()
                && current.leftMargin == pane.left && current.topMargin == pane.top) return;
        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(pane.width(), pane.height());
        params.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        params.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        params.leftMargin = pane.left;
        params.topMargin = pane.top;
        child.setLayoutParams(params);
    }

    private void clearPanes() {
        if (paneButton == null) return;
        mLayout.removeView(paneButton);
        paneButton = null;
        mSurface.setLayoutParams(fullscreenParams);
        fullscreenParams = null;
    }

    private void showCompanion(Display display) {
        Presentation window = new Presentation(this, display);
        window.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        window.setContentView(createCounter(window.getContext()));
        window.setOnDismissListener(dialog -> {
            if (companion == window) companion = null;
            Log.i(TAG, "Companion dismissed display=" + display.getDisplayId());
        });
        window.show();
        companion = window;
        Log.i(TAG, "Companion attached display=" + display.getDisplayId() + " taps=" + taps);
    }

    private Button createCounter(Context context) {
        Button button = new Button(context);
        button.setFocusable(false); // D-pad and gamepad events stay with SDL.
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
            Log.i(TAG, "Companion click display=" + view.getDisplay().getDisplayId() + " taps=" + taps);
        });
        return button;
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) {
            return super.createSDLSurface(context);
        }
        return new SDLSurface(context) {
            @Override
            public boolean onTouch(View view, MotionEvent event) {
                traceTouch("SDL surface", getDisplay(), event);
                return super.onTouch(view, event);
            }
        };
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
        if (mLayout != null) mLayout.getViewTreeObserver().removeOnGlobalLayoutListener(contentListener);
        clearPanes();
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
