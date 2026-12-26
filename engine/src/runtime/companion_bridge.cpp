#include "companion_bridge.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>

#include "game_options.h"

#if defined(__ANDROID__)
#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>
#endif

namespace gbarecomp::companion {
namespace {

struct Shared {
    std::mutex lock;
    std::string game = "null";
    std::vector<GameAction> game_actions;
    std::map<std::string, std::vector<std::uint8_t>> pictures;  // as picture_bytes
    Requests requests;
    SavestateTimes slots{};
    bool fast_forward = false, menu_open = false;
    unsigned report_number = 0;
    bool report_ok = false;
    std::string report_text;
};
Shared& shared() { static Shared s; return s; }

std::atomic<bool> g_display{false}, g_touch{false};

// The slot the quick Save and Load buttons use.
constexpr const char* kOptionSlot = "SecondScreenSlot";
bool is_slot(int slot) { return slot >= 1 && slot <= kSavestateSlots; }
int quick_slot() {
    const int slot = game_option_get(kOptionSlot, 1);
    return is_slot(slot) ? slot : 1;
}

std::vector<std::uint8_t> packed(int width, int height, const std::vector<std::uint32_t>& argb) {
    std::vector<std::uint8_t> out{'G', 'S', 'R', 'P'};
    out.reserve(8u + argb.size() * 4u);
    for (const int size : {width, height}) {
        out.push_back(static_cast<std::uint8_t>(size));
        out.push_back(static_cast<std::uint8_t>(size >> 8));
    }
    for (const std::uint32_t c : argb)
        for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(c >> shift));
    return out;
}

const char* json_bool(bool on) { return on ? "true" : "false"; }

// Calls a no-argument method of the activity, when it has it.
void call_activity([[maybe_unused]] const char* method) {
#if defined(__ANDROID__)
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    jclass type = env->GetObjectClass(activity);
    if (const jmethodID id = type ? env->GetMethodID(type, method, "()V") : nullptr)
        env->CallVoidMethod(activity, id);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (type) env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
#endif
}

}  // namespace

bool display_present() { return g_display.load(); }
bool screen_enabled() { return game_option_get(kOptionScreen, g_touch.load() ? 1 : 0) != 0; }
void set_screen_enabled(bool on) {
    game_option_set(kOptionScreen, on ? 1 : 0);
    call_activity("companionChanged");
}

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void publish_game(std::string json_object) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.game = std::move(json_object);
}

void append_string(std::string& json, const std::string& text) {
    json += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') json += '\\';
        json += static_cast<unsigned char>(c) < 0x20u ? ' ' : c;
    }
    json += '"';
}

void publish_picture(const std::string& key, int width, int height,
                     const std::vector<std::uint32_t>& argb) {
    if (width <= 0 || height <= 0 || argb.size() != static_cast<std::size_t>(width) * height) return;
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.pictures[key] = packed(width, height, argb);
}

bool has_picture(const std::string& key) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    return s.pictures.count(key) != 0;
}

void report(bool ok, std::string text) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.report_ok = ok;
    s.report_text = std::move(text);
    ++s.report_number;
}

std::vector<GameAction> take_game_actions() {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    return std::exchange(s.game_actions, {});
}

Requests take_requests() {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    return std::exchange(s.requests, {});
}

void set_engine_state(bool fast_forward, bool menu_open) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.fast_forward = fast_forward;
    s.menu_open = menu_open;
}

void set_savestate_times(const SavestateTimes& times) {
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    s.slots = times;
}

std::string snapshot_json() {
    const int slot = quick_slot();
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    std::string out = std::string("{\"ff\":") + json_bool(s.fast_forward) +
                      ",\"menu\":" + json_bool(s.menu_open) +
                      ",\"slot\":" + std::to_string(slot) + ",\"slots\":[";
    for (std::size_t i = 0; i < s.slots.size(); ++i) {
        if (i) out += ',';
        out += std::to_string(s.slots[i]);
    }
    out += "],\"report\":{\"n\":" + std::to_string(s.report_number) +
           ",\"ok\":" + json_bool(s.report_ok) + ",\"t\":";
    append_string(out, s.report_text);
    out += "},\"game\":" + s.game + '}';
    return out;
}

