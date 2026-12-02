// Android only: display calls shared by the games and the launcher.
//
// gsr_cached_display_dpi: Dear ImGui's SDL2 backend refreshes its monitor list every
// frame (ImGui_ImplSDL2_UpdateMonitors from ImGui_ImplSDL2_NewFrame), and on
// Android SDL_GetDisplayDPI is a Java call (SDLActivity.getDisplayDPI). A phone
// profile measured it at 1.1% of the game thread with no menu open.
// engine/CMakeLists.txt points that one backend file's SDL_GetDisplayDPI here.
// The answer is kept per display and asked again only when the display's
// bounds change (rotation, a folding phone), which SDL reads natively.
#include "android_display.h"
#include "android_menu.h"
#include "game_options.h"
#include "host_config_ui.h"

#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>

#include <atomic>
#include <cstdio>
#include <cstring>

extern "C" int gsr_cached_display_dpi(int display, float* ddpi, float* hdpi, float* vdpi) {
    struct Entry {
        SDL_Rect bounds;
        int result;
        float d, h, v;
        bool valid;
    };
    static Entry cache[8] = {};
    if (display < 0 || display >= int(sizeof(cache) / sizeof(cache[0])))
        return SDL_GetDisplayDPI(display, ddpi, hdpi, vdpi);
    SDL_Rect bounds{};
    SDL_GetDisplayBounds(display, &bounds);
    Entry& e = cache[display];
    if (!e.valid || std::memcmp(&bounds, &e.bounds, sizeof bounds) != 0) {
        e.d = e.h = e.v = 0.0f;
        e.result = SDL_GetDisplayDPI(display, &e.d, &e.h, &e.v);
        e.bounds = bounds;
        e.valid = true;
    }
    if (ddpi) *ddpi = e.d;
    if (hdpi) *hdpi = e.h;
    if (vdpi) *vdpi = e.v;
    return e.result;
}

// Tells Android the game's frame rate; otherwise the screen can run at 120 Hz
// under a 60 Hz game.
void android_set_frame_rate(double hz) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    jclass type = env->GetObjectClass(activity);
    jmethodID method = type ? env->GetMethodID(type, "setFrameRate", "(F)V") : nullptr;
    if (method) env->CallVoidMethod(activity, method, static_cast<jfloat>(hz));
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (type) env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
    std::fprintf(stderr, "[frame-rate] asked the system for %.3f Hz\n", hz);
}

namespace {
jobjectArray strings(JNIEnv* env, jclass string_type, const std::vector<std::string>& values) {
    auto array = env->NewObjectArray(static_cast<jsize>(values.size()), string_type, nullptr);
    if (!array) return nullptr;
    for (jsize i = 0; i < static_cast<jsize>(values.size()); ++i) {
        jstring value = env->NewStringUTF(values[i].c_str());
        if (!value) return nullptr;
        env->SetObjectArrayElement(array, i, value);
        env->DeleteLocalRef(value);
        if (env->ExceptionCheck()) return nullptr;
    }
    return array;
}
}

namespace {
// SDL returns a local activity reference. Release it and the arrays together
// after Java has taken ownership of a complete update.
template<class Send>
bool companion_call(const char* name, const char* signature, Send send) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env) return false;
    if (env->PushLocalFrame(12) < 0) {
        env->ExceptionClear();
        return false;
    }
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    jclass type = activity ? env->GetObjectClass(activity) : nullptr;
    jmethodID method = type ? env->GetMethodID(type, name, signature) : nullptr;
    if (method) send(env, activity, method);
    const bool delivered = method && !env->ExceptionCheck();
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    return delivered;
}

jbyteArray bytes(JNIEnv* env, const std::uint8_t* src, int size) {
    auto out = env->NewByteArray(size);
    if (out) env->SetByteArrayRegion(out, 0, size, reinterpret_cast<const jbyte*>(src));
    return out;
}
jshortArray colors(JNIEnv* env, const std::uint16_t* src, int count) {
    auto out = env->NewShortArray(count);
    if (out && count) env->SetShortArrayRegion(out, 0, count, reinterpret_cast<const jshort*>(src));
    return out;
}
jintArray integers(JNIEnv* env, const std::vector<int>& values) {
    const auto count = static_cast<jsize>(values.size());
    auto out = env->NewIntArray(count);
    if (out && count) env->SetIntArrayRegion(out, 0, count, values.data());
    return out;
}
}

