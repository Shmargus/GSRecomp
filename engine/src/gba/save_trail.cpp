#include "save_trail.h"

#include <algorithm>
#include <fstream>

#include "file_replace.h"

namespace gba {

namespace {

// A thousand times what a long game records. Anything larger is not a trail.
constexpr std::uintmax_t kMaxFileBytes = 64 * 1024 * 1024;

// False when there is something here that cannot be read whole.
bool read_records(const std::filesystem::path& path, std::vector<uint8_t>* out) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return !ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxFileBytes) return false;
    out->resize(static_cast<std::size_t>(size));
    std::ifstream file(path, std::ios::binary);
    file.read(reinterpret_cast<char*>(out->data()),
              static_cast<std::streamsize>(out->size()));
    const bool whole = static_cast<bool>(file);
    out->resize(static_cast<std::size_t>(file.gcount()));
    return whole;
}

// A name beside `path` that is not in use.
std::filesystem::path damaged_path(const std::filesystem::path& path) {
    std::error_code ec;
    auto aside = path;
    aside += ".damaged";
    for (unsigned n = 2; std::filesystem::exists(aside, ec); ++n) {
        aside = path;
        aside += ".damaged-" + std::to_string(n);
    }
    return aside;
}

}  // namespace

std::optional<SaveTrail::Id> SaveTrail::add(const Id& previous, const Payload& payload) {
    if (previous != Id{} && !find(previous)) return std::nullopt;
    std::array<uint8_t, kRecordBytes> record;
    std::copy(payload.begin(), payload.end(),
              std::copy(previous.begin(), previous.end(), record.begin()));
    const Id id = sha1(record.data(), record.size()).bytes;
    if (offsets_.emplace(id, bytes_.size()).second) {
        bytes_.insert(bytes_.end(), record.begin(), record.end());
        dirty_ = true;
    }
    return id;
}

const uint8_t* SaveTrail::find(const Id& id) const {
    const auto it = offsets_.find(id);
    return it == offsets_.end() ? nullptr : bytes_.data() + it->second;
}

bool SaveTrail::merge(const uint8_t* data, std::size_t size) {
    bool whole = size % kRecordBytes == 0;
    for (; size >= kRecordBytes; data += kRecordBytes, size -= kRecordBytes) {
        Id previous;
        Payload payload;
        std::copy_n(data, previous.size(), previous.begin());
        std::copy_n(data + previous.size(), payload.size(), payload.begin());
        // Cleared bytes are not a record.
        if ((previous == Id{} && payload == Payload{}) || !add(previous, payload)) whole = false;
    }
    return whole;
}

bool SaveTrail::merge_after(std::size_t fixed, const uint8_t* data, std::size_t size) {
    if (size < fixed + kRecordBytes) return false;
    // A trail begins with a record that has none before it.
    data += fixed;
    const auto clear = [](uint8_t byte) { return byte == 0; };
    if (!std::all_of(data, data + sizeof(Id), clear) ||
        std::all_of(data + sizeof(Id), data + kRecordBytes, clear)) return false;
    if (!merge(data, size - fixed)) {
        // The file comes first and is rewritten. A later state keeps its own.
        if (damaged_.empty()) damaged_.assign(data, data + (size - fixed));
        dirty_ = true;
    }
    return true;
}

void SaveTrail::load(const std::filesystem::path& path) {
    std::vector<uint8_t> records;
    const bool was_dirty = dirty_;
    read_records(path, &records);
    merge(records.data(), records.size());
    dirty_ = was_dirty;
}

bool SaveTrail::flush(const std::filesystem::path& path, std::string* err) {
    if (!dirty_) return true;
    std::vector<uint8_t> records;
    const bool read = read_records(path, &records);
    if (!merge(records.data(), records.size()) || !read) {
        std::error_code ec;
        std::filesystem::rename(path, damaged_path(path), ec);
        if (ec) {
            if (err) *err = "cannot read " + path.string();
            return false;
        }
    }
    if (!damaged_.empty()) {
        if (!replace_file(damaged_path(path), damaged_.data(), damaged_.size(), err)) return false;
        damaged_.clear();
    }
    if (!replace_file(path, bytes_.data(), bytes_.size(), err)) return false;
    dirty_ = false;
    return true;
}

}  // namespace gba
