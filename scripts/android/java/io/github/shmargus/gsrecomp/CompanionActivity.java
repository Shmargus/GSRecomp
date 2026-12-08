package io.github.shmargus.gsrecomp;

import android.app.ActivityOptions;
import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.hardware.display.DeviceProductInfo;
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
import java.util.Arrays;
import java.util.TreeMap;

// Places a companion beside the SDL surface or on a selected presentation display.
// V is the content view the subclass builds for each attachment.
abstract class CompanionActivity<V extends View> extends GsrActivity implements DisplayManager.DisplayListener {
    protected static final String TAG = "GSRecomp";
    private DisplayManager displays;
    private boolean resumed;
    private CompanionChoice choice = CompanionChoice.AUTOMATIC;
    private int lastDisplay = Display.INVALID_DISPLAY; // Where this activity last placed a presentation.
    // The screen chooser's rows as last published, and the choices they stand for.
    private volatile Screens screens;
    private CompanionChoice[] screenChoices = {};
    // The attached companion, the one record of whether one is (native asks from its own thread), and its
    // window when that is a presentation.
    private volatile CompanionMenu menuPane;
    private Presentation companion;
    private boolean displayChanged; // Since the presentation was built.
    private Attachment attachment;
    private int menuShowing; // The native menu's last state (CompanionMenu.showMenu).
    private final Runnable retry = this::reconcileDisplays;
    private boolean companionRequested;
    protected abstract V createCompanionContent(Context context, Attachment size);
    protected boolean canUsePane(Rect bounds, Attachment size) { return !bounds.isEmpty(); }
    protected void companionAttached() {}
    protected void companionDetached() {}
    protected final boolean hasCompanion() { return menuPane != null; }
    // The attached companion's content, or null.
    @SuppressWarnings("unchecked")
    protected final V companionContent() {
        CompanionMenu pane = menuPane;
        return pane == null ? null : (V) pane.content();
    }
    public CompanionMenu.Target getCompanionMenuTarget() { return CompanionMenu.target(); }

    // The attachment owns the companion's size, read once per attachment: the pane's from this window, a
    // presentation's from its display. A change rebuilds the attachment (reconcileDisplays, showPanes).
    static final class Attachment {
        final float density, fontScale;
        Attachment(float density, float fontScale) {
            this.density = density;
            this.fontScale = fontScale;
        }
        boolean same(Attachment other) {
            return other != null && density == other.density && fontScale == other.fontScale;
        }
    }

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
        if (state != null) {
            returnDisplay = state.getInt("returnDisplay", Display.INVALID_DISPLAY);
            returnRequest = state.getInt("returnRequest");
        }
        if (mBrokenLibraries) return;

