// launcher_online.h: what the Windows and Linux launchers share for their
// two online features, both of which only run when the player agrees:
//
//   * Updates: on start the launcher asks GitHub for the project's newest
//     release (pre-releases included). The player can open its GitHub page
//     or choose to download and verify the matching package.
//   * Bug reports: the "Send report" button uploads a report archive to the
//     project's report service (The Broken Seal/tools/report_service/
//     worker.js). The service's address is not in the source: only the
//     official release scripts build it in (GSR_REPORT_HOST). A launcher
//     built without it has no Send button and offers the bug report form
//     instead, so a fork never sends reports to the project by accident.
//
// Plain C++ only: the HTTP and file work is platform code in each launcher.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <string_view>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#ifndef GSR_RELEASE_VERSION
#define GSR_RELEASE_VERSION "dev"
#endif
#ifndef GSR_REPORT_HOST
#define GSR_REPORT_HOST ""
#endif
#ifndef GSR_RELEASE_REPOSITORY
#define GSR_RELEASE_REPOSITORY "Shmargus/GSRecomp"
#endif

namespace gsr_online {

constexpr const char* kReleaseVersion = GSR_RELEASE_VERSION;
constexpr const char* kReleasesApiHost = "api.github.com";
constexpr const char* kReleasesApiPath = "/repos/" GSR_RELEASE_REPOSITORY "/releases?per_page=1";
constexpr const char* kReleasesPage = "https://github.com/" GSR_RELEASE_REPOSITORY "/releases";
constexpr const char* kReportHost = GSR_REPORT_HOST;
constexpr const char* kReportPath = "/report";
constexpr const char* kUserAgent = "GoldenSunLauncher";
// Message from Jim, editable on GitHub without a release (launcher_message.txt
// at the repository root, main branch).
constexpr const char* kMessageHost = "raw.githubusercontent.com";
constexpr const char* kMessagePath = "/" GSR_RELEASE_REPOSITORY "/main/launcher_message.txt";

// A development build ("dev") never offers updates.
inline bool update_checks_enabled() {
    return std::strcmp(kReleaseVersion, "dev") != 0 && kReleaseVersion[0] != '\0';
}

// Only a launcher built with the report service's address can send reports.
inline bool report_upload_enabled() { return kReportHost[0] != '\0'; }

// ---------------------------------------------------------------- JSON
// Just enough JSON for GitHub's release list: objects, arrays, strings
// (with escapes), numbers, true/false/null.
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::map<std::string, Json> fields;