bool android_set_djinn_tracker(const std::string& title, const std::vector<std::string>& elements,
                               const std::vector<std::string>& choices, const std::vector<std::string>& details,
                               const std::vector<std::string>& locations, bool show_all) {
    return companion_call("setDjinnTracker", "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Z)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto heading = type ? env->NewStringUTF(title.c_str()) : nullptr;
            auto buttons = heading ? strings(env, type, elements) : nullptr;
            auto entries = buttons ? strings(env, type, choices) : nullptr;
            auto captions = entries ? strings(env, type, details) : nullptr;
            auto routes = captions ? strings(env, type, locations) : nullptr;
            if (routes) env->CallVoidMethod(activity, method, heading, buttons, entries, captions, routes, show_all);
        });
}

bool android_set_treasure(int location, const std::string& area, const std::string& progress,
                          const std::vector<std::string>& rows, const std::vector<int>& keys, int selected, bool open_map) {
    return companion_call("setTreasure", "(ILjava/lang/String;Ljava/lang/String;[Ljava/lang/String;[IIZ)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto name = env->NewStringUTF(area.c_str());
            auto count = name ? env->NewStringUTF(progress.c_str()) : nullptr;
            auto type = count ? env->FindClass("java/lang/String") : nullptr;
            auto entries = type ? strings(env, type, rows) : nullptr;
            auto ids = entries ? integers(env, keys) : nullptr;
            if (ids) env->CallVoidMethod(activity, method, location, name, count, entries, ids, selected, jboolean(open_map));
        });
}

bool android_set_battle(bool active, int opening, int selected, int affected_rows, const std::vector<std::string>& names,
                        const std::vector<int>& targets, const std::vector<int>& hp,
                        int ally_cursor, int ally_targets, int heal_targets, int recovery) {
    return companion_call("setBattle", "(ZIII[Ljava/lang/String;[I[IIIII)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto rows = type ? strings(env, type, names) : nullptr;
            auto units = rows ? integers(env, targets) : nullptr;
            auto values = units ? integers(env, hp) : nullptr;
            if (values) env->CallVoidMethod(activity, method, active, opening, selected, affected_rows, rows, units, values,
                                            ally_cursor, ally_targets, heal_targets, recovery);
        });
}

bool android_set_battle_list(int kind, int actor, int cursor, int opening, const std::vector<std::string>& names,
                             const std::vector<int>& list_members) {
    return companion_call("setBattleList", "(IIII[Ljava/lang/String;[I)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto rows = type ? strings(env, type, names) : nullptr;
            auto members = rows ? integers(env, list_members) : nullptr;
            if (members) env->CallVoidMethod(activity, method, kind, actor, cursor, opening, rows, members);
        });
}

bool android_set_battle_panel(const std::vector<int>& state, const std::string& action, const CompanionBattleRows& commands,
                              const CompanionBattleRows& enemies, const CompanionBattleRows& heroes,
                              const CompanionBattleRows& rows, const std::vector<std::string>& texts,
                              const CompanionBattleRows& detail) {
    return companion_call("setBattlePanel",
        "([ILjava/lang/String;[Ljava/lang/String;[I[Ljava/lang/String;[I[Ljava/lang/String;[I"
        "[Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;[I)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto picker = type ? integers(env, state) : nullptr;
            auto chosen = picker ? env->NewStringUTF(action.c_str()) : nullptr;
            auto captions = chosen ? strings(env, type, commands.names) : nullptr;
            auto icons = captions ? integers(env, commands.values) : nullptr;
            auto foes = icons ? strings(env, type, enemies.names) : nullptr;
            auto marks = foes ? integers(env, enemies.values) : nullptr;
            auto party = marks ? strings(env, type, heroes.names) : nullptr;
            auto stats = party ? integers(env, heroes.values) : nullptr;
            auto labels = stats ? strings(env, type, rows.names) : nullptr;
            auto words = labels ? integers(env, rows.values) : nullptr;
            auto lines = words ? strings(env, type, texts) : nullptr;
            auto extra = lines ? strings(env, type, detail.names) : nullptr;
            auto numbers = extra ? integers(env, detail.values) : nullptr;
            if (numbers) env->CallVoidMethod(activity, method, picker, chosen, captions, icons, foes, marks, party, stats,
                                             labels, words, lines, extra, numbers);
        });
}

