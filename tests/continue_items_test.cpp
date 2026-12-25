// Game fix "Keep items after a continue" (keepItemsPatch(), Tools > Extras > Extra): turned on and off and saved through
// Document, and played in the emulator. Shadax picks up two credits and then other items, dies and continues with each
// credit; then he has none left, or the continue screen's countdown runs out, and a new game starts from nothing.
//   continue_items_test <rom> <work folder>
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "app/document.hpp"
#include "core/objects.hpp"
#include "core/patches.hpp"
#include "emu/nes.hpp"
#include "render/room_renderer.hpp"

using namespace sol;
using sol::emu::u32;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

// One item in each of these otherwise empty rooms, picked up in this order: credits 1 and 2 first.
struct Item {
    int room;
    u8 id;
};
constexpr Item kItems[] = {{0x01, 0xEB}, {0x02, 0xEC}, {0x03, 0xD0}, {0x04, 0xD1}, {0x05, 0xD4},
                           {0x06, 0xD5}, {0x07, 0xD8}, {0x08, 0xC1}, {0x09, 0xDB}};
constexpr u8 kDetonatorFlag = 0xFD;

constexpr u16 kMainLoop = 0x884A, kReloadRoom = 0x87F4, kContinueScreen = 0xBF5E, kRestartTitle = 0x8077;
constexpr std::size_t kLives = 0x789, kStaff = 0x795, kKeys = 0x796, kJump = 0x791, kCredits = 0x79F, kPotions = 0x784, kDemo = 0x7A2;

using Flags = std::array<u8, 8>;

struct Game {
    emu::Nes nes;

    u8 ram(std::size_t a) const { return nes.ram()[a]; }
    // The picked-up / triggered bits in CHR-RAM.
    Flags flags() const {
        Flags f{};
        std::copy_n(nes.ppu().chr.begin() + 0x1FC8, f.size(), f.begin());
        return f;
    }
    bool flag(u8 id) const {
        const int i = id - 0xC0;
        return (flags()[static_cast<std::size_t>(i / 8)] & (0x80 >> (i % 8))) != 0;
    }
    void frames(int n, u8 buttons = 0) {
        nes.setButtons(buttons);
        for (int i = 0; i < n; ++i) nes.runFrame();
    }
    // Runs until the code at one of `addrs` (bank 0) is reached; returns the address, 0 if it never is.
    u16 until(std::initializer_list<u16> addrs, int maxFrames, const std::function<u8(int)>& buttons = nullptr) {
        nes.clearBreakpoint();
        for (u16 a : addrs) nes.addBreakpoint(0, a);
        nes.resume();
        u16 hit = 0;
        for (int f = 0; f < maxFrames && !hit; ++f) {
            nes.setButtons(buttons ? buttons(f) : 0);
            nes.runFrame();
            if (nes.breakpointHit()) hit = nes.breakpointAddr();
        }
        nes.clearBreakpoint();
        nes.resume();
        return hit;
    }
    static u8 tapStart(int f) { return f % 40 < 4 ? emu::kStart : 0; }

    // From the title screen into a new game (not one of the title screen's demos).
    bool startGame() {
        for (int i = 0; i < 4000; ++i) {
            if (!until({kMainLoop}, 6000, tapStart)) return false;
            if (ram(kDemo) == 0) {
                frames(30);
                return true;
            }
            frames(7, i % 4 == 0 ? emu::kStart : 0);
        }
        return false;
    }
    bool enterRoom(int room) {
        if (!until({kMainLoop}, 10)) return false;
        nes.poke(0x15, static_cast<u8>(room));
        nes.cpu().pc = kReloadRoom;
        if (!until({kMainLoop}, 200)) return false;
        frames(20);
        return true;
    }
    // Is the object of room `room` there?
    bool itemThere(const Item& it) { return enterRoom(it.room) && ram(0x73D) == it.id; }
    bool pickUp(const Item& it) {
        if (!itemThere(it)) return false;
        nes.poke(0x2D, ram(0x2E));  // on top of it
        nes.poke(0x31, ram(0x32));
        nes.poke(0x35, static_cast<u8>(ram(0x36) + 12));
        frames(30);
        for (int f = 0; f < 60 && ram(0x78A) == 0; ++f) frames(1, f % 6 < 3 ? emu::kB : 0);
        if (ram(0x78A) != it.id) return false;
        frames(90);  // the big picture, until a button is pressed
        for (int f = 0; f < 200 && !flag(it.id); ++f) frames(1);
        frames(8, emu::kA);
        frames(60);
        return flag(it.id);
    }
    // The last life is lost. Returns what comes after the game over screen: kContinueScreen or kRestartTitle.
    u16 gameOver() {
        if (!until({kMainLoop}, 10)) return 0;
        nes.poke(kLives, 0);
        nes.poke(0x783, 1);
        return until({kContinueScreen, kRestartTitle}, 3000);
    }
    // Start on the continue screen, back in the game.
    bool pressContinue() {
        frames(60);
        if (until({kMainLoop, kRestartTitle}, 1000, tapStart) != kMainLoop) return false;
        frames(20);
        return true;
    }
};

// A new game with everything in kItems picked up and a detonator triggered.
bool collectAll(Game& g, const Rom& rom) {
    std::string err;
    if (!g.nes.load(rom.bytes(), &err) || !g.startGame()) return false;
    for (const Item& it : kItems) {
        if (!g.pickUp(it)) {
            std::fprintf(stderr, "could not pick up $%02X\n", it.id);
            return false;
        }
    }
    if (!g.until({kMainLoop}, 10)) return false;
    g.nes.poke(0x79C, kDetonatorFlag);  // as a detonator does; the main loop sets the bit
    g.frames(10);
    return g.flag(kDetonatorFlag);
}

