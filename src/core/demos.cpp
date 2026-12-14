#include "core/demos.hpp"

#include <cstdio>
#include <map>

#include "core/expand.hpp"

namespace sol {

namespace {
// sub_BA8F_start_demo must read the tables from where they are expected, or they have been moved. (In the expanded
// ROM the code is the expanded ROM's, which tablesInBank4() checks.)
bool codeLooksOriginal(const Rom& rom) {
    if (tablesInBank4(rom)) return true;
    auto loads = [&](u16 originalPc, u16 table) {  // LDA table-1,X
        const u16 pc = addrOfVerified(0, originalPc);
        return rom.read(0, pc) == 0xBD && rom.read16(0, static_cast<u16>(pc + 1)) == static_cast<u16>(table - 1);
    };
    return loads(0xBA92, kDemoRooms) && loads(0xBA97, kDemoExits) && loads(0xBAA0, kDemoPtrLo) && loads(0xBAA5, kDemoPtrHi);
}
}  // namespace

DemoSites demoSites(const Rom& rom) {
    if (tablesInBank4(rom)) {
        const int b = kTablesBank;
        return {b, addrOf(b, kBank4DemoRooms), addrOf(b, kBank4DemoExits), addrOf(b, kBank4DemoPtrLo), addrOf(b, kBank4DemoPtrHi),
                addrOf(b, kBank4DemoPool), endOf(b, kBank4DemoPoolEnd)};
    }
    return {0, kDemoRooms, kDemoExits, kDemoPtrLo, kDemoPtrHi, kDemoPoolStart, kDemoPoolEnd};
}

int demoPoolSize(const Rom& rom) {
    const DemoSites s = demoSites(rom);
    return s.poolEnd - s.pool;
}

int Demos::bytesUsed() const {
    std::vector<bool> used(inputs.size(), false);
    for (int i : inputOf) used[static_cast<std::size_t>(i)] = true;
    int n = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i)
        if (used[i]) n += static_cast<int>(inputs[i].size());
    return n;
}

Demos readDemos(const Rom& rom) {
    Demos d;
    if (!codeLooksOriginal(rom)) return d;
    const DemoSites s = demoSites(rom);
    std::map<u16, int> at;
    for (int i = 0; i < kDemoCount; ++i) {
        const auto k = static_cast<std::size_t>(i);
        d.room[k] = rom.read(s.bank, static_cast<u16>(s.rooms + i));
        d.exit[k] = rom.read(s.bank, static_cast<u16>(s.exits + i));
        const u16 addr = static_cast<u16>(rom.read(s.bank, static_cast<u16>(s.ptrLo + i)) |
                                          (rom.read(s.bank, static_cast<u16>(s.ptrHi + i)) << 8));
        if (addr < s.pool || addr >= s.poolEnd) return Demos{};
        auto it = at.find(addr);
        if (it == at.end()) {
            std::vector<u8> in;
            u16 a = addr;
            for (; a < s.poolEnd && rom.read(s.bank, a) != 0xFF; a = static_cast<u16>(a + 2)) {
                in.push_back(rom.read(s.bank, a));
                in.push_back(rom.read(s.bank, static_cast<u16>(a + 1)));
            }
            if (a >= s.poolEnd) return Demos{};
            in.push_back(0xFF);
            it = at.emplace(addr, static_cast<int>(d.inputs.size())).first;
            d.inputs.push_back(std::move(in));
        }
        d.inputOf[k] = it->second;
    }
    d.poolSize = demoPoolSize(rom);
    d.loaded = true;
    return d;
}