bool android_set_battle_art(const CompanionBattleArt& portraits, const CompanionBattleArt& icons,
                            const CompanionBattleArt& items, const CompanionBattleArt& psynergy,
                            const CompanionBattleArt& conditions, const std::vector<std::uint16_t>& orb_colours) {
    return companion_call("setBattleArt", "([I[S[I[S[I[S[I[S[I[S[S)V", [&](JNIEnv* env, jobject activity, jmethodID method) {
        auto heroes = integers(env, portraits.ids);
        auto faces = heroes ? colors(env, portraits.pixels.data(), portraits.pixels.size()) : nullptr;
        auto commands = faces ? integers(env, icons.ids) : nullptr;
        auto pictures = commands ? colors(env, icons.pixels.data(), icons.pixels.size()) : nullptr;
        auto bag = pictures ? integers(env, items.ids) : nullptr;
        auto bag_pictures = bag ? colors(env, items.pixels.data(), items.pixels.size()) : nullptr;
        auto spells = bag_pictures ? integers(env, psynergy.ids) : nullptr;
        auto spell_pictures = spells ? colors(env, psynergy.pixels.data(), psynergy.pixels.size()) : nullptr;
        auto states = spell_pictures ? integers(env, conditions.ids) : nullptr;
        auto state_pictures = states ? colors(env, conditions.pixels.data(), conditions.pixels.size()) : nullptr;
        auto orbs = state_pictures ? colors(env, orb_colours.data(), orb_colours.size()) : nullptr;
        if (orbs) env->CallVoidMethod(activity, method, heroes, faces, commands, pictures, bag, bag_pictures,
                                      spells, spell_pictures, states, state_pictures, orbs);
    });
}

bool android_set_party(int field, const CompanionShopInventory& inventory, const std::vector<std::string>& names, const std::vector<int>& records,
                       const std::vector<std::string>& bags, const std::vector<std::string>& psynergy,
                       const std::vector<std::string>& status, const std::vector<std::string>& djinn_names,
                       const std::vector<int>& shortcut_words, const std::vector<std::string>& shortcut_names,
                       const std::vector<std::string>& recovery_text, const CompanionShopOffer& offer) {
    return companion_call("setParty", "(IIIII[Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;II[Ljava/lang/String;I[I[I)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto members = type ? strings(env, type, names) : nullptr;
            auto items = members ? strings(env, type, bags) : nullptr;
            auto spells = items ? strings(env, type, psynergy) : nullptr;
            auto summaries = spells ? strings(env, type, status) : nullptr;
            auto djinn = summaries ? strings(env, type, djinn_names) : nullptr;
            auto values = djinn ? integers(env, records) : nullptr;
            auto words = values ? integers(env, shortcut_words) : nullptr;
            auto labels = words ? strings(env, type, shortcut_names) : nullptr;
            auto effects = labels ? strings(env, type, recovery_text) : nullptr;
            auto comparisons = effects ? strings(env, type, offer.rows) : nullptr;
            auto artifacts = comparisons ? integers(env, offer.artifact_ids) : nullptr;
            auto town = artifacts ? integers(env, offer.town_choices) : nullptr;
            if (town) env->CallVoidMethod(activity, method, field, inventory.session, inventory.owner, inventory.sale_hero, inventory.slot, members, values, items,
                spells, summaries, djinn, words, labels, effects, offer.session, offer.recipient, comparisons, offer.artifact, artifacts, town);
        });
}

void android_set_djinn_preview(int field, int ticket, const std::vector<std::string>& changes) {
    companion_call("setDjinnPreview", "(II[Ljava/lang/String;)V", [&](JNIEnv* env, jobject activity, jmethodID method) {
        auto type = env->FindClass("java/lang/String");
        auto rows = type ? strings(env, type, changes) : nullptr;
        if (rows) env->CallVoidMethod(activity, method, field, ticket, rows);
    });
}

