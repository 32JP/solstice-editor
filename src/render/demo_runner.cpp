#include "render/demo_runner.hpp"

#include <cstdio>

#include "core/patches.hpp"

namespace sol {

namespace {
// The breakpoints the runs stop at (their addresses depend on the opened disassembly, so no case labels).
enum class Pc { Other, RoomEntry, RoomReset, Jump, Tick, PauseTick, End };
Pc pcKind(u16 a) {
    if (a == DemoRunner::kRoomEntryPc) return Pc::RoomEntry;
    if (a == DemoRunner::kRoomResetPc) return Pc::RoomReset;
    if (a == DemoRunner::kJumpPc) return Pc::Jump;
    if (a == DemoRunner::kTickPc) return Pc::Tick;
    if (a == DemoRunner::kPauseTickPc) return Pc::PauseTick;
    if (a == DemoRunner::kEndPc) return Pc::End;
    return Pc::Other;
}
}  // namespace

using namespace emu;

namespace {
// Game order (ram_buttons: $01 right ... $80 A) to the emulator's controller bits (A = $01 ... right = $80).
u8 toPad(u8 b) {
    u8 r = 0;
    for (int i = 0; i < 8; ++i)
        if (b & (1 << i)) r = static_cast<u8>(r | (0x80 >> i));
    return r;
}
std::size_t prgIndex(int bank, u16 addr) { return static_cast<std::size_t>(bank) * 0x8000u + (addr - 0x8000u); }
// Where the demo tables are in a PRG image (bank 0, or bank 4 in the expanded ROM; core/demos.hpp).
DemoSites sitesOf(const std::vector<u8>& prg) {
    Rom rom;
    rom.bytes().assign(Rom::kHeaderSize, 0);
    rom.bytes().insert(rom.bytes().end(), prg.begin(), prg.end());
    return demoSites(rom);
}
// Shadax and the room's objects as the game has them now.
DemoEvent snap(DemoEvent::Kind kind, const std::array<u8, 0x800>& ram) {
    DemoEvent e;
    e.kind = kind;
    e.x = ram[0x2D];
    e.y = ram[0x31];
    e.z = ram[0x35];
    e.room = ram[0x15];
    e.lastDir = ram[0x07B6];
    e.facing = ram[0x0740] & 0x03;
    for (int k = 0; k < 3; ++k) {
        if (!ram[static_cast<std::size_t>(0x073D + k)]) continue;  // no object in the slot (ram_obj_id): left-overs
        e.others[static_cast<std::size_t>(k * 3)] = ram[static_cast<std::size_t>(0x2E + k)];
        e.others[static_cast<std::size_t>(k * 3 + 1)] = ram[static_cast<std::size_t>(0x32 + k)];
        e.others[static_cast<std::size_t>(k * 3 + 2)] = ram[static_cast<std::size_t>(0x36 + k)];
    }
    return e;
}
}  // namespace

bool DemoRunner::init(const std::vector<u8>& ines, std::string* error) {
    ready_ = false;
    Nes nes;
    if (!nes.load(ines, error)) return false;
    removeVisibleBuild(nes.prg());
    nes.setBreakpoint(0, kDemoStartPc);
    for (int frame = 0; frame < 20000; ++frame) {
        const bool done = nes.runFrame();
        if (nes.breakpointHit()) {
            nes.clearBreakpoint();
            snapshot_ = nes;
            ready_ = true;
            return true;
        }
        if (!done) {
            if (error) *error = "emulator jammed before the first gameplay demo";
            return false;
        }
    }
    if (error) *error = "the title screen did not start a gameplay demo";
    return false;
}

std::vector<u8> DemoRunner::patched(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& input) {
    std::vector<u8> p = prg;
    if (slot < 1 || slot > kDemoCount || p.size() < 0x8000) return p;
    const auto k = static_cast<u16>(slot - 1);
    const DemoSites s = sitesOf(p);
    p[prgIndex(s.bank, static_cast<u16>(s.rooms + k))] = static_cast<u8>(room);
    p[prgIndex(s.bank, static_cast<u16>(s.exits + k))] = static_cast<u8>(exit);
    if (!input.empty() && input.size() <= static_cast<std::size_t>(s.poolEnd - s.pool)) {
        for (std::size_t i = 0; i < input.size(); ++i) p[prgIndex(s.bank, s.pool) + i] = input[i];
        p[prgIndex(s.bank, static_cast<u16>(s.ptrLo + k))] = s.pool & 0xFF;
        p[prgIndex(s.bank, static_cast<u16>(s.ptrHi + k))] = s.pool >> 8;
    }
    return p;
}

emu::Nes DemoRunner::machine(const std::vector<u8>& prg, int slot) const {
    Nes nes = snapshot_;
    if (prg.size() == nes.prg().size()) nes.prg() = prg;
    removeVisibleBuild(nes.prg());
    nes.poke(0x07A2, static_cast<u8>(slot));
    nes.setBreakpoint(0, kEndPc);
    return nes;
}

DemoRunner::Run DemoRunner::record(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& movie,
                                   int framesInRoom) const {
    Run out;
    if (!ready_) {
        out.error = "emulator not ready";
        return out;
    }
    Nes nes = snapshot_;
    const std::vector<u8> p = patched(prg, slot, room, exit, {});
    if (p.size() != nes.prg().size()) {
        out.error = "wrong PRG size";
        return out;
    }
    nes.prg() = p;
    removeVisibleBuild(nes.prg());
    nes.poke(0x07A2, static_cast<u8>(slot));
    nes.clearBreakpoint();
    for (u16 a : {kTickPc, kTickDonePc, kPauseTickPc, kPauseTickDonePc, kRoomEntryPc, kRoomResetPc}) nes.addBreakpoint(0, a);
    bool reset = false, started = false;
    std::size_t k = 0;  // movie frame
    int tail = 0;
    DemoEvent tick;
    const int limit = static_cast<int>(movie.size()) + 3000;
    for (out.frames = 0; out.frames < limit; ++out.frames) {
        const auto& ram = nes.ram();
        if (!started && reset && ram[0x21] == (framesInRoom & 0xFF)) {
            started = true;
            out.start = snap(DemoEvent::Tick, ram);
            nes.clearBreakpoint();  // the room reset is no longer needed: watch jumps instead
            for (u16 a : {kTickPc, kTickDonePc, kPauseTickPc, kPauseTickDonePc, kRoomEntryPc, kJumpPc}) nes.addBreakpoint(0, a);
        }
        const bool inMovie = !started || k < movie.size();
        nes.setButtons(started && k < movie.size() ? toPad(static_cast<u8>(movie[k] & ~0x30)) : 0);
        while (!nes.runFrame()) {
            if (!nes.breakpointHit()) {
                out.error = "emulator jammed";
                return out;
            }
            switch (pcKind(nes.breakpointAddr())) {
                case Pc::RoomEntry: out.events.push_back(snap(DemoEvent::RoomEntry, ram)); break;
                case Pc::RoomReset: reset = true; break;
                case Pc::Jump:
                    if (!out.events.empty() && out.events.back().kind == DemoEvent::Tick) out.events.back().jumped = true;
                    break;
                case Pc::Tick:
                case Pc::PauseTick:
                    tick = snap(nes.breakpointAddr() == kTickPc ? DemoEvent::Tick : DemoEvent::PauseTick, ram);
                    break;
                default: {  // the game gets the movie's buttons
                    tick.buttons = static_cast<u8>(ram[0x0A] & ~0x30);
                    nes.poke(0x0B, tick.buttons);
                    if (!out.events.empty()) {
                        out.events.push_back(tick);
                        if (inMovie) ++out.ticks;
                        else ++tail;
                    }
                }
            }
            nes.resume();
        }
        if (started) ++k;
        if (started && k > movie.size() && tail >= 2) {
            out.ok = true;
            return out;
        }
    }
    out.error = started ? "the movie did not finish" : "the room never ran " + std::to_string(framesInRoom) + " frames";
    return out;
}

DemoRunner::Run DemoRunner::play(const std::vector<u8>& prg, int slot, int maxTicks) const {
    return play(prg, slot, -1, -1, {}, maxTicks);
}

DemoRunner::Run DemoRunner::play(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& input, int maxTicks,
                                 const std::vector<DemoEvent>* stopAt) const {
    if (!ready_) {
        Run out;
        out.error = "emulator not ready";
        return out;
    }
    Nes nes = snapshot_;
    std::vector<u8> p = prg;
    const DemoSites s = sitesOf(prg);
    const bool extra = room >= 0 && input.size() > static_cast<std::size_t>(s.poolEnd - s.pool);
    if (room >= 0) p = patched(prg, slot, room, exit, extra ? std::vector<u8>{} : input);
    if (p.size() != nes.prg().size()) {
        Run out;
        out.error = "wrong PRG size";
        return out;
    }
    if (extra) {
        p[prgIndex(s.bank, static_cast<u16>(s.ptrLo + slot - 1))] = kExtraInput & 0xFF;
        p[prgIndex(s.bank, static_cast<u16>(s.ptrHi + slot - 1))] = kExtraInput >> 8;
        nes.setExtraRom(input);
    }
    nes.prg() = p;
    removeVisibleBuild(nes.prg());
    nes.poke(0x07A2, static_cast<u8>(slot));
    return playMachine(std::move(nes), maxTicks, stopAt);
}

DemoRunner::Run DemoRunner::playMachine(Nes nes, int maxTicks, const std::vector<DemoEvent>* stopAt) {
    Run out;
    std::size_t next = 0;  // in stopAt
    auto strayed = [&](const DemoEvent& e) {
        if (!stopAt) return false;
        while (next < stopAt->size() && (*stopAt)[next].kind == DemoEvent::RoomEntry) ++next;
        if (next >= stopAt->size()) return false;
        const DemoEvent& r = (*stopAt)[next++];
        return !r.samePlace(e);
    };
    nes.clearBreakpoint();
    for (u16 a : {kTickPc, kTickDonePc, kPauseTickPc, kPauseTickDonePc, kRoomEntryPc, kEndPc}) nes.addBreakpoint(0, a);
    DemoEvent tick;
    for (out.frames = 0; out.frames < maxTicks * 4; ++out.frames) {
        const auto& ram = nes.ram();
        nes.setButtons(0);
        while (!nes.runFrame()) {
            if (!nes.breakpointHit()) {
                out.error = "emulator jammed";
                return out;
            }
            switch (pcKind(nes.breakpointAddr())) {
                case Pc::RoomEntry: out.events.push_back(snap(DemoEvent::RoomEntry, ram)); break;
                case Pc::End:
                    out.ended = out.ok = true;
                    return out;
                case Pc::Tick:
                case Pc::PauseTick:
                    tick = snap(nes.breakpointAddr() == kTickPc ? DemoEvent::Tick : DemoEvent::PauseTick, ram);
                    break;
                default:
                    tick.buttons = ram[0x0B];
                    out.events.push_back(tick);
                    if (strayed(tick)) {
                        out.ok = true;
                        return out;
                    }
                    if (tick.kind == DemoEvent::Tick && tick.buttons == 0xFF) break;  // the end (not counted), RTS at $889D
                    if (++out.ticks >= maxTicks) {
                        out.ok = true;
                        return out;
                    }
            }
            nes.resume();
        }
    }
    out.ok = true;
    return out;
}

DemoRunner::Made DemoRunner::make(const std::vector<u8>& prg, int slot, int room, int exit, const Run& rec) const {
    Made out;
    std::vector<DemoEvent> ev = normalizeDemoEvents(rec.events);
    auto check = [&](const std::vector<u8>& in, std::string* text) {
        const Run test = play(prg, slot, room, exit, in, rec.ticks + 50, &rec.events);
        std::string t;
        int d = firstDifference(rec.events, test.events, rec.ticks, &t);
        if (d < 0 && !test.ended) {
            d = rec.ticks;
            t = "it does not end";
        }
        if (text) *text = t;
        return d;
    };
    out.input = compileDemo(ev, rec.ticks);
    out.difference = check(out.input, &out.differenceText);
    if (out.difference >= 0) return out;
    const std::size_t before = out.input.size();
    const std::vector<DemoEvent> recorded = ev;

    // Held A/B cut down to the ticks the game reacts to.
    {
        std::vector<DemoEvent> cut = ev;
        bool prevB = false;
        for (auto& e : cut) {
            if (e.kind == DemoEvent::RoomEntry) {
                prevB = false;
                continue;
            }
            const bool b = (e.buttons & 0x40) != 0;
            if (e.kind == DemoEvent::Tick) {
                if (b && prevB) e.buttons = static_cast<u8>(e.buttons & ~0x40);
                if ((e.buttons & 0x80) && !e.jumped) e.buttons = static_cast<u8>(e.buttons & ~0x80);
            }
            prevB = b;
        }
        // Walking into something: the direction does not move him (or anything), so no buttons.
        for (std::size_t i = 0; i + 1 < cut.size(); ++i) {
            DemoEvent& e = cut[i];
            const DemoEvent& n = cut[i + 1];
            if (e.kind != DemoEvent::Tick || n.kind != DemoEvent::Tick || !e.buttons || (e.buttons & 0xF0)) continue;
            if (n.x == e.x && n.y == e.y && n.z == e.z && n.facing == e.facing && n.others == e.others && (i == 0 || cut[i - 1].kind != DemoEvent::RoomEntry))
                e.buttons = 0;
        }
        std::vector<std::size_t> ticks;  // tick number -> event
        for (std::size_t i = 0; i < ev.size(); ++i)
            if (ev[i].kind != DemoEvent::RoomEntry) ticks.push_back(i);
        auto same = [&](int t) { return cut[ticks[static_cast<std::size_t>(t)]].buttons == ev[ticks[static_cast<std::size_t>(t)]].buttons; };
        for (int round = 0; round < 300; ++round) {
            std::vector<u8> in = compileDemo(cut, rec.ticks);
            if (in.size() >= out.input.size()) break;
            const int d = check(in, nullptr);
            if (d < 0) {
                out.input = std::move(in);
                ev = cut;
                break;
            }
            // Put back the held press that ends last before the tick where he went elsewhere.
            int t = std::min<int>(d, static_cast<int>(ticks.size()) - 1);
            while (t >= 0 && same(t)) --t;
            if (t < 0) break;
            const u8 orig = ev[ticks[static_cast<std::size_t>(t)]].buttons;
            auto restore = [&](int u) { cut[ticks[static_cast<std::size_t>(u)]].buttons = orig; };
            for (int u = t; u >= 0 && ev[ticks[static_cast<std::size_t>(u)]].buttons == orig; --u) restore(u);
            for (int u = t + 1; u < static_cast<int>(ticks.size()) && ev[ticks[static_cast<std::size_t>(u)]].buttons == orig; ++u) restore(u);
        }
        for (std::size_t i = 0; i < ev.size(); ++i) out.trimmedTicks += ev[i].buttons != recorded[i].buttons;
    }

    // Tick events by tick number, and the places that could be simpler.
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i < ev.size(); ++i)
        if (ev[i].kind != DemoEvent::RoomEntry && static_cast<int>(at.size()) < rec.ticks) at.push_back(i);
    using Change = std::vector<std::pair<std::size_t, u8>>;  // event, new buttons
    std::vector<Change> changes;
    for (std::size_t t = 0; t < at.size();) {
        const u8 v = ev[at[t]].buttons;
        std::size_t e = t + 1;
        while (e < at.size() && ev[at[e]].buttons == v && at[e] == at[e - 1] + 1) ++e;  // a run: same buttons, no room entry
        if ((v & 0xC0) && ev[at[t]].kind == DemoEvent::Tick) {
            if (e - t >= 2) {
                Change c;
                for (std::size_t k = t + 1; k < e; ++k) c.push_back({at[k], static_cast<u8>(v & 0x0F)});
                changes.push_back(c);
            } else if (e < at.size() && at[e] == at[e - 1] + 1 && ev[at[e]].buttons == 0) {
                changes.push_back({{at[e], v}});
            }
        }
        t = e;
    }
    auto apply = [&](std::vector<DemoEvent> base, const Change& c) {
        for (const auto& [i, b] : c) base[i].buttons = b;
        return base;
    };
    // One at a time; only those that make the input shorter are played.
    for (const auto& c : changes) {
        std::vector<DemoEvent> tryEv = apply(ev, c);
        std::vector<u8> in = compileDemo(tryEv, rec.ticks);
        if (in.size() >= out.input.size() || check(in, nullptr) >= 0) continue;
        ev = std::move(tryEv);
        out.input = std::move(in);
        ++out.simplified;
    }
    out.bytesSaved = static_cast<int>(before - out.input.size());
    return out;
}

