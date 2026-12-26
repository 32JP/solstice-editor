// Completion rate (core/completion.hpp, Tools > Extras > Completion rate): which rooms and items count, the values that
// make 100%, and what the game itself shows for them on the pause menu and the game over screen.
//   completion_test <rom> <work folder>
#include <algorithm>
#include <cstdio>
#include <future>
#include <string>
#include <vector>

#include "app/document.hpp"
#include "core/completion.hpp"
#include "core/objects.hpp"
#include "core/patches.hpp"
#include "emu/nes.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

constexpr u16 kMainLoop = 0x884A;
constexpr std::size_t kLives = 0x789, kDying = 0x783, kDemo = 0x7A2, kRooms = 0x356, kHundreds = 0x37B, kDecimals = 0x380;

struct Game {
    emu::Nes nes;

    u8 ram(std::size_t a) const { return nes.ram()[a]; }
    bool toMainLoop(int maxFrames, bool tapStart) {
        nes.clearBreakpoint();
        nes.addBreakpoint(0, kMainLoop);
        nes.resume();
        bool hit = false;
        for (int f = 0; f < maxFrames && !hit; ++f) {
            nes.setButtons(tapStart && f % 40 < 4 ? emu::kStart : 0);
            nes.runFrame();
            hit = nes.breakpointHit();
        }
        nes.clearBreakpoint();
        nes.resume();
        return hit;
    }
    void frames(int n, u8 buttons = 0) {
        nes.setButtons(buttons);
        for (int i = 0; i < n; ++i) nes.runFrame();
    }
    // Into a new game (not one of the title screen's demos).
    bool start(const Rom& rom) {
        std::string err;
        if (!nes.load(rom.bytes(), &err)) return false;
        for (int i = 0; i < 4000; ++i) {
            if (!toMainLoop(6000, true)) return false;
            if (ram(kDemo) == 0) {
                frames(30);
                return toMainLoop(10, false);
            }
            frames(7, i % 4 == 0 ? emu::kStart : 0);
        }
        return false;
    }
    int flagsSet(std::size_t chr, int bytes) const {
        int n = 0;
        for (int i = 0; i < bytes; ++i) n += __builtin_popcount(nes.ppu().chr[chr + static_cast<std::size_t>(i)]);
        return n;
    }
    // The visited and picked-up bits, as the game sets them.
    void collect(const std::vector<int>& rooms, const std::vector<u8>& items) {
        auto& chr = nes.ppu().chr;
        std::fill_n(chr.begin() + 0x1FC8, 8, u8{0});
        std::fill_n(chr.begin() + 0x1FD0, 32, u8{0});
        for (int r : rooms) chr[0x1FD0 + static_cast<std::size_t>(r / 8)] |= static_cast<u8>(0x80 >> (r % 8));
        for (u8 i : items) chr[0x1FC8 + static_cast<std::size_t>((i - 0xC0) / 8)] |= static_cast<u8>(0x80 >> (i % 8));
    }
    // Opens the pause menu.
    bool pause() {
        nes.poke(static_cast<u16>(kDecimals), 0xEE);
        frames(4, emu::kSelect);
        for (int f = 0; f < 300 && ram(kDecimals) == 0xEE; ++f) frames(1);
        frames(60);  // that was the menu's text being copied; the numbers follow
        return ram(kDecimals) != 0xEE;
    }
    // Digits are tiles: 1 = "0". The hundreds are "1" or blank.
    static int digit(u8 tile) { return tile ? tile - 1 : 0; }
    int rate() const {
        return (ram(kHundreds) == 2 ? 10000 : 0) + digit(ram(0x37C)) * 1000 + digit(ram(0x37D)) * 100 + digit(ram(0x37F)) * 10 + digit(ram(kDecimals));
    }
    int rooms() const { return digit(ram(kRooms)) * 100 + digit(ram(kRooms + 1)) * 10 + digit(ram(kRooms + 2)); }
};

