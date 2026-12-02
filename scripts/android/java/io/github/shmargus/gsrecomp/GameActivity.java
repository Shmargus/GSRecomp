package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.util.Log;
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
    private Bitmap chart;
    private int chartLocation;
    private int[] mapPins = {};
    private String[] pinLabels = {};
    private CompanionMapView.JunctionMenu junctions = new CompanionMapView.JunctionMenu("", new int[0], new String[0], new String[0], new int[0], null, new int[0]);
    private final SparseBooleanArray heldMapKeys = new SparseBooleanArray();
    private final CompanionMapView.Viewport mapViewport = new CompanionMapView.Viewport();
    private String area = "";
    private int markerX = -1, markerY = -1, markerFacing = -1;
    private boolean inBattle;
    private int enemyCursor = -1;
    private int affectedRows;
    private String[] enemies = {};
    private int[] enemyTargets = {};
    private int[] enemyHp = {};
    private CompanionBattlePanel.State battlePanel = CompanionBattlePanel.State.CLOSED;
    private CompanionBattlePanel.Art battleArt;
    private int lastPicker;
    private CompanionView.Tab fieldTab = CompanionView.Tab.Map, lastPage = CompanionView.Tab.Journal;
    private int battleListKind;
    private int listActor = -1, listCursor = -1, listOpening;
    private String[] battleRowNames = {};
    private int[] listMembers = {};
    private int allyCursor = -1, healTargets;
    private int recovery;
    private int allyTargets, targetOpening;
    private volatile CompanionSettingsView.Page settingsPage = CompanionSettingsView.Page.Root;
    private CompanionSettingsView.DisplayState displayState;
    private volatile CompanionView.Tab selectedTab = CompanionView.Tab.Map;
    private int volume = -1, maxVolume;
    private boolean mute;
    private CompanionPartyView.Member[] party = {};
    private int[] shortcutWords = {};
    private String[] shortcutNames = {};
    private CompanionPartyView.ShopOffer shopOffer = new CompanionPartyView.ShopOffer(0, -1, new String[0], 0, new int[0], new int[0], 0, -1, -1, -1);
    private int selectedMember = -1, fieldSession;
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

    public void setExplorationMap(String name, int location, int x, int y, int facing, int width, int height,
                                  short[] pixels, int[] pins, String[] labels, String caption, int[] actions,
                                  String[] actionLabels, String[] chambers, int[] destinations, short[] pictures, int[] walk) {
        runOnUiThread(() -> {
            // The terrain can be cropped or repainted as the camera moves within a room.
            if (width > 0) mapViewport.enter(location);
            chartLocation = location;
            if (width == 0) {
                chart = null;
            } else if (pixels != null) {
                chart = Bitmap.createBitmap(CompanionSkin.colors(pixels), width, height, Bitmap.Config.ARGB_8888);
            }
            area = name;
            markerX = x;
            markerY = y;
            markerFacing = facing;
            mapPins = pins;
            pinLabels = labels;
            junctions = new CompanionMapView.JunctionMenu(caption, actions, actionLabels, chambers, destinations,
                    pictures == null && CompanionMapView.isPicker(actions) ? junctions.pictures : pictures, walk);
            if (companionView != null) companionView.map(area, chartLocation, chart, x, y, facing, pins, labels, junctions);
        });
    }

    public void setBattle(boolean active, int opening, int cursor, int affected, String[] names, int[] targets, int[] hp,
                          int ally, int allies, int healTargets, int recovery) {
        runOnUiThread(() -> {
            inBattle = active;
            targetOpening = opening;
            enemyCursor = cursor;
            affectedRows = affected;
            enemies = names;
            enemyTargets = targets;
            enemyHp = hp;
            allyCursor = ally;
            allyTargets = allies;
            this.healTargets = healTargets;
            this.recovery = recovery;
            if (companionView != null) companionView.battle(active, opening, cursor, affected, names, targets, hp, ally, allies, healTargets, recovery);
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

    public void setBattleList(int kind, int actor, int cursor, int opening, String[] names, int[] members) {
        runOnUiThread(() -> {
            battleListKind = kind;
            listActor = actor;
            listCursor = cursor;
            listOpening = opening;
            battleRowNames = names;
            listMembers = members;
            if (companionView != null) companionView.setBattleList(kind, actor, cursor, opening, names, members);
        });
    }

    public void setParty(int field, int inventorySession, int owner, int saleHero, int slot, String[] names, int[] records, String[] bags, String[] psynergy, String[] status,
                         String[] djinnNames, int[] shortcutWords, String[] shortcutNames, String[] recoveryText,
                         int buySession, int buyer, String[] offerRows, int artifact, int[] artifactIds, int[] townChoices) {
        runOnUiThread(() -> {
            boolean enteringShop = (shopOffer.inventorySession == 0 && inventorySession != 0) || (shopOffer.rows.length == 0 && offerRows.length != 0);
            shopOffer = new CompanionPartyView.ShopOffer(buySession, buyer, offerRows, artifact, artifactIds, townChoices, inventorySession, owner, saleHero, slot);
            fieldSession = field;
            this.shortcutWords = shortcutWords;
            this.shortcutNames = shortcutNames;
            party = new CompanionPartyView.Member[names.length];
            boolean stillJoined = false;
            int at = 0, firstDjinn = 0;
            for (int i = 0; i < names.length; i++) {
                party[i] = new CompanionPartyView.Member(names[i], records, at, i, bags, psynergy[i], status[i],
                                                        djinnNames, firstDjinn, recoveryText[i]);
                at += CompanionPartyView.Member.FIXED_WORDS + party[i].djinn.length;
                firstDjinn += party[i].djinn.length;
                if (party[i].id == selectedMember) stillJoined = true;
            }
            if (!stillJoined) selectedMember = -1;
            if (enteringShop && companionView != null && selectedTab == CompanionView.Tab.Map)
                selectTab(CompanionView.Tab.Party);
            if (companionView != null) companionView.party(party, selectedMember, fieldSession, shortcutWords, shortcutNames, shopOffer);
        });
    }

    public void setDjinnPreview(int field, int ticket, String[] changes) {
        runOnUiThread(() -> {
            if (companionView != null) companionView.setDjinnPreview(field, ticket, changes);
        });
    }

    private void selectMember(int id) {
        selectedMember = selectedMember == id ? -1 : id;
        if (companionView != null) companionView.party(party, selectedMember, fieldSession, shortcutWords, shortcutNames, shopOffer);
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
        view.battle(inBattle, targetOpening, enemyCursor, affectedRows, enemies, enemyTargets, enemyHp, allyCursor, allyTargets, healTargets, recovery);
        view.battleArt(battleArt);
        view.battlePanel(battlePanel, selectedTab);
        // Restore roster rows before scrolling to the battle cursor.
        view.party(party, selectedMember, fieldSession, shortcutWords, shortcutNames, shopOffer);
        view.setBattleList(battleListKind, listActor, listCursor, listOpening, battleRowNames, listMembers);
        view.tab(selectedTab);
        view.audio(volume, mute, maxVolume);
        view.display(displayState);
        view.settingsPage(settingsPage);
        view.djinn(djinn, selectedDjinni);
        view.treasure(treasure);
        view.journalPage(journalPage);
        view.map(area, chartLocation, chart, markerX, markerY, markerFacing, mapPins, pinLabels, junctions);
    }

    private void selectTab(CompanionView.Tab tab) {
        selectedTab = tab;
        if (tab != CompanionView.Tab.Map) lastPage = tab;
        if (companionView != null) companionView.tab(tab);
        Log.d(TAG, "Companion selected " + tab);
    }

    @Override
    protected View createCompanionContent(Context context) {
        CompanionView view = new CompanionView(context, mapViewport, this::selectTab, this::selectMember, slot -> {
            selectedDjinni = slot;
            if (companionView != null) companionView.djinn(djinn, slot);
            Log.d(TAG, "Companion selected Djinni slot=" + slot);
        }, page -> {
            journalPage = page;
            if (companionView != null) companionView.journalPage(page);
        }, this::selectSettingsPage, this::chooseCompanionScreen, () -> selectTab(lastPage), this::restore);
        restore(view);
        companionView = view;
        return view;
    }

    @Override
    protected void onPause() {
        heldMapKeys.clear();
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
            int key = event.getKeyCode();
            if (heldMapKeys.get(key)) {
                if (event.getAction() == KeyEvent.ACTION_UP) heldMapKeys.delete(key);
                return true;
            }
            if (companionView != null && event.getAction() == KeyEvent.ACTION_DOWN
                    && event.getRepeatCount() == 0 && companionView.mapKey(key)) {
                heldMapKeys.put(key, true);
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_JOYSTICK) && companionView != null
                && companionView.mapMotion(event)) return true;
        return super.dispatchGenericMotionEvent(event);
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
