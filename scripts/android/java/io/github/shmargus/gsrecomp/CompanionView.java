package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.widget.LinearLayout;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// Placement belongs to CompanionActivity, selection to CompanionGame. A new attachment (another display,
// density or font scale, CompanionActivity) builds a new view from the game's last complete snapshot.
final class CompanionView extends LinearLayout {
    enum Tab { Map, Party, Journal, Settings, Town }

    // The tab and pages the player sees, held by CompanionGame across attachments and read by this view and its
    // panels. Every change goes through a select, which tells the one listener (CompanionGame) the part it changed.
    static final class Selection {
        enum Part { Tab, Settings, Journal, Djinni, Party }
        private final Consumer<Part> changed;
        private volatile Tab tab = Tab.Map;
        // returnTab: the tab a battle or a shop visit turned from, returned to at its end. lastPage: the page
        // battle's corner offers; Town is not one, as no visit outlives the field.
        private Tab returnTab = Tab.Map, lastPage = Tab.Journal;
        private volatile CompanionSettingsPanel.Page settings = CompanionSettingsPanel.Page.Root;
        private CompanionJournalPanel.Page journal = CompanionJournalPanel.Page.Djinn;
        private int djinni; // Element-major tracker slot, retained with the game session.
        private int partyHero = -1, partyPage = CompanionPartyPanel.PSYNERGY_PAGE;

        Selection(Consumer<Part> changed) { this.changed = changed; }

        Tab tab() { return tab; }
        Tab lastPage() { return lastPage; }
        CompanionSettingsPanel.Page settings() { return settings; }
        CompanionJournalPanel.Page journal() { return journal; }
        int djinni() { return djinni; }
        int partyHero() { return partyHero; }
        int partyPage() { return partyPage; }

        void select(Tab next) {
            tab = next;
            if (next != Tab.Map && next != Tab.Town) lastPage = next;
            changed.accept(Part.Tab);
        }

        // An automatic turn (battle, a shop visit) to `next`; back() returns to the tab it turned from, never to
        // Town (a visit whose close was not seen keeps the tab before it).
        void turn(Tab next) {
            if (tab != Tab.Town) returnTab = tab;
            select(next);
        }

        // A visit's end selects the tab it turned from; a battle's end only shows it again, so the battle
        // corner keeps the page last chosen, in the battle too.
        void back(boolean battle) {
            if (!battle) {
                select(returnTab);
                return;
            }
            tab = returnTab;
            changed.accept(Part.Tab);
        }

        void select(CompanionSettingsPanel.Page next) {
            if (next == null) return;
            settings = next;
            changed.accept(Part.Settings);
        }

        void select(CompanionJournalPanel.Page next) {
            if (next == null || next == journal) return;
            journal = next;
            changed.accept(Part.Journal);
        }

        void selectDjinni(int slot) {
            djinni = slot;
            changed.accept(Part.Djinni);
        }

        void select(int hero, int page) {
            partyHero = hero;
            partyPage = page;
            changed.accept(Part.Party);
        }

        // android_companion_showing's word (android_companion.h CompanionShowing): the tab from 1, and on Journal
        // its page above it.
        int showing() { return tab.ordinal() + 1 | (tab == Tab.Journal ? journal.ordinal() + 1 << 8 : 0); }
    }

    // The tabs on every panel's caption, with the shop visit and battle they show.
    private final CompanionKit.Tabs tabs;
    private final Selection selection;
    private final IntConsumer chooseScreen;
    private CompanionSkin skin;
    private final CompanionMapPanel.Viewport viewport;
    private CompanionPartyPanel partyPanel;
    private CompanionSettingsPanel settings;
    private CompanionMapPanel mapPanel;
    private CompanionBattlePanel battle;
    private boolean inBattle;
    private CompanionJournalPanel journal;
    // The shop's panel, offered on the other panels' captions only while a visit is open.
    private CompanionTownPanel townPanel;

