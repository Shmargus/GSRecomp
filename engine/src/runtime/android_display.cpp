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

#include <algorithm>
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

// Queued like the attachment, so a detach clears it before the next view's first tab; read at capture.
static std::atomic<int> showing{0}; // Town too as its turn goes out, before Java's echo
int android_companion_showing() { return showing.load(std::memory_order_relaxed); }
bool android_set_town_panel(const CompanionTownPanel& panel, bool open_town) {
    return companion_call("setTownPanel",
        "(IIILjava/lang/String;Ljava/lang/String;[I[I[I[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Z)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto title = env->NewStringUTF(panel.title.c_str());
            auto item = title ? env->NewStringUTF(panel.item.c_str()) : nullptr;
            auto header = item ? integers(env, panel.header) : nullptr;
            auto rows = header ? integers(env, panel.rows) : nullptr;
            auto cards = rows ? integers(env, panel.cards) : nullptr;
            auto type = cards ? env->FindClass("java/lang/String") : nullptr;
            auto labels = type ? strings(env, type, panel.labels) : nullptr;
            auto names = labels ? strings(env, type, panel.names) : nullptr;
            auto descriptions = names ? strings(env, type, panel.descriptions) : nullptr;
            if (descriptions) env->CallVoidMethod(activity, method, panel.snapshot, panel.page, panel.cursor, title, item,
                                                  header, rows, cards, labels, names, descriptions, jboolean(open_town));
            if (descriptions && open_town) showing.store(kCompanionShowsTown, std::memory_order_relaxed);
        });
}

bool android_set_journal(const CompanionJournal& journal, bool open_map) {
    return companion_call("setJournal",
        "(III[I[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;II"
        "Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[ILjava/lang/String;Z)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto djinn = type ? integers(env, journal.djinn) : nullptr;
            auto elements = djinn ? strings(env, type, journal.elements) : nullptr;
            auto names = elements ? strings(env, type, journal.names) : nullptr;
            auto labels = names ? strings(env, type, journal.labels) : nullptr;
            auto locations = labels ? strings(env, type, journal.locations) : nullptr;
            auto area = locations ? env->NewStringUTF(journal.area.c_str()) : nullptr;
            auto progress = area ? env->NewStringUTF(journal.progress.c_str()) : nullptr;
            auto rows = progress ? strings(env, type, journal.rows) : nullptr;
            auto keys = rows ? integers(env, journal.keys) : nullptr;
            auto chests_only = keys ? env->NewStringUTF(journal.chests_only.c_str()) : nullptr;
            if (chests_only) env->CallVoidMethod(activity, method, journal.snapshot, journal.flags, journal.per_element,
                                                 djinn, elements, names, labels, locations, journal.location, journal.selected,
                                                 area, progress, rows, keys, chests_only, jboolean(open_map));
        });
}

bool android_set_journal_art(const CompanionBattleArt& djinn) {
    return companion_call("setJournalArt", "([I[S)V", [&](JNIEnv* env, jobject activity, jmethodID method) {
        auto ids = integers(env, djinn.ids);
        auto pixels = ids ? colors(env, djinn.pixels.data(), djinn.pixels.size()) : nullptr;
        if (pixels) env->CallVoidMethod(activity, method, ids, pixels);
    });
}

bool android_set_party_panel(const CompanionPartyPanel& panel) {
    return companion_call("setPartyPanel",
        "(II[Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;[I[Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto type = env->FindClass("java/lang/String");
            auto names = type ? strings(env, type, panel.names) : nullptr;
            auto heroes = names ? integers(env, panel.heroes) : nullptr;
            auto labels = heroes ? strings(env, type, panel.labels) : nullptr;
            auto descriptions = labels ? strings(env, type, panel.descriptions) : nullptr;
            auto rows = descriptions ? integers(env, panel.rows) : nullptr;
            auto notes = rows ? strings(env, type, panel.notes) : nullptr;
            auto status = notes ? integers(env, panel.status) : nullptr;
            auto status_names = status ? strings(env, type, panel.status_names) : nullptr;
            auto shortcuts = status_names ? strings(env, type, panel.shortcuts) : nullptr;
            if (shortcuts) env->CallVoidMethod(activity, method, panel.snapshot, panel.field, names, heroes, labels,
                                               descriptions, rows, notes, status, status_names, shortcuts);
        });
}

void android_set_party_preview(int snapshot, int value, bool refused, const std::vector<std::string>& lines) {
    companion_call("setPartyPreview", "(IIZ[Ljava/lang/String;)V", [&](JNIEnv* env, jobject activity, jmethodID method) {
        auto type = env->FindClass("java/lang/String");
        auto rows = type ? strings(env, type, lines) : nullptr;
        if (rows) env->CallVoidMethod(activity, method, snapshot, value, jboolean(refused), rows);
    });
}

