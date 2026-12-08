package io.github.shmargus.gsrecomp;

import android.util.Log;

// The values Java mirrors from android_companion.h, compared once per process with the ones native returns
// (android_companion.cpp, CompanionContract_values, in this order). A difference is logged by name and refuses
// the companion (CompanionActivity), so a shifted value never retargets a request.
final class CompanionContract {
    private CompanionContract() {}

    private static native int[] values();

    // Name, Java's value.
    private static final Object[] JAVA = {
            "SURFACE_BATTLE", CompanionView.SURFACE_BATTLE, "SURFACE_MAP", CompanionView.SURFACE_MAP,
            "SURFACE_PARTY", CompanionView.SURFACE_PARTY, "SURFACE_TOWN", CompanionView.SURFACE_TOWN,
            "SURFACE_JOURNAL", CompanionView.SURFACE_JOURNAL, "SURFACE_SETTINGS", CompanionView.SURFACE_SETTINGS,
            "BATTLE_AIM", CompanionView.BATTLE_AIM, "BATTLE_ACCEPT", CompanionView.BATTLE_ACCEPT,
            "BATTLE_TAP", CompanionView.BATTLE_TAP, "BATTLE_BACK", CompanionView.BATTLE_BACK,
            "BATTLE_CONTINUE", CompanionView.BATTLE_CONTINUE,
            "Settings VOLUME", CompanionSettingsPanel.VOLUME, "Settings MUTE", CompanionSettingsPanel.MUTE,
            "Settings FPS", CompanionSettingsPanel.FPS, "Settings SHARP", CompanionSettingsPanel.SHARP,
            "Settings VSYNC", CompanionSettingsPanel.VSYNC, "Settings MODE", CompanionSettingsPanel.MODE,
            "Settings ASPECT", CompanionSettingsPanel.ASPECT, "Settings PUZZLE_HINTS", CompanionSettingsPanel.PUZZLE_HINTS,
            "Settings MENU", CompanionSettingsPanel.MENU,
            "Town HEADER", CompanionTownPanel.State.HEADER, "Town ROW", CompanionTownPanel.State.ROW,
            "Town CARD", CompanionTownPanel.State.CARD,
            "Journal SHOW_ALL", CompanionJournalPanel.State.SHOW_ALL,
            "Journal CHESTS_ONLY", CompanionJournalPanel.State.CHESTS_ONLY,
            "Journal WANTED", CompanionJournalPanel.State.WANTED,
            "Party HERO_WORDS", CompanionPartyPanel.State.HERO_WORDS, "Party ROW_WORDS", CompanionPartyPanel.State.ROW_WORDS,
            "Party TARGET_PARTY", CompanionPartyPanel.State.TARGET_PARTY,
            "Party TARGET_FIELD", CompanionPartyPanel.State.TARGET_FIELD,
            "Party TARGET_L", CompanionPartyPanel.State.TARGET_L, "Party TARGET_R", CompanionPartyPanel.State.TARGET_R,
            "Party CHOICE_AIM", CompanionPartyPanel.State.CHOICE_AIM,
            "Party TOKEN_SHIFT", CompanionPartyPanel.State.TOKEN_SHIFT, "Party TOKENS", CompanionPartyPanel.State.TOKENS,
            "PARTY_USE", CompanionView.PARTY_USE, "PARTY_TAP", CompanionView.PARTY_TAP,
            "Party EQUIPPED", CompanionPartyPanel.State.EQUIPPED, "Party BROKEN", CompanionPartyPanel.State.BROKEN,
            "Party NEW", CompanionPartyPanel.State.NEW,
            "Battle LAYOUT_WORD", CompanionBattlePanel.State.LAYOUT_WORD,
            "Battle OPENING_WORD", CompanionBattlePanel.State.OPENING_WORD,
            "Battle MESSAGE_WORD", CompanionBattlePanel.State.MESSAGE_WORD,
            "Battle BACK_WORD", CompanionBattlePanel.State.BACK_WORD,
            "Battle ACTOR_WORD", CompanionBattlePanel.State.ACTOR_WORD,
            "Battle CURSOR_WORD", CompanionBattlePanel.State.CURSOR_WORD,
            "Battle AIMED_WORD", CompanionBattlePanel.State.AIMED_WORD,
            "Battle LIST_KIND_WORD", CompanionBattlePanel.State.LIST_KIND_WORD,
            "Battle STATE_WORDS", CompanionBattlePanel.State.STATE_WORDS,
            "Battle ENEMY_WORDS", CompanionBattlePanel.State.ENEMY_WORDS,
            "Battle HERO_WORDS", CompanionBattlePanel.State.HERO_WORDS,
            "Battle ROW_WORDS", CompanionBattlePanel.State.ROW_WORDS,
            "CHOOSE_SCREEN", CompanionActivity.CHOOSE_SCREEN, "MENU_SHOWING", CompanionActivity.MENU_SHOWING,
            "REQUEST_COMPANION", CompanionActivity.REQUEST_COMPANION,
            "Map LETTER_TAG", CompanionMapPanel.LETTER_TAG,
    };
    private static Boolean holds;

    static synchronized boolean holds() {
        if (holds != null) return holds;
        int[] theirs;
        try {
            theirs = values();
        } catch (UnsatisfiedLinkError e) {
            theirs = null;
        }
        int count = JAVA.length / 2;
        boolean same = theirs != null && theirs.length == count;
        if (!same) {
            Log.e(CompanionActivity.TAG, "Companion contract: native sends " + (theirs == null ? "none" : theirs.length)
                    + " values, Java has " + count);
        } else {
            for (int i = 0; i < count; i++) {
                int mine = (Integer) JAVA[2 * i + 1];
                if (theirs[i] == mine) continue;
                Log.e(CompanionActivity.TAG, "Companion contract: " + JAVA[2 * i] + " is " + mine + " in Java, "
                        + theirs[i] + " in native");
                same = false;
            }
        }
        holds = same;
        if (same) Log.i(CompanionActivity.TAG, "Companion contract holds: " + count + " values");
        else Log.e(CompanionActivity.TAG, "Companion refused: Java and native disagree");
        return same;
    }
}
