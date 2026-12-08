package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.util.Log;
import android.util.SparseArray;
import android.util.SparseBooleanArray;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.function.Consumer;
import java.util.function.Predicate;

// The game's companion: the panels' last snapshots and the selection, kept across attachments, and the Map's
// pad browsing. Native calls it through GameActivity.companionGame() (android_companion.cpp companion_call);
// GameActivity hands it the companion's lifecycle and its input first.
final class CompanionGame {
    private final GameActivity activity;
    // The game's own dispatch, past GameActivity's: what Map browsing passes or centres reaches SDL directly.
    private final Predicate<KeyEvent> gameKey;
    private final Predicate<MotionEvent> gameMotion;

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
    // The companion's tab and pages, kept across attachments; selected() shows each change.
    private final CompanionView.Selection selection = new CompanionView.Selection(this::selected);
    private CompanionSettingsPanel.DisplayState displayState;
    private int volume = -1, maxVolume;
    private boolean mute;
    private CompanionTownPanel.State townPanel = CompanionTownPanel.State.CLOSED;
    private CompanionJournalPanel.State journal = CompanionJournalPanel.State.EMPTY;
    private SparseArray<Bitmap> journalArt; // the Djinn pictures by element

    CompanionGame(GameActivity activity, Predicate<KeyEvent> gameKey, Predicate<MotionEvent> gameMotion) {
        this.activity = activity;
        this.gameKey = gameKey;
        this.gameMotion = gameMotion;
    }

    // The running title samples and sends only for an attached companion.
    static native void notifyCompanion(boolean attached);
    public boolean isCompanionAttached() { return activity.hasCompanion(); }

    // A game owns its snapshot and selection while displays come and go.
    // One Journal snapshot from native android_set_journal (android_companion.h CompanionJournal), in the same text
    // as Menu > Trackers. openMap: a Journal chest route just started, so the Treasure page turns to Map.
    public void setJournal(int snapshot, int flags, int perElement, int[] djinn, String[] elements, String[] names,
                           String[] labels, String[] locations, int location, int selected, String area, String progress,
                           String[] rows, int[] keys, String chestsOnly, boolean openMap) {
        activity.runOnUiThread(() -> {
            journal = new CompanionJournalPanel.State(snapshot, flags, perElement, djinn, elements, names, labels,
                    locations, location, selected, area, progress, rows, keys, chestsOnly);
            companion(view -> view.journal(journal));
            if (openMap && selection.tab() == CompanionView.Tab.Journal
                    && selection.journal() == CompanionJournalPanel.Page.Treasure)
                selection.select(CompanionView.Tab.Map);
        });
    }

    // The four Djinn pictures stock draws, 32 x 32 by element, once per companion view.
    public void setJournalArt(int[] ids, short[] pixels) {
        activity.runOnUiThread(() -> {
            journalArt = CompanionBattlePanel.Art.cut(ids, pixels, CompanionBattlePanel.Art.PORTRAIT);
            companion(view -> view.journalArt(journalArt));
        });
    }

    // The menu text of an English key in the cartridge's language (ui_text). Native registers it before it
    // first calls setCompanionSkin (android_set_companion_skin); CompanionSkin asks it for each label.
    static native String translate(String english);
    // A companion screen chooser row's label in those words (CompanionScreens::compose), registered with translate.
    static native String screenLabel(int kind, int number, boolean away);

    public void setCompanionSkin(byte[] tiles, byte[] widths, short[] palette) {
        activity.runOnUiThread(() -> {
            menuSkin = new CompanionSkin(tiles, widths, palette);
            companion(this::restore);
        });
    }

    // One Map snapshot from native android_set_map_panel. Art and chamber pictures come only when they change.
    public void setMapPanel(String name, int location, int snapshot, int x, int y, int facing, int width, int height,
                            short[] pixels, int[] pins, int[] tags, String[] labels, String caption, String step, int bearing, int[] actions,
                            String[] actionLabels, String[] chambers, int[] destinations, short[] pictures, int[] walk, int stop) {
        activity.runOnUiThread(() -> {
            CompanionView.mapSnapshot = snapshot;
            // The terrain can be cropped or repainted as the camera moves within a room.
            if (width > 0) mapViewport.enter(location);
            Bitmap chart = width == 0 ? null : pixels == null ? map.art
                    : Bitmap.createBitmap(CompanionSkin.colors(pixels), width, height, Bitmap.Config.ARGB_8888);
            map = new CompanionMapPanel.Snapshot(name, location, chart, x, y, facing, pins, tags, labels, caption, step, bearing,
                    actions, actionLabels, chambers, destinations,
                    pictures == null && CompanionMapPanel.isPicker(actions) ? map.pictures : pictures, walk, stop);
            companion(view -> view.map(map));
        });
    }