        displays = getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, null); // For the whole activity, even while paused.
        // Automatic's first place: the screen Play left, if it is lit. The choice is read first, so loading it on
        // resume clears none of this. A recreated activity starts afresh, as it did before.
        choice = CompanionChoice.load(this, choice);
        Display seed = state != null ? null : displays.getDisplay(getIntent().getIntExtra(PLAY_DISPLAY, Display.INVALID_DISPLAY));
        if (seed != null && seed.getState() == Display.STATE_ON) lastDisplay = seed.getDisplayId();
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

    private void attachmentChanged() { reconcileDisplays(); }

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

    // SDL messages from native (android_companion.h CompanionMessage), delivered on the UI thread.
    static final int CHOOSE_SCREEN = COMMAND_USER, MENU_SHOWING = COMMAND_USER + 1, REQUEST_COMPANION = COMMAND_USER + 2;
    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == MENU_SHOWING) {
            menuShowing = (Integer)param;
            if (menuPane != null) menuPane.showMenu(menuShowing);
            return true;
        }
        if (command != CHOOSE_SCREEN) return super.onUnhandledMessage(command, param);
        chooseCompanionScreen((Integer)param);
        return true;
    }

    protected void requestCompanion(boolean requested) {
        companionRequested = requested;
        reconcileDisplays();
    }

    // The screen chooser's rows, one owner for every place that draws them: the Settings panel's Screen page, the
    // stock menu and the collection's form (android_menu::screen_choice, which pulls them with getCompanionScreens).
    // A row's label is native's CompanionScreens::compose, for the panel through CompanionGame.screenLabel.
    static final class Screens {
        static final int AUTOMATIC = 0, SINGLE = 1, OTHER = 2, EXTERNAL = 3;
        final int generation, checked;
        final boolean offered; // another screen, a hinge pane or Play's move to choose, or a choice to undo
        final int[] kinds, numbers; // numbers: 0 for a role's first screen, then 2, 3...
        final boolean[] away;

        Screens(int generation, int checked, boolean offered, int[] kinds, int[] numbers, boolean[] away) {
            this.generation = generation;
            this.checked = checked;
            this.offered = offered;
            this.kinds = kinds;
            this.numbers = numbers;
            this.away = away;
        }

        boolean sameRows(Screens other) {
            return other != null && checked == other.checked && offered == other.offered
                    && Arrays.equals(kinds, other.kinds) && Arrays.equals(numbers, other.numbers)
                    && Arrays.equals(away, other.away);
        }

        // The code a chosen row comes back with (chooseCompanionScreen).
        int code(int row) { return generation << 8 | row; }
    }

    // Java's rows changed: native pulls them again (android_companion.cpp).
    private static native void notifyScreens(int generation);

    // Called by native on its own thread: generation, offered, checked, then kind, number and away per row.
    public int[] getCompanionScreens() {
        Screens rows = screens;
        if (rows == null) return new int[] {0, 0, -1};
        int[] packed = new int[3 + 3 * rows.kinds.length];
        packed[0] = rows.generation;
        packed[1] = rows.offered ? 1 : 0;
        packed[2] = rows.checked;
        for (int i = 0; i < rows.kinds.length; i++) {
            packed[3 + 3 * i] = rows.kinds[i];
            packed[4 + 3 * i] = rows.numbers[i];
            packed[5 + 3 * i] = rows.away[i] ? 1 : 0;
        }
        return packed;
    }

    protected final Screens companionScreens() { return screens; }
    protected void companionScreensChanged(Screens rows) {}

    // A display Android reports as connected through a sink (a cable, directly or through a dock) is an external
    // display; any other is the device's other screen. A built-in second panel can report its connection as
    // unknown, and before Android 12 none is reported.
    private static int role(Display display) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return Screens.OTHER;
        DeviceProductInfo product = display.getDeviceProductInfo();
        int sink = product == null ? DeviceProductInfo.CONNECTION_TO_SINK_UNKNOWN : product.getConnectionToSinkType();
        return sink == DeviceProductInfo.CONNECTION_TO_SINK_DIRECT || sink == DeviceProductInfo.CONNECTION_TO_SINK_TRANSITIVE
                ? Screens.EXTERNAL : Screens.OTHER;
    }

    private void publishScreens(Display host) {
        TreeMap<Integer, Display> attached = attachedDisplays(host), on = onDisplays(attached);
        Display chosen = choice.find(attached.values());
        ArrayList<CompanionChoice> choices = new ArrayList<>();
        choices.add(CompanionChoice.AUTOMATIC);
        choices.add(CompanionChoice.SINGLE);
        int checked = choice.mode.ordinal();
        for (Display display : on.values()) {
            if (display == chosen) checked = choices.size();
            choices.add(CompanionChoice.screen(display, role(display)));
        }
        boolean away = choice.mode == CompanionChoice.Mode.Screen && !on.containsValue(chosen);
        if (away) {
            checked = choices.size();
            choices.add(choice);
        }
        int count = choices.size();
        int[] kinds = new int[count], numbers = new int[count], shared = new int[4];
        boolean[] gone = new boolean[count];
        kinds[1] = Screens.SINGLE;
        for (int i = 2; i < count; i++) {
            kinds[i] = choices.get(i).role;
            if (++shared[kinds[i]] > 1) numbers[i] = shared[kinds[i]];
        }
        if (away) gone[count - 1] = true;
        boolean offered = !attached.isEmpty() || hinge != null || playMovesToMain(host)
                || choice.mode != CompanionChoice.Mode.Automatic;
        Screens last = screens;
        Screens next = new Screens(last == null ? 1 : last.generation, checked, offered, kinds, numbers, gone);
        screenChoices = choices.toArray(new CompanionChoice[0]);
        if (next.sameRows(last)) return;
        if (last != null) next = new Screens(last.generation + 1, checked, offered, kinds, numbers, gone);
        screens = next;
        notifyScreens(next.generation);
        companionScreensChanged(next);
    }

    // A row chosen in any of the chooser's places, as Screens.code. A row of rows since replaced is not applied:
    // the place asking shows the new rows.
    protected final void chooseCompanionScreen(int code) {
        Screens rows = screens;
        int row = code & 0xff;
        if (rows == null || code >>> 8 != rows.generation || row >= screenChoices.length) {
            Log.i(TAG, part() + " screen choice " + code + " is for other rows");
            if (rows != null) notifyScreens(rows.generation);
            return;
        }
        setChoice(screenChoices[row]);
        choice.save(this); // A failure is logged; the choice holds until the activity is left.
        reconcileDisplays(); // Validate against the live host and eligible outputs.
    }

    // The collection on another screen can move Play to the lit main one (playDisplay).
    protected final boolean playMovesToMain(Display host) {
        Display main = displays == null ? null : displays.getDisplay(Display.DEFAULT_DISPLAY);
        return host.getDisplayId() != Display.DEFAULT_DISPLAY && main != null && main.getState() == Display.STATE_ON;
    }

    // Where Play from the collection on `host` starts the game (LauncherActivity), as the companion choice wants
    // it: on the lit main screen, so the companion has the screen the collection was on, unless Single screen is
    // chosen or the chosen companion screen is the main one. INVALID_DISPLAY: where the collection is.
    protected final int playDisplay(Display host) {
        if (!playMovesToMain(host) || choice.mode == CompanionChoice.Mode.Single) return Display.INVALID_DISPLAY;
        Display chosen = choice.find(attachedDisplays(host).values());
        return chosen != null && chosen.getDisplayId() == Display.DEFAULT_DISPLAY ? Display.INVALID_DISPLAY
                : Display.DEFAULT_DISPLAY;
    }

    // The collection's screen when Play moved the game off it: Automatic's first place for the game's companion
    // (lastDisplay). Carried from the launcher through the session to the game (GsrActivity.startChild).
    static final String PLAY_DISPLAY = "companionPlayDisplay";
    static void carryPlayDisplay(Intent from, Intent to) {
        if (from.hasExtra(PLAY_DISPLAY)) to.putExtra(PLAY_DISPLAY, from.getIntExtra(PLAY_DISPLAY, Display.INVALID_DISPLAY));
    }

    // A game started from the collection (LauncherActivity) opens where the companion choice puts it (playDisplay): moved to the
    // main screen, it carries the screen the collection was on, where Automatic puts the companion.
    // Play starts the session (game setup and build), which starts the game on its own display.
    @Override
    public void startActivityForResult(Intent intent, int requestCode, Bundle options) {
        Display here = getWindow().getDecorView().getDisplay();
        String target = intent.getComponent() == null ? "" : intent.getComponent().getClassName();
        int display = Display.INVALID_DISPLAY;
        if (options == null && (target.equals(SessionActivity.class.getName()) || target.equals(GameActivity.class.getName()))
                && here != null && (display = playDisplay(here)) != Display.INVALID_DISPLAY) {
            options = ActivityOptions.makeBasic().setLaunchDisplayId(display).toBundle();
            intent.putExtra(PLAY_DISPLAY, here.getDisplayId());
            Log.i(TAG, part() + " starts the game on display " + display + " from " + here.getDisplayId());
            returnDisplay = here.getDisplayId();
            returnRequest = requestCode;
        }
        super.startActivityForResult(intent, requestCode, options);
    }

    // The launch display moved this whole task with the game; when the game ends the collection goes back
    // to the screen it was opened on, if that screen is still there.
    private int returnDisplay = Display.INVALID_DISPLAY, returnRequest;

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (returnDisplay == Display.INVALID_DISPLAY || request != returnRequest) return;
        Display back = getSystemService(DisplayManager.class).getDisplay(returnDisplay);
        returnDisplay = Display.INVALID_DISPLAY;
        if (back == null || !back.isValid()) return;
        Log.i(TAG, part() + " returns to display " + back.getDisplayId());
        startActivity(new Intent(this, getClass()).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
                ActivityOptions.makeBasic().setLaunchDisplayId(back.getDisplayId()).toBundle());
    }

    // Android can recreate the collection while the game plays; the way back survives it.
    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("returnDisplay", returnDisplay);
        out.putInt("returnRequest", returnRequest);
    }

    private void setChoice(CompanionChoice next) {
        if (next != choice) lastDisplay = Display.INVALID_DISPLAY; // Automatic starts afresh.
        choice = next;
    }

    private void reconcileDisplays() {
        if (!resumed) return;
        Display host = getWindow().getDecorView().getDisplay();
        if (host != null) publishScreens(host); // The collection offers the chooser with no companion asked.
        if (!companionRequested || !CompanionContract.holds()) {
            detachCompanion();
            return;
        }
        if (host == null) return; // Initial resume can precede decor attachment.

        TreeMap<Integer, Display> attached = attachedDisplays(host), on = onDisplays(attached);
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
                && attachment.same(new Attachment(metrics(target).density, fontScale()))) {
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
        // Keep the touch pane clear of every bar, hidden ones included: a large-screen taskbar
        // keeps its area while hidden, and nothing the window draws there is shown.
        Insets stable = windowInsets == null ? Insets.NONE : windowInsets.getInsetsIgnoringVisibility(
                WindowInsetsCompat.Type.systemBars() | WindowInsetsCompat.Type.displayCutout());
        if (!other.intersect(stable.left - origin[0], stable.top - origin[1],
                decor.getWidth() - stable.right - origin[0], decor.getHeight() - stable.bottom - origin[1]))
            return false;
        Attachment size = new Attachment(getResources().getDisplayMetrics().density, fontScale());
        if (game.isEmpty() || !canUsePane(other, size)) return false;
        if (fullscreenParams != null && !size.same(attachment))
            detachCompanion(); // Rebuild at the new size.
        if (fullscreenParams == null) {
            detachCompanion();
            fullscreenParams = mSurface.getLayoutParams();
            attachment = size;
            menuPane = new CompanionMenu(createCompanionContent(this, size), size, menuShowing != 0);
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
        attachment = new Attachment(metrics(display).density, fontScale());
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
        menuPane = new CompanionMenu(createCompanionContent(window.getContext(), attachment), attachment,
                menuShowing != 0);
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