    const Json* get(const std::string& key) const {
        auto it = fields.find(key);
        return it == fields.end() ? nullptr : &it->second;
    }
    std::string str(const std::string& key) const {
        const Json* v = get(key);
        return v && v->kind == String ? v->text : std::string();
    }
    double num(const std::string& key) const {
        const Json* v = get(key);
        return v && v->kind == Number ? v->number : 0;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    bool parse(Json* out) {
        if (!value(out, 0)) return false;
        ws();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    std::size_t pos_ = 0;

    void ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' ||
                                    s_[pos_] == '\r' || s_[pos_] == '\t'))
            ++pos_;
    }
    bool literal(const char* word) {
        const std::size_t n = std::strlen(word);
        if (s_.compare(pos_, n, word) != 0) return false;
        pos_ += n;
        return true;
    }
    static void append_utf8(std::string* out, unsigned cp) {
        if (cp < 0x80) {
            out->push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool hex4(unsigned* cp) {
        if (pos_ + 4 > s_.size()) return false;
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        *cp = v;
        return true;
    }
    bool string(std::string* out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) return false;
            const char e = s_[pos_++];
            switch (e) {
            case '"': out->push_back('"'); break;
            case '\\': out->push_back('\\'); break;
            case '/': out->push_back('/'); break;
            case 'b': out->push_back('\b'); break;
            case 'f': out->push_back('\f'); break;
            case 'n': out->push_back('\n'); break;
            case 'r': out->push_back('\r'); break;
            case 't': out->push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(&cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && pos_ + 6 <= s_.size() &&
                    s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                    pos_ += 2;
                    unsigned low = 0;
                    if (!hex4(&low)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                append_utf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool value(Json* out, int depth) {
        if (depth > 64) return false;
        ws();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '{') {
            out->kind = Json::Object;
            ++pos_;
            ws();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!string(&key)) return false;
                ws();
                if (pos_ >= s_.size() || s_[pos_++] != ':') return false;
                Json v;
                if (!value(&v, depth + 1)) return false;
                out->fields[key] = std::move(v);
                ws();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '[') {
            out->kind = Json::Array;
            ++pos_;
            ws();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            for (;;) {
                Json v;
                if (!value(&v, depth + 1)) return false;
                out->items.push_back(std::move(v));
                ws();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '"') {
            out->kind = Json::String;
            return string(&out->text);
        }
        if (literal("true")) { out->kind = Json::Bool; out->boolean = true; return true; }
        if (literal("false")) { out->kind = Json::Bool; return true; }
        if (literal("null")) { out->kind = Json::Null; return true; }
        const std::size_t start = pos_;
        while (pos_ < s_.size() && std::strchr("+-0123456789.eE", s_[pos_])) ++pos_;
        if (pos_ == start) return false;
        out->kind = Json::Number;
        out->number = std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr);
        return true;
    }
};

// ---------------------------------------------------------------- releases

struct Release {
    std::string tag;         // e.g. v0.2-test
    std::string title;       // the release's name
    std::string page;        // its GitHub page
    std::string notes;       // its release notes (GitHub markdown)
    std::string asset_name;  // this platform's zip
    std::string asset_url;
    std::uint64_t asset_size = 0;
    std::string asset_sha256;
};

// The newest release's tag, name, page and notes, without its downloads
// (the launcher's What's New window). Null when the reply holds none.
inline const Json* read_newest_release(const std::string& reply, Json* root, Release* out,
                                       std::string* error) {
    if (!JsonParser(reply).parse(root) || root->kind != Json::Array) {
        *error = "GitHub's answer could not be read.";
        return nullptr;
    }
    if (root->items.empty()) {
        *error = "There are no releases yet.";
        return nullptr;
    }
    const Json& rel = root->items.front();
    out->tag = rel.str("tag_name");
    out->title = rel.str("name");
    out->page = rel.str("html_url");
    out->notes = rel.str("body");
    return &rel;
}

enum class ReleasePlatform { Windows, Linux, LinuxArm64, Android, MacOS };

#if defined(__ANDROID__)
inline constexpr auto kReleasePlatform = ReleasePlatform::Android;
#elif defined(_WIN32)
inline constexpr auto kReleasePlatform = ReleasePlatform::Windows;
#elif defined(__APPLE__)
inline constexpr auto kReleasePlatform = ReleasePlatform::MacOS;
#elif defined(__aarch64__)
inline constexpr auto kReleasePlatform = ReleasePlatform::LinuxArm64;
#else
inline constexpr auto kReleasePlatform = ReleasePlatform::Linux;
#endif

inline constexpr bool kArmLinuxBuild = kReleasePlatform == ReleasePlatform::LinuxArm64;

inline bool package_token(std::string_view value) {
    return !value.empty() && value != "." && value != ".." && value.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == value.npos;
}

inline std::string release_page(std::string_view tag) {
    std::string page = kReleasesPage;
    if (package_token(tag)) page.append("/tag/").append(tag);
    return page;
}

inline bool automatic_asset(const Release& release) {
    if (!package_token(release.tag) || !package_token(release.asset_name) ||
        !release.asset_size || release.asset_sha256.size() != 64 ||
        release.asset_sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
        return false;
    return release.asset_url == "https://github.com/" GSR_RELEASE_REPOSITORY
        "/releases/download/" + release.tag + "/" + release.asset_name;
}

inline bool parse_newest_release(const std::string& reply, ReleasePlatform platform,
                                 bool ashley, Release* out, std::string* error) {
    Json root;
    const Json* found = read_newest_release(reply, &root, out, error);
    if (!found || out->tag.empty()) return false;
    const Json* assets = found->get("assets");
    unsigned best = 0;
    if (assets && assets->kind == Json::Array) for (const Json& a : assets->items) {
        const std::string name = a.str("name");
        std::string lower = name;
        for (char& c : lower)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool launcher_only = lower.starts_with("goldensunlauncher-");
        if (!launcher_only && !lower.starts_with("goldensunrecompiled-")) continue;
        const bool linux = lower.find("-linux") != std::string::npos;
        const bool arm = lower.find("-arm64") != std::string::npos;
        const bool android = lower.find("-android") != std::string::npos;
        const bool mac = lower.find("-macos") != std::string::npos;
        if (mac != (platform == ReleasePlatform::MacOS)) continue;
        if (platform == ReleasePlatform::Android) {
            if (launcher_only || !android || !lower.ends_with(".apk")) continue;
        } else if (mac) {
            if (!lower.ends_with(".zip")) continue;
        } else {
            if (android || !lower.ends_with(".zip")) continue;
            if (linux != (platform != ReleasePlatform::Windows) ||
                arm != (platform == ReleasePlatform::LinuxArm64)) continue;
        }
        if (launcher_only ? ashley : ((lower.find("-ashley") != std::string::npos) != ashley))
            continue;
        const unsigned rank = launcher_only ? 1 : 2;
        if (rank <= best || a.str("browser_download_url").empty()) continue;
        best = rank;
        out->asset_name = name;
        out->asset_url = a.str("browser_download_url");
        const double size = a.num("size");
        // GitHub asset sizes are JSON integers. Keep only exactly representable sizes.
        out->asset_size = size > 0 && size <= 9007199254740991.0 && std::floor(size) == size
            ? static_cast<std::uint64_t>(size) : 0;
        const std::string digest = a.str("digest");
        out->asset_sha256 = digest.starts_with("sha256:") ? digest.substr(7) : "";
    }
    return true;
}

// Legacy standalone game sessions still offer manual downloads.
inline bool parse_newest_release(const std::string& reply, bool linux_build, Release* out,
                                 std::string* error) {
    const auto platform = kReleasePlatform == ReleasePlatform::MacOS ? kReleasePlatform
        : linux_build
        ? (kArmLinuxBuild ? ReleasePlatform::LinuxArm64 : ReleasePlatform::Linux)
        : ReleasePlatform::Windows;
    if (!parse_newest_release(reply, platform, false, out, error)) return false;
    if (!out->asset_url.empty()) return true;
    *error = "The newest release has no download for this platform.";
    return false;
}

// Compare numeric release tags with optional v prefix and prerelease suffix.
inline std::optional<bool> ordered_update(const Release& release) {
    const auto split = [](std::string_view tag, std::vector<std::string_view>& parts,
                          std::string_view& suffix) {
        if (tag.starts_with("v") || tag.starts_with("V")) tag.remove_prefix(1);
        const auto dash = tag.find('-');
        if (dash != tag.npos) {
            suffix = tag.substr(dash + 1);
            tag = tag.substr(0, dash);
        }
        for (;;) {
            const auto dot = tag.find('.');
            auto part = tag.substr(0, dot);
            if (part.empty() || part.find_first_not_of("0123456789") != part.npos) return false;
            part.remove_prefix(std::min(part.find_first_not_of('0'), part.size() - 1));
            parts.push_back(part);
            if (dot == tag.npos) return true;
            tag.remove_prefix(dot + 1);
        }
    };
    std::vector<std::string_view> current, newest;
    std::string_view current_suffix, newest_suffix;
    if (!split(kReleaseVersion, current, current_suffix) ||
        !split(release.tag, newest, newest_suffix)) return std::nullopt;
    const auto count = std::max(current.size(), newest.size());
    current.resize(count, "0");
    newest.resize(count, "0");
    for (std::size_t i = 0; i < count; ++i) {
        if (current[i].size() != newest[i].size()) return current[i].size() < newest[i].size();
        if (current[i] != newest[i]) return current[i] < newest[i];
    }
    if (current_suffix.empty()) return false;
    if (newest_suffix.empty()) return true;
    // Project tags use a short label with an optional trailing serial number.
    const auto label = [](std::string_view suffix) {
        auto end = suffix.size();
        while (end && suffix[end - 1] >= '0' && suffix[end - 1] <= '9') --end;
        return std::pair{suffix.substr(0, end), suffix.substr(end)};
    };
    const auto [old_label, old_serial] = label(current_suffix);
    const auto [new_label, new_serial] = label(newest_suffix);
    if (old_label != new_label) return old_label < new_label;
    if (old_serial.size() != new_serial.size()) return old_serial.size() < new_serial.size();
    return old_serial < new_serial;
}

inline bool is_newer_release(const Release& release) {
    return update_checks_enabled() && !release.tag.empty() &&
           ordered_update(release).value_or(release.tag != kReleaseVersion);
}

// Release notes (GitHub markdown) as plain text for display: headings keep
// their text, bold and code marks go, list items get a bullet (two spaces of
// indent per nesting level), [text](url) becomes text.
inline std::string notes_to_plain_text(const std::string& markdown) {
    std::string text;
    for (std::size_t i = 0; i < markdown.size(); ++i)
        if (markdown[i] != '\r') text.push_back(markdown[i]);
    std::string out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        std::size_t indent = 0;
        while (indent < line.size() && (line[indent] == ' ' || line[indent] == '\t')) ++indent;
        std::string body = line.substr(indent);
        if (!body.empty() && body[0] == '#') {
            std::size_t h = 0;
            while (h < body.size() && body[h] == '#') ++h;
            while (h < body.size() && body[h] == ' ') ++h;
            body = body.substr(h);
            indent = 0;
        } else if (body.size() > 1 && (body[0] == '-' || body[0] == '*') && body[1] == ' ') {
            body = "\xE2\x80\xA2 " + body.substr(2);
            indent = (indent / 2) * 2;
        } else {
            indent = 0;
        }
        // Inline marks: ** __ ` and [text](url).
        std::string clean;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const char c = body[i];
            if (c == '`') continue;
            if ((c == '*' || c == '_') && i + 1 < body.size() && body[i + 1] == c) {
                ++i;
                continue;
            }
            if (c == '[') {
                const std::size_t close = body.find("](", i);
                const std::size_t paren = close == std::string::npos ? close : body.find(')', close);
                if (paren != std::string::npos) {
                    clean += body.substr(i + 1, close - i - 1);
                    i = paren;
                    continue;
                }
            }
            clean.push_back(c);
        }
        out += std::string(indent, ' ') + clean + "\n";
        if (end == text.size()) break;
    }
    // At most one blank line in a row, no blank lines at either end.
    std::string collapsed;
    int newlines = 0;
    for (char c : out) {
        newlines = c == '\n' ? newlines + 1 : 0;
        if (newlines <= 2) collapsed.push_back(c);
    }
    const std::size_t first = collapsed.find_first_not_of("\n");
    if (first == std::string::npos) return std::string();
    const std::size_t last = collapsed.find_last_not_of(" \n");
    return collapsed.substr(first, last - first + 1);
}

// ---------------------------------------------------------------- message

// launcher_message.txt as one line of text: a UTF-8 byte-order mark and
// lines starting with '#' (notes for whoever edits it) are dropped, line
// breaks and tabs become spaces, other control characters go, runs of spaces
// collapse, and both ends are trimmed. Kept to 400 bytes (cut at a character
// boundary): the launcher shows two lines and ends a longer one with "...",
// re-measuring it every frame, so the limit only keeps that cheap.
inline std::string clean_message(const std::string& file) {
    std::string text = file.compare(0, 3, "\xEF\xBB\xBF") == 0 ? file.substr(3) : file;
    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const std::size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;
        for (char c : line) {
            const unsigned char u = static_cast<unsigned char>(c);
            const bool space = u == ' ' || u == '\t' || u == '\r';
            if (!space && (u < 0x20 || u == 0x7F)) continue;
            if (space) {
                if (!out.empty() && out.back() != ' ') out.push_back(' ');
            } else {
                out.push_back(c);
            }
        }
        if (!out.empty() && out.back() != ' ') out.push_back(' ');
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > 400) {
        std::size_t cut = 400;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    return out;
}

// ---------------------------------------------------------------- reports

// For the X-GSR-Description header: UTF-8, every byte outside
// [A-Za-z0-9-_.~ ] percent-encoded (the service decodes it).
inline std::string percent_encode(const std::string& s, std::size_t max_bytes = 1500) {
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s.substr(0, max_bytes)) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(digits[c >> 4]);
            out.push_back(digits[c & 0xF]);
        }
    }
    return out;
}

// The optional Reddit username on the report form, for the X-GSR-Reddit
// header: "u/Name", "/u/Name" and "@Name" become "Name"; only the characters
// Reddit allows (letters, digits, _ and -) are kept, at most 20 of them.
inline std::string reddit_name(const std::string& typed) {
    std::size_t at = typed.find_first_not_of(" \t");
    if (at == std::string::npos) return std::string();
    for (const char* prefix : {"/u/", "u/", "@"}) {
        if (typed.compare(at, std::strlen(prefix), prefix) == 0) {
            at += std::strlen(prefix);
            break;
        }
    }
    std::string out;
    for (std::size_t i = at; i < typed.size() && out.size() < 20; ++i) {
        const char c = typed[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-')
            out.push_back(c);
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            break;
    }
    return out;
}

}  // namespace gsr_online