    // The panel takes the Map's place in battle. It comes back for each new picker.
    public void setBattlePanel(int[] state, String action, String[] commands, int[] icons,
                               String[] enemies, int[] enemyValues, String[] heroes, int[] heroValues,
                               String[] rows, int[] rowValues, String[] texts, String[] detailNames, int[] detail) {
        activity.runOnUiThread(() -> {
            boolean was = battlePanel.active();
            battlePanel = new CompanionBattlePanel.State(state, action, commands, icons, enemies, enemyValues, heroes, heroValues,
                    rows, rowValues, texts, detailNames, detail);
            boolean active = battlePanel.active(), picker = battlePanel.picker() && battlePanel.opening() != lastPicker;
            if (picker) lastPicker = battlePanel.opening();
            companion(view -> view.battlePanel(battlePanel));
            // Battle shows its panel in Map's place, from its start and for each new picker; its end returns to
            // the tab it turned from.
            if (active && !was) selection.turn(CompanionView.Tab.Map);
            else if (active && picker) selection.select(CompanionView.Tab.Map);
            else if (was && !active) selection.back(true);
        });
    }

    public void setBattleArt(int[] heroes, short[] portraits, int[] commands, short[] icons, int[] itemIds, short[] items,
                             int[] psynergyIds, short[] psynergy, int[] conditionIds, short[] conditions, short[] orbColours) {
        activity.runOnUiThread(() -> {
            battleArt = new CompanionBattlePanel.Art(heroes, portraits, commands, icons, itemIds, items,
                    psynergyIds, psynergy, conditionIds, conditions, orbColours);
            companion(view -> view.battleArt(battleArt));
        });
    }

    // The Town panel snapshot of a shop, inn or Sanctum (android_companion.h CompanionTownPanel). openTown: the
    // visit's first snapshot (companion_town_panel.h decides), which turns to Town; the visit's end returns to
    // the tab it turned from only while Town is still shown. A tab picked during the visit stays.
    public void setTownPanel(int snapshot, int page, int cursor, String title, String item, int[] header, int[] rows,
                             int[] cards, String[] labels, String[] names, String[] descriptions, boolean openTown) {
        activity.runOnUiThread(() -> {
            boolean was = townPanel.open();
            townPanel = new CompanionTownPanel.State(snapshot, page, cursor, title, item, header, rows, cards, labels, names,
                    descriptions);
            companion(view -> view.townPanel(townPanel));
            if (openTown && townPanel.open()) selection.turn(CompanionView.Tab.Town);
            else if (!townPanel.open() && was && selection.tab() == CompanionView.Tab.Town) selection.back(false);
        });
    }

    public void setPartyPanel(int snapshot, int field, String[] names, int[] heroes, String[] labels,
                              String[] descriptions, int[] rows, String[] notes, int[] status, String[] statusNames,
                              String[] shortcuts) {
        activity.runOnUiThread(() -> {
            partyPanel = new CompanionPartyPanel.State(snapshot, field, names, heroes, labels, descriptions, rows, notes,
                    status, statusNames, shortcuts);
            companion(view -> view.partyPanel(partyPanel));
        });
    }

    public void setPartyPreview(int snapshot, int value, boolean refused, String[] lines) {
        activity.runOnUiThread(() -> {
            companion(view -> view.partyPreview(snapshot, value, refused, lines));
        });
    }

    public void setCompanionAudio(int level, boolean muted, int maximum) {
        activity.runOnUiThread(() -> {
            volume = level;
            mute = muted;
            maxVolume = maximum;
            companion(view -> view.audio(volume, mute, maxVolume));
        });
    }

    public void setCompanionDisplay(boolean fps, boolean sharp, boolean sharpLocked, boolean vsync,
                                    int mode, int aspect, boolean aspectEnabled, boolean puzzleHints,
                                    String[] modes, String[] aspects) {
        activity.runOnUiThread(() -> {
            displayState = new CompanionSettingsPanel.DisplayState(fps, sharp, sharpLocked, vsync,
                    mode, aspect, aspectEnabled, puzzleHints, modes, aspects);
            companion(view -> view.display(displayState));
        });
    }

    private boolean companionHasBack() {
        return activity.hasCompanion() && selection.tab() == CompanionView.Tab.Settings
                && selection.settings() != CompanionSettingsPanel.Page.Root;
    }

    public boolean backFromCompanionSettings() {
        if (!companionHasBack()) return false;
        activity.runOnUiThread(() -> {
            if (companionHasBack()) selection.select(selection.settings().parent());
        });
        return true;
    }

