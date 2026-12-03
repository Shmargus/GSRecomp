// Every path through a room-pack routine (Thumb) that the cartridge alone decides. The ROM, the
// pack at 02008000 and the bytes given in `known` are known; any other memory reads as unknown.
// Calls that leave the pack are not run: the hook sees them, and each returns an unknown r0. A
// conditional branch on unknown flags takes each edge once; known values follow their outcome.
// gbarecomp::dry_run replays one concrete path and cannot take both sides of a story test, which
// town handlers make on records that ROM calls return. Port of local/android/phase1.3/t7/probes/thumb.py.
// A call to the cartridge's story-flag getter (`flag_read`) forks on its 0/1 result instead, and each
// path keeps the flags it read, so a call found on it carries the story it needs.
#pragma once
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace gsr::companion_map {
class PackExplorer {
public:
    static constexpr unsigned pack = 0x02008000u;
    using Flags = std::vector<std::pair<unsigned, bool>>; // story flag, value read on the path
    // Registers on entry to a call out of the pack; `unknown[i]`: r<i> holds no known value.
    struct Call { unsigned pc; std::array<unsigned, 4> r; std::bitset<4> unknown; Flags flags; };

    PackExplorer(std::span<const std::uint8_t> rom, std::span<const std::uint8_t> overlay) : rom(rom), ov(overlay) {}
    std::map<unsigned, std::uint8_t> known;
    unsigned flag_read = 0; // the story-flag getter (r0 flag, returns 0 or 1); 0: none known
    // Where the exit routine stores its route (the field's route slot, F10); 0: none. A path that
    // ends with a known halfword stored there reports it to the hook as a call with pc 0 and r0 that
    // route: scripted world icons store it themselves instead of calling the exit routine.
    unsigned route_slot = 0;

    template<class Hook>
    void explore(unsigned pc, unsigned arg, Hook hook, int max_steps = 400000, int max_paths = 2000) {
        Path start;
        start.R[0] = arg;
        start.R[13] = 0x03007d00u;
        start.R[14] = 1;
        start.R[15] = pc & ~1u;
        std::vector<Path> work{std::move(start)};
        // Edges taken, per story the path read: a later path under other flags takes them again.
        std::map<Flags, std::vector<std::pair<unsigned, unsigned>>> taken_edges;
        int total = 0, paths = 0;
        while (!work.empty() && total < max_steps && paths < max_paths) {
            Path p = std::move(work.back());
            work.pop_back();
            ++paths;
            for (int steps = 0;; ++steps) {
                if (++total > max_steps || steps > 60000) break;
                if (p.R[15] == 0) break;
                const unsigned at = p.R[15];
                if (at - pack >= ov.size() || at - pack + 1 >= ov.size()) {
                    auto leave = [](Path& q, unsigned r0, bool unknown) {
                        q.R[0] = r0;
                        for (int i = 0; i < 4; ++i) q.T[i] = true;
                        q.T[0] = unknown;
                        if (q.T[14]) return false;
                        q.R[15] = q.R[14] > 1 ? q.R[14] & ~1u : 0;
                        return true;
                    };
                    if (flag_read && !p.T[0] && target(at) == (flag_read & ~1u)) {
                        const unsigned flag = p.R[0] & 0xfff;
                        const auto read = std::find_if(p.flags.begin(), p.flags.end(), [&](const auto& f) { return f.first == flag; });
                        bool value = read != p.flags.end() && read->second;
                        if (read == p.flags.end()) {
                            Path q = p;
                            q.flags.push_back({flag, true});
                            if (leave(q, 1, false)) work.push_back(std::move(q));
                            p.flags.push_back({flag, false});
                        }
                        if (!leave(p, value, false)) break;
                        continue;
                    }
                    Call call{at, {p.R[0], p.R[1], p.R[2], p.R[3]}, {}, p.flags};
                    for (int i = 0; i < 4; ++i) call.unknown[i] = p.T[i];
                    hook(call);
                    if (!leave(p, scratch, true)) break;
                    continue;
                }
                unsigned taken, fall;
                const Step result = step(p, at, taken, fall);
                if (result == Step::Kill) break;
                if (result == Step::Fork) {
                    int alt = -1;
                    auto& edges = taken_edges[p.flags];
                    for (unsigned target : {taken, fall}) {
                        const std::pair edge{at, target};
                        if (std::find(edges.begin(), edges.end(), edge) != edges.end()) continue;
                        edges.push_back(edge);
                        if (alt < 0) alt = int(target);
                        else {
                            Path q = p;
                            q.R[15] = target;
                            work.push_back(std::move(q));
                        }
                    }
                    // Both edges taken before (a loop over unknown values, as Madra's door handler
                    // runs over the actors before its exit call): go on forward, which ends the loop.
                    p.R[15] = alt >= 0 ? unsigned(alt) : std::max(taken, fall);
                }
            }
            if (route_slot) {
                const auto [route, unknown] = read(p, route_slot, 2, false);
                if (!unknown && p.mem.contains(route_slot)) {
                    Call call{0, {route, 0, 0, 0}, {}, p.flags};
                    call.unknown.set().reset(0);
                    hook(call);
                }
            }
        }
    }

private:
    static constexpr unsigned scratch = 0x0203f000u;
    std::span<const std::uint8_t> rom, ov;
    struct Path {
        std::array<unsigned, 16> R{};
        std::bitset<16> T;
        bool N = false, Z = false, C = false, V = false, ft = false;
        std::map<unsigned, std::pair<std::uint8_t, bool>> mem;
        Flags flags;
    };
    enum class Step { Next, Fork, Kill };

    bool byte(const Path& p, unsigned a, std::uint8_t& v, bool& t) const {
        if (const auto it = p.mem.find(a); it != p.mem.end()) { v = it->second.first; t = it->second.second; return true; }
        t = false;
        if (a - 0x08000000u < rom.size()) { v = rom[a - 0x08000000u]; return true; }
        if (a - pack < ov.size()) { v = ov[a - pack]; return true; }
        if (const auto it = known.find(a); it != known.end()) { v = it->second; return true; }
        return false;
    }
    std::pair<unsigned, bool> read(const Path& p, unsigned a, unsigned n, bool ta) const {
        const std::pair<unsigned, bool> unknown{n == 4 ? scratch : 0u, true};
        if (ta) return unknown;
        unsigned v = 0;
        bool tainted = false;
        for (unsigned k = 0; k < n; ++k) {
            std::uint8_t b;
            bool t;
            if (!byte(p, a + k, b, t)) return unknown;
            v |= unsigned(b) << (8 * k);
            tainted |= t;
        }
        return {v, tainted};
    }
    static void write(Path& p, unsigned a, unsigned n, unsigned v, bool t, bool ta) {
        if (ta) return;
        for (unsigned k = 0; k < n; ++k) p.mem[a + k] = {std::uint8_t(v >> (8 * k)), t};
    }
    static void setnz(Path& p, unsigned v, bool t) { p.N = v >> 31; p.Z = v == 0; p.ft = t; }
    static unsigned add(Path& p, unsigned a, unsigned b, bool t, unsigned c = 0) {
        const std::uint64_t wide = std::uint64_t(a) + b + c;
        const unsigned res = unsigned(wide);
        p.N = res >> 31; p.Z = res == 0; p.C = wide >> 32; p.V = (~(a ^ b) & (a ^ res)) >> 31; p.ft = t;
        return res;
    }
    static unsigned sub(Path& p, unsigned a, unsigned b, bool t, unsigned c = 1) {
        const unsigned res = a - b - (1 - c);
        p.N = res >> 31; p.Z = res == 0; p.C = std::uint64_t(a) >= std::uint64_t(b) + (1 - c);
        p.V = ((a ^ b) & (a ^ res)) >> 31; p.ft = t;
        return res;
    }
    unsigned half(unsigned at) const { return ov[at - pack] | (ov[at - pack + 1] << 8); }
    // Where a ROM call lands past its `ldr rN,[pc,#k]; bx rN` stubs (pack veneers lead to them).
    unsigned target(unsigned at) const {
        for (int hop = 0; hop < 4; ++hop) {
            const unsigned o = at - 0x08000000u;
            if (o >= rom.size() || rom.size() - o < 4) break;
            const unsigned ldr = rom[o] | (rom[o + 1] << 8), bx = rom[o + 2] | (rom[o + 3] << 8);
            if ((ldr >> 11) != 9 || (bx & 0xff87) != 0x4700 || ((bx >> 3) & 15) != ((ldr >> 8) & 7)) break;
            const unsigned lit = ((at + 4) & ~3u) + (ldr & 255) * 4 - 0x08000000u;
            if (lit >= rom.size() || rom.size() - lit < 4) break;
            at = (rom[lit] | (rom[lit + 1] << 8) | (rom[lit + 2] << 16) | (unsigned(rom[lit + 3]) << 24)) & ~1u;
        }
        return at;
    }

    Step step(Path& p, unsigned pc, unsigned& taken, unsigned& fall) {
        auto& R = p.R;
        auto& T = p.T;
        const unsigned op = half(pc);
        unsigned next = pc + 2;
        auto load = [&](unsigned rd, unsigned a, unsigned n, bool ta) {
            const auto [v, t] = read(p, a, n, ta);
            R[rd] = v;
            T[rd] = t;
        };
        if ((op >> 11) == 3) {
            const unsigned rd = op & 7, rs = (op >> 3) & 7;
            const unsigned v = op & 0x400 ? (op >> 6) & 7 : R[(op >> 6) & 7];
            const bool t = T[rs] || (!(op & 0x400) && T[(op >> 6) & 7]);
            R[rd] = op & 0x200 ? sub(p, R[rs], v, t) : add(p, R[rs], v, t);
            T[rd] = t;
        } else if ((op >> 13) == 0) {
            const unsigned rd = op & 7, rs = (op >> 3) & 7, kind = (op >> 11) & 3;
            unsigned imm = (op >> 6) & 31, v = R[rs];
            if (kind == 0) {
                if (imm) { p.C = (v >> (32 - imm)) & 1; v <<= imm; }
            } else if (kind == 1) {
                imm = imm ? imm : 32;
                p.C = (v >> (imm - 1)) & 1;
                v = imm < 32 ? v >> imm : 0;
            } else {
                imm = imm ? imm : 32;
                p.C = (v >> (imm - 1)) & 1;
                v = unsigned(std::int32_t(v) >> std::min(imm, 31u));
            }
            R[rd] = v;
            T[rd] = T[rs];
            setnz(p, v, T[rs]);
        } else if ((op >> 13) == 1) {
            const unsigned rd = (op >> 8) & 7, imm = op & 255, k = (op >> 11) & 3;
            if (k == 0) { R[rd] = imm; T[rd] = false; setnz(p, imm, false); }
            else if (k == 1) sub(p, R[rd], imm, T[rd]);
            else if (k == 2) R[rd] = add(p, R[rd], imm, T[rd]);
            else R[rd] = sub(p, R[rd], imm, T[rd]);
        } else if ((op >> 10) == 0x10) {
            const unsigned rd = op & 7, rs = (op >> 3) & 7, k = (op >> 6) & 15;
            const unsigned a = R[rd], b = R[rs];
            bool t = T[rd] || T[rs];
            unsigned s = b & 255;
            switch (k) {
            case 0: R[rd] = a & b; break;
            case 1: R[rd] = a ^ b; break;
            case 2: R[rd] = s < 32 ? a << s : 0; break;
            case 3: R[rd] = s < 32 ? a >> s : 0; break;
            case 4: R[rd] = unsigned(std::int32_t(a) >> std::min(s, 31u)); break;
            case 5: R[rd] = add(p, a, b, t, p.C); T[rd] = t; R[15] = next; return Step::Next;
            case 6: R[rd] = sub(p, a, b, t, p.C); T[rd] = t; R[15] = next; return Step::Next;
            case 7: s = b & 31; R[rd] = s ? (a >> s) | (a << (32 - s)) : a; break;
            case 8: setnz(p, a & b, t); R[15] = next; return Step::Next;
            case 9: R[rd] = sub(p, 0, b, T[rs]); T[rd] = T[rs]; R[15] = next; return Step::Next;
            case 10: sub(p, a, b, t); R[15] = next; return Step::Next;
            case 11: add(p, a, b, t); R[15] = next; return Step::Next;
            case 12: R[rd] = a | b; break;
            case 13: R[rd] = a * b; break;
            case 14: R[rd] = a & ~b; break;
            default: R[rd] = ~b; t = T[rs]; break;
            }
            T[rd] = t;
            setnz(p, R[rd], t);
        } else if ((op >> 10) == 0x11) {
            const unsigned k = (op >> 8) & 3, rd = (op & 7) | ((op >> 4) & 8), rs = (op >> 3) & 15;
            const unsigned vs = rs != 15 ? R[rs] : pc + 4, vd = rd != 15 ? R[rd] : pc + 4;
            const bool ts = rs != 15 && T[rs], td = rd != 15 && T[rd];
            if (k == 0) {
                if (rd == 15) { if (ts) return Step::Kill; next = (vd + vs) & ~1u; }
                else { R[rd] = vd + vs; T[rd] = td || ts; }
            } else if (k == 1) sub(p, vd, vs, td || ts);
            else if (k == 2) {
                if (rd == 15) { if (ts) return Step::Kill; next = vs & ~1u; }
                else { R[rd] = vs; T[rd] = ts; }
            } else {
                if (ts) return Step::Kill;
                if (vs <= 1) next = 0;
                else if (!(vs & 1) && vs < 0x08000000u) return Step::Kill; // ARM code
                else next = vs & ~1u;
            }
        } else if ((op >> 11) == 9) {
            load((op >> 8) & 7, ((pc + 4) & ~3u) + (op & 255) * 4, 4, false);
        } else if ((op >> 12) == 5) {
            const unsigned rd = op & 7, a = R[(op >> 3) & 7] + R[(op >> 6) & 7], k = (op >> 9) & 7;
            const bool ta = T[(op >> 3) & 7] || T[(op >> 6) & 7];
            if (k < 3) write(p, a, k == 0 ? 4 : k == 1 ? 2 : 1, R[rd], T[rd], ta);
            else {
                constexpr unsigned size[] = {0, 0, 0, 1, 4, 2, 1, 2};
                load(rd, a, size[k], ta);
                if (k == 3 && (R[rd] & 0x80)) R[rd] |= 0xffffff00u;
                if (k == 7 && (R[rd] & 0x8000)) R[rd] |= 0xffff0000u;
            }
        } else if ((op >> 13) == 3) {
            const unsigned rd = op & 7, rb = (op >> 3) & 7, imm = (op >> 6) & 31;
            const bool single = op & 0x1000;
            const unsigned a = R[rb] + (single ? imm : imm * 4);
            if (op & 0x800) load(rd, a, single ? 1 : 4, T[rb]);
            else write(p, a, single ? 1 : 4, R[rd], T[rd], T[rb]);
        } else if ((op >> 12) == 8) {
            const unsigned rd = op & 7, rb = (op >> 3) & 7, a = R[rb] + ((op >> 6) & 31) * 2;
            if (op & 0x800) load(rd, a, 2, T[rb]);
            else write(p, a, 2, R[rd], T[rd], T[rb]);
        } else if ((op >> 12) == 9) {
            const unsigned rd = (op >> 8) & 7, a = R[13] + (op & 255) * 4;
            if (op & 0x800) load(rd, a, 4, false);
            else write(p, a, 4, R[rd], T[rd], false);
        } else if ((op >> 12) == 10) {
            const unsigned rd = (op >> 8) & 7;
            R[rd] = (op & 0x800 ? R[13] : (pc + 4) & ~3u) + (op & 255) * 4;
            T[rd] = false;
        } else if ((op >> 8) == 0xb0) {
            const unsigned imm = (op & 127) * 4;
            R[13] = op & 0x80 ? R[13] - imm : R[13] + imm;
        } else if ((op >> 12) == 11 && ((op >> 9) & 3) == 2) {
            if (op & 0x800) {
                for (unsigned i = 0; i < 8; ++i)
                    if (op & (1u << i)) { load(i, R[13], 4, false); R[13] += 4; }
                if (op & 0x100) {
                    const auto [v, t] = read(p, R[13], 4, false);
                    R[13] += 4;
                    if (t) return Step::Kill;
                    next = v > 1 ? v & ~1u : 0;
                }
            } else {
                if (op & 0x100) { R[13] -= 4; write(p, R[13], 4, R[14], T[14], false); }
                for (int i = 7; i >= 0; --i)
                    if (op & (1u << i)) { R[13] -= 4; write(p, R[13], 4, R[i], T[i], false); }
            }
        } else if ((op >> 12) == 12) {
            const unsigned rb = (op >> 8) & 7;
            if (T[rb]) {
                for (unsigned i = 0; i < 8; ++i)
                    if ((op & (1u << i)) && (op & 0x800)) { R[i] = scratch; T[i] = true; }
            } else {
                for (unsigned i = 0; i < 8; ++i) {
                    if (!(op & (1u << i))) continue;
                    if (op & 0x800) load(i, R[rb], 4, false);
                    else write(p, R[rb], 4, R[i], T[i], false);
                    R[rb] += 4;
                }
            }
        } else if ((op >> 12) == 13) {
            const unsigned c = (op >> 8) & 15;
            if (c >= 14) return Step::Kill;
            const unsigned target = pc + 4 + unsigned(int(std::int8_t(op & 255)) * 2);
            if (p.ft) {
                R[15] = next;
                taken = target;
                fall = next;
                return Step::Fork;
            }
            const bool N = p.N, Z = p.Z, C = p.C, V = p.V;
            const bool pass[] = {Z, !Z, C, !C, N, !N, V, !V, C && !Z, !C || Z,
                                 N == V, N != V, !Z && N == V, Z || N != V};
            if (pass[c]) next = target;
        } else if ((op >> 11) == 0x1c) {
            int off = op & 0x7ff;
            if (off & 0x400) off -= 0x800;
            next = pc + 4 + unsigned(off * 2);
        } else if ((op >> 11) == 0x1e) {
            if (pc + 4 - pack > ov.size()) return Step::Kill;
            const unsigned lo = half(pc + 2);
            if ((lo >> 11) != 0x1f) return Step::Kill;
            int off = int(((op & 0x7ff) << 12) | ((lo & 0x7ff) << 1));
            if (off & 0x400000) off -= 0x800000;
            R[14] = (pc + 4) | 1;
            T[14] = false;
            next = pc + 4 + unsigned(off);
        } else return Step::Kill;
        R[15] = next;
        return Step::Next;
    }
};
} // namespace gsr::companion_map