bool android_set_map(const char* area, int location, int x, int y, int facing, int width, int height,
                     const std::uint16_t* pixels, const std::vector<int>& markers,
                     const std::vector<std::string>& marker_labels, const CompanionMapMenu& menu,
                     const std::vector<std::uint16_t>* junction_pictures) {
    return companion_call("setExplorationMap", "(Ljava/lang/String;IIIIII[S[I[Ljava/lang/String;Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;[I[S[I)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto label = env->NewStringUTF(area);
            if (!label) return;
            auto art = pixels ? colors(env, pixels, width * height) : nullptr;
            if (env->ExceptionCheck()) return;
            auto pins = integers(env, markers);
            auto type = pins ? env->FindClass("java/lang/String") : nullptr;
            auto labels = type ? strings(env, type, marker_labels) : nullptr;
            auto caption = labels ? env->NewStringUTF(menu.caption.c_str()) : nullptr;
            auto keys = caption ? integers(env, menu.actions) : nullptr;
            auto choices = keys ? strings(env, type, menu.labels) : nullptr;
            auto chambers = choices ? strings(env, type, menu.chambers) : nullptr;
            auto chamber_pins = chambers ? integers(env, menu.chamber_pins) : nullptr;
            auto pictures = chamber_pins && junction_pictures ? colors(env, junction_pictures->data(), junction_pictures->size()) : nullptr;
            if (env->ExceptionCheck()) return;
            auto walk = chamber_pins ? integers(env, menu.walk) : nullptr;
            if (walk) env->CallVoidMethod(activity, method, label, location, x, y, facing, width, height,
                                              art, pins, labels, caption, keys, choices, chambers, chamber_pins, pictures, walk);
        });
}

bool android_set_companion_skin(const std::uint8_t* tiles, const std::uint8_t* widths,
                                const std::uint16_t* palette, const std::vector<std::string>& labels) {
    return companion_call("setCompanionSkin", "([B[B[S[Ljava/lang/String;)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto art = bytes(env, tiles, 256 * 32);
            auto advance = art ? bytes(env, widths, 224) : nullptr;
            auto pal = advance ? colors(env, palette, 16) : nullptr;
            auto string_type = pal ? env->FindClass("java/lang/String") : nullptr;
            auto text = string_type ? strings(env, string_type, labels) : nullptr;
            if (text) env->CallVoidMethod(activity, method, art, advance, pal, text);
        });
}

namespace {
// The launcher loads the game engine in the same process. Both use the
// same SDL queue, even though Java calls into libmain and the game pumps
// events in its own library. Other SDL_USEREVENT producers use code zero.
enum CompanionCommand { SetVolume = 1, ToggleMute, ToggleFps, ToggleSharp, ToggleVsync, SetMode, SetAspect, PartyAction, PartySpell, BattleRequest, PartyGive, PartyDjinni, PartyTransfer, PartyReorder, BrowseMap, SetDjinnShowAll, BrowseTreasure, TownChoice, SetPuzzleHints, ViewChanged };

void push_command(int command, jint value = 0) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = command;
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(value));
    SDL_PushEvent(&event);
}

void push_party_data(CompanionCommand command, jint field, std::uint32_t heroes, std::uint32_t action_data) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = command;
    event.user.windowID = field;
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(heroes));
    event.user.data2 = reinterpret_cast<void*>(static_cast<std::intptr_t>(action_data));
    SDL_PushEvent(&event);
}

