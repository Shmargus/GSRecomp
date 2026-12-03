#include "companion_bridge.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>

#include "game_options.h"
#include "savestate_slots.h"

#if defined(__ANDROID__)
#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>
#endif

namespace gbarecomp::companion {
namespace {

struct Picture {
    int width = 0, height = 0;
    std::vector<std::uint32_t> argb;
};

struct Shared {
    std::mutex lock;
    std::string game = "null";
    std::vector<GameAction> game_actions;
    std::map<std::string, Picture> pictures;
};
Shared& shared() { static Shared s; return s; }

std::atomic<unsigned> g_engine_actions{0};
std::atomic<bool> g_fast_forward{false};
std::atomic<bool> g_menu_open{false};
std::atomic<bool> g_display_present{false};

void append_escaped(std::string& out, const std::string& text) {
    out += '"';
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': break;
        case '\t': out += ' '; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) out += ' ';
            else out += c;
        }
    }
    out += '"';
}

}  // namespace

bool screen_enabled() { return game_option_get(kOptionScreen, 1) != 0; }
bool display_present() { return g_display_present.load(); }

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void publish_game(std::string json_object) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.game = json_object.empty() ? std::string("null") : std::move(json_object);
}

void publish_picture(const std::string& key, int width, int height,
                     std::vector<std::uint32_t> argb) {
    if (width <= 0 || height <= 0 || argb.size() != static_cast<std::size_t>(width) * height) return;
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.pictures[key] = Picture{width, height, std::move(argb)};
}

bool has_picture(const std::string& key) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    return s.pictures.count(key) != 0;
}

std::vector<std::uint8_t> picture_bytes(const std::string& key) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    const auto it = s.pictures.find(key);
    if (it == s.pictures.end()) return {};
    const Picture& p = it->second;
    std::vector<std::uint8_t> out;
    out.reserve(8u + p.argb.size() * 4u);
    out.insert(out.end(), {'G', 'S', 'R', 'P',
                           static_cast<std::uint8_t>(p.width & 0xFF), static_cast<std::uint8_t>(p.width >> 8),
                           static_cast<std::uint8_t>(p.height & 0xFF), static_cast<std::uint8_t>(p.height >> 8)});
    for (const std::uint32_t c : p.argb) {
        out.push_back(static_cast<std::uint8_t>(c));
        out.push_back(static_cast<std::uint8_t>(c >> 8));
        out.push_back(static_cast<std::uint8_t>(c >> 16));
        out.push_back(static_cast<std::uint8_t>(c >> 24));
    }
    return out;
}

std::vector<GameAction> take_game_actions() {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    std::vector<GameAction> out;
    out.swap(s.game_actions);
    return out;
}

unsigned take_engine_actions() { return g_engine_actions.exchange(0); }

void set_engine_state(bool fast_forward, bool menu_open) {
    g_fast_forward.store(fast_forward);
    g_menu_open.store(menu_open);
}

std::string snapshot_json() {
    std::string out = "{\"ff\":";
    out += g_fast_forward.load() ? "true" : "false";
    out += ",\"menu\":";
    out += g_menu_open.load() ? "true" : "false";
    out += ",\"slot\":" + std::to_string(savestates::hotkey_slot());
    out += ",\"gen\":" + std::to_string(savestates::generation().load());
    out += ",\"slots\":[";
    for (int slot = 1; slot <= savestates::kSlots; ++slot) {
        if (slot > 1) out += ',';
        out += std::to_string(savestates::slot_time(slot));
    }
    out += "],\"thumbs\":[";
    for (int slot = 1; slot <= savestates::kSlots; ++slot) {
        if (slot > 1) out += ',';
        append_escaped(out, savestates::thumb_path(slot));
    }
    out += "],\"game\":";
    {
        Shared& s = shared();
        std::lock_guard<std::mutex> hold(s.lock);
        out += s.game;
    }
    out += '}';
    return out;
}

