// The save trail: its archive, its place in save states beside the fixed
// save extension, and the doorway trail kept in it.

#include "companion_door_trail.h"
#include "gba_bus.h"
#include "gba_ppu.h"
#include "gba_save.h"
#include "save_trail.h"
#include "snapshot.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using gba::SaveTrail;
using gsr::companion_map::DoorTrail;
using gsr::companion_map::Threshold;
using Bytes = std::vector<uint8_t>;
int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d %s\n", __func__, __LINE__, #condition);  \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

SaveTrail::Payload payload(unsigned n) {
    return {uint8_t(n), uint8_t(n >> 8), uint8_t(n >> 16), 1, 2, 3};
}

// A trail of `count` linked records with payloads from `first`.
SaveTrail trail_of(unsigned first, unsigned count) {
    SaveTrail trail;
    SaveTrail::Id id{};
    for (unsigned n = 0; n < count; ++n) id = *trail.add(id, payload(first + n));
    return trail;
}

// This run's own folder, emptied of `name`.
fs::path folder;
fs::path temp(const char* name) {
    fs::remove(folder / name);
    return folder / name;
}

Bytes slurp(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

void spill(const fs::path& path, const Bytes& bytes) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

void test_add() {
    CHECK(gba::save_trail_path("Saves/Game (France).sav") == fs::path("Saves/Game (France).sav.trail"));
    CHECK(gba::save_trail_path("Saves/Game.trail") != fs::path("Saves/Game.trail"));
    SaveTrail trail;
    CHECK(!trail.dirty());
    const auto a = trail.add({}, payload(1));
    CHECK(a && trail.dirty() && trail.bytes().size() == SaveTrail::kRecordBytes);
    CHECK(*a == gba::sha1(trail.bytes().data(), SaveTrail::kRecordBytes).bytes);
    const auto b = trail.add(*a, payload(1));  // same payload, later in the trail
    CHECK(b && *b != *a && trail.bytes().size() == 2 * SaveTrail::kRecordBytes);
    CHECK(std::equal(a->begin(), a->end(), trail.find(*b)));
    CHECK(trail.find(*b)[a->size()] == 1);
    // Known records are found again. A missing predecessor is refused.
    CHECK(trail.add({}, payload(1)) == a);
    CHECK(trail.bytes().size() == 2 * SaveTrail::kRecordBytes);
    auto missing = *b;
    missing[0] ^= 1;
    CHECK(!trail.find(missing) && !trail.add(missing, payload(2)));
    CHECK(trail.bytes().size() == 2 * SaveTrail::kRecordBytes);
}

void test_merge() {
    const SaveTrail shared = trail_of(1, 2), longer = trail_of(1, 4), other = trail_of(9, 3);
    SaveTrail trail;
    CHECK(trail.merge(shared.bytes().data(), shared.bytes().size()) && trail.dirty());
    CHECK(trail.bytes() == shared.bytes());
    // Records already here are neither repeated nor put out of order.
    CHECK(trail.merge(longer.bytes().data(), longer.bytes().size()));
    CHECK(trail.bytes() == longer.bytes());
    CHECK(trail.merge(other.bytes().data(), other.bytes().size()));
    Bytes both = longer.bytes();
    both.insert(both.end(), other.bytes().begin(), other.bytes().end());
    CHECK(trail.bytes() == both);

    // Part of a record, cleared bytes and anything unlinked are left out.
    SaveTrail cut;
    CHECK(!cut.merge(longer.bytes().data(), 2 * SaveTrail::kRecordBytes + 25));
    CHECK(cut.bytes() == shared.bytes());
    SaveTrail none;
    const Bytes cleared(3 * SaveTrail::kRecordBytes), full(3 * SaveTrail::kRecordBytes, 0xFF);
    CHECK(!none.merge(cleared.data(), cleared.size()));
    CHECK(!none.merge(full.data(), full.size()));
    CHECK(!none.merge(longer.bytes().data() + SaveTrail::kRecordBytes, SaveTrail::kRecordBytes));
    CHECK(!none.merge(longer.bytes().data(), SaveTrail::kRecordBytes - 1));
    CHECK(none.merge(longer.bytes().data(), 0));
    CHECK(none.bytes().empty() && !none.dirty());
    Bytes damaged = longer.bytes();
    damaged[SaveTrail::kRecordBytes + 22] ^= 1;  // the second record: a new name
    damaged.insert(damaged.end(), other.bytes().begin(), other.bytes().end());
    SaveTrail salvaged;
    CHECK(!salvaged.merge(damaged.data(), damaged.size()));
    CHECK(salvaged.bytes().size() == 5 * SaveTrail::kRecordBytes);
    CHECK(std::equal(other.bytes().begin(), other.bytes().end(),
                     salvaged.bytes().end() - std::ptrdiff_t(other.bytes().size())));

    // After fixed bytes: only what begins as a trail does.
    Bytes combined(16, 0xFF);
    combined.insert(combined.end(), longer.bytes().begin(), longer.bytes().end());
    SaveTrail early;
    CHECK(early.merge_after(16, combined.data(), combined.size()) && early.dirty());
    CHECK(early.bytes() == longer.bytes());
    SaveTrail refused;
    CHECK(!refused.merge_after(16, combined.data(), 16));
    CHECK(!refused.merge_after(16, combined.data(), 16 + SaveTrail::kRecordBytes - 1));
    CHECK(!refused.merge_after(17, combined.data(), combined.size()));
    CHECK(!refused.merge_after(0, combined.data(), combined.size()));
    CHECK(!refused.merge_after(0, cleared.data(), cleared.size()));
    // Whatever the bytes after them look like.
    Bytes save(SaveTrail::kRecordBytes, 0xFF);
    save.insert(save.end(), other.bytes().begin(), other.bytes().end());
    CHECK(!refused.merge_after(0, save.data(), save.size()));
    CHECK(!refused.merge_after(16, combined.data() + SaveTrail::kRecordBytes, combined.size() - SaveTrail::kRecordBytes));
    CHECK(refused.bytes().empty() && !refused.dirty());
}

void test_file() {
    const fs::path path = temp("game.sav.trail");
    const auto aside = [&](const char* suffix) { return fs::path(path.string() + suffix); };
    std::string err;
    SaveTrail trail;
    trail.load(path);  // no file yet
    CHECK(trail.bytes().empty() && !trail.dirty());
    CHECK(trail.flush(path, &err) && !fs::exists(path));

    trail = trail_of(1, 2);
    CHECK(trail.flush(path, &err) && !trail.dirty());
    CHECK(slurp(path) == trail.bytes() && !fs::exists(aside(".damaged")));
    SaveTrail again;
    again.load(path);
    CHECK(again.bytes() == trail.bytes() && !again.dirty());
    CHECK(again.merge(trail.bytes().data(), trail.bytes().size()) && !again.dirty());
    const SaveTrail longer = trail_of(1, 3);
    CHECK(again.merge(longer.bytes().data(), longer.bytes().size()) && again.dirty());

    // Records another copy wrote meanwhile stay in the file.
    const SaveTrail other = trail_of(20, 2);
    spill(path, other.bytes());
    CHECK(again.flush(path, &err) && !fs::exists(aside(".damaged")));
    again = {};
    again.load(path);
    CHECK(again.bytes().size() == 5 * SaveTrail::kRecordBytes);

    // A file cut short still gives its whole records, and is kept.
    Bytes stored = slurp(path);
    stored.resize(stored.size() - 1);
    spill(path, stored);
    again = {};
    again.load(path);
    CHECK(again.bytes().size() == 4 * SaveTrail::kRecordBytes && !again.dirty());
    CHECK(again.flush(path, &err) && slurp(path) == stored);  // nothing to add
    again.add({}, payload(70));
    CHECK(again.flush(path, &err) && slurp(path) == again.bytes());
    CHECK(slurp(aside(".damaged")) == stored);
    // As is the next.
    spill(path, stored);
    again.add({}, payload(71));
    CHECK(again.flush(path, &err) && slurp(path) == again.bytes());
    CHECK(slurp(aside(".damaged")) == stored && slurp(aside(".damaged-2")) == stored);

    // Loading does not hide records that are waiting to be written.
    again = trail_of(50, 1);
    again.load(path);
    CHECK(again.dirty());

    // Something that cannot be read does not stop it being written.
    fs::remove(path);
    fs::create_directory(path);
    CHECK(again.flush(path, &err) && !again.dirty() && slurp(path) == again.bytes());
    CHECK(fs::is_directory(aside(".damaged-3")));
    again.add({}, payload(60));
    const Bytes before = slurp(path);
    fs::permissions(path, fs::perms::none);
    if (!std::ifstream(path)) {  // not for root, or on Windows
        CHECK(again.flush(path, &err) && !again.dirty() && slurp(path) == again.bytes());
        fs::permissions(aside(".damaged-4"), fs::perms::owner_all);
        CHECK(slurp(aside(".damaged-4")) == before);
    }
    fs::permissions(path, fs::perms::owner_all);
    // Something too large to be a trail is not read.
    again.add({}, payload(63));
    fs::resize_file(path, std::uintmax_t{65} << 20);
    CHECK(again.flush(path, &err) && slurp(path) == again.bytes());
    again = {};
    again.load(aside(".damaged-5"));
    CHECK(again.bytes().empty() && fs::file_size(aside(".damaged-5")) == std::uintmax_t{65} << 20);
    again.load(path);
    // A file that cannot be written leaves the records waiting.
    again.add({}, payload(61));
    CHECK(!again.flush(path / "inside.trail", &err) && again.dirty());
    CHECK(again.flush(path, &err) && !again.dirty());

    // The same for what followed the fixed bytes of an early file.
    const fs::path early_path = temp("early.sav.trail");
    Bytes early = trail_of(1, 4).bytes();
    early[SaveTrail::kRecordBytes + 22] ^= 1;
    SaveTrail migrated;
    CHECK(migrated.merge_after(0, early.data(), early.size()));
    CHECK(!migrated.flush(path / "inside.trail", &err) && migrated.dirty());
    // A damaged state loaded meanwhile does not take its place.
    Bytes other_state = trail_of(1, 2).bytes();
    other_state.push_back(1);
    CHECK(migrated.merge_after(0, other_state.data(), other_state.size()));
    CHECK(migrated.flush(early_path, &err) && !migrated.dirty());
    CHECK(slurp(early_path).size() == 3 * SaveTrail::kRecordBytes);
    CHECK(slurp(early_path.string() + ".damaged") == early);
    // Even when there is nothing new in it.
    early = trail_of(1, 1).bytes();
    early.push_back(1);
    CHECK(migrated.merge_after(0, early.data(), early.size()) && migrated.dirty());
    CHECK(migrated.flush(early_path, &err));
    CHECK(slurp(early_path.string() + ".damaged-2") == early);
    migrated.add({}, payload(80));
    CHECK(migrated.flush(early_path, &err) && !fs::exists(early_path.string() + ".damaged-3"));
}

// --- save states -------------------------------------------------------------

struct Section {
    std::string tag;
    Bytes data;
};

uint32_t word(const Bytes& bytes, std::size_t at) {
    return bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16 | uint32_t(bytes[at + 3]) << 24;
}

void push_word(Bytes& bytes, std::size_t value) {
    for (int shift = 0; shift < 32; shift += 8) bytes.push_back(uint8_t(value >> shift));
}

constexpr std::size_t kHeaderBytes = 4 + 4 + 40;

std::vector<Section> sections_of(const Bytes& state) {
    std::vector<Section> sections(word(state, kHeaderBytes));
    std::size_t at = kHeaderBytes + 4;
    for (auto& section : sections) {
        section.tag.assign(state.begin() + at, state.begin() + at + 4);
        const std::size_t size = word(state, at + 4);
        section.data.assign(state.begin() + at + 8, state.begin() + at + 8 + size);
        at += 8 + size;
    }
    CHECK(at == state.size());
    return sections;
}

Bytes state_of(const Bytes& like, const std::vector<Section>& sections) {
    Bytes state(like.begin(), like.begin() + kHeaderBytes);
    push_word(state, sections.size());
    for (const auto& section : sections) {
        state.insert(state.end(), section.tag.begin(), section.tag.end());
        push_word(state, section.data.size());
        state.insert(state.end(), section.data.begin(), section.data.end());
    }
    return state;
}

Bytes* find(std::vector<Section>& sections, const char* tag) {
    for (auto& section : sections)
        if (section.tag == tag) return &section.data;
    return nullptr;
}

// The machines are static: they are large for a stack.
void test_states() {
    const fs::path path = temp("game.state");
    static gba::GbaBus bus;
    static gba::GbaPpu ppu;
    gba::GbaSave& save = bus.save();
    gbarecomp::debug::SnapshotContext ctx;
    ctx.bus = &bus;
    ctx.ppu = &ppu;
    std::string err;
    auto store = [&] {
        CHECK(gbarecomp::debug::save_state(path.string().c_str(), ctx, &err));
        return slurp(path);
    };
    auto load = [&](const Bytes& state) {
        spill(path, state);
        return gbarecomp::debug::load_state(path.string().c_str(), ctx, &err);
    };
    const Bytes files{9, 8, 7, 6, 5, 4, 3, 2}, others(8, 1);
    auto running = [&](const SaveTrail& trail) {
        save.load_extension_bytes(others.data(), others.size());
        save.trail() = trail;
        CHECK(save.trail().flush(temp("state.sav.trail"), &err));
    };
    auto holds_files = [&] { return std::equal(files.begin(), files.end(), save.extension_data()); };

    // No trail: the sections of a state from any other build.
    save.configure_extension(files.size());
    save.load_extension_bytes(files.data(), files.size());
    Bytes plain = store();
    auto sections = sections_of(plain);
    CHECK(sections.size() == 10 && !find(sections, "SAVT"));

    // A trail is a section of its own. The extension keeps its size, so a
    // build without trails restores files 4-9 from it.
    const SaveTrail trail = trail_of(1, 3);
    save.trail() = trail;
    const Bytes state = store();
    sections = sections_of(state);
    CHECK(sections.size() == 11 && *find(sections, "SAVT") == trail.bytes());
    CHECK(find(sections, "SAVX")->size() == 4 + files.size());
    CHECK(word(*find(sections, "SAVX"), 0) == files.size());

    // Going back restores the files and keeps records made since.
    const SaveTrail longer = trail_of(1, 4);
    running(longer);
    CHECK(load(state) && holds_files() && save.extension_dirty());
    CHECK(save.trail().bytes() == longer.bytes() && !save.trail().dirty());
    running(longer);
    CHECK(load(plain) && holds_files() && save.trail().bytes() == longer.bytes());
    // A state from another device brings its records.
    running(trail_of(30, 2));
    CHECK(load(state) && holds_files() && save.trail().dirty());
    CHECK(save.trail().bytes().size() == 5 * SaveTrail::kRecordBytes);

    // An early dual-screen state: the trail after the files in one section.
    auto early = sections_of(plain);
    Bytes& combined = *find(early, "SAVX");
    combined.clear();
    push_word(combined, files.size() + trail.bytes().size());
    combined.insert(combined.end(), files.begin(), files.end());
    combined.insert(combined.end(), trail.bytes().begin(), trail.bytes().end());
    running({});
    CHECK(load(state_of(plain, early)) && holds_files() && save.extension_dirty());
    CHECK(save.trail().bytes() == trail.bytes() && save.extension_size() == files.size());
    // Neither cut short nor beside a damaged section does it add records.
    const Bytes whole = combined;
    auto refused = [&](const std::vector<Section>& state_sections) {
        running({});
        CHECK(!load(state_of(plain, state_sections)));
        CHECK(!holds_files() && save.trail().bytes().empty());
    };
    combined.pop_back();
    refused(early);
    combined = whole;
    auto beside = early;
    find(beside, "PPU0")->clear();
    refused(beside);
    // The same size with anything else after the files is still refused.
    std::fill(combined.begin() + 4 + files.size(), combined.end(), uint8_t(0xFF));
    running({});
    CHECK(load(state_of(plain, early)) && !holds_files() && !save.extension_dirty());
    CHECK(save.trail().bytes().empty());

    // A damaged state changes nothing.
    auto damaged = sections_of(state);
    find(damaged, "SAVX")->resize(4 + files.size() - 1);
    running(trail_of(30, 2));
    const Bytes before = save.trail().bytes();
    CHECK(!load(state_of(state, damaged)));
    CHECK(!holds_files() && save.trail().bytes() == before && !save.trail().dirty());
    fs::remove(path);
}

// --- doorways ----------------------------------------------------------------

constexpr unsigned kParty = 0xf80;  // the party's reference, in EWRAM
constexpr unsigned kPartyBytes = 44;

Bytes party(gba::GbaBus& bus) { return {bus.ewram_ptr() + kParty, bus.ewram_ptr() + kParty + kPartyBytes}; }
void set_party(gba::GbaBus& bus, const Bytes& ref) { std::copy(ref.begin(), ref.end(), bus.ewram_ptr() + kParty); }
void give(gba::GbaBus& bus, const SaveTrail& trail) { bus.save().trail().merge(trail.bytes().data(), trail.bytes().size()); }

const Threshold kDoors[] = {{97, 6, 10}, {97, 1, 20}, {98, 2, 30}, {99, 3, 40}, {100, 4, 50}};

// Marks doors [first, last) and a chest beside the last of them.
void cross(gba::GbaBus& bus, DoorTrail& trail, int first, int last) {
    for (int i = first; i < last; ++i) trail.mark(bus, kDoors[i]);
    trail.remember(bus, trail.number(kDoors[last - 1]), {unsigned(0x100 + last), 12, 34});
}

// Whether a trail has exactly these doors in this order.
bool crossed(const DoorTrail& trail, std::initializer_list<int> doors) {
    int number = 0;
    for (int door : doors)
        if (trail.number(kDoors[door]) != ++number) return false;
    return trail.next_number() == number + 1;
}

// Whether the chest of cross(.., last) is beside its door, and only there.
bool sighted(const DoorTrail& trail, int last) {
    int found = 0;
    for (int anchor = 1; anchor < trail.next_number(); ++anchor)
        for (const auto& chest : trail.chests(anchor))
            if (chest.flag == unsigned(0x100 + last))
                found += anchor == trail.number(kDoors[last - 1]) && chest.x == 12 && chest.y == 34 ? 1 : 100;
    return found == 1;
}

void test_doorways() {
    static gba::GbaBus bus;
    DoorTrail trail;
    trail.restore(bus, true);
    CHECK(party(bus) == Bytes(kPartyBytes) && crossed(trail, {}));
    cross(bus, trail, 0, 2);
    const Bytes shared = party(bus);
    cross(bus, trail, 2, 3);
    const Bytes first = party(bus);
    CHECK(crossed(trail, {0, 1, 2}) && bus.save().trail().bytes().size() == 5 * SaveTrail::kRecordBytes);
    // Marking again adds nothing.
    trail.mark(bus, kDoors[0]);
    trail.remember(bus, 2, {0x102, 12, 34});
    CHECK(party(bus) == first && bus.save().trail().bytes().size() == 5 * SaveTrail::kRecordBytes);

    // Back to an earlier save, then another way: each keeps its own.
    set_party(bus, shared);
    CHECK(trail.restore(bus, false) && crossed(trail, {0, 1}) && sighted(trail, 2));
    CHECK(!trail.restore(bus, false));
    cross(bus, trail, 4, 5);
    const Bytes second = party(bus);
    DoorTrail reader;
    set_party(bus, first);
    CHECK(reader.restore(bus, false) && crossed(reader, {0, 1, 2}) && sighted(reader, 3));
    set_party(bus, second);
    CHECK(reader.restore(bus, false) && crossed(reader, {0, 1, 4}) && sighted(reader, 5));
}

void test_new_game() {
    static gba::GbaBus bus;
    DoorTrail trail;
    cross(bus, trail, 0, 3);
    const SaveTrail old = bus.save().trail();
    DoorTrail::forget(bus);
    CHECK(party(bus) == Bytes(kPartyBytes));
    CHECK(trail.restore(bus, false) && crossed(trail, {}) && trail.chests(1).empty());
    // The new party's first door does not continue from the old one's.
    trail.mark(bus, kDoors[0]);
    CHECK(crossed(trail, {0}) && bus.save().trail().bytes() == old.bytes());
    trail.mark(bus, kDoors[4]);
    const Bytes& bytes = bus.save().trail().bytes();
    CHECK(bytes.size() == old.bytes().size() + SaveTrail::kRecordBytes);
    const auto id = gba::sha1(bytes.data(), SaveTrail::kRecordBytes).bytes;
    CHECK(std::equal(id.begin(), id.end(), bytes.end() - SaveTrail::kRecordBytes));

    // Another mod's data in the padding is left alone.
    static gba::GbaBus modded;
    Bytes taken(kPartyBytes);
    taken.back() = 7;
    set_party(modded, taken);
    DoorTrail::forget(modded);
    DoorTrail other;
    other.restore(modded, true);
    other.mark(modded, kDoors[0]);
    CHECK(party(modded) == taken && modded.save().trail().bytes().empty());
}

void test_missing_records() {
    static gba::GbaBus home;
    DoorTrail trail;
    cross(home, trail, 0, 3);
    const SaveTrail old = home.save().trail();
    const Bytes saved = party(home);

    // The .sav alone: the trail reads as empty and starts again.
    static gba::GbaBus away;
    set_party(away, saved);
    DoorTrail moved;
    CHECK(moved.restore(away, true) && crossed(moved, {}) && party(away) == saved);
    cross(away, moved, 2, 4);
    const Bytes again = party(away);
    CHECK(crossed(moved, {2, 3}));
    DoorTrail reader;
    CHECK(reader.restore(away, true) && crossed(reader, {2, 3}) && sighted(reader, 4));
    const SaveTrail newer = away.save().trail();
    // Saved and transferred again, its own newest name is the one to keep.
    static gba::GbaBus onward;
    set_party(onward, again);
    give(onward, newer);
    DoorTrail player;
    player.restore(onward, true);
    player.mark(onward, kDoors[4]);
    CHECK(std::equal(saved.begin() + 4, saved.begin() + 24, onward.ewram_ptr() + kParty + 24));

    // Its records return, as from a state: both, numbered from the first.
    give(away, old);
    CHECK(reader.restore(away, true) && crossed(reader, {0, 1, 2, 3}));
    CHECK(sighted(reader, 3) && sighted(reader, 4));
    CHECK(std::count(away.ewram_ptr() + kParty + 24, away.ewram_ptr() + kParty + kPartyBytes, 0) == 20);
    const std::size_t size = away.save().trail().bytes().size();
    const Bytes joined = party(away);
    DoorTrail after;
    CHECK(after.restore(away, true) && crossed(after, {0, 1, 2, 3}) && sighted(after, 4));
    CHECK(party(away) == joined && away.save().trail().bytes().size() == size);
    after.mark(away, kDoors[4]);
    CHECK(reader.restore(away, true) && crossed(reader, {0, 1, 2, 3, 4}) && sighted(reader, 4));

    // The same from a trail with several saves behind it.
    static gba::GbaBus later;
    set_party(later, saved);
    give(later, old);
    trail.restore(later, true);
    trail.mark(later, kDoors[3]);
    const Bytes newest = party(later);
    static gba::GbaBus alone;
    set_party(alone, newest);
    trail.restore(alone, true);
    trail.mark(alone, kDoors[4]);
    give(alone, later.save().trail());
    CHECK(trail.restore(alone, true) && crossed(trail, {0, 1, 2, 3, 4}));

    // The old file put back over the new one: its doors, then both if the
    // other records ever return.
    static gba::GbaBus replaced;
    set_party(replaced, again);
    give(replaced, old);
    DoorTrail back;
    CHECK(back.restore(replaced, true) && crossed(back, {0, 1, 2}) && sighted(back, 3));
    CHECK(party(replaced) == again);
    back.mark(replaced, kDoors[4]);
    CHECK(reader.restore(replaced, true) && crossed(reader, {0, 1, 2, 4}));
    give(replaced, newer);
    CHECK(reader.restore(replaced, true) && crossed(reader, {2, 3, 0, 1, 4}));
    CHECK(sighted(reader, 3) && sighted(reader, 4));

    // The same doors again: the earlier trail serves for both.
    static gba::GbaBus retraced;
    set_party(retraced, saved);
    DoorTrail same;
    same.restore(retraced, true);
    same.mark(retraced, kDoors[1]);
    give(retraced, old);
    CHECK(same.restore(retraced, true) && crossed(same, {0, 1, 2}));
    CHECK(party(retraced) == saved);

    // Neither: a third start keeps the name of the first.
    static gba::GbaBus lost;
    set_party(lost, again);
    DoorTrail third;
    CHECK(third.restore(lost, true) && crossed(third, {}));
    third.mark(lost, kDoors[4]);
    give(lost, old);
    CHECK(reader.restore(lost, true) && crossed(reader, {0, 1, 2, 4}) && sighted(reader, 3));
}

}  // namespace

int main() {
    folder = fs::temp_directory_path() / ("gba_save_trail_" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(folder)) return 1;
    test_add();
    test_merge();
    test_file();
    test_states();
    test_doorways();
    test_new_game();
    test_missing_records();
    fs::remove_all(folder);
    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