void push_party_command(CompanionCommand command, jint field, jint member, jint target, std::uint32_t action_data,
                       std::uint32_t exchange = 0) {
    push_party_data(command, field, member | ((target + 1) << 8) | (exchange << 12), action_data);
}
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestFieldItem(
        JNIEnv*, jclass, jint field, jint member, jint target, jint item_slot, jint item_word) {
    // Copy both hero IDs and the selected stack into the event. No cross-thread pointers.
    if (field <= 0 || member < 0 || member > 7 || target < 0 || target > CompanionPartyRequest::Field ||
        item_slot < 0 || item_slot >= 15 || item_word <= 0 || item_word > 0xFFFF) return;
    push_party_command(PartyAction, field, member, target, item_slot | (item_word << 8));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestSwapPositions(
        JNIEnv*, jclass, jint field, jint member, jint target, jint slot, jint target_slot) {
    if (field <= 0 || member < 0 || member > 7 || target < 0 || target > 7 || member == target ||
        slot < 0 || slot > 7 || target_slot < 0 || target_slot > 7 || slot == target_slot) return;
    push_party_command(PartyReorder, field, member, target, slot | (target_slot << 3));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestDjinni(
        JNIEnv*, jclass, jint field, jint member, jint djinni, jboolean set) {
    if (field <= 0 || member < 0 || member > 7 || djinni < 0 || djinni >= 80) return;
    push_party_command(PartyDjinni, field, member, member, (djinni << 1) | (set ? 1 : 0));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestDjinnTransfer(
        JNIEnv*, jclass, jint field, jint member, jint target, jint offered, jint returned, jint ticket, jboolean confirm) {
    if (field <= 0 || member < 0 || member >= 8 || target < 0 || target >= 8 || member == target ||
        offered < 0 || offered >= 320 || returned < -1 || returned >= 320 || ticket <= 0 || ticket > 0xfffff) return;
    push_party_command(PartyTransfer, field, member, target,
                       offered | ((returned + 1) << 9) | (unsigned(confirm) << 18), ticket);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestShopItem(
        JNIEnv*, jclass, jint session, jint member, jint slot, jint word) {
    if (session <= 0 || unsigned(member) >= 8 || unsigned(slot) >= 15 || unsigned(word) > 0xffff) return;
    push_party_command(PartyAction, -session, member, CompanionPartyRequest::ShopItem, slot | (word << 8));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestArtifact(JNIEnv*, jclass, jint session, jint item) {
    if (session > 0 && item > 0 && item <= 0x1ff)
        push_party_command(PartyAction, -session, 0, CompanionPartyRequest::BuyItem, item << 8);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestTownChoice(JNIEnv*, jclass, jint session, jint choice) {
    if (session > 0 && unsigned(choice) < 8)
        push_party_data(TownChoice, -session, choice, 0);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestBuyer(JNIEnv*, jclass, jint session, jint member) {
    if (session > 0 && unsigned(member) < 8)
        push_party_command(PartyAction, -session, member, CompanionPartyRequest::BuyItem, 0);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestGear(
        JNIEnv*, jclass, jint field, jint member, jint slot, jint word, jint old_slot, jint old_word) {
    if (field <= 0 || member < 0 || member > 7 || slot < 0 || slot >= 15 || word <= 0 || word > 0xFFFF ||
        old_slot < -1 || old_slot >= 15 || old_word < 0 || old_word > 0xFFFF) return;
    push_party_command(PartyAction, field, member, CompanionPartyRequest::OwnGear,
                       slot | (word << 8), (old_slot + 1) | (old_word << 4));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestGive(
        JNIEnv*, jclass, jint field, jint member, jint target, jint slot, jint word,
        jint quantity, jint swap_slot, jint swap_word, jboolean equip, jint worn_word) {
    if (field <= 0 || member < 0 || member > 7 || target < 0 || target > 7 || member == target ||
        slot < 0 || slot >= 15 || word <= 0 || word > 0xFFFF || quantity < 1 || quantity > 30 ||
        swap_slot < -1 || swap_slot >= 15 || swap_word < 0 || swap_word > 0xFFFF) return;
    // Two 32-bit payloads keep the offered, exchanged and displaced items bound to the tap.
    const unsigned bags = member | (target << 3) | (slot << 6) | ((swap_slot + 1) << 10) |
                          (unsigned(equip) << 14) | (unsigned(swap_word) << 16);
    const unsigned items = quantity | ((worn_word & 0x5FF) << 5) | (unsigned(word) << 16);
    push_party_data(PartyGive, field, bags, items);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionPartyView_requestFieldSpell(
        JNIEnv*, jclass, jint field, jint member, jint spell, jint target) {
    if (field <= 0 || member < 0 || member > 7 || spell <= 0 || spell > 0x3ff ||
        target < -1 || (target > CompanionPartyRequest::WholeParty && !CompanionPartyRequest::shortcut_target(target))) return;
    push_party_command(PartySpell, field, member, target, spell);
}

// The SDL pump and the guest field poll both run on the game thread. A field
// update can span several pumps, so keep a tap until the poll checks it once.
static CompanionPartyRequest pending_party;
static Uint32 party_timestamp;
bool android_read_party_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT) return false;
    if (event.user.code != PartyAction && event.user.code != PartySpell && event.user.code != PartyGive &&
        event.user.code != PartyDjinni && event.user.code != PartyTransfer && event.user.code != PartyReorder &&
        event.user.code != TownChoice) return false;
    const int field = static_cast<int>(event.user.windowID);
    const auto heroes = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(event.user.data1));
    const int action = static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data2));
    pending_party = {.field = field, .member = int(heroes & 255), .target = int((heroes >> 8) & 15) - 1};
    if (event.user.code == TownChoice) pending_party.target = CompanionPartyRequest::Town;
    else if (event.user.code == PartySpell) pending_party.spell = action;
    else if (event.user.code == PartyReorder) {
        pending_party.order_slot = action & 7;
        pending_party.target_order_slot = (action >> 3) & 7;
    } else if (event.user.code == PartyTransfer) {
        pending_party.offered = action & 511;
        pending_party.returned = ((action >> 9) & 511) - 1;
        pending_party.confirm = (action >> 18) & 1;
        pending_party.ticket = heroes >> 12;
    } else if (event.user.code == PartyGive) {
        pending_party.member = heroes & 7;
        pending_party.target = (heroes >> 3) & 7;
        pending_party.item_slot = (heroes >> 6) & 15;
        pending_party.swap_slot = int((heroes >> 10) & 15) - 1;
        pending_party.equip = (heroes >> 14) & 1;
        pending_party.swap_word = heroes >> 16;
        pending_party.quantity = action & 31;
        pending_party.worn_item = (action >> 5) & 0x5FF;
        pending_party.item_word = static_cast<unsigned>(action) >> 16;
    } else if (event.user.code == PartyDjinni) {
        pending_party.djinni = action >> 1;
        pending_party.set_djinni = action & 1;
    } else {
        pending_party.item_slot = action & 255;
        pending_party.item_word = (action >> 8) & 0xFFFF;
        if (pending_party.target == CompanionPartyRequest::OwnGear) {
            pending_party.swap_slot = int((heroes >> 12) & 15) - 1;
            pending_party.swap_word = heroes >> 16;
        }
    }
    party_timestamp = event.user.timestamp;
    return true;
}

CompanionPartyRequest android_take_party_request() {
    const auto request = pending_party;
    pending_party = {};
    return request.field && SDL_GetTicks() - party_timestamp < 250 ? request : CompanionPartyRequest{};
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_DjinnTrackerView_requestShowAll(JNIEnv*, jclass, jboolean enabled) {
    push_command(SetDjinnShowAll, enabled ? 1 : 0);
}

// JNI and the running title can be in different libraries. Use their shared
// SDL queue, then apply the last requested value in the title's tracker poll.
static int pending_djinn_show_all = -1;
bool android_read_djinn_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != SetDjinnShowAll) return false;
    pending_djinn_show_all = event.user.data1 ? 1 : 0;
    return true;
}

int android_take_djinn_show_all() {
    return std::exchange(pending_djinn_show_all, -1);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionMapView_requestDoorway(JNIEnv*, jclass, jint location, jint route) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = BrowseMap;
    event.user.windowID = location;
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(route));
    SDL_PushEvent(&event);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionJournalView_browseTreasure(JNIEnv*, jclass, jboolean visible) {
    push_command(BrowseTreasure, visible ? 1 : 0);
}

static bool browsing_treasure = false;
bool android_browsing_treasure() { return browsing_treasure; }

static CompanionMapRequest pending_map;
bool android_read_map_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT) return false;
    if (event.user.code == BrowseTreasure) {
        browsing_treasure = event.user.data1 != nullptr;
        return true;
    }
    if (event.user.code != BrowseMap) return false;
    pending_map = {static_cast<int>(event.user.windowID), static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1))};
    return true;
}