std::vector<std::uint8_t> picture_bytes(const std::string& key) {
    constexpr const char kLetter[] = "letter:";
    if (key.rfind(kLetter, 0) == 0) {
        std::uint8_t rows[24];
        const long code = std::strtol(key.c_str() + sizeof kLetter - 1, nullptr, 10);
        if (code <= 0 || !config_ui_private_letter(static_cast<unsigned>(code), rows)) return {};
        std::vector<std::uint32_t> argb(12u * 12u);
        for (unsigned y = 0; y < 12u; ++y)
            for (unsigned x = 0; x < 12u; ++x)
                if (rows[y * 2u + x / 8u] >> (7u - x % 8u) & 1u) argb[y * 12u + x] = 0xFFFFFFFFu;
        return packed(12, 12, argb);
    }
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    const auto it = s.pictures.find(key);
    return it == s.pictures.end() ? std::vector<std::uint8_t>{} : it->second;
}

void action(const std::string& kind, int arg) {
    if (kind == "slot") {
        if (is_slot(arg)) game_option_set(kOptionSlot, arg);
        return;
    }
    Shared& s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    if (kind == "cast") s.game_actions.push_back({kCast, arg, now_ms()});
    else if (kind == "heal") s.game_actions.push_back({kHeal, arg, now_ms()});
    else if (kind == "use") s.game_actions.push_back({kUseItem, arg, now_ms()});
    else if (kind == "save") s.requests.save_slot = is_slot(arg) ? arg : 0;
    else if (kind == "load") s.requests.load_slot = is_slot(arg) ? arg : 0;
    else if (kind == "ff") s.requests.fast_forward = true;
    else if (kind == "menu") s.requests.menu = true;
}

#if defined(__ANDROID__)
namespace {

std::string from_java(JNIEnv* env, jstring text) {
    const char* chars = text ? env->GetStringUTFChars(text, nullptr) : nullptr;
    if (!chars) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(text, chars);
    return out;
}

template <class Bytes>
jbyteArray to_java(JNIEnv* env, const Bytes& bytes) {
    const auto size = static_cast<jsize>(bytes.size());
    jbyteArray out = size ? env->NewByteArray(size) : nullptr;
    if (out) env->SetByteArrayRegion(out, 0, size, reinterpret_cast<const jbyte*>(bytes.data()));
    return out;
}

jbyteArray JNICALL native_poll(JNIEnv* env, jclass) { return to_java(env, snapshot_json()); }

jbyteArray JNICALL native_picture(JNIEnv* env, jclass, jstring key) {
    return to_java(env, picture_bytes(from_java(env, key)));
}

jbyteArray JNICALL native_text(JNIEnv* env, jclass, jstring english) {
    const std::string key = from_java(env, english);
    return to_java(env, std::string(ui_text(key.c_str())));
}

void JNICALL native_action(JNIEnv* env, jclass, jstring kind, jint arg) {
    action(from_java(env, kind), static_cast<int>(arg));
}

jboolean JNICALL native_wanted(JNIEnv*, jclass, jboolean display, jboolean touch) {
    g_touch.store(touch != JNI_FALSE);
    g_display.store(display != JNI_FALSE);
    return showing() ? JNI_TRUE : JNI_FALSE;
}

}  // namespace

void android_register() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeCompanionPoll"), const_cast<char*>("()[B"),
         reinterpret_cast<void*>(native_poll)},
        {const_cast<char*>("nativeCompanionPicture"), const_cast<char*>("(Ljava/lang/String;)[B"),
         reinterpret_cast<void*>(native_picture)},
        {const_cast<char*>("nativeCompanionText"), const_cast<char*>("(Ljava/lang/String;)[B"),
         reinterpret_cast<void*>(native_text)},
        {const_cast<char*>("nativeCompanionAction"), const_cast<char*>("(Ljava/lang/String;I)V"),
         reinterpret_cast<void*>(native_action)},
        {const_cast<char*>("nativeCompanionWanted"), const_cast<char*>("(ZZ)Z"),
         reinterpret_cast<void*>(native_wanted)},
    };
    jclass type = env->GetObjectClass(activity);
    const bool registered =
        type && env->RegisterNatives(type, methods, static_cast<jint>(std::size(methods))) == 0;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (type) env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
    if (registered) call_activity("companionReady");
    else std::fprintf(stderr, "[companion] this app has no second screen\n");
}
#else
void android_register() {}
#endif

}  // namespace gbarecomp::companion
