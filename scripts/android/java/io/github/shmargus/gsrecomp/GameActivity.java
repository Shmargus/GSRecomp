package io.github.shmargus.gsrecomp;

import android.app.AlertDialog;
import android.app.Presentation;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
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
import java.util.LinkedHashMap;
import java.util.Set;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends GsrActivity implements DisplayManager.DisplayListener {
    private static final String TAG = "GSRecomp";
    // Listen for removal throughout the game, even while its windows are paused.
    // Display IDs identify a current attachment, never a saved player preference.
    private DisplayManager displays;
    private boolean resumed;
    private boolean automatic = true;
    private Integer selectedDisplay;
    private AlertDialog picker;
    private Set<Integer> pickerTargets;
    private Presentation companion;
    // The SDL thread also checks these three fields when the host passes Android Back.
    private volatile CompanionView companionView;
    private CompanionMenu menuPane;
    private CompanionSkin menuSkin;
    private Bitmap chart;
    private String area = "";
    private int markerX = -1, markerY = -1;
    private volatile CompanionSettingsView.Page settingsPage = CompanionSettingsView.Page.Root;
    private CompanionSettingsView.DisplayState displayState;
    private volatile CompanionView.Tab selectedTab = CompanionView.Tab.Map;
    private int volume = -1, maxVolume;
    private boolean mute;
    private String[] partyNames = {};
    private int[] partyStats = {};
    private DjinnTrackerView.Snapshot djinn;
    private int selectedElement = -1;
    private ViewGroup.LayoutParams fullscreenParams;

    private WindowInfoTrackerCallbackAdapter windowTracker;
    private FoldingFeature hinge;
    private boolean layoutReported;
    private final Consumer<WindowLayoutInfo> layoutListener = this::onWindowLayout;
    private final ViewTreeObserver.OnGlobalLayoutListener contentListener = () -> {
        if (automatic && hinge != null) reconcileDisplays();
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
        layoutReported = false;
        hinge = null;
        super.onStop();
    }

    @Override
    protected String part() { return "game"; }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries) return;
        nativeSetenv("GSR_COMPANION_PICKER", "1");
        displays = getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, null);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (displays == null) return;
        resumed = true;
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

    @Override public void onDisplayAdded(int id) { attachmentChanged(id); }
    @Override public void onDisplayChanged(int id) { reconcileDisplays(); }
    @Override public void onDisplayRemoved(int id) { attachmentChanged(id); }

    private void attachmentChanged(int id) {
        if (selectedDisplay != null && selectedDisplay == id) selectedDisplay = null;
        if (companion != null && companion.getDisplay().getDisplayId() == id) dismissCompanion();
        dismissPicker(); // Its rows referred to the previous set of attachments.
        reconcileDisplays();
    }

    private LinkedHashMap<Integer, Display> candidates(Display host) {
        LinkedHashMap<Integer, Display> candidates = new LinkedHashMap<>();
        for (Display display : displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) {
            if (display.getDisplayId() != host.getDisplayId() && display.isValid()
                    && display.getState() == Display.STATE_ON) {
                candidates.put(display.getDisplayId(), display);
            }
        }
        return candidates;
    }

    // Sent by the game's Video > Display page. SDL delivers it on the UI thread.
    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == COMMAND_USER + 1) {
            if (menuPane != null) menuPane.showMenu((Integer)param);
            return true;
        }
        if (command != COMMAND_USER) return super.onUnhandledMessage(command, param);
        chooseCompanionScreen();
        return true;
    }

    private void chooseCompanionScreen() {
        Display host = getWindow().getDecorView().getDisplay();
        if (resumed && host != null && picker == null) showPicker(host);
    }

    private void showPicker(Display host) {
        LinkedHashMap<Integer, Display> choices = candidates(host);
        ArrayList<Integer> ids = new ArrayList<>(choices.keySet());
        pickerTargets = choices.keySet();
        ArrayList<String> labels = new ArrayList<>();
        labels.add("Automatic");
        labels.add("Single screen");
        int checked = automatic ? 0 : 1;
        for (Display display : choices.values()) {
            int id = display.getDisplayId();
            if (selectedDisplay != null && selectedDisplay == id) checked = labels.size();
            labels.add(display.getName() + " (" + id + ")");
        }
        picker = new AlertDialog.Builder(this)
                .setTitle("Companion screen")
                .setSingleChoiceItems(labels.toArray(new String[0]), checked, (dialog, row) -> {
                    if (dialog != picker) return;
                    automatic = row == 0;
                    selectedDisplay = row < 2 ? null : ids.get(row - 2);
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
        Display host = getWindow().getDecorView().getDisplay();
        if (host == null) return; // Initial resume can precede decor attachment.

        LinkedHashMap<Integer, Display> candidates = candidates(host);
        if (picker != null && !candidates.keySet().equals(pickerTargets)) dismissPicker();
        if (automatic) {
            // The first fold report can arrive after resume. Avoid flashing a
            // presentation on another screen while the two panes are measured.
            if (!layoutReported || (hinge != null && !mLayout.isLaidOut())) return;
            if (hinge != null && showPanes()) return;
        }
        clearPanes();
        Display target = candidates.get(selectedDisplay);
        if (target == null) selectedDisplay = null;
        if (automatic && candidates.size() == 1) target = candidates.values().iterator().next();
        Log.d(TAG, "Game host=" + host.getDisplayId() + " eligible companions=" + candidates.keySet()
                + " mode=" + (automatic ? "automatic" : target == null ? "single" : "selected " + selectedDisplay));
        if (target == null) {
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
        if (fullscreenParams == null) {
            dismissCompanion();
            fullscreenParams = mSurface.getLayoutParams();
            companionView = createCompanionView(this);
            menuPane = new CompanionMenu(companionView);
            mLayout.addView(menuPane);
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

    private void clearPanes() {
        if (fullscreenParams == null) return;
        mLayout.removeView(menuPane);
        menuPane = null;
        companionView = null;
        mSurface.setLayoutParams(fullscreenParams);
        fullscreenParams = null;
    }

    private void showCompanion(Display display) {
        Presentation window = new Presentation(this, display);
        window.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        CompanionView tracker = createCompanionView(window.getContext());
        CompanionMenu menu = new CompanionMenu(tracker);
        window.setContentView(menu);
        window.setOnDismissListener(dialog -> {
            if (companion == window) {
                companion = null;
                menuPane = null;
                companionView = null;
            }
            Log.i(TAG, "Companion dismissed display=" + display.getDisplayId());
        });
        window.show();
        companion = window;
        companionView = tracker;
        menuPane = menu;
        Log.i(TAG, "Companion attached display=" + display.getDisplayId());
    }

    // A game owns its snapshot and selection while displays come and go.
    // Native publishes copied, element-major rows using the same text as Menu > Trackers.
    public void setDjinnTracker(String title, String[] elements, String[] names, String[] locations) {
        runOnUiThread(() -> {
            djinn = new DjinnTrackerView.Snapshot(title, elements, names, locations);
            if (companionView != null) companionView.djinn(djinn, selectedElement);
        });
    }

    public void setCompanionSkin(byte[] tiles, byte[] widths, short[] palette, String[] labels) {
        runOnUiThread(() -> {
            menuSkin = new CompanionSkin(tiles, widths, palette, labels);
            if (companionView != null) restore(companionView);
        });
    }

    public void setExplorationMap(String name, int x, int y, int width, int height,
                                  byte[] tiles, short[] palette) {
        runOnUiThread(() -> {
            if (tiles != null) chart = CompanionView.chart(width, height, tiles, palette);
            area = name;
            markerX = x;
            markerY = y;
            if (companionView != null) companionView.map(area, chart, x, y);
        });
    }

    public void setParty(String[] names, int[] stats) {
        runOnUiThread(() -> {
            partyNames = names;
            partyStats = stats;
            if (companionView != null) companionView.party(names, stats);
        });
    }

    public void setCompanionAudio(int level, boolean muted, int maximum) {
        runOnUiThread(() -> {
            volume = level;
            mute = muted;
            maxVolume = maximum;
            if (companionView != null) companionView.audio(volume, mute, maxVolume);
        });
    }

    public void setCompanionDisplay(boolean fps, boolean sharp, boolean sharpLocked, boolean vsync,
                                    int mode, int aspect, boolean aspectEnabled, String[] modes, String[] aspects) {
        runOnUiThread(() -> {
            displayState = new CompanionSettingsView.DisplayState(fps, sharp, sharpLocked, vsync,
                    mode, aspect, aspectEnabled, modes, aspects);
            if (companionView != null) companionView.display(displayState);
        });
    }

    public CompanionMenu.Target getCompanionMenuTarget() { return CompanionMenu.target(); }

    private void selectSettingsPage(CompanionSettingsView.Page page) {
        settingsPage = page;
        if (companionView != null) companionView.settingsPage(page);
    }

    private boolean companionHasBack() {
        return companionView != null && selectedTab == CompanionView.Tab.Settings
                && settingsPage != CompanionSettingsView.Page.Root;
    }

    public boolean backFromCompanionSettings() {
        if (!companionHasBack()) return false;
        runOnUiThread(() -> {
            if (companionHasBack()) selectSettingsPage(settingsPage.parent());
        });
        return true;
    }

    private void restore(CompanionView view) {
        view.skin(menuSkin);
        view.tab(selectedTab);
        view.party(partyNames, partyStats);
        view.audio(volume, mute, maxVolume);
        view.display(displayState);
        view.settingsPage(settingsPage);
        view.djinn(djinn, selectedElement);
        view.map(area, chart, markerX, markerY);
    }

    private CompanionView createCompanionView(Context context) {
        CompanionView view = new CompanionView(context, tab -> {
            selectedTab = tab;
            if (companionView != null) companionView.tab(tab);
            Log.d(TAG, "Companion selected " + tab);
        }, element -> {
            selectedElement = element;
            if (companionView != null) companionView.djinn(djinn, element);
            Log.d(TAG, "Companion selected element=" + element);
        }, this::selectSettingsPage, this::chooseCompanionScreen, this::restore);
        restore(view);
        return view;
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
            menuPane = null;
            companionView = null;
        }
    }

    private void stopCompanion() {
        if (!resumed) return;
        resumed = false;
        dismissPicker();
        if (mLayout != null) mLayout.getViewTreeObserver().removeOnGlobalLayoutListener(contentListener);
        clearPanes();
        dismissCompanion();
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