CompanionMapRequest android_take_map_request() {
    auto request = pending_map;
    pending_map = {};
    return request;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionView_requestBattle(JNIEnv*, jclass, jint opening, jint action, jint value) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = BattleRequest;
    event.user.windowID = static_cast<Uint32>(opening);
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(action));
    event.user.data2 = reinterpret_cast<void*>(static_cast<std::intptr_t>(value));
    SDL_PushEvent(&event);
}

static CompanionBattleRequest pending_battle;
static Uint32 battle_timestamp;
static int battle_back;
static Uint32 battle_back_since; // when the opening battle_back names became Back's
static bool battle_back_closed;  // the last opening Back could take has closed:
static Uint32 battle_back_from, battle_back_until; // it took Back between these times
bool android_read_battle_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != BattleRequest) return false;
    pending_battle = {static_cast<int>(event.user.windowID),
                      static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1)),
                      static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data2))};
    battle_timestamp = event.user.timestamp;
    return true;
}

CompanionBattleRequest android_peek_battle_request() {
    if (pending_battle.opening && SDL_GetTicks() - battle_timestamp >= 250) pending_battle = {};
    return pending_battle;
}

CompanionBattleRequest android_take_battle_request() {
    const auto request = android_peek_battle_request();
    pending_battle = {};
    return request;
}