bool android_set_map_panel(const CompanionMapSnapshot& map, const std::uint16_t* pixels,
                           const std::vector<std::uint16_t>* pictures) {
    return companion_call("setMapPanel", "(Ljava/lang/String;IIIIIII[S[I[I[Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I[I[Ljava/lang/String;[Ljava/lang/String;[I[S[I)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto label = env->NewStringUTF(map.area.c_str());
            if (!label) return;
            auto art = pixels ? colors(env, pixels, map.width * map.height) : nullptr;
            if (env->ExceptionCheck()) return;
            auto pins = integers(env, map.markers);
            auto tags = pins ? integers(env, map.tags) : nullptr;
            auto type = tags ? env->FindClass("java/lang/String") : nullptr;
            auto labels = type ? strings(env, type, map.labels) : nullptr;
            auto caption = labels ? env->NewStringUTF(map.caption.c_str()) : nullptr;
            auto step = caption ? env->NewStringUTF(map.step.c_str()) : nullptr;
            auto keys = step ? integers(env, map.actions) : nullptr;
            auto choices = keys ? strings(env, type, map.action_labels) : nullptr;
            auto chambers = choices ? strings(env, type, map.chambers) : nullptr;
            auto chamber_pins = chambers ? integers(env, map.chamber_pins) : nullptr;
            auto tiles = chamber_pins && pictures ? colors(env, pictures->data(), pictures->size()) : nullptr;
            if (env->ExceptionCheck()) return;
            auto walk = chamber_pins ? integers(env, map.walk) : nullptr;
            if (walk) env->CallVoidMethod(activity, method, label, map.location, map.snapshot, map.x, map.y, map.facing,
                                              map.width, map.height, art, pins, tags, labels, caption, step, map.bearing, keys,
                                              choices, chambers, chamber_pins, tiles, walk);
        });
}

namespace {
// The skin's translation, set by the engine's copy of this file, which registers GameActivity.translate (Java
// would otherwise enter libmain's copy, which has no menu tables).
std::atomic<const char* (*)(const char*)> skin_text{nullptr};
jstring translate_label(JNIEnv* env, jclass, jstring english) {
    const char* key = english ? env->GetStringUTFChars(english, nullptr) : nullptr;
    if (!key) return english;
    const auto text = skin_text.load();
    const char* found = text ? text(key) : key;
    jstring out = found != key ? env->NewStringUTF(found) : english;
    env->ReleaseStringUTFChars(english, key);
    return out;
}
// GameActivity.screenLabel: the Settings panel's chooser row, in the skin's words.
jstring screen_label(JNIEnv* env, jclass, jint kind, jint number, jboolean away) {
    const auto text = skin_text.load();
    return env->NewStringUTF(CompanionScreens::compose(kind, number, away,
        text ? text : +[](const char* english) { return english; }).c_str());
}
}

bool android_set_companion_skin(const std::uint8_t* tiles, const std::uint8_t* widths,
                                const std::uint16_t* palette, const char* (*translate)(const char*)) {
    skin_text.store(translate);
    return companion_call("setCompanionSkin", "([B[B[S)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            static const JNINativeMethod natives[] = {
                {"translate", "(Ljava/lang/String;)Ljava/lang/String;", reinterpret_cast<void*>(translate_label)},
                {"screenLabel", "(IIZ)Ljava/lang/String;", reinterpret_cast<void*>(screen_label)}};
            if (env->RegisterNatives(env->GetObjectClass(activity), natives, 2) != 0) return;
            auto art = bytes(env, tiles, 256 * 32);
            auto advance = art ? bytes(env, widths, 224) : nullptr;
            auto pal = advance ? colors(env, palette, 16) : nullptr;
            if (pal) env->CallVoidMethod(activity, method, art, advance, pal);
        });
}

namespace {
// The launcher loads the game engine in the same process. Both use the
// same SDL queue, even though Java calls into libmain and the game pumps
// events in its own library. Other SDL_USEREVENT producers use code zero.
// The Settings panel's controls share SettingsRequest.
enum CompanionCommand { BattleRequest = 1, MapRequest, ViewChanged, PartyRequest, TownRequest, Showing, JournalRequest, SettingsRequest, ScreensChanged };

void push_command(int command, jint value = 0) {
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = command;
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(value));
    SDL_PushEvent(&event);
}
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_GameActivity_companionShowing(JNIEnv*, jclass, jint word) {
    push_command(Showing, word);
}

