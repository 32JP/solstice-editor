// Tools > Extras (core/extras.hpp): read the original values, write back unchanged = same ROM, edits read
// back, and the game uses them (presents screen tilemap in the nametable, the demos' starting potions and
// lives in RAM).
// Usage: extras_test <rom>
#include <cstdio>
#include <string>

#include "core/extras.hpp"
#include "core/rom.hpp"
#include "emu/nes.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

// First frame (up to maxFrames) for which `test` holds; -1 if never.
template <class F>
static int firstFrame(const Rom& rom, int maxFrames, F test) {
    emu::Nes nes;
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return -1;
    for (int f = 0; f < maxFrames; ++f) {
        while (!nes.runFrame()) nes.resume();
        if (test(nes)) return f;
    }
    return -1;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Rom rom;
    std::string err;
    if (!rom.load(argv[1], &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    const GameExtras x = readExtras(rom);
    CHECK(x.valuesOk && x.palettesOk && x.presentsOk && x.cheatOk);
    CHECK(x.startPotions == 2 && x.continuePotions == 2 && x.startLives == 4 && x.continueLives == 3);
    CHECK(x.playerPal[17] == 0x25 && x.playerPal[18] == 0x13 && x.pausePal[1] == 0x37 && x.introPal[1] == 0x19);
    CHECK(x.logo.ppu == 0x216A && x.logo.width == 12 && x.logo.rows == 4 && x.logo.tiles[0] == 0x01);
    CHECK(x.presents.ppu == 0x220D && x.presents.tiles.size() == 6 && x.presents.tiles[0] == 0x22);
    CHECK(x.presentsPal[5] == 0x2B && x.presentsPalAfter[9] == 0x2C);
    CHECK(x.spriteX == 0x8A && x.spriteY == 0x64 && x.spriteTile == 0x28);
    CHECK(x.cheatLives == 0x5A && x.cheatPotions == 4 && x.cheatSequence.size() == 32 && x.cheatCapacity == 64);
    CHECK(cheatText(x.cheatSequence) == "SSB BSS BBS SSB SBB BSS SBS BSS BSS BBS BS");
    std::vector<u8> seq;
    CHECK(parseCheat(cheatText(x.cheatSequence), seq) && seq == x.cheatSequence && !parseCheat("BXS", seq));

    {
        Rom again = rom;
        CHECK(writeExtras(again, x, &err));
        CHECK(again.bytes() == rom.bytes());
    }

    GameExtras e = x;
    e.startPotions = 3;
    e.startLives = 7;
    e.continuePotions = 1;
    e.continueLives = 5;
    e.playerPal[17] = 0x2A;
    e.pausePal[30] = 0x30;
    e.introPal[2] = 0x01;
    e.logo.tiles[0] = 0x10;
    e.presents.tiles[5] = 0x00;
    e.presentsPalAfter[9] = 0x16;
    e.spriteX = 0x30;
    e.spriteY = 0x2A;
    e.spriteTile = 0x05;
    e.cheatLives = 9;
    e.cheatPotions = 1;
    e.cheatSequence.assign(40, 1);
    e.cheatSequence[39] = 0;
    Rom edited = rom;
    CHECK(writeExtras(edited, e, &err));
    const GameExtras back = readExtras(edited);
    CHECK(back == e);
    // Shorter again: the freed bytes go back to $FF and the table can grow again.
    {
        GameExtras s = back;
        s.cheatSequence.resize(10);
        Rom r = edited;
        CHECK(writeExtras(r, s, &err));
        const GameExtras b2 = readExtras(r);
        CHECK(b2.cheatSequence.size() == 10 && b2.cheatCapacity == 64 && r.read(2, 0xBC3F + 10) == 0xFF);
    }
    // Bad values: refused, ROM untouched.
    {
        GameExtras bad = e;
        bad.startPotions = 5;
        Rom r = edited;
        CHECK(!writeExtras(r, bad, &err) && r.bytes() == edited.bytes());
        bad = e;
        bad.cheatSequence.assign(65, 0);
        CHECK(!writeExtras(r, bad, &err) && r.bytes() == edited.bytes());
    }

    // In the game: the presents screen's first tile (nametable $216A).
    const int shown = firstFrame(edited, 600, [](const emu::Nes& n) { return n.ppu().vram[0x16A] == 0x10 && n.ppu().vram[0x16B] == 0x02; });
    std::printf("edited presents tilemap shown at frame %d\n", shown);
    CHECK(shown >= 0);
    // The presents screen's sprite (OAM entry 0 at $0200: Y, tile, attributes, X).
    const int sprite = firstFrame(edited, 600, [](const emu::Nes& n) {
        return n.ram()[0x200] == 0x2A && n.ram()[0x201] == 0x05 && n.ram()[0x203] == 0x30;
    });
    std::printf("edited presents sprite in OAM at frame %d\n", sprite);
    CHECK(sprite >= 0);
    // The gameplay demos start with the default player stats (sub_8D17): potions $0784-$0787, lives $0789.
    const int demo = firstFrame(edited, 4000, [](const emu::Nes& n) {
        return n.ram()[0x784] == 3 && n.ram()[0x787] == 3 && n.ram()[0x789] == 7;
    });
    std::printf("edited starting potions and lives in RAM at frame %d\n", demo);
    CHECK(demo >= 0);
    CHECK(firstFrame(rom, 4000, [](const emu::Nes& n) { return n.ram()[0x784] == 3 && n.ram()[0x789] == 7; }) < 0);

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