bool writeDemos(Rom& rom, const Demos& d, std::string* error) {
    if (!d.loaded) return true;
    if (d.bytesUsed() > demoPoolSize(rom)) {
        if (error)
            *error = "gameplay demos need " + std::to_string(d.bytesUsed()) + " bytes but only " +
                     std::to_string(demoPoolSize(rom)) + " are available";
        return false;
    }
    const DemoSites s = demoSites(rom);
    std::vector<int> addrOf(d.inputs.size(), -1);  // in order of first use: the original packs back byte for byte
    u16 cursor = s.pool;
    for (int i = 0; i < kDemoCount; ++i) {
        const auto k = static_cast<std::size_t>(i);
        const auto body = static_cast<std::size_t>(d.inputOf[k]);
        if (addrOf[body] < 0) {
            addrOf[body] = cursor;
            for (u8 v : d.inputs[body]) rom.write(s.bank, cursor++, v);
        }
        rom.write(s.bank, static_cast<u16>(s.rooms + i), d.room[k]);
        rom.write(s.bank, static_cast<u16>(s.exits + i), d.exit[k]);
        rom.write(s.bank, static_cast<u16>(s.ptrLo + i), static_cast<u8>(addrOf[body] & 0xFF));
        rom.write(s.bank, static_cast<u16>(s.ptrHi + i), static_cast<u8>(addrOf[body] >> 8));
    }
    while (cursor < s.poolEnd) rom.write(s.bank, cursor++, 0xFF);
    return true;
}

// --- Demo input from a recording -----------------------------------------------------------------

namespace {
constexpr u8 kWait = 0xFE, kEnd = 0xFF;
bool isWalk(u8 v) { return v != 0 && !(v & 0xF0); }
u8 axisOf(u8 v, const DemoEvent& e) { return (v & 0x03) ? e.y : e.x; }  // what a direction is checked against
}  // namespace

std::vector<DemoEvent> normalizeDemoEvents(std::vector<DemoEvent> ev) {
    for (auto& e : ev) {
        if (e.kind == DemoEvent::RoomEntry) {
            e.buttons = 0;
            continue;
        }
        u8 b = static_cast<u8>(e.buttons & ~0x30);  // Start ends a demo, Select opens the menu
        if (e.kind == DemoEvent::PauseTick) {
            e.buttons = static_cast<u8>(b & 0x80);  // the message waits for A (sub at $8AF4)
            continue;
        }
        const u8 dirs = b & 0x0F;
        if ((dirs & 0x03) && (dirs & 0x0C)) {  // sub_A3E2: the last direction if still held, else left/right
            u8 keep = (dirs & e.lastDir) ? static_cast<u8>(dirs & e.lastDir) : static_cast<u8>(dirs & 0x03);
            keep = static_cast<u8>(keep & -keep);  // right before left, down before up (the order it tests them)
            b = static_cast<u8>((b & 0xC0) | keep);
        } else if ((dirs & 0x03) == 0x03 || (dirs & 0x0C) == 0x0C) {
            b = static_cast<u8>((b & 0xC0) | (dirs & -dirs));
        }
        e.buttons = b;
    }
    return ev;
}