    private void restore(CompanionView view) {
        view.skin(menuSkin);
        view.battleArt(battleArt);
        view.battlePanel(battlePanel);
        view.partyPanel(partyPanel);
        view.townPanel(townPanel);
        view.selected(CompanionView.Selection.Part.Tab);
        view.audio(volume, mute, maxVolume);
        view.display(displayState);
        view.screens(activity.companionScreens());
        view.selected(CompanionView.Selection.Part.Settings);
        view.journalArt(journalArt);
        view.journal(journal);
        view.selected(CompanionView.Selection.Part.Djinni);
        view.selected(CompanionView.Selection.Part.Journal);
        view.map(map);
        companionShowing(selection.showing());
    }

    void screensChanged(CompanionActivity.Screens rows) {
        companion(view -> view.screens(rows));
    }

    // What the attached companion shows, for native (android_companion_showing): the one sender. A detach
    // clears it there; restore sends it again.
    private static native void companionShowing(int word);

    // The Selection's one listener: the attached view shows the change, and native hears a new tab or page.
    private void selected(CompanionView.Selection.Part part) {
        if (part == CompanionView.Selection.Part.Tab)
            Log.d(CompanionActivity.TAG, "Companion selected " + selection.tab());
        companion(view -> {
            view.selected(part);
            if (part == CompanionView.Selection.Part.Tab || part == CompanionView.Selection.Part.Journal)
                companionShowing(selection.showing());
        });
    }

    // Hands the attached companion's view an update; none while detached (restore brings it up to date).
    private void companion(Consumer<CompanionView> update) {
        CompanionView view = activity.companionContent();
        if (view != null) update.accept(view);
    }

    CompanionView createContent(Context context) {
        CompanionView view = new CompanionView(context, mapViewport, selection, activity::chooseCompanionScreen);
        restore(view);
        return view;
    }

    // The game pump says when the quit prompt or the Settings menu owns input.
    // Map pad browsing ends and every key and motion reaches the game.
    private boolean hostOwnsInput;

    public void setHostOwnsInput(boolean owned) {
        activity.runOnUiThread(() -> {
            hostOwnsInput = owned;
            CompanionTouch.hostOwnsInput(owned);
            if (owned) companion(CompanionView::endMapBrowsing);
        });
    }

    void pause() {
        heldMapKeys.clear();
        gameDpadDown.clear();
    }

    // A controller key, before the game: true when Map browsing took it.
    boolean dispatchKey(KeyEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_GAMEPAD) && !event.isFromSource(InputDevice.SOURCE_DPAD)
                && !event.isFromSource(InputDevice.SOURCE_JOYSTICK))
            return false;
        int key = event.getKeyCode(), slot = keySlot(event);
        if (heldMapKeys.get(slot)) {
            if (event.getAction() == KeyEvent.ACTION_UP) heldMapKeys.delete(slot);
            return true;
        }
        CompanionView view = activity.companionContent();
        if (!hostOwnsInput && view != null && event.getAction() == KeyEvent.ACTION_DOWN
                && event.getRepeatCount() == 0 && view.mapKey(key)) {
            heldMapKeys.put(slot, true);
            // Browsing takes the stick and D-pad: a walk held through R3 stops now, not at the next
            // motion event or key-up; the held D-pad key's repeats and real key-up are consumed.
            if (view.mapBrowsing()) {
                for (int i = 0; i < lastMotion.size(); i++) { // every controller's stick
                    MotionEvent centred = centred(lastMotion.valueAt(i));
                    gameMotion.test(centred);
                    centred.recycle();
                }
                for (int i = 0; i < gameDpadDown.size(); i++) {
                    gameKey.test(KeyEvent.changeAction(gameDpadDown.valueAt(i), KeyEvent.ACTION_UP));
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
        return false;
    }

    // A controller motion, before the game: true when Map browsing took it. Sticks are tracked while no
    // companion is attached too: a walk held through an attach is still centred when browsing starts.
    boolean dispatchMotion(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK)) return false;
        MotionEvent last = lastMotion.get(event.getDeviceId());
        if (last != null) last.recycle();
        // Each controller's stick state, for centring it when browsing starts.
        lastMotion.put(event.getDeviceId(), MotionEvent.obtain(event));
        CompanionView view = activity.companionContent();
        if (view == null || hostOwnsInput || !view.mapMotion(event)) return false;
        // Map browsing owns the stick and D-pad: the game sees them centred, which also releases
        // a walk SDL received before R3. Other axes pass as they are.
        MotionEvent centred = centred(event);
        gameMotion.test(centred);
        centred.recycle();
        return true;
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
}