bool android_read_map_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != Showing) return false;
    showing.store(int(reinterpret_cast<std::intptr_t>(event.user.data1)), std::memory_order_relaxed);
    return true;
}

// Each surface's code on the SDL queue.
constexpr int request_codes[CompanionRequest::Surfaces] = {BattleRequest, MapRequest, PartyRequest, TownRequest,
                                                          JournalRequest, SettingsRequest};

// The values Java mirrors from android_display.h, in CompanionContract.NAMES order.
extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_shmargus_gsrecomp_CompanionContract_values(JNIEnv* env, jclass) {
    using R = CompanionRequest;
    using S = CompanionSetting;
    using B = CompanionBattleState;
    using P = CompanionPartyPanel;
    const std::vector<int> values = {
        R::Battle, R::Map, R::Party, R::Town, R::Journal, R::Settings,
        R::Aim, R::Accept, R::Tap, R::Back, R::Continue,
        int(S::Volume), int(S::Mute), int(S::Fps), int(S::Sharp), int(S::Vsync), int(S::Mode), int(S::Aspect),
        int(S::PuzzleHints), int(S::Menu),
        kTownHeader, kTownRow, kTownCard,
        kCompanionJournalShowAll, kCompanionJournalChestsOnly, kCompanionJournalWanted,
        P::HeroWords, P::RowWords, P::WholeParty, P::Field, P::ShortcutL, P::ShortcutR,
        P::ChoiceAim, P::TokenShift, P::Tokens, R::Accept, R::Tap, P::ItemWorn, P::ItemBroken, P::ItemNew,
        B::Layout, B::Opening, B::Message, B::Back, B::Actor, B::Cursor, B::Aimed, B::ListKind, B::Words,
        B::EnemyWords, B::HeroWords, B::RowWords,
        kChooseCompanionScreen, kCompanionMenuShowing, kRequestCompanion,
        CompanionMapSnapshot::LetterTag,
    };
    return integers(env, values);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionView_request(JNIEnv*, jclass, jint surface, jint opening, jint action, jint value) {
    if (surface < 0 || surface >= CompanionRequest::Surfaces) return;
    SDL_Event event{};
    event.type = SDL_USEREVENT;
    event.user.code = request_codes[surface];
    event.user.windowID = static_cast<Uint32>(opening);
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(action));
    event.user.data2 = reinterpret_cast<void*>(static_cast<std::intptr_t>(value));
    SDL_PushEvent(&event);
}

static CompanionRequest pending_requests[CompanionRequest::Surfaces];
static Uint32 request_timestamps[CompanionRequest::Surfaces];
static bool settings_dropped; // the Settings panel may show an unapplied value until sent the true ones
static int battle_back;
static Uint32 battle_back_since; // when the opening battle_back names became Back's
static bool battle_back_closed;  // the last opening Back could take has closed:
static Uint32 battle_back_from, battle_back_until; // it took Back between these times
bool android_read_request_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT) return false;
    const auto code = std::find(std::begin(request_codes), std::end(request_codes), event.user.code);
    if (code == std::end(request_codes)) return false;
    const auto surface = code - std::begin(request_codes);
    if (surface == CompanionRequest::Settings && pending_requests[surface].opening) settings_dropped = true;
    pending_requests[surface] = {static_cast<int>(event.user.windowID),
                                 static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1)),
                                 static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data2))};
    request_timestamps[surface] = event.user.timestamp;
    return true;
}

CompanionRequest android_peek_request(CompanionRequest::Surface surface) {
    auto& pending = pending_requests[surface];
    if (pending.opening && SDL_GetTicks() - request_timestamps[surface] >= 250) {
        if (surface == CompanionRequest::Settings) settings_dropped = true;
        pending = {};
    }
    return pending;
}

CompanionRequest android_take_request(CompanionRequest::Surface surface) {
    const auto request = android_peek_request(surface);
    pending_requests[surface] = {};
    return request;
}