void action(const std::string& kind, int arg) {
    if (kind == "cast" || kind == "heal" || kind == "use") {
        const int k = kind == "cast" ? kCast : kind == "heal" ? kHeal : kUseItem;
        Shared& s = shared();
        std::lock_guard<std::mutex> hold(s.lock);
        s.game_actions.push_back({k, arg, now_ms()});
    } else if (kind == "save") {
        savestates::request_save(arg > 0 ? arg : savestates::hotkey_slot());
    } else if (kind == "load") {
        savestates::request_load(arg > 0 ? arg : savestates::hotkey_slot());
    } else if (kind == "slot") {
        savestates::set_hotkey_slot(arg);
        savestates::generation().fetch_add(1);
    } else if (kind == "ff") {
        g_engine_actions.fetch_or(kToggleFastForward);
    } else if (kind == "menu") {
        g_engine_actions.fetch_or(kOpenMenu);
    } else if (kind == "states") {
        g_engine_actions.fetch_or(kOpenSaveStates);
    }
}

#if defined(__ANDROID__)
namespace {

jbyteArray JNICALL native_poll(JNIEnv* env, jclass) {
    const std::string json = snapshot_json();
    jbyteArray bytes = env->NewByteArray(static_cast<jsize>(json.size()));
    if (!bytes) return nullptr;
    env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(json.size()),
                            reinterpret_cast<const jbyte*>(json.data()));
    return bytes;
}

jbyteArray JNICALL native_picture(JNIEnv* env, jclass, jstring key) {
    if (!key) return nullptr;
    const char* text = env->GetStringUTFChars(key, nullptr);
    if (!text) return nullptr;
    const std::string k(text);
    env->ReleaseStringUTFChars(key, text);
    const std::vector<std::uint8_t> bytes = picture_bytes(k);
    if (bytes.empty()) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(bytes.size()));
    if (!out) return nullptr;
    env->SetByteArrayRegion(out, 0, static_cast<jsize>(bytes.size()),
                            reinterpret_cast<const jbyte*>(bytes.data()));
    return out;
}

void JNICALL native_action(JNIEnv* env, jclass, jstring kind, jint arg) {
    if (!kind) return;
    const char* text = env->GetStringUTFChars(kind, nullptr);
    if (!text) return;
    const std::string k(text);
    env->ReleaseStringUTFChars(kind, text);
    action(k, static_cast<int>(arg));
}

jboolean JNICALL native_wanted(JNIEnv*, jclass, jboolean display) {
    g_display_present.store(display != JNI_FALSE);
    return screen_enabled() ? JNI_TRUE : JNI_FALSE;
}

}  // namespace

void android_register() {
    static bool done = false;
    if (done) return;
    done = true;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    jclass type = env->GetObjectClass(activity);
    if (type) {
        const JNINativeMethod methods[] = {
            {const_cast<char*>("nativeCompanionPoll"), const_cast<char*>("()[B"),
             reinterpret_cast<void*>(native_poll)},
            {const_cast<char*>("nativeCompanionAction"), const_cast<char*>("(Ljava/lang/String;I)V"),
             reinterpret_cast<void*>(native_action)},
            {const_cast<char*>("nativeCompanionPicture"), const_cast<char*>("(Ljava/lang/String;)[B"),
             reinterpret_cast<void*>(native_picture)},
            {const_cast<char*>("nativeCompanionWanted"), const_cast<char*>("(Z)Z"),
             reinterpret_cast<void*>(native_wanted)},
        };
        // Only GameActivity declares them; an older Java layer simply has no
        // companion screen.
        if (env->RegisterNatives(type, methods, static_cast<jint>(std::size(methods))) == 0) {
            if (jmethodID ready = env->GetMethodID(type, "companionReady", "()V"))
                env->CallVoidMethod(activity, ready);
            std::fprintf(stderr, "[companion] natives registered\n");
        } else {
            std::fprintf(stderr, "[companion] no companion screen in this app\n");
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(type);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(activity);
}
#else
void android_register() {}
#endif

}  // namespace gbarecomp::companion
