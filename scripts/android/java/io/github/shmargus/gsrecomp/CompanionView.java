package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.widget.LinearLayout;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// Placement and selection belong to GameActivity. This view can be rebuilt
// at the new display's density from its activity's last complete snapshot.
final class CompanionView extends LinearLayout {
    enum Tab { Map, Party, Journal, Settings, Town }

    private final Consumer<Tab> selectTab;
    private final IntConsumer selectDjinni;
    private final Consumer<CompanionJournalPanel.Page> selectJournal;
    private final Consumer<CompanionSettingsPanel.Page> selectPage;
    private final IntConsumer chooseScreen;
    private final Consumer<CompanionView> restore;
    private CompanionSkin skin;
    private int densityDpi;
    private final CompanionMapPanel.Viewport viewport;
    private CompanionPartyPanel partyPanel;
    private final CompanionPartyPanel.Choice partyChoice;
    private int partyHero = -1, partyPage;
    private Tab shown = Tab.Map;
    private CompanionSettingsPanel settings;
    private CompanionMapPanel mapPanel;
    private final Runnable showTabs;
    private CompanionBattlePanel battle;
    private boolean inBattle;
    private CompanionJournalPanel journal;
    // The shop's panel, offered on the other panels' captions only while a visit is open.
    private CompanionTownPanel townPanel;
    private boolean townOpen;

    CompanionView(Context context, CompanionMapPanel.Viewport viewport, Consumer<Tab> tab, IntConsumer slot,
                  Consumer<CompanionJournalPanel.Page> journalPage, Consumer<CompanionSettingsPanel.Page> page,
                  IntConsumer chooseScreen, Runnable showTabs, Consumer<CompanionView> restore,
                  CompanionPartyPanel.Choice partyChoice) {
        super(context);
        this.viewport = viewport;
        selectTab = tab;
        this.partyChoice = partyChoice;
        selectDjinni = slot;
        selectJournal = journalPage;
        selectPage = page;
        this.chooseScreen = chooseScreen;
        this.showTabs = showTabs;
        this.restore = restore;
        setOrientation(VERTICAL);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        setClickable(true); // consume touches even in the empty space around the chart
    }