    CompanionView(Context context, CompanionMapPanel.Viewport viewport, Selection selection, IntConsumer chooseScreen) {
        super(context);
        this.viewport = viewport;
        this.selection = selection;
        tabs = new CompanionKit.Tabs(this::pick);
        this.chooseScreen = chooseScreen;
        setOrientation(VERTICAL);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        setClickable(true); // consume touches even in the empty space around the chart
    }

    void skin(CompanionSkin art) {
        if (art == null || art == skin) return;
        skin = art;
        removeAllViews();
        Context c = getContext();
        setBackground(skin.frame(c, false));
        mapPanel = new CompanionMapPanel(c, skin, viewport, tabs);
        addView(mapPanel, -1, -1);
        battle = new CompanionBattlePanel(c, skin, () -> selection.select(selection.lastPage()));
        addView(battle, -1, -1);
        partyPanel = new CompanionPartyPanel(c, skin, tabs, selection::select);
        partyPanel.choose(selection.partyHero(), selection.partyPage());
        addView(partyPanel, -1, -1);
        townPanel = new CompanionTownPanel(c, skin, tabs);
        addView(townPanel, -1, -1);
        journal = new CompanionJournalPanel(c, skin, tabs, selection);
        addView(journal, -1, -1);
        settings = new CompanionSettingsPanel(c, skin, tabs, selection, chooseScreen);
        addView(settings, -1, -1);
    }

    // A caption's tab button. Town only while the visit is open: a press made as it ended does nothing.
    private void pick(Tab tab) {
        if (tab != Tab.Town || tabs.townOpen()) selection.select(tab);
    }

    // Shows what the Selection's `part` now holds (all of it after an attachment: restore).
    void selected(Selection.Part part) {
        switch (part) {
            case Tab: tab(); break;
            case Settings: if (settings != null) settings.pageChanged(); break;
            case Journal: if (journal != null) journal.pageChanged(); break;
            case Djinni: if (journal != null) journal.djinni(selection.djinni()); break;
            case Party: break; // the panel chose it
        }
    }

    private void tab() {
        if (skin == null) return;
        Tab selected = selection.tab();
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

    // Surfaces and battle actions from CompanionRequest in android_companion.h.
    static final int SURFACE_BATTLE = 0, SURFACE_MAP = 1, SURFACE_PARTY = 2, SURFACE_TOWN = 3, SURFACE_JOURNAL = 4,
            SURFACE_SETTINGS = 5;
    static final int BATTLE_AIM = 1, BATTLE_ACCEPT = 2, BATTLE_TAP = 3, BATTLE_BACK = 4, BATTLE_CONTINUE = 5;
    static native void request(int surface, int opening, int action, int value);
    static void requestBattle(int opening, int action, int value) { request(SURFACE_BATTLE, opening, action, value); }
    // The Map snapshot on screen, which Map and Journal requests name. Written on the UI thread.
    static int mapSnapshot;
    static void requestMap(int location, int route) { request(SURFACE_MAP, mapSnapshot, route, location); }
    static void requestMap(int snapshot, int location, int route) { request(SURFACE_MAP, snapshot, route, location); }
    // Use a Party panel row on CompanionPartyPanel.State.TARGET_PARTY or TARGET_FIELD, or an Order or
    // Shortcut row. A row on one hero takes Tap with the drawn aim's token: native aims or confirms.
    static final int PARTY_USE = 2, PARTY_TAP = 3;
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

    // The quit prompt or the Settings menu took the controller.
    void endMapBrowsing() {
        if (mapPanel != null) mapPanel.clearSelection();
        if (partyPanel != null) partyPanel.disarm();
    }

    void battlePanel(CompanionBattlePanel.State state) {
        boolean was = inBattle;
        inBattle = state.active();
        if (battle == null) return;
        boolean shown = battle.getVisibility() == VISIBLE;
        battle.show(state);
        tabs.battle(inBattle);
        partyPanel.battle(inBattle);
        if (was != inBattle || shown != (inBattle && selection.tab() == Tab.Map)) tab();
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
        boolean was = tabs.townOpen();
        tabs.town(state.open());
        if (was != state.open()) tab();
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
}