// What the game's pause menu says after visiting `rooms` and picking up `items`.
int gameRate(const Game& started, const std::vector<int>& rooms, const std::vector<u8>& items) {
    Game g = started;
    g.collect(rooms, items);
    if (!g.pause()) return -1;
    return g.rooms() == static_cast<int>(rooms.size()) ? g.rate() : -2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string err, notice;
    Document doc;
    if (!doc.open(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const Rom rom = doc.baseRom();

    // --- the original: 252 rooms (not $A2) and 52 items (two hats are not placed) are 512 points -------------------
    CHECK(newGameRoom(rom) == 0);
    const GameExtras original = doc.bank().extras;
    CHECK(original.completionOk && original.itemPoints == 5 && original.fullPoints == 512);
    const CompletionStats all = completionStats(doc.bank(), 0);
    std::printf("original: %zu rooms, %zu items, %d points\n", all.rooms.size(), all.items.size(), all.points(5));
    CHECK(all.rooms.size() == 252 && all.items.size() == 52 && all.points(5) == 512);
    CHECK(all.shared == std::vector<int>{0xA2} && all.stray.empty() && all.placeholders.empty());
    CHECK(all.itemsNotPlaced.size() == 2 && all.itemsOutOfReach.empty());
    for (u8 i : all.itemsNotPlaced) CHECK(i >= 0xC0 && i <= 0xCF);
    {
        GameExtras e = original;
        setFullCompletion(e, all);
        CHECK(e == original);
        Rom again = rom;
        CHECK(writeExtras(again, e, &err) && again.bytes() == rom.bytes());
    }

    // --- the math ------------------------------------------------------------------------------------------------
    CHECK(completionRate(512, 512) == 10000 && completionRate(513, 512) == 10019 && completionRate(1, 512) == 19);
    CHECK(completionReadable(563, 512) && !completionReadable(564, 512) && !completionReadable(656, 655));
    for (int n = 1; n <= kMaxCompletionPoints; ++n) CHECK(completionRate(n, n) == 10000);

    // --- edited rooms ----------------------------------------------------------------------------------------------
    {
        RoomBank b = doc.bank();
        // $A2 gets its own data: still not linked to anything.
        b.rooms.push_back(b.room(0xA2));
        b.idToRoom[0xA2] = static_cast<int>(b.rooms.size()) - 1;
        CompletionStats s = completionStats(b, 0);
        CHECK(s.rooms.size() == 252 && s.shared.empty() && s.stray == std::vector<int>{0xA2});
        // The two hats only in the stray room: not counted. Then an exit leads there.
        b.room(0xA2).sprites = {Sprite{all.itemsNotPlaced[0], 0x55, 0, {0x28, 0x18}}, Sprite{all.itemsNotPlaced[1], 0x33, 0, {0x28, 0x18}}};
        s = completionStats(b, 0);
        CHECK(s.items.size() == 52 && s.itemsOutOfReach == all.itemsNotPlaced);
        b.room(0).exits[static_cast<std::size_t>(ExitSide::Hole)] = Exit{true, 0, 0xA2};
        s = completionStats(b, 0);
        CHECK(s.rooms.size() == 253 && s.items.size() == 54 && s.points(5) == 523);
        // An item placed twice counts once.
        b.room(0xA2).sprites.push_back(b.room(0xA2).sprites[0]);
        CHECK(completionStats(b, 0).items.size() == 54);
        // Teleporters: only with a teleporter block and a pair.
        b = doc.bank();
        const TeleporterEntry from = b.teleporters.entries.at(0), to = b.teleporters.entries.at(1);
        for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
            for (Exit& e : b.room(id).exits)
                if (e.present && e.destination == to.room) e.present = false;
        const std::size_t with = completionStats(b, 0).rooms.size();
        CHECK(with == 252);
        b.teleporters.entries.clear();
        s = completionStats(b, 0);
        CHECK(s.rooms.size() < 252 && std::count(s.stray.begin(), s.stray.end(), to.room) == 1);
        std::printf("teleporter from $%02X to $%02X: %zu rooms without it\n", from.room, to.room, s.rooms.size());
        // Too many points for the game's 16-bit math: fewer per item.
        GameExtras e = original;
        e.itemPoints = 50;
        setFullCompletion(e, all);
        CHECK(e.itemPoints == 7 && e.fullPoints == 252 + 52 * 7);
        // Everything cleared: only the starting room.
        b = doc.bank();
        b.clearAll();
        s = completionStats(b, 0);
        CHECK(s.rooms == std::vector<int>{0} && s.items.empty() && s.placeholders.size() == RoomBankLayout::kRoomCount - 1);
        setFullCompletion(e = original, s);
        CHECK(e.fullPoints == 1);
    }

    // --- in the game -----------------------------------------------------------------------------------------------
    std::vector<int> manyRooms = all.rooms;
    std::vector<u8> manyItems = all.items;
    manyRooms.insert(manyRooms.end(), {0xA2});
    manyItems.insert(manyItems.end(), all.itemsNotPlaced.begin(), all.itemsNotPlaced.end());
    struct Values {
        int itemPoints, fullPoints;
    };
    struct Case {
        int points, got;
    };
    struct Played {
        Values v;
        bool started = false, fresh = false;
        std::vector<Case> cases;
    };
    std::vector<std::future<Played>> games;
    for (const Values v : {Values{5, 512}, Values{5, 523}, Values{7, 616}, Values{0, 252}, Values{1, 100}, Values{5, 20}, Values{5, 476}}) {
        doc.beginChange();
        doc.bank().extras.itemPoints = static_cast<u8>(v.itemPoints);
        doc.bank().extras.fullPoints = static_cast<u16>(v.fullPoints);
        CHECK(doc.rebuild(&err, &notice));
        CHECK(readExtras(doc.builtRom()) == doc.bank().extras);
        games.push_back(std::async(std::launch::async, [&, v, built = doc.builtRom()] {
            Played p{v, false, false, {}};
            Game g;
            p.started = g.start(built);
            if (!p.started) return p;
            // A new game: only the starting room is visited (not the intro).
            p.fresh = g.flagsSet(0x1FD0, 32) == 1 && g.flagsSet(0x1FC8, 8) == 0;
            auto play = [&](const std::vector<int>& rooms, const std::vector<u8>& items) {
                p.cases.push_back({static_cast<int>(rooms.size() + items.size() * static_cast<std::size_t>(v.itemPoints)), gameRate(g, rooms, items)});
            };
            play({0}, {});
            play({0, 1, 2, 3, 4, 5, 6}, {0xC1, 0xD0, 0xFD});
            play(all.rooms, all.items);
            play(manyRooms, manyItems);
            return p;
        }));
    }
    for (auto& f : games) {
        const Played p = f.get();
        CHECK(p.started && p.fresh && p.cases.size() == 4);
        for (const Case& c : p.cases) {
            const int want = completionRate(c.points, p.v.fullPoints);
            const bool ok = completionReadable(c.points, p.v.fullPoints);
            std::printf("  item %d, 100%% = %d: %d points, %d.%02d%%, game shows %d.%02d%%%s\n", p.v.itemPoints, p.v.fullPoints, c.points,
                        want / 100, want % 100, c.got / 100, c.got % 100, ok ? "" : " (not readable)");
            if (ok) CHECK(c.got == want);
        }
    }

    // --- "Show a completion rate of 100% and more" -------------------------------------------------------------------
    // The game over screen's row from $2208 (the "1", tens, ones, ".", decimals), without the fix and with it.
    CHECK(doc.canToggleCompletionRatePatch() && !doc.completionRatePatchEnabled());
    doc.beginChange();
    doc.bank().extras = original;
    CHECK(doc.rebuild(&err, &notice));
    const std::vector<u8> before = doc.builtRom().bytes();
    struct Shown {
        bool started = false;
        int want = 0, pause = 0;
        std::vector<u8> row, rooms;
        bool sameRest = false;
        emu::u32 busy = 0;
    };
    auto screens = [&](Rom built, int rooms, int fullPoints) {
        Shown r;
        Game g;
        r.started = g.start(built);
        if (!r.started) return r;
        std::vector<int> visited(manyRooms.begin(), manyRooms.begin() + rooms);
        r.want = completionRate(rooms + 5 * static_cast<int>(manyItems.size()), fullPoints);
        r.pause = gameRate(g, visited, manyItems);
        g.collect(visited, manyItems);
        g.nes.poke(static_cast<u16>(kLives), 0);
        g.nes.poke(static_cast<u16>(kDying), 1);
        const auto busy = g.nes.ppu().busyAccesses;
        g.frames(300);
        r.busy = g.nes.ppu().busyAccesses - busy;
        const auto& v = g.nes.ppu().vram;
        r.row.assign(v.begin() + 0x208, v.begin() + 0x20E);
        r.rooms.assign(v.begin() + 0x1AB, v.begin() + 0x1AE);
        r.sameRest = v[0x207] == 0x46 && v[0x20F] == 0x1A;  // blank before the number, "p" of "percent" after it
        return r;
    };
    struct Rate {
        int rooms, fullPoints;
    };
    const Rate rates[] = {{1, 512}, {241, 512}, {242, 512}, {253, 512}, {253, 460}, {253, 380}};  // 52% to 137%
    std::vector<std::future<Shown>> without, with;
    for (const bool on : {false, true}) {
        doc.setCompletionRatePatch(on);
        for (const Rate& r : rates) {
            doc.beginChange();
            doc.bank().extras.fullPoints = static_cast<u16>(r.fullPoints);
            CHECK(doc.rebuild(&err, &notice));
            (on ? with : without).push_back(std::async(std::launch::async, screens, doc.builtRom(), r.rooms, r.fullPoints));
        }
    }
    for (std::size_t i = 0; i < std::size(rates); ++i) {
        const Shown a = without[i].get(), b = with[i].get();
        CHECK(a.started && b.started);
        auto tile = [](int digit) { return static_cast<u8>(digit + 1); };
        const int w = b.want;
        const std::vector<u8> want{w >= 10000 ? tile(1) : u8{0x46}, tile(w / 1000 % 10), tile(w / 100 % 10), 0x40, tile(w / 10 % 10), tile(w % 10)};
        std::printf("  game over at %d.%02d%%: pause menu %d.%02d%%, row", w / 100, w % 100, b.pause / 100, b.pause % 100);
        for (u8 t : b.row) std::printf(" %02X", t);
        std::printf(" (without the fix");
        for (u8 t : a.row) std::printf(" %02X", t);
        std::printf(")\n");
        CHECK(b.row == want && b.pause == w && b.sameRest);
        CHECK(a.row[0] == 0x46 && b.rooms == a.rooms && a.sameRest);
        CHECK(b.rooms == std::vector<u8>({tile(rates[i].rooms / 100), tile(rates[i].rooms / 10 % 10), tile(rates[i].rooms % 10)}));
        if (w < 10000) CHECK(a.row == b.row);
        CHECK(a.busy == b.busy);
    }
    CHECK(completionReadable(523, 380, true) && !completionReadable(523, 380) && !completionReadable(523, 378, true));
    {  // on when saved, and off again: the bytes from before
        doc.beginChange();
        doc.bank().extras = original;
        const std::string path = std::string(argv[2]) + "/completion_fix.nes";
        CHECK(doc.completionRatePatchEnabled() && doc.saveRom(path, &err));
        Document d;
        CHECK(d.open(path, &err) && d.completionRatePatchEnabled() && d.bank().extras.completionOk);
        d.setCompletionRatePatch(false);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == before);
        doc.setCompletionRatePatch(false);
    }

    // --- saved, JSON ------------------------------------------------------------------------------------------------
    doc.beginChange();
    doc.bank().extras.itemPoints = 6;
    doc.bank().extras.fullPoints = 564;
    const std::string saved = std::string(argv[2]) + "/completion.nes", json = std::string(argv[2]) + "/completion.json";
    CHECK(doc.saveRom(saved, &err) && doc.exportJson(json, &err));
    Document again;
    CHECK(again.open(saved, &err) && again.bank().extras == doc.bank().extras);
    CHECK(again.open(argv[1], &err) && again.importJson(json, &err) && again.bank().extras == doc.bank().extras);
    {  // other code there: shown as unknown, never written
        Rom other = rom;
        other.write(2, 0x816D, 0xE9);
        CHECK(!readExtras(other).completionOk && !writeExtras(other, original, &err));
    }

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
