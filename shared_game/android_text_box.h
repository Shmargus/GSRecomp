#pragma once

#ifdef __ANDROID__
#include <SDL_system.h>
#include <jni.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace gsr::android_text_box {

enum class Input { SingleLine, Multiline, Seed };

// GsrActivity runs the editor on Android's UI thread. Use UTF-8 byte arrays
// across JNI so pasted text and supplementary characters keep their encoding.
inline std::optional<std::string> ask(std::string_view title, std::string_view prompt,
                                      std::string_view initial, std::string_view ok,
                                      std::string_view cancel, int limit, Input input) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env || env->PushLocalFrame(12) < 0) return std::nullopt;

    const auto edit = [&]() -> std::optional<std::string> {
        const auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
        if (!activity) return std::nullopt;
        const jclass type = env->GetObjectClass(activity);
        const jmethodID method = type ? env->GetMethodID(type, "editText", "([[BII)[B") : nullptr;
        if (!method) return std::nullopt;
        const jclass bytes = env->FindClass("[B");
        if (!bytes) return std::nullopt;
        const std::array fields{title, prompt, initial, ok, cancel};
        const jobjectArray args = env->NewObjectArray(static_cast<jsize>(fields.size()), bytes, nullptr);
        if (!args) return std::nullopt;
        for (jsize i = 0; i < static_cast<jsize>(fields.size()); ++i) {
            const auto field = fields[i];
            const auto size = static_cast<jsize>(field.size());
            const jbyteArray str = env->NewByteArray(size);
            if (!str) return std::nullopt;
            if (size != 0)
                env->SetByteArrayRegion(str, 0, size, reinterpret_cast<const jbyte*>(field.data()));
            env->SetObjectArrayElement(args, i, str);
            if (env->ExceptionCheck()) return std::nullopt;
        }
        const auto result = static_cast<jbyteArray>(
            env->CallObjectMethod(activity, method, args, limit, static_cast<jint>(input)));
        if (env->ExceptionCheck() || !result) return std::nullopt;
        const jsize size = env->GetArrayLength(result);
        std::string text(static_cast<std::size_t>(size), '\0');
        if (size != 0)
            env->GetByteArrayRegion(result, 0, size, reinterpret_cast<jbyte*>(text.data()));
        if (env->ExceptionCheck()) return std::nullopt;
        if (size > limit) {
            // The native fields' limits are measured in UTF-8 bytes.
            while (limit > 0 && (static_cast<unsigned char>(text[limit]) & 0xc0) == 0x80)
                --limit;
            text.resize(static_cast<std::size_t>(limit));
        }
        return text;
    };

    auto result = edit();
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    return result;
}

}  // namespace gsr::android_text_box
#endif
