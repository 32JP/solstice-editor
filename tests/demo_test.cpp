// Gameplay demos: the demo player model (core/demos.hpp) against the game, and .fm2 movies made into demos.
// Usage: demo_test <rom> [movie.fm2 room exit]...
#include <cstdio>
#include <cstdlib>
#include <string>

#include "app/document.hpp"
#include "core/fm2.hpp"
#include "render/demo_runner.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

static void print(const std::vector<u8>& in) {
    for (std::size_t i = 0; i < in.size(); i += 2) {
        if (in[i] == 0xFF) {
            std::printf("    FF\n");
            break;
        }
        std::printf("    %02X %02X  %s\n", in[i], in[i + 1], describeDemoCommand(in[i], in[i + 1]).c_str());
    }
}

// The recorded ticks made into commands must give the game the same buttons, and so the same demo.
static void roundTrip(const DemoRunner& dr, const std::vector<u8>& prg, int slot, int room, int exit, const DemoRunner::Run& ref,
                      const char* what, bool show) {
    const std::vector<u8> in = compileDemo(ref.events, ref.ticks);
    std::vector<u8> sim;
    const int end = simulateDemo(in, ref.events, ref.ticks, &sim);
    const auto norm = normalizeDemoEvents(ref.events);
    std::vector<u8> want;
    for (const auto& e : norm)
        if (e.kind != DemoEvent::RoomEntry && static_cast<int>(want.size()) < ref.ticks) want.push_back(e.buttons);
    int bad = -1;
    for (std::size_t i = 0; i < want.size() && bad < 0; ++i)
        if (i >= sim.size() || sim[i] != want[i]) bad = static_cast<int>(i);
    const DemoRunner::Run test = dr.play(prg, slot, room, exit, in, ref.ticks + 50);
    std::string diff;
    const int d = firstDifference(ref.events, test.events, ref.ticks, &diff);
    std::printf("%-28s %4d ticks, %3zu bytes, model %s (ends tick %d), game %s %s\n", what, ref.ticks, in.size(),
                bad < 0 ? "same" : ("differs at tick " + std::to_string(bad)).c_str(), end, d < 0 ? "same" : ("differs at tick " + std::to_string(d) + ":").c_str(),
                diff.c_str());
    CHECK(bad < 0 && end == ref.ticks && d < 0 && test.ended);
    if (show) print(in);
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    std::string err;
    DemoRunner dr;
    if (!doc.open(argv[1], &err) || !dr.init(doc.baseRom().bytes(), &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    const std::vector<u8> prg = doc.builtPrg();
    const Demos& d = doc.bank().demos;
    CHECK(d.loaded);

    // The original demos: the model gives what the game gave, and recompiled they play the same.
    for (int slot = 1; slot <= 6; ++slot) {
        const auto k = static_cast<std::size_t>(slot - 1);
        const DemoRunner::Run r = dr.play(prg, slot);
        CHECK(r.ok && r.ended);
        std::vector<u8> sim;
        const int end = simulateDemo(d.inputs[static_cast<std::size_t>(d.inputOf[k])], r.events, r.ticks, &sim);
        int bad = -1;
        int t = 0;
        for (const auto& e : r.events)
            if (e.kind != DemoEvent::RoomEntry) {
                if (bad < 0 && t < r.ticks && (static_cast<std::size_t>(t) >= sim.size() || sim[static_cast<std::size_t>(t)] != e.buttons)) bad = t;
                ++t;
            }
        char what[64];
        std::snprintf(what, sizeof what, "original demo %d (room $%02X)", slot, d.room[k]);
        std::printf("%-28s model %s, ends tick %d of %d\n", what, bad < 0 ? "same" : ("differs at tick " + std::to_string(bad)).c_str(), end, r.ticks);
        CHECK(bad < 0 && end == r.ticks);
        DemoRunner::Run ref = r;
        roundTrip(dr, prg, slot, d.room[k], d.exit[k], ref, "  recompiled", false);
    }

    // On the title screen the demos follow each other (6, 1, 2, ...): each plays as it does from the
    // first demo's start, so what the editor shows is what the title screen shows.
    {
        emu::Nes n = dr.machine(prg, 6);
        n.setBreakpoint(0, DemoRunner::kDemoStartPc);
        n.resume();
        for (int slot = 1; slot <= 3; ++slot) {
            int frames = 0;
            while (frames < 60000 && !n.breakpointHit()) {
                n.setButtons(0);
                if (n.runFrame()) ++frames;
            }
            CHECK(n.breakpointHit());
            emu::Nes at = n;
            const int next = n.ram()[0x07A2];  // set at $80AE
            const DemoRunner::Run a = DemoRunner::playMachine(at), b = dr.play(prg, next);
            std::string what;
            const int d = firstDifference(b.events, a.events, b.ticks, &what);
            std::printf("demo %d after demo %d: %s %s\n", next, next == 1 ? 6 : next - 1, d < 0 ? "same" : ("differs at tick " + std::to_string(d)).c_str(),
                        what.c_str());
            CHECK(d < 0);
            n.resume();
        }
    }

    // Movies.
    for (int i = 2; i + 2 < argc; i += 3) {
        Fm2Movie m;
        CHECK(readFm2(argv[i], m, &err));
        const int room = static_cast<int>(std::strtol(argv[i + 1], nullptr, 16)), exit = std::atoi(argv[i + 2]);
        std::printf("%s: %zu frames, savestate %d, room $%02X exit %d at %d,%d,%d, %d frames in the room\n", argv[i], m.frames.size(),
                    m.fromSavestate, m.room(), m.exit(), m.x(), m.y(), m.z(), m.framesInRoom());
        CHECK(m.room() == room && m.exit() == exit);
        const DemoRunner::Run ref = dr.record(prg, 6, room, exit, m.frames, m.framesInRoom());
        std::printf("  recorded: %s %s, %d ticks, starts at %d,%d,%d\n", ref.ok ? "ok" : "FAILED", ref.error.c_str(), ref.ticks, ref.start.x,
                    ref.start.y, ref.start.z);
        CHECK(ref.ok);
        CHECK(ref.start.x == m.x() && ref.start.y == m.y() && ref.start.z == m.z());
        roundTrip(dr, prg, 6, room, exit, ref, "  as a demo", false);
        const DemoRunner::Made made = dr.make(prg, 6, room, exit, ref);
        std::printf("  simplified: %zu bytes (%d held A/B ticks cut, %d places, %d bytes saved), %s\n", made.input.size(), made.trimmedTicks,
                    made.simplified, made.bytesSaved, made.difference < 0 ? "same path" : made.differenceText.c_str());
        CHECK(made.difference < 0);
        print(made.input);
        if (made.input.size() > 180) continue;  // too long to save next to demo 1
        // Into the ROM as the editor does it (demos 2 and 3 repeat demo 1 to make room), saved, played from the title screen.
        Document copy;
        CHECK(copy.open(argv[1], &err));
        copy.beginChange();
        Demos& cd = copy.bank().demos;
        repeatDemo(cd, 2, 1);
        repeatDemo(cd, 3, 1);
        setDemoInput(cd, 6, made.input);
        cd.room[5] = static_cast<u8>(room);
        cd.exit[5] = static_cast<u8>(exit);
        std::string notice;
        CHECK(cd.bytesUsed() <= kDemoPoolSize && copy.rebuild(&err, &notice));
        const std::string saved = std::string(argv[i]) + ".test.nes";
        CHECK(copy.saveRom(saved, &err));
        Document again;
        CHECK(again.open(saved, &err));
        std::remove(saved.c_str());
        CHECK(again.bank().demos == cd);
        const DemoRunner::Run fromRom = dr.play(again.builtPrg(), 6);
        std::string what;
        const int diff = firstDifference(ref.events, fromRom.events, ref.ticks, &what);
        std::printf("  saved ROM, demo 6: %s %s\n", diff < 0 ? "same path" : ("differs at tick " + std::to_string(diff)).c_str(), what.c_str());
        CHECK(diff < 0 && fromRom.ended);
    }
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
