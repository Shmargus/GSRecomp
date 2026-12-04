package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.util.Log;
import android.util.SparseArray;
import android.util.SparseBooleanArray;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLSurface;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

// Game window. Runs in its own process (see GsrActivity).
public class GameActivity extends CompanionActivity {
    private volatile CompanionView companionView;
    private CompanionSkin menuSkin;
    private CompanionMapPanel.Snapshot map = CompanionMapPanel.Snapshot.NONE;
    private final SparseBooleanArray heldMapKeys = new SparseBooleanArray();
    // D-pad keys the game holds down (last key-down passed to SDL), released when Map browsing takes the pad.
    private final SparseArray<KeyEvent> gameDpadDown = new SparseArray<>();
    private final CompanionMapPanel.Viewport mapViewport = new CompanionMapPanel.Viewport();
    private CompanionBattlePanel.State battlePanel = CompanionBattlePanel.State.CLOSED;
    private CompanionBattlePanel.Art battleArt;
    private CompanionPartyPanel.State partyPanel = CompanionPartyPanel.State.EMPTY;
    private int lastPicker;
    private CompanionView.Tab fieldTab = CompanionView.Tab.Map, lastPage = CompanionView.Tab.Journal;
    private volatile CompanionSettingsView.Page settingsPage = CompanionSettingsView.Page.Root;
    private CompanionSettingsView.DisplayState displayState;
    private volatile CompanionView.Tab selectedTab = CompanionView.Tab.Map;
    private int volume = -1, maxVolume;
    private boolean mute;
    private CompanionShopView.ShopOffer shopOffer = new CompanionShopView.ShopOffer(0, -1, new String[0], new int[0]);
    private CompanionTownPanel.State townPanel = CompanionTownPanel.State.CLOSED;
    // The tab shown when the shop visit opened Town, returned to at its end if Town is still shown.
    private CompanionView.Tab visitTab = CompanionView.Tab.Map;
    // The Party panel's hero ID and page, kept across a rebuild.
    private int partyHero = -1, partyPage = CompanionPartyPanel.PSYNERGY_PAGE;
    private DjinnTrackerView.Snapshot djinn;
    private int selectedDjinni; // Element-major tracker slot, retained with the game session.
    private CompanionJournalView.Page journalPage = CompanionJournalView.Page.Djinn;
    private CompanionJournalView.Treasure treasure;

    private static final int MAX_TRACE_BYTES = 512 * 1024;

    private volatile boolean traceController;
    private final Object traceLock = new Object();
    private FileOutputStream traceStream;
    private int traceBytesWritten;

    private void traceLog(String message) {
        Log.i("GSRController", message);
        synchronized (traceLock) {
            if (traceStream == null || traceBytesWritten >= MAX_TRACE_BYTES) return;
            try {
                byte[] bytes = (message + "\n").getBytes(StandardCharsets.UTF_8);
                traceStream.write(bytes);
                traceStream.flush();
                traceBytesWritten += bytes.length;
            } catch (IOException ignored) {
                // Logging must never interrupt gameplay.
            }
        }
    }

    private void openTraceFile() {
        String[] extra = getIntent().getStringArrayExtra("args");
        if (extra == null) return;
        String outputPath = null;
        for (int i = 0; i + 1 < extra.length; ++i) {
            if ("--".equals(extra[i])) break;
            if ("--output".equals(extra[i])) {
                outputPath = extra[i + 1];
                break;
            }
        }
        if (outputPath == null || outputPath.isEmpty()) return;
        String tracePath = outputPath.endsWith(".log")
                ? outputPath.substring(0, outputPath.length() - 4) + ".controller.log"
                : outputPath + ".controller.log";
        synchronized (traceLock) {
            try {
                File file = new File(tracePath);
                File parent = file.getParentFile();
                if (parent != null) parent.mkdirs();
                traceStream = new FileOutputStream(file, true);
                traceBytesWritten = 0;
            } catch (IOException ignored) {
                traceStream = null;
            }
        }
    }