std::vector<u8> compileDemo(const std::vector<DemoEvent>& events, int ticks) {
    const std::vector<DemoEvent> ev = normalizeDemoEvents(events);
    std::vector<DemoEvent> tk;  // tick events (also those after `ticks`, for positions)
    std::vector<int> entriesBefore;
    int pending = 0;
    for (const auto& e : ev) {
        if (e.kind == DemoEvent::RoomEntry) {
            ++pending;
            continue;
        }
        tk.push_back(e);
        entriesBefore.push_back(pending);
        pending = 0;
        if (static_cast<int>(tk.size()) > ticks + 1) break;
    }
    if (static_cast<int>(tk.size()) <= ticks) {  // no tick after the last one: he stays where he is
        entriesBefore.resize(static_cast<std::size_t>(ticks) + 1, 0);
        entriesBefore[static_cast<std::size_t>(ticks)] = pending;
        DemoEvent last = tk.empty() ? DemoEvent{} : tk.back();
        last.buttons = 0;
        tk.resize(static_cast<std::size_t>(ticks) + 1, last);
    }
    auto at = [&](int t) -> const DemoEvent& { return tk[static_cast<std::size_t>(t)]; };

    struct Item {
        enum Kind { Entry, Run, End } kind;
        u8 v = 0;
        int s = 0, e = 0;  // ticks [s, e)
    };
    std::vector<Item> items;
    for (int t = 0; t <= ticks; ++t) {
        for (int k = 0; k < entriesBefore[static_cast<std::size_t>(t)]; ++k) items.push_back({Item::Entry, 0, t, t});
        if (t == ticks) break;
        const u8 v = at(t).buttons;
        if (!items.empty() && items.back().kind == Item::Run && items.back().v == v && items.back().e == t) items.back().e = t + 1;
        else items.push_back({Item::Run, v, t, t + 1});
    }
    items.push_back({Item::End, 0, ticks, ticks});

    std::vector<u8> out = {kWait, 0x01};  // read when the demo starts (sub_BA8F_start_demo)
    auto emit = [&](u8 a, u8 b) {
        out.push_back(a);
        out.push_back(b);
    };
    auto waits = [&](int n) {  // n ticks: the counts add up
        while (n > 0) {
            const int m = n < 255 ? n : 255;
            emit(kWait, static_cast<u8>(m));
            n -= m;
        }
    };
    // How a run's first command is read: on its first tick, at the room entry just before it, or
    // (a wait only) on the last tick of the run before it.
    enum class In { Tick, Entry, Early } in = In::Tick;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        if (it.kind == Item::End) {
            emit(kEnd, 0x00);
            out.pop_back();  // a single $FF
            break;
        }
        const Item& nx = items[i + 1];
        if (it.kind == Item::Entry) {
            if (nx.kind == Item::Run && (isWalk(nx.v) || nx.v == 0)) {
                in = In::Entry;
            } else {
                emit(kWait, 0x01);  // the next command is read on the next tick
                in = In::Tick;
            }
            continue;
        }
        const int s = it.s, e = it.e, len = e - s;
        const bool nextWait = nx.kind == Item::Run && nx.v == 0 && nx.e - nx.s + 1 <= 255;
        bool early = false;
        if (nextWait && isWalk(it.v)) early = in == In::Entry || len >= 2;
        if (nextWait && (it.v & 0xF0)) early = len >= 2;
        if (isWalk(it.v)) {
            const int from = in == In::Entry ? s : s + 1;  // first tick that checks the coordinate
            if (nx.kind == Item::Entry) {  // walks out of the room: any coordinate he does not pass
                const int dir = (it.v & 0x05) ? 2 : -2;
                u8 t = static_cast<u8>(axisOf(it.v, at(e - 1)) + dir);
                for (bool hit = true; hit;) {
                    hit = false;
                    for (int j = from; j < e; ++j) hit = hit || axisOf(it.v, at(j)) == t;
                    if (hit) t = static_cast<u8>(t + dir);
                }
                emit(it.v, t);
            } else {
                const int x = early ? e - 1 : e;  // tick that reads the next command
                const u8 target = axisOf(it.v, at(x));
                for (int f = from;;) {
                    int j = f;
                    while (j < x && axisOf(it.v, at(j)) != target) ++j;
                    emit(it.v, target);  // ends on tick j (he got there early: blocked, or pushed back)
                    if (j >= x) break;
                    f = j + 1;
                }
            }
        } else if (it.v & 0xF0) {  // buttons: one command per tick
            emit(it.v, 0x00);
            for (int k = early ? len - 2 : len - 1; k > 0; --k) emit(it.v, 0x00);
        } else {  // no buttons
            if (in == In::Entry) {
                if (len + 1 <= 255) {
                    emit(kWait, static_cast<u8>(len + 1));
                } else {
                    emit(0x00, at(s).x);  // read again on tick s: the waits then give nothing
                    waits(len);
                }
            } else if (in == In::Tick) {
                if (len == 1) {
                    emit(0x00, nx.kind == Item::Entry ? 0x00 : at(e).x);
                } else {
                    emit(0x00, at(s + 1).x);
                    waits(len - 1);
                }
            }
        }
        if (early) emit(kWait, static_cast<u8>(nx.e - nx.s + 1));
        in = early ? In::Early : In::Tick;
    }
    return out;
}

