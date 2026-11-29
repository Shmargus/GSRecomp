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
    private CompanionBattleView battle;
    private CompanionScrollView monsters;
    private CompanionBattleChoices monsterChoices;
    private CompanionPartyView.Member[] roster = {};
    private int listActor = -1;
    private boolean inBattle;
    private CompanionJournalView journal;

    CompanionView(Context context, CompanionMapView.Viewport viewport, Consumer<Tab> tab, IntConsumer member, IntConsumer slot,
                  Consumer<CompanionJournalView.Page> journalPage, Consumer<CompanionSettingsView.Page> page,
                  Runnable chooseScreen, Consumer<CompanionView> restore) {
        super(context);
        this.viewport = viewport;
        selectTab = tab;
        selectMember = member;
        selectDjinni = slot;
        selectJournal = journalPage;
        selectPage = page;
        this.chooseScreen = chooseScreen;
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
        int inset = CompanionSkin.dp(c, 12);
        setPadding(inset, inset, inset, inset);
        HorizontalScrollView strip = new HorizontalScrollView(c);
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
        monsters = new CompanionScrollView(c);
        LinearLayout encounter = new LinearLayout(c);
        encounter.setOrientation(VERTICAL);
        battle = new CompanionBattleView(monsters, skin);
        monsterChoices = new CompanionBattleChoices(monsters, skin);
        int pad = CompanionSkin.dp(c, 8);
        encounter.setPadding(pad, pad, pad, pad);
        encounter.addView(battle, -1, -2);
        encounter.addView(monsterChoices, -1, -2);
        monsters.addView(encounter);
        addView(monsters, -1, -1);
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
        monsters.setVisibility(selected == Tab.Map && inBattle ? VISIBLE : GONE);
        party.setVisibility(selected == Tab.Party ? VISIBLE : GONE);
        if (selected == Tab.Journal && journal.getVisibility() != VISIBLE) journal.revealTreasure();
        journal.setVisibility(selected == Tab.Journal ? VISIBLE : GONE);
        settings.setVisibility(selected == Tab.Settings ? VISIBLE : GONE);
    }

    static native void requestBattleTarget(int target);

    void battle(boolean active, int cursor, int affected, String[] names, int[] targets, int[] hp,
                int allyCursor, int[] allyTargets, int healTargets, int recovery, Tab selected) {
        if (active != inBattle) {
            inBattle = active;
            tab(selected);
        }
        if (battle != null) battle.show(names, cursor, affected, targets, hp);
        if (party != null) {
            party.enemyTargets(active, names, cursor, affected, targets, hp);
            party.battleTargets(active, allyCursor, allyTargets, healTargets, recovery);
        }
    }

    void setDjinnPreview(int field, int ticket, String[] changes) {
        if (party != null) party.setDjinnPreview(field, ticket, changes);
    }

    void setBattleList(int kind, int actor, int cursor, int firstKey, String[] names, int[] listMembers) {
        listActor = actor;
        if (monsterChoices != null) {
            monsterChoices.show(kind, cursor, firstKey, names);
            monsterChoices.heading(actorName());
            if (cursor >= 0 && names.length > 0) monsterChoices.reveal(cursor);
        }
        if (party != null) party.setBattleList(kind, actor, cursor, firstKey, names, listMembers);
    }

    private String actorName() {
        for (CompanionPartyView.Member member : roster)
            if (member.id == listActor) return member.name;
        return "";
    }

    void party(CompanionPartyView.Member[] members, int selectedId, int field, int repairSession, int repairOwner, int[] shortcutWords, String[] shortcutNames, CompanionPartyView.ShopWeapon weapon) {
        roster = members;
        if (monsterChoices != null) monsterChoices.heading(actorName());
        if (party != null) {
            party.setRepairPicker(repairSession, repairOwner);
            party.setShopWeapon(weapon, members);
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
