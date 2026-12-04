package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

// Placement and selection belong to GameActivity. This view can be rebuilt
// at the new display's density from its activity's last complete snapshot.
final class CompanionView extends LinearLayout {
    enum Tab { Map, Party, Journal, Settings }

    private final Consumer<Tab> selectTab;
    private final IntConsumer selectMember;
    private final IntConsumer selectDjinni;
    private final Consumer<CompanionJournalView.Page> selectJournal;
    private final Consumer<CompanionSettingsView.Page> selectPage;
    private final Runnable chooseScreen;
    private final Consumer<CompanionView> restore;
    private CompanionSkin skin;
    private int densityDpi;
    private final TextView[] tabs = new TextView[Tab.values().length];
    private final CompanionMapPanel.Viewport viewport;
    private CompanionPartyView party;
    // The Party tab shows the panel; the old view only while a shop, Inn or Sanctum offers rows, a shop has a
    // hero's bag open (Sell or Repair), or after the panel's Change order button, until Party is chosen again.
    private CompanionPartyPanel partyPanel;
    private final CompanionPartyPanel.Choice partyChoice;
    private int partyHero = -1, partyPage;
    private boolean partyOld;
    private Tab shown = Tab.Map;
    private CompanionSettingsView settings;
    private CompanionMapPanel mapPanel;
    private final Runnable showTabs;
    private HorizontalScrollView strip;
    private CompanionBattlePanel battle;
    private boolean inBattle;
    private CompanionJournalView journal;

    CompanionView(Context context, CompanionMapPanel.Viewport viewport, Consumer<Tab> tab, IntConsumer member, IntConsumer slot,
                  Consumer<CompanionJournalView.Page> journalPage, Consumer<CompanionSettingsView.Page> page,
                  Runnable chooseScreen, Runnable showTabs, Consumer<CompanionView> restore,
                  CompanionPartyPanel.Choice partyChoice) {
        super(context);
        this.viewport = viewport;
        // Choosing Party again, from the strip or a panel's caption, returns to the panel.
        selectTab = selected -> {
            if (selected == Tab.Party) partyOld = false;
            tab.accept(selected);
        };
        this.partyChoice = partyChoice;
        selectMember = member;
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
        strip = new HorizontalScrollView(c);
        strip.setHorizontalScrollBarEnabled(false);
        LinearLayout row = new LinearLayout(c);
        strip.addView(row);
        addView(strip, -1, -2);
        for (Tab tab : Tab.values()) {
            TextView button = skin.label(c, 18, true);
            tabs[tab.ordinal()] = button;
            button.setMinWidth(CompanionSkin.dp(c, 80));
            row.addView(button);
            button.setOnClickListener(v -> selectTab.accept(tab));
        }
        mapPanel = new CompanionMapPanel(c, skin, viewport, selectTab);
        addView(mapPanel, -1, -1);
        battle = new CompanionBattlePanel(c, skin, showTabs);
        addView(battle, -1, -1);
        // A hero chosen in the old view (Change order, shops) is the panel's hero on return.
        party = new CompanionPartyView(c, skin, id -> {
            selectMember.accept(id);
            if (partyPanel == null || id < 0 || id == partyHero) return;
            partyHero = id;
            this.partyChoice.chose(id, partyPage);
            partyPanel.choose(id, partyPage);
        });
        addView(party, -1, -1);
        partyPanel = new CompanionPartyPanel(c, skin, selectTab, (hero, page) -> {
            partyHero = hero;
            partyPage = page;
            partyChoice.chose(hero, page);
        }, () -> {
            partyOld = true;
            party.openMember(partyHero);
            tab(shown);
        });
        partyPanel.choose(partyHero, partyPage);
        addView(partyPanel, -1, -1);
        journal = new CompanionJournalView(c, skin, selectJournal, selectDjinni);
        addView(journal, -1, -1);
        settings = new CompanionSettingsView(c, skin, selectPage, chooseScreen);
        addView(settings, -1, -1);
    }

    void tab(Tab selected) {
        if (skin == null) return;
        shown = selected;
        String[] labels = {inBattle ? skin.monsters : skin.map, skin.party, skin.journal, skin.settings};
        for (Tab tab : Tab.values()) {
            TextView button = tabs[tab.ordinal()];
            button.setSelected(tab == selected);
            skin.text(button, labels[tab.ordinal()], tab == selected);
        }
        TextView active = tabs[selected.ordinal()];
        active.post(() -> active.requestRectangleOnScreen(
                new Rect(0, 0, active.getWidth(), active.getHeight()), true));
        if (selected != Tab.Map || inBattle) mapPanel.clearSelection();
        mapPanel.setVisibility(selected == Tab.Map && !inBattle ? VISIBLE : GONE);
        // The battle, Map and Party panels take the whole pane, with their own way to the other tabs.
        boolean oldParty = selected == Tab.Party && (partyOld || party.shopping());
        boolean panel = selected == Tab.Map || selected == Tab.Party && !oldParty;
        int inset = panel ? 0 : CompanionSkin.dp(getContext(), 12);
        setPadding(inset, inset, inset, inset);
        strip.setVisibility(panel ? GONE : VISIBLE);
        battle.setVisibility(selected == Tab.Map && inBattle ? VISIBLE : GONE);
        party.setVisibility(oldParty ? VISIBLE : GONE);
        partyPanel.setVisibility(selected == Tab.Party && !oldParty ? VISIBLE : GONE);
        if (selected == Tab.Journal && journal.getVisibility() != VISIBLE) journal.revealTreasure();
        journal.setVisibility(selected == Tab.Journal ? VISIBLE : GONE);
        settings.setVisibility(selected == Tab.Settings ? VISIBLE : GONE);
    }

    // Surfaces and battle actions from CompanionRequest in android_display.h.
    static final int SURFACE_BATTLE = 0, SURFACE_MAP = 1, SURFACE_PARTY = 2;
    static final int BATTLE_AIM = 1, BATTLE_ACCEPT = 2, BATTLE_TAP = 3, BATTLE_BACK = 4, BATTLE_CONTINUE = 5;
    static native void request(int surface, int opening, int action, int value);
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
        party.battle(inBattle); // its roster is read-only in battle
        partyPanel.battle(inBattle);
        if (was != inBattle || shown != (inBattle && selected == Tab.Map)) tab(selected);
    }

    void battleArt(CompanionBattlePanel.Art art) {
        if (battle != null) battle.art(art);
        if (partyPanel != null && art != null) partyPanel.art(art);
    }

    void partyPreview(int snapshot, int value, boolean refused, String[] lines) {
        if (partyPanel != null) partyPanel.preview(snapshot, value, refused, lines);
    }

    void party(CompanionPartyView.Member[] members, int selectedId, int field, int[] shortcutWords, String[] shortcutNames, CompanionPartyView.ShopOffer offer) {
        if (party != null) {
            boolean shopping = party.shopping();
            party.setShopOffer(offer, members);
            party.setShortcuts(shortcutWords, shortcutNames);
            party.show(members, selectedId, field);
            if (shopping != party.shopping()) tab(shown);
        }
    }

    void display(CompanionSettingsView.DisplayState state) {
        if (settings != null) settings.showDisplay(state);
    }

    void settingsPage(CompanionSettingsView.Page page) {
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

    void djinn(DjinnTrackerView.Snapshot data, int slot) {
        if (journal != null) journal.djinn(data, slot);
    }

    void journalPage(CompanionJournalView.Page page) {
        if (journal != null) journal.page(page);
    }

    void treasure(CompanionJournalView.Treasure data) {
        if (journal != null) journal.treasure(data);
    }
}