void android_set_battle_back(int opening) {
    if (opening == battle_back) return;
    const auto now = SDL_GetTicks();
    if (battle_back) { // closed, or replaced by the next opening
        battle_back_closed = true;
        battle_back_from = battle_back_since;
        battle_back_until = now;
    }
    if (opening) battle_back_since = now;
    battle_back = opening;
}

static std::uint16_t held_battle_key, player_keys = 0x3ff;
static Uint32 held_timestamp;
std::uint16_t android_hold_battle_key(std::uint16_t key) {
    held_timestamp = SDL_GetTicks();
    return std::exchange(held_battle_key, key);
}

std::uint16_t android_held_battle_key() { return held_battle_key; }

// The key stays held until the frame hook or the key build puts the player's state back in KEYINPUT.
bool android_battle_key_expired() {
    return held_battle_key && SDL_GetTicks() - held_timestamp >= 250;
}

std::uint16_t android_battle_keys(std::uint16_t keys) {
    player_keys = keys;
    if (android_battle_key_expired()) held_battle_key = 0;
    return keys & ~held_battle_key;
}

std::uint16_t android_player_keys() { return player_keys; }

void android_drop_battle_input() {
    pending_battle = {};
    held_battle_key = 0;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionSettingsView_setFieldPuzzleHints(JNIEnv*, jclass, jboolean enabled) {
    push_command(SetPuzzleHints, enabled ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionSettingsView_openSettingsMenu(JNIEnv*, jclass) {
    push_command(android_menu::kOpenSettingsEvent);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionSettingsView_requestVolume(JNIEnv*, jclass, jint volume) {
    push_command(SetVolume, volume);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionSettingsView_toggleMute(JNIEnv*, jclass) {
    push_command(ToggleMute);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_GameActivity_notifyCompanion(JNIEnv*, jclass, jboolean attached) {
    push_command(ViewChanged, attached ? 1 : 0);
}

// Events pushed before SDL starts are dropped, so the first reader asks Java.
static std::atomic<unsigned>& companion_view() {
    static std::atomic<unsigned> view = [] {
        bool attached = false;
        companion_call("isCompanionAttached", "()Z", [&](JNIEnv* env, jobject activity, jmethodID method) {
            attached = env->CallBooleanMethod(activity, method);
        });
        return attached ? 1u : 0u;
    }();
    return view;
}
unsigned android_companion_view() { return companion_view().load(std::memory_order_relaxed); }

bool android_read_view_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != ViewChanged) return false;
    static unsigned last = 1; // 1 is an attachment found by the first reader
    const bool attached = event.user.data1 != nullptr;
    auto& view = companion_view();
    if (attached && ++last == 0) last = 2;
    view.store(attached ? last : 0, std::memory_order_relaxed);
    if (!attached) {
        // A tap must not outlive the controls it was made on.
        pending_party = {};
        pending_map = {};
        android_drop_battle_input();
        battle_back = 0;
    }
    return true;
}

bool android_take_audio_event(const SDL_Event& event, int& volume, bool& mute) {
    if (event.type != SDL_USEREVENT) return false;
    switch (event.user.code) {
        case SetVolume:
            volume = static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1));
            return true;
        case ToggleMute:
            mute = !mute;
            return true;
        default: return false;
    }
}

bool android_set_companion_audio(int volume, bool mute, int max_volume) {
    return companion_call("setCompanionAudio", "(IZI)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            env->CallVoidMethod(activity, method, volume, static_cast<jboolean>(mute), max_volume);
        });
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionSettingsView_requestDisplay(JNIEnv*, jclass, jint control, jint value) {
    // Same order as CompanionSettingsView.Control.
    constexpr CompanionCommand controls[] = {ToggleFps, ToggleSharp, ToggleVsync, SetMode, SetAspect};
    if (control >= 0 && control < static_cast<int>(std::size(controls)))
        push_command(controls[control], value);
}

bool android_take_display_event(const SDL_Event& event, gbarecomp::ConfigUiState& st) {
    if (event.type != SDL_USEREVENT) return false;
    const int value = static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1));
    switch (event.user.code) {
        case SetPuzzleHints:
            gbarecomp::game_option_set(gbarecomp::kOptionFieldPuzzleHints, value != 0);
            return true;
        case ToggleFps: st.show_fps = !st.show_fps; break;
        case ToggleSharp:
            if (st.sharp_pixels_locked()) return true;
            st.integer_scale = !st.integer_scale;
            break;
        case ToggleVsync: st.vsync = !st.vsync; break;
        case SetMode: st.select_display_mode(value); return true;
        case SetAspect: st.select_display_aspect(value); return true;
        default: return false;
    }
    st.video_changed = true;
    return true;
}

