package io.github.shmargus.gsrecomp;

import android.app.AlertDialog;
import android.app.Presentation;
import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
import android.widget.RelativeLayout;
import android.widget.Toast;

import androidx.core.graphics.Insets;
import androidx.core.util.Consumer;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.window.java.layout.WindowInfoTrackerCallbackAdapter;
import androidx.window.layout.DisplayFeature;
import androidx.window.layout.FoldingFeature;
import androidx.window.layout.WindowInfoTracker;
import androidx.window.layout.WindowLayoutInfo;

import java.util.ArrayList;
import java.util.Set;
import java.util.TreeMap;

// Places a companion beside the SDL surface or on a selected presentation display.
abstract class CompanionActivity extends GsrActivity implements DisplayManager.DisplayListener {
    protected static final String TAG = "GSRecomp";
    private DisplayManager displays;
    private boolean resumed;
    private CompanionChoice choice = CompanionChoice.AUTOMATIC;
    private int lastDisplay = Display.INVALID_DISPLAY; // Where this activity last placed a presentation.
    private AlertDialog picker;
    private Set<Integer> pickerTargets;
    // The attached companion, and its window when that is a presentation.
    private CompanionMenu menuPane;
    private Presentation companion;
    private boolean displayChanged; // Since the presentation was built.
    // The attachment owns the menu's size: both are read once per attachment.
    private float companionDensity, companionFontScale;
    private int menuShowing; // The native menu's last state (CompanionMenu.showMenu).
    private final Runnable retry = this::reconcileDisplays;
    private boolean companionRequested;
    protected abstract View createCompanionContent(Context context);
    protected boolean canUsePane(Rect bounds) { return !bounds.isEmpty(); }
    protected void companionAttached() {}
    protected void companionDetached() {}
    protected final boolean hasCompanion() { return menuPane != null; }
    public CompanionMenu.Target getCompanionMenuTarget() { return CompanionMenu.target(); }

    private ViewGroup.LayoutParams fullscreenParams;

    private WindowInfoTrackerCallbackAdapter windowTracker;
    private FoldingFeature hinge;
    private boolean layoutReported;
    private final Consumer<WindowLayoutInfo> layoutListener = this::onWindowLayout;
    private final ViewTreeObserver.OnGlobalLayoutListener contentListener = () -> {
        if (choice.mode != CompanionChoice.Mode.Single && hinge != null) reconcileDisplays();
    };

    private void onWindowLayout(WindowLayoutInfo layout) {
        layoutReported = true;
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
        Log.i(TAG, hinge == null ? part() + " separating hinge absent"
                : part() + " separating hinge bounds=" + hinge.getBounds().toShortString()
                + " orientation=" + hinge.getOrientation());
        reconcileDisplays();
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (displays == null) return;
        windowTracker = new WindowInfoTrackerCallbackAdapter(WindowInfoTracker.getOrCreate(this));
        windowTracker.addWindowLayoutInfoListener(this, getMainExecutor(), layoutListener);
    }

    @Override
    protected void onStop() {
        if (windowTracker != null) windowTracker.removeWindowLayoutInfoListener(layoutListener);
        layoutReported = false;
        hinge = null;
        super.onStop();
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries) return;

