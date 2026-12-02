package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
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
    private final CompanionMapView.Viewport viewport;
    private CompanionPartyView party;
    private CompanionSettingsView settings;
    private CompanionMapView exploration;
    private final Runnable showTabs;
    private HorizontalScrollView strip;
    private CompanionBattlePanel battle;
    private boolean inBattle;
    private CompanionJournalView journal;

    CompanionView(Context context, CompanionMapView.Viewport viewport, Consumer<Tab> tab, IntConsumer member, IntConsumer slot,
                  Consumer<CompanionJournalView.Page> journalPage, Consumer<CompanionSettingsView.Page> page,
                  Runnable chooseScreen, Runnable showTabs, Consumer<CompanionView> restore) {
        super(context);
        this.viewport = viewport;
        selectTab = tab;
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
        exploration = new CompanionMapView(c, skin, viewport);
        addView(exploration, -1, -1);
        battle = new CompanionBattlePanel(c, skin, showTabs);
        addView(battle, -1, -1);
        party = new CompanionPartyView(c, skin, selectMember);
        addView(party, -1, -1);
        journal = new CompanionJournalView(c, skin, selectJournal, selectDjinni);
        addView(journal, -1, -1);
        settings = new CompanionSettingsView(c, skin, selectPage, chooseScreen);
        addView(settings, -1, -1);
    }

    void tab(Tab selected) {
        if (skin == null) return;
        String[] labels = {inBattle ? skin.monsters : skin.map, skin.party, skin.journal, skin.settings};
        for (Tab tab : Tab.values()) {
            TextView button = tabs[tab.ordinal()];
            button.setSelected(tab == selected);
            skin.text(button, labels[tab.ordinal()], tab == selected);
        }
        TextView active = tabs[selected.ordinal()];
        active.post(() -> active.requestRectangleOnScreen(
                new Rect(0, 0, active.getWidth(), active.getHeight()), true));
        if (selected != Tab.Map || inBattle) exploration.clearSelection();
        exploration.setVisibility(selected == Tab.Map && !inBattle ? VISIBLE : GONE);
        // The battle panel takes the whole pane, above the roster for the picks made there.
        boolean panel = selected == Tab.Map && inBattle;
        int inset = panel ? 0 : CompanionSkin.dp(getContext(), 12);
        setPadding(inset, inset, inset, inset);
        strip.setVisibility(panel ? GONE : VISIBLE);
        battle.setVisibility(panel ? VISIBLE : GONE);
        battle.setLayoutParams(new LayoutParams(-1, battle.usesParty() ? -2 : -1));
        party.setVisibility(selected == Tab.Party || (panel && battle.usesParty()) ? VISIBLE : GONE);
        if (selected == Tab.Journal && journal.getVisibility() != VISIBLE) journal.revealTreasure();
        journal.setVisibility(selected == Tab.Journal ? VISIBLE : GONE);
        settings.setVisibility(selected == Tab.Settings ? VISIBLE : GONE);
    }

    // Actions from CompanionBattleRequest in android_display.h.
    static final int BATTLE_AIM = 1, BATTLE_ACCEPT = 2, BATTLE_TAP = 3, BATTLE_BACK = 4, BATTLE_CONTINUE = 5;
    static native void requestBattle(int opening, int action, int value);

    void battle(boolean active, int opening, int cursor, int affected, String[] names, int[] targets, int[] hp,
                int allyCursor, int allyTargets, int healTargets, int recovery) {
        if (party != null) {
            party.enemyTargets(active, opening, names, cursor, affected, targets, hp);
            party.battleTargets(active, opening, allyCursor, allyTargets, healTargets, recovery);
        }
    }

    void battlePanel(CompanionBattlePanel.State state, Tab selected) {
        boolean was = inBattle;
        inBattle = state.active();
        if (battle == null) return;
        boolean party = battle.usesParty(), shown = battle.getVisibility() == VISIBLE;
        battle.show(state);
        if (was != inBattle || party != battle.usesParty() || shown != (inBattle && selected == Tab.Map)) tab(selected);
    }

    void battleArt(CompanionBattlePanel.Art art) {
        if (battle != null) battle.art(art);
    }

    void setDjinnPreview(int field, int ticket, String[] changes) {
        if (party != null) party.setDjinnPreview(field, ticket, changes);
    }

    void setBattleList(int kind, int actor, int cursor, int opening, String[] names, int[] listMembers) {
        if (battle != null) battle.list(kind, cursor, opening, names);
        if (party != null) party.setBattleList(kind, actor, cursor, opening, names, listMembers);
    }

    void party(CompanionPartyView.Member[] members, int selectedId, int field, int[] shortcutWords, String[] shortcutNames, CompanionPartyView.ShopOffer offer) {
        if (party != null) {
            party.setShopOffer(offer, members);
            party.setShortcuts(shortcutWords, shortcutNames);
            party.show(members, selectedId, field);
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
        return exploration != null && exploration.isShown() && exploration.controllerKey(key);
    }

    boolean mapMotion(MotionEvent event) {
        return exploration != null && exploration.isShown() && exploration.controllerMotion(event);
    }

    void map(String name, int location, Bitmap art, int x, int y, int facing, int[] pins, String[] labels,
             CompanionMapView.JunctionMenu junctions) {
        if (exploration != null) exploration.show(name, location, art, x, y, facing, pins, labels, junctions);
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
