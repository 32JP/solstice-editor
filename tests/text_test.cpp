// In-game text (core/texts.hpp): read, write back unchanged = same ROM, edits read back, and the game
// shows edited text (cut-scene and title credits, found in the emulator's nametables).
// Usage: text_test <rom>
#include <cstdio>
#include <string>

#include "core/rom.hpp"
#include "core/texts.hpp"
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

static std::string text(const TextBlock& b, std::size_t line) { return line < b.lines.size() ? decodeText(b.lines[line].chars) : "?"; }

// Frames until the tiles (character value + offset) appear in a nametable; -1 if never.
static int showsTiles(const Rom& rom, const std::vector<u8>& chars, int offset, int maxFrames) {
    emu::Nes nes;
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return -1;
    std::vector<u8> want;
    for (u8 c : chars) want.push_back(static_cast<u8>(c + offset));
    for (int f = 0; f < maxFrames; ++f) {
        while (!nes.runFrame()) nes.resume();
        const auto& v = nes.ppu().vram;
        for (std::size_t i = 0; i + want.size() <= v.size(); ++i)
            if (std::equal(want.begin(), want.end(), v.begin() + static_cast<std::ptrdiff_t>(i))) return f;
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
    const GameTexts t = readTexts(rom);
    CHECK(t.loaded);
    if (!t.loaded) return 1;

    // What the disassembly says is there.
    CHECK(text(t.cutscene[0], 0) == "\"Shadax! help me!\"");
    CHECK(text(t.cutscene[4], 1) == "her soul that I may   ");
    CHECK(text(t.title[0], 0) == "CSG Imagesoft Inc.");
    CHECK(text(t.title[1], 0) == "Programmed by Mike Webb");
    CHECK(text(t.gameOver, 2) == " 000 rooms");
    CHECK(text(t.staffMessage, 0) == "The staff of DEMNOS");
    CHECK(t.bigText.size() == 9 && text(t.bigText[0], 0) == "a credit" && text(t.bigText[8], 0) == "a blue potion");
    CHECK(t.bigTextOf[0x10] == 2 && t.bigTextOf[0x2B] == 0);
    CHECK(t.cutscenePals.size() == 4 && t.bigPals.size() == 8);
    CHECK(decodeText(t.credits[0]) == "       SOLSTICE");
    CHECK(text(t.endScreen, 0) == "[49][4A][4B][4C][4D][4E][4F][50][51][52][53]");
    CHECK(std::string(reinterpret_cast<const char*>(t.hidden.data()), 16) == "SOLSTICE V1.00  ");
    for (const auto& s : textSpace(t)) {
        std::printf("%-18s %3d / %3d bytes\n", s.what, s.used, s.capacity);
        CHECK(s.used <= s.capacity);
    }

    // Unchanged: the same bytes.
    {
        Rom again = rom;
        CHECK(writeTexts(again, t, &err));
        CHECK(again.bytes() == rom.bytes());
    }
    // Characters round trip.
    for (const auto& b : t.cutscene)
        for (const auto& l : b.lines) CHECK(encodeText(decodeText(l.chars)) == l.chars);
    CHECK(encodeText("\"Hi, you?\" ©") == (std::vector<u8>{0x42, 0x2C, 0x13, 0x45, 0x00, 0x23, 0x19, 0x1F, 0x44, 0x43, 0x00, 0x3F}));
    std::string bad;
    CHECK(!encodeText("a:b", &bad) && bad == ":");

    // Edits: longer and shorter texts move the others (each part is full in the original, so what one
    // gains another must give up); read back the same.
    GameTexts e = t;
    e.cutscene[0].lines[0].chars = *encodeText("\"Shadax! Help me, quickly!\"");
    e.cutscene[0].lines[0].ppu = 0x2243;
    e.cutscene[4].lines.resize(4);
    e.title[0].lines[0].chars = *encodeText("Edited by the editor");
    e.title[1].lines.pop_back();
    e.title[1].lines.push_back({0x2304, *encodeText("One more line")});
    e.bigText[0].lines[0].chars = *encodeText("one credit");
    e.bigText[2].lines[0].chars = *encodeText("boots");
    e.credits[2] = *encodeText("    Text edit test");
    e.gameOver.lines[0].chars = *encodeText(" Oh no");
    e.titlePal[5] = 0x2A;
    e.bigPals[3][25 + 13] = 0x30;
    e.hidden[0] = 'X';
    Rom edited = rom;
    CHECK(writeTexts(edited, e, &err));
    if (!err.empty()) std::printf("%s\n", err.c_str());
    const GameTexts back = readTexts(edited);
    CHECK(back == e);
    // Too long: refused, ROM untouched.
    {
        GameTexts big = e;
        big.staffMessage.lines[0].chars.assign(200, 0x0B);
        Rom r = edited;
        CHECK(!writeTexts(r, big, &err) && r.bytes() == edited.bytes());
        std::printf("too long: %s\n", err.c_str());
    }

    // In the game: the title credits (shown without input; characters + $70).
    const int title = showsTiles(edited, e.title[0].lines[0].chars, 0x70, 2000);
    std::printf("title credits shown at frame %d\n", title);
    CHECK(title >= 0);

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