        displays = getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, null); // For the whole activity, even while paused.
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (displays == null) return;
        resumed = true;
        setChoice(CompanionChoice.load(this, choice)); // Another activity can have changed it.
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

    @Override public void onDisplayAdded(int id) { attachmentChanged(); }
    @Override public void onDisplayChanged(int id) {
        displayChanged = true;
        reconcileDisplays();
    }
    @Override public void onDisplayRemoved(int id) { attachmentChanged(); }

    private void attachmentChanged() {
        dismissPicker(); // Its rows referred to the previous set of attachments.
        reconcileDisplays();
    }

    // In the order they were attached, as Android numbers displays.
    private TreeMap<Integer, Display> attachedDisplays(Display host) {
        TreeMap<Integer, Display> attached = new TreeMap<>();
        for (Display display : displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) {
            if (display.getDisplayId() != host.getDisplayId() && display.isValid())
                attached.put(display.getDisplayId(), display);
        }
        return attached;
    }

    // A panel stays attached while it sleeps, and can wake after its activity resumes.
    private static TreeMap<Integer, Display> onDisplays(TreeMap<Integer, Display> attached) {
        TreeMap<Integer, Display> on = new TreeMap<>(attached);
        on.values().removeIf(display -> display.getState() != Display.STATE_ON);
        return on;
    }

    // SDL delivers the native menu and chooser commands on the UI thread.
    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == COMMAND_USER + 1) {
            menuShowing = (Integer)param;
            if (menuPane != null) menuPane.showMenu(menuShowing);
            return true;
        }
        if (command != COMMAND_USER) return super.onUnhandledMessage(command, param);
        chooseCompanionScreen();
        return true;
    }

    protected void requestCompanion(boolean requested) {
        companionRequested = requested;
        reconcileDisplays();
    }

    protected final void chooseCompanionScreen() {
        Display host = getWindow().getDecorView().getDisplay();
        if (resumed && host != null && picker == null) showPicker(host);
    }

    private void setChoice(CompanionChoice next) {
        if (next != choice) lastDisplay = Display.INVALID_DISPLAY; // Automatic starts afresh.
        choice = next;
    }

    private void showPicker(Display host) {
        TreeMap<Integer, Display> attached = attachedDisplays(host), on = onDisplays(attached);
        Display chosen = choice.find(attached.values());
        ArrayList<CompanionChoice> choices = new ArrayList<>();
        ArrayList<String> labels = new ArrayList<>();
        choices.add(CompanionChoice.AUTOMATIC);
        labels.add("Automatic");
        choices.add(CompanionChoice.SINGLE);
        labels.add("Single screen");
        int checked = choice.mode.ordinal();
        for (Display display : on.values()) {
            if (display == chosen) checked = choices.size();
            choices.add(CompanionChoice.screen(display));
            labels.add(display.getName() + " (" + display.getDisplayId() + ")");
        }
        if (choice.mode == CompanionChoice.Mode.Screen && !on.containsValue(chosen)) {
            checked = choices.size();
            choices.add(choice);
            labels.add(choice.name + " (not available)");
        }
        pickerTargets = on.keySet();
        picker = new AlertDialog.Builder(this)
                .setTitle("Companion screen")
                .setSingleChoiceItems(labels.toArray(new String[0]), checked, (dialog, row) -> {
                    if (dialog != picker) return;
                    setChoice(choices.get(row));
                    if (!choice.save(this))
                        Toast.makeText(this, "Could not save the companion screen", Toast.LENGTH_LONG).show();
                    dismissPicker();
                    reconcileDisplays(); // Validate against the live host and eligible outputs.
                })
                .setNegativeButton(android.R.string.cancel, null)
                .create();
        picker.setOnDismissListener(dialog -> {
            if (picker == dialog) {
                picker = null;
                pickerTargets = null;
            }
        });
        picker.show();
    }

    private void dismissPicker() {
        if (picker == null) return;
        picker.dismiss();
        picker = null;
        pickerTargets = null;
    }

    private void reconcileDisplays() {
        if (!resumed) return;
        if (!companionRequested) {
            detachCompanion();
            return;
        }
        Display host = getWindow().getDecorView().getDisplay();
        if (host == null) return; // Initial resume can precede decor attachment.

        TreeMap<Integer, Display> attached = attachedDisplays(host), on = onDisplays(attached);
        if (picker != null && !on.keySet().equals(pickerTargets)) dismissPicker();
        Display chosen = choice.find(attached.values());
        // A chosen screen that is off leaves a companion working elsewhere alone.
        if (chosen != null && !on.containsValue(chosen) && menuPane != null && !companionIsOn(chosen)) chosen = null;
        if (chosen == null && choice.mode != CompanionChoice.Mode.Single) {
            // Automatic, or the chosen screen is away. The first fold report
            // can arrive after resume. Avoid flashing a presentation on
            // another screen while the two panes are measured.
            if (!layoutReported || (hinge != null && !mLayout.isLaidOut())) return;
            if (hinge != null && showPanes()) return;
            // Stay put when another display arrives.
            chosen = attached.get(lastDisplay);
            if (chosen == null && !on.isEmpty()) chosen = on.firstEntry().getValue();
        }
        // A panel can wake after the activity resumes. Wait for it instead of flashing elsewhere.
        Display target = on.containsValue(chosen) ? chosen : null;
        // A panel can still be changing density as it wakes, and its views are not always told.
        if (target != null && companionIsOn(target) && companion.isShowing()
                && metrics(target).density == companionDensity && fontScale() == companionFontScale) {
            lastDisplay = target.getDisplayId();
            return;
        }
        Log.d(TAG, part() + " host=" + host.getDisplayId() + " eligible companions=" + on.keySet()
                + " choice=" + choice + " target=" + (target == null ? "none" : target.getDisplayId()));
        detachCompanion();
        if (target == null) return;
        try {
            showCompanion(target);
        } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException e) {
            detachCompanion();
            Log.w(TAG, "Cannot show companion on display=" + target.getDisplayId(), e);
        }
    }

    private float fontScale() { return getResources().getConfiguration().fontScale; }

    private static DisplayMetrics metrics(Display display) {
        DisplayMetrics metrics = new DisplayMetrics();
        display.getMetrics(metrics);
        return metrics;
    }

    // Before Android 12 a presentation cancels itself unless it matches its display.
    private static boolean canShow(Presentation window, Display display) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) return true;
        DisplayMetrics now = metrics(display), built = window.getResources().getDisplayMetrics();
        return now.widthPixels == built.widthPixels && now.heightPixels == built.heightPixels
                && now.density == built.density && now.densityDpi == built.densityDpi
                && now.xdpi == built.xdpi && now.ydpi == built.ydpi;
    }

    private boolean companionIsOn(Display display) {
        return companion != null && companion.getDisplay().getDisplayId() == display.getDisplayId();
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
        if (game.isEmpty() || !canUsePane(other)) return false;
        float density = getResources().getDisplayMetrics().density;
        if (fullscreenParams != null && (density != companionDensity || fontScale() != companionFontScale))
            detachCompanion(); // Rebuild at the new size.
        if (fullscreenParams == null) {
            detachCompanion();
            fullscreenParams = mSurface.getLayoutParams();
            companionDensity = density;
            companionFontScale = fontScale();
            menuPane = new CompanionMenu(createCompanionContent(this), companionDensity, companionFontScale,
                    menuShowing != 0);
            mLayout.addView(menuPane);
            companionAttached();
            Log.i(TAG, "Companion attached in other pane");
        }
        place(mSurface, game);
        place(menuPane, other);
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

    private void showCompanion(Display display) {
        companionDensity = metrics(display).density;
        companionFontScale = fontScale();
        Presentation window = new Presentation(this, display);
        if (!canShow(window, display)) {
            // It shares the last one's resources until those are collected.
            View decor = getWindow().getDecorView();
            decor.removeCallbacks(retry);
            decor.postDelayed(retry, 1000);
            return;
        }
        window.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        displayChanged = false;
        menuPane = new CompanionMenu(createCompanionContent(window.getContext()), companionDensity,
                companionFontScale, menuShowing != 0);
        companion = window;
        window.setContentView(menuPane);
        window.setOnDismissListener(dialog -> {
            Log.i(TAG, "Companion dismissed display=" + display.getDisplayId());
            if (companion != window) return;
            detachCompanion();
            if (displayChanged) reconcileDisplays(); // It cancelled itself.
        });
        window.show();
        lastDisplay = display.getDisplayId();
        companionAttached();
        Log.i(TAG, "Companion attached display=" + display.getDisplayId());
    }

    // Every detach ends here, so the view, its window and the host surface change together.
    private void detachCompanion() {
        if (menuPane == null) return;
        Presentation window = companion;
        companion = null;
        if (window != null) {
            window.dismiss();
        } else {
            mLayout.removeView(menuPane);
            mSurface.setLayoutParams(fullscreenParams);
            fullscreenParams = null;
        }
        menuPane = null;
        companionDetached();
    }

    private void stopCompanion() {
        if (!resumed) return;
        resumed = false;
        dismissPicker();
        if (mLayout != null) mLayout.getViewTreeObserver().removeOnGlobalLayoutListener(contentListener);
        detachCompanion();
    }

    @Override
    protected void onPause() {
        stopCompanion();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        stopCompanion();
        if (displays != null) displays.unregisterDisplayListener(this);
        super.onDestroy();
    }
}