void android_set_host_input(bool owned) {
    static int told = -1;
    if (told == int(owned)) return;
    if (owned) android_drop_companion_input();
    if (companion_call("setHostOwnsInput", "(Z)V", [&](JNIEnv* env, jobject activity, jmethodID method) {
            env->CallVoidMethod(activity, method, static_cast<jboolean>(owned));
        }))
        told = owned;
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

void android_drop_companion_input() {
    if (pending_requests[CompanionRequest::Settings].opening) settings_dropped = true;
    for (auto& pending : pending_requests) pending = {};
    held_battle_key = 0;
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

namespace {
CompanionScreens screens;
bool screens_stale = true;
Uint32 screens_drawn;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_shmargus_gsrecomp_CompanionActivity_notifyScreens(JNIEnv*, jclass, jint generation) {
    push_command(ScreensChanged, generation);
}

bool android_read_screens_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != ScreensChanged) return false;
    screens_stale = true;
    return true;
}

const CompanionScreens& android_companion_screens() {
    const Uint32 now = SDL_GetTicks();
    if (screens_stale || now - screens_drawn > 250) {
        CompanionScreens next;
        companion_call("getCompanionScreens", "()[I", [&](JNIEnv* env, jobject activity, jmethodID method) {
            auto packed = static_cast<jintArray>(env->CallObjectMethod(activity, method));
            if (!packed || env->ExceptionCheck()) return;
            std::vector<jint> v(static_cast<std::size_t>(env->GetArrayLength(packed)));
            env->GetIntArrayRegion(packed, 0, static_cast<jsize>(v.size()), v.data());
            if (v.size() < 3 || env->ExceptionCheck()) return;
            next.generation = v[0];
            next.offered = v[1] != 0;
            next.checked = v[2];
            for (std::size_t i = 3; i + 2 < v.size(); i += 3) next.rows.push_back({v[i], v[i + 1], v[i + 2] != 0});
        });
        screens = std::move(next);
        screens_stale = false;
    }
    screens_drawn = now;
    return screens;
}

std::string CompanionScreens::compose(int kind, int number, bool away, const char* (*text)(const char*)) {
    static const char* const kinds[] = {"Automatic", "Single screen", "Other screen", "External display"};
    std::string out = text(kinds[std::clamp(kind, 0, 3)]);
    if (number > 0) out += " " + std::to_string(number);
    if (away) out += std::string(" (") + text("not available") + ")";
    return out;
}

void android_choose_companion_screen(int row) {
    SDL_AndroidSendMessage(kChooseCompanionScreen, screens.generation << 8 | row);
}

bool android_read_view_event(const SDL_Event& event) {
    if (event.type != SDL_USEREVENT || event.user.code != ViewChanged) return false;
    static unsigned last = 1; // 1 is an attachment found by the first reader
    const bool attached = event.user.data1 != nullptr;
    auto& view = companion_view();
    if (attached && ++last == 0) last = 2;
    view.store(attached ? last : 0, std::memory_order_relaxed);
    if (!attached) {
        showing.store(0, std::memory_order_relaxed);
        // A tap must not outlive the controls it was made on.
        android_drop_companion_input();
        battle_back = 0;
    }
    return true;
}

bool android_take_menu_request() {
    const auto request = android_peek_request(CompanionRequest::Settings);
    if (!request.opening || request.action != static_cast<int>(CompanionSetting::Menu)) return false;
    pending_requests[CompanionRequest::Settings] = {};
    return true;
}

CompanionSetting android_take_settings(gbarecomp::ConfigUiState& st) {
    const auto request = android_take_request(CompanionRequest::Settings); // marks an expired one dropped
    const bool dropped = settings_dropped;
    settings_dropped = false;
    if (!request.opening) return dropped ? CompanionSetting::Dropped : CompanionSetting::None;
    const bool on = request.value != 0;
    const auto control = static_cast<CompanionSetting>(request.action);
    switch (control) {
        case CompanionSetting::Volume: st.volume = request.value; st.audio_changed = true; break;
        case CompanionSetting::Mute: st.mute = on; st.audio_changed = true; break;
        case CompanionSetting::Fps: st.show_fps = on; st.video_changed = true; break;
        case CompanionSetting::Sharp:
            if (st.sharp_pixels_locked()) break;
            st.integer_scale = on;
            st.video_changed = true;
            break;
        case CompanionSetting::Vsync: st.vsync = on; st.video_changed = true; break;
        case CompanionSetting::Mode: st.select_display_mode(request.value); break;
        case CompanionSetting::Aspect: st.select_display_aspect(request.value); break;
        case CompanionSetting::PuzzleHints: gbarecomp::game_option_set(gbarecomp::kOptionFieldPuzzleHints, on); break;
        case CompanionSetting::None:
        case CompanionSetting::Menu:
        case CompanionSetting::Dropped: break;
    }
    return control;
}

bool android_set_companion_audio(int volume, bool mute, int max_volume) {
    return companion_call("setCompanionAudio", "(IZI)V",
        [&](JNIEnv* env, jobject activity, jmethodID method) {
            env->CallVoidMethod(activity, method, volume, static_cast<jboolean>(mute), max_volume);
        });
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
        pending_requests[CompanionRequest::Battle] = {battle_back, CompanionRequest::Back, 0};
        request_timestamps[CompanionRequest::Battle] = timestamp;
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