    private void logInputDevices() {
        int[] keys = new int[] {
            KeyEvent.KEYCODE_BUTTON_A,
            KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X,
            KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_START,
            KeyEvent.KEYCODE_BACK,
        };
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device == null) continue;
            int sources = device.getSources();
            if ((sources & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK |
                    InputDevice.SOURCE_DPAD)) == 0) {
                continue;
            }
            boolean[] has = device.hasKeys(keys);
            StringBuilder bits = new StringBuilder(has.length);
            for (boolean b : has) bits.append(b ? '1' : '0');
            traceLog("android device=" + id + " name=" + device.getName() +
                    " vid=0x" + Integer.toHexString(device.getVendorId()) +
                    " pid=0x" + Integer.toHexString(device.getProductId()) +
                    " sources=0x" + Integer.toHexString(sources) +
                    " hasKeys[A,B,X,Y,Sel,Start,Back]=" + bits);
        }
    }

    @Override
    public void onBackPressed() {
        if (traceController) traceLog("android back navigation");
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        synchronized (traceLock) {
            if (traceStream != null) {
                try {
                    traceStream.close();
                } catch (IOException ignored) {
                }
                traceStream = null;
            }
        }
        super.onDestroy();
    }

    @Override
    protected String part() { return "game"; }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries) return;
        nativeSetenv("GSR_COMPANION_PICKER", "1");
        requestCompanion(true);
    }

    // The running title samples and sends only for an attached companion.
    private static native void notifyCompanion(boolean attached);
    public boolean isCompanionAttached() { return companionView != null; }

    @Override
    protected void companionAttached() {
        notifyCompanion(true);
    }

    @Override
    protected void companionDetached() {
        companionView = null;
        notifyCompanion(false);
    }

    // A game owns its snapshot and selection while displays come and go.
    // Native publishes copied, element-major rows using the same text as Menu > Trackers.
    public void setDjinnTracker(String title, String[] elements, String[] choices, String[] details,
                                String[] locations, boolean showAll) {
        runOnUiThread(() -> {
            djinn = new DjinnTrackerView.Snapshot(title, elements, choices, details, locations, showAll);
            if (companionView != null) companionView.djinn(djinn, selectedDjinni);
        });
    }

    public void setTreasure(int location, String area, String progress, String[] rows, int[] keys, int selected, boolean openMap) {
        runOnUiThread(() -> {
            treasure = new CompanionJournalView.Treasure(location, area, progress, rows, keys, selected);
            if (companionView != null) companionView.treasure(treasure);
            if (openMap && selectedTab == CompanionView.Tab.Journal && journalPage == CompanionJournalView.Page.Treasure)
                selectTab(CompanionView.Tab.Map);
        });
    }

    public void setCompanionSkin(byte[] tiles, byte[] widths, short[] palette, String[] labels) {
        runOnUiThread(() -> {
            menuSkin = new CompanionSkin(tiles, widths, palette, labels);
            if (companionView != null) restore(companionView);
        });
    }

    // One Map snapshot from native android_set_map_panel. Art and chamber pictures come only when they change.
    public void setMapPanel(String name, int location, int snapshot, int x, int y, int facing, int width, int height,
                            short[] pixels, int[] pins, String[] labels, String caption, String step, int bearing, int[] actions,
                            String[] actionLabels, String[] chambers, int[] destinations, short[] pictures, int[] walk) {
        runOnUiThread(() -> {
            CompanionView.mapSnapshot = snapshot;
            // The terrain can be cropped or repainted as the camera moves within a room.
            if (width > 0) mapViewport.enter(location);
            Bitmap chart = width == 0 ? null : pixels == null ? map.art
                    : Bitmap.createBitmap(CompanionSkin.colors(pixels), width, height, Bitmap.Config.ARGB_8888);
            map = new CompanionMapPanel.Snapshot(name, location, chart, x, y, facing, pins, labels, caption, step, bearing,
                    actions, actionLabels, chambers, destinations,
                    pictures == null && CompanionMapPanel.isPicker(actions) ? map.pictures : pictures, walk);
            if (companionView != null) companionView.map(map);
        });
    }

    // The panel takes the Map's place in battle. It comes back for each new picker.
    public void setBattlePanel(int[] state, String action, String[] commands, int[] icons,
                               String[] enemies, int[] enemyValues, String[] heroes, int[] heroValues,
                               String[] rows, int[] rowValues, String[] texts, String[] detailNames, int[] detail) {
        runOnUiThread(() -> {
            boolean was = battlePanel.active();
            battlePanel = new CompanionBattlePanel.State(state, action, commands, icons, enemies, enemyValues, heroes, heroValues,
                    rows, rowValues, texts, detailNames, detail);
            boolean active = battlePanel.active(), picker = battlePanel.picker() && battlePanel.opening() != lastPicker;
            if (picker) lastPicker = battlePanel.opening();
            CompanionView.Tab tab = selectedTab;
            if (active && !was) fieldTab = selectedTab;
            if (active && (!was || picker)) tab = CompanionView.Tab.Map;
            if (was && !active) tab = fieldTab;
            selectedTab = tab;
            if (companionView != null) companionView.battlePanel(battlePanel, tab);
        });
    }

    public void setBattleArt(int[] heroes, short[] portraits, int[] commands, short[] icons, int[] itemIds, short[] items,
                             int[] psynergyIds, short[] psynergy, int[] conditionIds, short[] conditions, short[] orbColours) {
        runOnUiThread(() -> {
            battleArt = new CompanionBattlePanel.Art(heroes, portraits, commands, icons, itemIds, items,
                    psynergyIds, psynergy, conditionIds, conditions, orbColours);
            if (companionView != null) companionView.battleArt(battleArt);
        });
    }

    // The shop's Town panel snapshot (android_display.h CompanionTownPanel), the one owner of a visit's
    // tab: the visit's first snapshot opens Town, attached or not, and remembers the tab it replaced; the
    // visit's end returns there only while Town is still shown. A tab picked during the visit stays.
    public void setTownPanel(int snapshot, int page, int cursor, String title, String item, int[] header, int[] rows,
                             int[] cards, String[] labels, String[] names, String[] descriptions) {
        runOnUiThread(() -> {
            boolean was = townPanel.open();
            townPanel = new CompanionTownPanel.State(snapshot, page, cursor, title, item, header, rows, cards, labels, names,
                    descriptions);
            if (companionView != null) companionView.townPanel(townPanel);
            if (townPanel.open() && !was) {
                visitTab = selectedTab;
                selectTab(CompanionView.Tab.Town);
            } else if (!townPanel.open() && was && selectedTab == CompanionView.Tab.Town) {
                selectTab(visitTab);
            }
        });
    }

    // The inn's and Sanctum's rows; the shop's fields are no longer sent (android_display.h android_set_shop).
    public void setShop(int inventorySession, int owner, int saleHero, int slot, String[] names, int[] records, String[] bags,
                        int buySession, int buyer, String[] offerRows, int artifact, int[] artifactIds, int[] townChoices) {
        runOnUiThread(() -> {
            boolean enteringShop = shopOffer.rows.length == 0 && offerRows.length != 0;
            shopOffer = new CompanionShopView.ShopOffer(buySession, buyer, offerRows, townChoices);
            if (enteringShop && companionView != null && selectedTab == CompanionView.Tab.Map)
                selectTab(CompanionView.Tab.Party);
            if (companionView != null) companionView.shop(shopOffer);
        });
    }

    public void setPartyPanel(int snapshot, int field, String[] names, int[] heroes, String[] labels,
                              String[] descriptions, int[] rows, String[] notes, int[] status, String[] statusNames,
                              String[] shortcuts) {
        runOnUiThread(() -> {
            partyPanel = new CompanionPartyPanel.State(snapshot, field, names, heroes, labels, descriptions, rows, notes,
                    status, statusNames, shortcuts);
            if (companionView != null) companionView.partyPanel(partyPanel);
        });
    }

    public void setPartyPreview(int snapshot, int value, boolean refused, String[] lines) {
        runOnUiThread(() -> {
            if (companionView != null) companionView.partyPreview(snapshot, value, refused, lines);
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
                                    int mode, int aspect, boolean aspectEnabled, boolean puzzleHints,
                                    String[] modes, String[] aspects) {
        runOnUiThread(() -> {
            displayState = new CompanionSettingsView.DisplayState(fps, sharp, sharpLocked, vsync,
                    mode, aspect, aspectEnabled, puzzleHints, modes, aspects);
            if (companionView != null) companionView.display(displayState);
        });
    }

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
        view.battleArt(battleArt);
        view.battlePanel(battlePanel, selectedTab);
        view.partyChoice(partyHero, partyPage);
        view.partyPanel(partyPanel);
        view.shop(shopOffer);
        view.townPanel(townPanel);
        view.tab(selectedTab);
        view.audio(volume, mute, maxVolume);
        view.display(displayState);
        view.settingsPage(settingsPage);
        view.djinn(djinn, selectedDjinni);
        view.treasure(treasure);
        view.journalPage(journalPage);
        view.map(map);
    }

    private void selectTab(CompanionView.Tab tab) {
        if (tab == CompanionView.Tab.Town && !townPanel.open()) return; // a press made as the visit ended
        selectedTab = tab;
        // Town is not a page battle's corner returns to: no visit outlives the field.
        if (tab != CompanionView.Tab.Map && tab != CompanionView.Tab.Town) lastPage = tab;
        if (companionView != null) companionView.tab(tab);
        Log.d(TAG, "Companion selected " + tab);
    }

    @Override
    protected View createCompanionContent(Context context) {
        CompanionView view = new CompanionView(context, mapViewport, this::selectTab, slot -> {
            selectedDjinni = slot;
            if (companionView != null) companionView.djinn(djinn, slot);
            Log.d(TAG, "Companion selected Djinni slot=" + slot);
        }, page -> {
            journalPage = page;
            if (companionView != null) companionView.journalPage(page);
        }, this::selectSettingsPage, this::chooseCompanionScreen, () -> selectTab(lastPage), this::restore, (hero, page) -> {
            partyHero = hero;
            partyPage = page;
        });
        restore(view);
        companionView = view;
        return view;
    }

    // The game pump says when the quit prompt or the Settings menu owns input.
    // Map pad browsing ends and every key and motion reaches the game.
    private boolean hostOwnsInput;

    public void setHostOwnsInput(boolean owned) {
        runOnUiThread(() -> {
            hostOwnsInput = owned;
            CompanionTouch.hostOwnsInput(owned);
            if (owned && companionView != null) companionView.endMapBrowsing();
        });
    }

    @Override
    protected void onPause() {
        heldMapKeys.clear();
        gameDpadDown.clear();
        super.onPause();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (traceController) {
            InputDevice device = event.getDevice();
            int key = event.getKeyCode();
            if (key == KeyEvent.KEYCODE_BACK || key == KeyEvent.KEYCODE_ESCAPE ||
                    KeyEvent.isGamepadButton(key) || event.isFromSource(InputDevice.SOURCE_DPAD)) {
                traceLog("android time=" + event.getEventTime() +
                        " device=" + event.getDeviceId() + " name=" +
                        (device == null ? "unknown" : device.getName()) +
                        " source=0x" + Integer.toHexString(event.getSource()) +
                        " scan=" + event.getScanCode() + " key=" + KeyEvent.keyCodeToString(key) +
                        " action=" + event.getAction() + " repeat=" + event.getRepeatCount());
            }
        }
        if (event.isFromSource(InputDevice.SOURCE_GAMEPAD) || event.isFromSource(InputDevice.SOURCE_DPAD)
                || event.isFromSource(InputDevice.SOURCE_JOYSTICK)) {
            int key = event.getKeyCode(), slot = keySlot(event);
            if (heldMapKeys.get(slot)) {
                if (event.getAction() == KeyEvent.ACTION_UP) heldMapKeys.delete(slot);
                return true;
            }
            if (!hostOwnsInput && companionView != null && event.getAction() == KeyEvent.ACTION_DOWN
                    && event.getRepeatCount() == 0 && companionView.mapKey(key)) {
                heldMapKeys.put(slot, true);
                // Browsing takes the stick and D-pad: a walk held through R3 stops now, not at the next
                // motion event or key-up; the held D-pad key's repeats and real key-up are consumed.
                if (companionView.mapBrowsing()) {
                    for (int i = 0; i < lastMotion.size(); i++) { // every controller's stick
                        MotionEvent centred = centred(lastMotion.valueAt(i));
                        super.dispatchGenericMotionEvent(centred);
                        centred.recycle();
                    }
                    for (int i = 0; i < gameDpadDown.size(); i++) {
                        super.dispatchKeyEvent(KeyEvent.changeAction(gameDpadDown.valueAt(i), KeyEvent.ACTION_UP));
                        heldMapKeys.put(gameDpadDown.keyAt(i), true);
                    }
                    gameDpadDown.clear();
                }
                return true;
            }
            if (isDpadKey(key)) {
                if (event.getAction() == KeyEvent.ACTION_DOWN) gameDpadDown.put(slot, event);
                else if (event.getAction() == KeyEvent.ACTION_UP) gameDpadDown.remove(slot);
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_JOYSTICK)) {
            MotionEvent last = lastMotion.get(event.getDeviceId());
            if (last != null) last.recycle();
            // Each controller's stick state, for centring it when browsing starts.
            lastMotion.put(event.getDeviceId(), MotionEvent.obtain(event));
        }
        if (!hostOwnsInput && event.isFromSource(InputDevice.SOURCE_JOYSTICK) && companionView != null
                && companionView.mapMotion(event)) {
            // Map browsing owns the stick and D-pad: the game sees them centred, which also releases
            // a walk SDL received before R3. Other axes pass as they are.
            MotionEvent centred = centred(event);
            super.dispatchGenericMotionEvent(centred);
            centred.recycle();
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private final SparseArray<MotionEvent> lastMotion = new SparseArray<>();

    // One controller's key: two pads holding the same direction each get their own release.
    private static int keySlot(KeyEvent event) {
        return event.getDeviceId() << 10 | (event.getKeyCode() & 0x3ff);
    }

    private static boolean isDpadKey(int key) {
        switch (key) {
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_DPAD_RIGHT:
            case KeyEvent.KEYCODE_DPAD_UP_LEFT: case KeyEvent.KEYCODE_DPAD_UP_RIGHT:
            case KeyEvent.KEYCODE_DPAD_DOWN_LEFT: case KeyEvent.KEYCODE_DPAD_DOWN_RIGHT:
                return true;
            default:
                return false;
        }
    }

    private static MotionEvent centred(MotionEvent event) {
        MotionEvent.PointerProperties[] properties = {new MotionEvent.PointerProperties()};
        MotionEvent.PointerCoords[] coords = {new MotionEvent.PointerCoords()};
        event.getPointerProperties(0, properties[0]);
        event.getPointerCoords(0, coords[0]);
        for (int axis : new int[]{MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y})
            coords[0].setAxisValue(axis, 0);
        return MotionEvent.obtain(event.getDownTime(), event.getEventTime(), event.getAction(), 1, properties, coords,
                event.getMetaState(), event.getButtonState(), event.getXPrecision(), event.getYPrecision(),
                event.getDeviceId(), event.getEdgeFlags(), event.getSource(), event.getFlags());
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

    @Override
    protected String[] getArguments() {
        // SDL calls this after loading its libraries and before SDL_main.
        traceController = new File(getFilesDir(), "collection/local/controller-log.enabled").isFile();
        if (traceController) {
            nativeSetenv("GSR_CONTROLLER_LOG", "1");
            openTraceFile();
            traceLog("Android controller logging enabled");
            logInputDevices();
        }
        if (getPackageName().endsWith(".mali")) {
            if (new File(getFilesDir(), "collection/local/mali-safe-gl.enabled").isFile()) {
                nativeSetenv("GSR_MALI_SAFE_GL", "1");
                Log.i("GSRMali", "Mali test: 0.9.1 graphics calls enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-direct-window.enabled").isFile()) {
                nativeSetenv("GSR_MALI_DIRECT_WINDOW", "1");
                Log.i("GSRMali", "Mali test: direct-to-window present enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-direct-blend.enabled").isFile()) {
                nativeSetenv("GSR_MALI_DIRECT_BLEND", "1");
                Log.i("GSRMali", "Mali test: direct blend settings enabled");
            }
            if (new File(getFilesDir(), "collection/local/mali-simple-shaders.enabled").isFile()) {
                nativeSetenv("GSR_MALI_SIMPLE_SHADERS", "1");
                Log.i("GSRMali", "Mali test: unbatched sprites & single BG shader enabled");
            }
        }
        return super.getArguments();
    }
}
