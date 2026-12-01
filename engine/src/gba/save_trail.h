// save_trail.h: optional records kept beside a battery save, in a companion
// file of their own (the dungeon doorways a party has crossed). A record is
// named by its SHA-1 and begins with the name of the one before it, so saves
// and states that share a past share its records. Records are only ever
// added. The battery save and its extension can be used without this file.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "sha1.h"

namespace gba {

// "Saves/Game.sav" -> "Saves/Game.sav.trail": added, so never the save itself.
inline std::filesystem::path save_trail_path(std::filesystem::path save_path) {
    save_path += ".trail";
    return save_path;
}

class SaveTrail {
public:
    using Id = decltype(Sha1Digest::bytes);  // all zero: no record
    using Payload = std::array<uint8_t, 6>;
    static constexpr std::size_t kRecordBytes = sizeof(Id) + sizeof(Payload);

    // The record's name, also when it is already here. Nothing when `previous`
    // names a record that is not.
    std::optional<Id> add(const Id& previous, const Payload& payload);
    // A record's kRecordBytes: the name before it, then its payload.
    const uint8_t* find(const Id& id) const;

    // Every record in the order it was added, as files and states carry them.
    const std::vector<uint8_t>& bytes() const { return bytes_; }
    // Adds the records in `data` that are not here yet. A damaged record, and
    // any that continue from it, are left out; false when there were any.
    bool merge(const uint8_t* data, std::size_t size);
    // Early dual-screen builds kept the trail at the end of the fixed save
    // extension. Adds it, and true, when that is what follows `fixed` bytes.
    // The whole of a damaged one goes beside the file.
    bool merge_after(std::size_t fixed, const uint8_t* data, std::size_t size);

    // There is something the file does not have.
    bool dirty() const { return dirty_; }
    // A missing or damaged file leaves what can be read of it.
    void load(const std::filesystem::path& path);
    // Writes the file when dirty, with any records another copy put there. A
    // damaged file is kept beside it.
    bool flush(const std::filesystem::path& path, std::string* err);

private:
    std::vector<uint8_t> bytes_;
    std::map<Id, std::size_t> offsets_;
    std::vector<uint8_t> damaged_;  // to be kept beside the file
    bool dirty_ = false;
};

}  // namespace gba