    @Override protected void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        if (skin != null && densityDpi != getResources().getConfiguration().densityDpi) {
            // Frames, glyphs and touch targets were sized in pixels for this display.
            skin = null;
            restore.accept(this);
        }
    }

    void skin(CompanionSkin art) {
        if (art == null || art == skin) return;
        skin = art;
        densityDpi = getResources().getConfiguration().densityDpi;
        removeAllViews();
        Context c = getContext();
        setBackground(skin.frame(c, false));
        mapPanel = new CompanionMapPanel(c, skin, viewport, selectTab);
        addView(mapPanel, -1, -1);
        battle = new CompanionBattlePanel(c, skin, showTabs);
        addView(battle, -1, -1);
        partyPanel = new CompanionPartyPanel(c, skin, selectTab, (hero, page) -> {
            partyHero = hero;
            partyPage = page;
            partyChoice.chose(hero, page);
        });
        partyPanel.choose(partyHero, partyPage);
        addView(partyPanel, -1, -1);
        townPanel = new CompanionTownPanel(c, skin, selectTab);
        addView(townPanel, -1, -1);
        journal = new CompanionJournalPanel(c, skin, selectTab, selectJournal, selectDjinni);
        addView(journal, -1, -1);
        settings = new CompanionSettingsPanel(c, skin, selectTab, selectPage, chooseScreen);
        addView(settings, -1, -1);
    }

    void tab(Tab selected) {
        if (skin == null) return;
        shown = selected;
        showTown(selected == Tab.Town);
        if (selected != Tab.Map || inBattle) mapPanel.clearSelection();
        mapPanel.setVisibility(selected == Tab.Map && !inBattle ? VISIBLE : GONE);
        // Every panel takes the whole pane, with its own way to the other tabs.
        battle.setVisibility(selected == Tab.Map && inBattle ? VISIBLE : GONE);
        partyPanel.setVisibility(selected == Tab.Party ? VISIBLE : GONE);
        townPanel.setVisibility(selected == Tab.Town ? VISIBLE : GONE);
        if (selected == Tab.Journal && journal.getVisibility() != VISIBLE) journal.reveal();
        journal.setVisibility(selected == Tab.Journal ? VISIBLE : GONE);
        settings.setVisibility(selected == Tab.Settings ? VISIBLE : GONE);
    }

    // Surfaces and battle actions from CompanionRequest in android_display.h.
    static final int SURFACE_BATTLE = 0, SURFACE_MAP = 1, SURFACE_PARTY = 2, SURFACE_TOWN = 3, SURFACE_JOURNAL = 4,
            SURFACE_SETTINGS = 5;
    static final int BATTLE_AIM = 1, BATTLE_ACCEPT = 2, BATTLE_TAP = 3, BATTLE_BACK = 4, BATTLE_CONTINUE = 5;
    static native void request(int surface, int opening, int action, int value);
    // The top screen leaves the visit's choice to the Town tab only while it is shown (battle_clear_top.h).
    private static native void showTown(boolean shown);
    static void requestBattle(int opening, int action, int value) { request(SURFACE_BATTLE, opening, action, value); }
    // The Map snapshot on screen, which Map and Journal requests name. Written on the UI thread.
    static int mapSnapshot;
    static void requestMap(int location, int route) { request(SURFACE_MAP, mapSnapshot, route, location); }
    static void requestMap(int snapshot, int location, int route) { request(SURFACE_MAP, snapshot, route, location); }
    // Use a Party panel row on a hero ID, CompanionPartyPanel.State.TARGET_PARTY or TARGET_FIELD. Give,
    // Equip, Remove and Djinn rows first preview (Aim), then confirm (Use) the same row, target and extra.
    static final int PARTY_AIM = 1, PARTY_USE = 2;
    static void requestParty(int snapshot, int row, int target) { request(SURFACE_PARTY, snapshot, PARTY_USE, row | target << 12); }
    static void requestPartyAction(int snapshot, int action, int value) { request(SURFACE_PARTY, snapshot, action, value); }
    // A Town panel request: a battle action above on the Town snapshot (row index, or Quantity's count).
    static void requestTown(int snapshot, int action, int value) { request(SURFACE_TOWN, snapshot, action, value); }
    // A Journal panel toggle: Tap on the Journal snapshot, CompanionJournalPanel.State SHOW_ALL or CHESTS_ONLY,
    // plus WANTED to turn it on.
    static void requestJournal(int snapshot, int action, int value) { request(SURFACE_JOURNAL, snapshot, action, value); }

    void partyPanel(CompanionPartyPanel.State state) {
        if (partyPanel != null) partyPanel.show(state);
    }

    // The hero and page the activity kept for the panel.
    void partyChoice(int hero, int page) {
        partyHero = hero;
        partyPage = page;
        if (partyPanel != null) partyPanel.choose(hero, page);
    }

    // The quit prompt or the Settings menu took the controller.
    void endMapBrowsing() {
        if (mapPanel != null) mapPanel.clearSelection();
        if (partyPanel != null) partyPanel.disarm();
    }

    void battlePanel(CompanionBattlePanel.State state, Tab selected) {
        boolean was = inBattle;
        inBattle = state.active();
        if (battle == null) return;
        boolean shown = battle.getVisibility() == VISIBLE;
        battle.show(state);
        partyPanel.battle(inBattle);
        journal.battle(inBattle);
        settings.battle(inBattle);
        if (was != inBattle || shown != (inBattle && selected == Tab.Map)) tab(selected);
    }

    void battleArt(CompanionBattlePanel.Art art) {
        if (battle != null) battle.art(art);
        if (partyPanel != null && art != null) partyPanel.art(art);
        if (townPanel != null && art != null) townPanel.art(art);
        if (journal != null && art != null) journal.art(art);
    }

    // The shop's snapshot; an open visit offers Town on the other panels' captions.
    void townPanel(CompanionTownPanel.State state) {
        if (townPanel == null) return;
        townPanel.show(state);
        partyPanel.town(state.open());
        mapPanel.town(state.open());
        journal.town(state.open());
        settings.town(state.open());
        if (townOpen != state.open()) {
            townOpen = state.open();
            tab(shown);
        }
    }

    void partyPreview(int snapshot, int value, boolean refused, String[] lines) {
        if (partyPanel != null) partyPanel.preview(snapshot, value, refused, lines);
    }

    void display(CompanionSettingsPanel.DisplayState state) {
        if (settings != null) settings.showDisplay(state);
    }

    void screens(CompanionActivity.Screens rows) {
        if (settings != null) settings.screens(rows);
    }

    void settingsPage(CompanionSettingsPanel.Page page) {
        if (settings != null) settings.page(page);
    }

    void audio(int volume, boolean mute, int maxVolume) {
        if (settings != null) settings.show(volume, mute, maxVolume);
    }

    boolean mapKey(int key) {
        return mapPanel != null && mapPanel.isShown() && mapPanel.controllerKey(key);
    }

    boolean mapBrowsing() {
        return mapPanel != null && mapPanel.isShown() && mapPanel.browsing();
    }

    boolean mapMotion(MotionEvent event) {
        return mapPanel != null && mapPanel.isShown() && mapPanel.controllerMotion(event);
    }

    void map(CompanionMapPanel.Snapshot snapshot) {
        if (mapPanel != null) mapPanel.show(snapshot);
    }

    void journal(CompanionJournalPanel.State state) {
        if (journal != null) journal.show(state);
    }

    void journalArt(SparseArray<Bitmap> pictures) {
        if (journal != null) journal.pictures(pictures);
    }

    void djinni(int slot) {
        if (journal != null) journal.djinni(slot);
    }

    void journalPage(CompanionJournalPanel.Page page) {
        if (journal != null) journal.page(page);
    }
}