int simulateDemo(const std::vector<u8>& input, const std::vector<DemoEvent>& ev, int ticks, std::vector<u8>* buttons) {
    std::size_t p = 0;
    u8 cur = 0x5A, target = 0, count = 0;  // cur: left over from the previous demo, never to be given
    bool broken = false;
    auto fetch = [&]() -> u8 {
        if (p >= input.size()) {
            broken = true;
            return 0;
        }
        const u8 c = input[p];
        const u8 a = p + 1 < input.size() ? input[p + 1] : 0;
        p += 2;
        if (c == kWait) count = a;
        else {
            cur = c;
            target = a;
        }
        return cur;
    };
    fetch();
    int tick = 0;
    for (const auto& e : ev) {
        if (e.kind == DemoEvent::RoomEntry) {
            fetch();
            continue;
        }
        u8 b;
        if (count) b = --count ? 0 : fetch();
        else if (cur & 0xF0) b = fetch();
        else if (axisOf(cur, e) == target) b = fetch();
        else b = cur;
        if (broken) return -1;
        if (b == kEnd) return tick;
        if (buttons && tick < ticks) buttons->push_back(b);
        ++tick;
    }
    return -1;
}

std::string describeDemoCommand(u8 cmd, u8 arg) {
    char buf[96];
    if (cmd == kWait) {
        std::snprintf(buf, sizeof buf, "wait %d tick%s", arg, arg == 1 ? "" : "s");
        return buf;
    }
    if (cmd == kEnd) return "end";
    static const char* const dirs[4] = {"right", "left", "down", "up"};
    const char* dir = nullptr;
    for (int k = 0; k < 4; ++k)
        if (cmd & (1 << k)) dir = dir ? "(several)" : dirs[k];
    const char axis = (cmd & 0x03) ? 'Y' : 'X';
    if (cmd & 0xF0) {
        std::string s = (cmd & 0x80) && (cmd & 0x40) ? "jump + use" : (cmd & 0x80) ? "jump (A)" : (cmd & 0x40) ? "use (B)" : "";
        if (cmd & 0x30) s += std::string(s.empty() ? "" : " + ") + ((cmd & 0x10) ? "Start" : "Select");
        if (dir) s += std::string(" while walking ") + dir;
        return s + " (1 tick)";
    }
    if (!dir) std::snprintf(buf, sizeof buf, "no buttons until X = $%02X", arg);
    else std::snprintf(buf, sizeof buf, "walk %s until %c = $%02X", dir, axis, arg);
    return buf;
}

// Slot k's input becomes `input`. Shared input data is split, unless only the unused demo 7 shares it.
void setDemoInput(Demos& d, int slot, const std::vector<u8>& input) {
    const auto k = static_cast<std::size_t>(slot - 1);
    const int idx = d.inputOf[k];
    bool sharedWithPlayed = false;
    for (int j = 0; j < kDemoCount; ++j)
        if (j != slot - 1 && j != 6 && d.inputOf[static_cast<std::size_t>(j)] == idx) sharedWithPlayed = true;
    if (sharedWithPlayed) {
        d.inputOf[k] = static_cast<int>(d.inputs.size());
        d.inputs.push_back(input);
    } else {
        d.inputs[static_cast<std::size_t>(idx)] = input;
    }
    pruneDemoInputs(d);
}

// Leaves out input data no demo uses.
void pruneDemoInputs(Demos& d) {
    std::vector<int> remap(d.inputs.size(), -1);
    std::vector<std::vector<u8>> kept;
    for (auto& i : d.inputOf) {
        auto& r = remap[static_cast<std::size_t>(i)];
        if (r < 0) {
            r = static_cast<int>(kept.size());
            kept.push_back(d.inputs[static_cast<std::size_t>(i)]);
        }
        i = r;
    }
    d.inputs = std::move(kept);
}

void repeatDemo(Demos& d, int slot, int other) {
    const auto k = static_cast<std::size_t>(slot - 1), o = static_cast<std::size_t>(other - 1);
    d.room[k] = d.room[o];
    d.exit[k] = d.exit[o];
    d.inputOf[k] = d.inputOf[o];
    pruneDemoInputs(d);
}

void clearDemos(Demos& d) {
    if (!d.loaded) return;
    d.room.fill(0x00);
    d.exit.fill(0x01);
    d.inputs.assign(kDemoCount, {0xFE, 0x01, 0xFE, 0x40, 0xFF});
    for (int i = 0; i < kDemoCount; ++i) d.inputOf[static_cast<std::size_t>(i)] = i;
}

}  // namespace sol