int firstDifference(const std::vector<DemoEvent>& ref, const std::vector<DemoEvent>& test, int ticks, std::string* what) {
    std::size_t i = 0, j = 0;
    int tick = 0;
    auto skipEntries = [](const std::vector<DemoEvent>& v, std::size_t& n) {
        int c = 0;
        while (n < v.size() && v[n].kind == DemoEvent::RoomEntry) ++n, ++c;
        return c;
    };
    char buf[160];
    for (; tick < ticks; ++tick, ++i, ++j) {
        const int ea = skipEntries(ref, i), eb = skipEntries(test, j);
        if (j >= test.size()) {
            if (what) *what = "the demo ended early";
            return tick;
        }
        if (i >= ref.size()) return -1;
        const DemoEvent &a = ref[i], &b = test[j];
        if (ea != eb || !a.samePlace(b)) {
            if (what) {
                std::snprintf(buf, sizeof buf, "room $%02X X $%02X Y $%02X Z $%02X, should be room $%02X X $%02X Y $%02X Z $%02X%s", b.room, b.x, b.y,
                              b.z, a.room, a.x, a.y, a.z, ea != eb ? " (room entries differ)" : "");
                if (a.x == b.x && a.y == b.y && a.z == b.z && a.room == b.room)
                    std::snprintf(buf, sizeof buf, "Shadax is in the same place but %s", a.facing != b.facing ? "faces another way" : "an object is somewhere else");
                *what = buf;
            }
            return tick;
        }
    }
    return -1;
}

}  // namespace sol