void play(const Rom& rom, bool keep, u32* busy) {
    Game g;
    CHECK(collectAll(g, rom));
    CHECK(g.ram(kCredits) == 0xC0 && g.ram(kKeys) == 0x09 && g.ram(kStaff) == 0x03 && g.ram(kJump) == 0x5F);
    const Flags all = g.flags();
    for (int i = 0; i < 4; ++i) g.nes.poke(static_cast<u16>(kPotions + i), 1);
    const Game collected = g;

    // Two continues, one with each credit.
    for (int n = 1; n <= 2; ++n) {
        CHECK(g.gameOver() == kContinueScreen);
        CHECK(g.pressContinue());
        const int left = __builtin_popcount(g.ram(kCredits));
        std::printf("  %s, continue %d: room $%02X, credits left %d, keys $%02X, staff pieces $%02X, jump $%02X\n", keep ? "fixed" : "original", n,
                    g.ram(0x15), left, g.ram(kKeys), g.ram(kStaff), g.ram(kJump));
        CHECK(left == 2 - n);
        CHECK(g.ram(kLives) == 3);
        CHECK(g.ram(kPotions) == (n == 1 ? 3 : 4));  // 2 more after each continue, up to 4
        CHECK(g.flag(0xEB) && g.flag(0xEC));
        if (keep) {
            CHECK(g.flags() == all);
            CHECK(g.ram(kKeys) == 0x09 && g.ram(kStaff) == 0x03 && g.ram(kJump) == 0x5F);
        } else {
            CHECK(g.flags() != all);
            CHECK(g.ram(kKeys) == 0 && g.ram(kStaff) == 0 && g.ram(kJump) == 0x57);
            CHECK(!g.flag(0xC1) && !g.flag(0xDB) && !g.flag(kDetonatorFlag));
        }
        // In the rooms: what was picked up is gone, or back in the original game.
        Game look = g;
        for (const Item& it : kItems) CHECK(look.itemThere(it) == (!keep && it.id < 0xEB));
    }
    // No credits left: the title screen, and a new game starts from nothing.
    auto newGame = [&](Game& t) {
        CHECK(t.startGame());
        CHECK(t.flags() == Flags{});
        CHECK(t.ram(kCredits) == 0 && t.ram(kKeys) == 0 && t.ram(kStaff) == 0 && t.ram(kJump) == 0x57 && t.ram(kLives) == 4);
        CHECK(t.itemThere(kItems[3]) && t.itemThere(kItems[0]));
    };
    CHECK(g.gameOver() == kRestartTitle);
    newGame(g);
    // Credits left, but the countdown runs out: the same.
    g = collected;
    CHECK(g.gameOver() == kContinueScreen);
    CHECK(g.until({kMainLoop, kRestartTitle}, 3000) == kRestartTitle);
    newGame(g);
    *busy = g.nes.ppu().busyAccesses;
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

    // --- on, off, saved ---------------------------------------------------------------------------
    CHECK(doc.canToggleKeepItemsPatch() && !doc.keepItemsPatchEnabled());
    CHECK(doc.rebuild(&err, &notice));
    const std::vector<u8> before = doc.builtRom().bytes();
    doc.setKeepItemsPatch(true);
    CHECK(doc.dirty() && doc.rebuild(&err, &notice));
    CHECK(patchState(doc.builtRom(), keepItemsPatch()) == PatchState::Applied);
    int changed = 0;
    for (std::size_t i = 0; i < before.size(); ++i) changed += before[i] != doc.builtRom().bytes()[i];
    CHECK(changed == 3);
    const std::string saved = std::string(argv[2]) + "/continue_items.nes";
    CHECK(doc.saveRom(saved, &err));
    {
        Document d;
        CHECK(d.open(saved, &err) && d.keepItemsPatchEnabled() && d.canToggleKeepItemsPatch());
        d.setKeepItemsPatch(false);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == before);
    }
    {  // other code there: left alone
        Rom other = doc.baseRom();
        other.write(0, 0x9626, 0x4C);
        Document d;
        CHECK(d.open(other, "other", &err) && !d.canToggleKeepItemsPatch());
        d.setKeepItemsPatch(true);
        CHECK(!d.keepItemsPatchEnabled() && d.rebuild(&err, &notice) && d.builtRom().read(0, 0x9626) == 0x4C);
    }

    // --- in the game ------------------------------------------------------------------------------
    RoomBank b = doc.bank();
    for (const Item& it : kItems) {
        Room& r = b.room(it.room);
        r = blankRoom();
        r.size = 0x00;  // the biggest
        r.sprites.push_back(Sprite{it.id, 0x55, 0x00, {0x28, 0x18}});
    }
    Rom original = doc.baseRom();
    CHECK(encodeRoomBank(b, original, &err));
    Rom fixed = original;  // with the other game fixes, too
    for (const CodePatch* p : currentCodePatches())
        CHECK(applyPatch(fixed, *p, &err) || (p == &visibleBuildPatch() && !fixed.expanded()));  // 256 KB only
    u32 busyOriginal = 0, busyFixed = 0;
    play(original, false, &busyOriginal);
    play(fixed, true, &busyFixed);
    std::printf("PPU data accesses while rendering: original %u, fixed %u\n", busyOriginal, busyFixed);
    CHECK(busyFixed == busyOriginal);

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