bool android_set_companion_display(const CompanionDisplayState& st,
                                   const std::vector<std::string>& modes,
                                   const std::vector<std::string>& aspects) {
    return companion_call("setCompanionDisplay", "(ZZZZIIZZ[Ljava/lang/String;[Ljava/lang/String;)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto sizes = type ? strings(env, type, modes) : nullptr;
            auto ratios = sizes ? strings(env, type, aspects) : nullptr;
            if (ratios) env->CallVoidMethod(activity, method, st.show_fps, st.sharp_pixels,
                st.sharp_locked, st.vsync, st.mode, st.aspect, st.aspect_enabled, st.puzzle_hints, sizes, ratios);
        });
}

bool android_companion_back(std::uint32_t timestamp) {
    bool handled = false;
    companion_call("backFromCompanionSettings", "()Z",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            handled = env->CallBooleanMethod(activity, method);
        });
    if (!handled && battle_back && static_cast<Sint32>(timestamp - battle_back_since) >= 0) {
        pending_battle = {battle_back, CompanionBattleRequest::Back, 0};
        battle_timestamp = timestamp;
        handled = true;
    } else if (!handled && battle_back_closed && static_cast<Sint32>(timestamp - battle_back_from) >= 0 &&
               static_cast<Sint32>(timestamp - battle_back_until) <= 0) {
        handled = true; // pressed for an opening that has closed since (same millisecond included)
    }
    // A Back pressed before any opening could take it, or between two, takes the stock route.
    return handled;
}

// Java enters through libmain. SDL's event queue is shared with the running
// title's engine library, which owns ImGui and the rendering context.
extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionMenu_notifyMenuEvent(JNIEnv*, jclass, jint action,
        jint generation, jint x, jint y) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = android_menu::kSurfaceEvent + 1 + action;
    event.user.windowID = static_cast<Uint32>(generation);
    event.user.data1 = reinterpret_cast<void*>(static_cast<intptr_t>(x));
    event.user.data2 = reinterpret_cast<void*>(static_cast<intptr_t>(y));
    SDL_PushEvent(&event);
}
