#pragma once
// In-game text and its palettes: cut-scenes, game over/continue, the staff message, the "big picture"
// item texts, the title and ending credits, the ending's "The end" screen and the developers' hidden
// message. See _misc/documentation/in-game text.txt.
//
// Most text is a stream of lines: $FE, PPU address (lo, hi), character values; $FF ends it. Some
// streams end with an attribute table instead ($FE $23xx $FD + bytes), kept as `tail`. Characters use
// the text table in _misc/documentation/Solstice text table file.tbl ($00 space ... $45 comma); the
// font is bank 2 $9A0C.
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

struct TextLine {
    u16 ppu = 0x2000;        // nametable address of the first character
    std::vector<u8> chars;   // character values (never $FD-$FF)
    int row() const { return (ppu - 0x2000) / 32; }
    int col() const { return (ppu - 0x2000) % 32; }
    bool operator==(const TextLine& o) const { return ppu == o.ppu && chars == o.chars; }
};

struct TextBlock {
    std::vector<TextLine> lines;
    std::vector<u8> tail;  // from the attribute table's $FE (or just $FF)
    std::size_t bytes() const;
    std::vector<u8> encode() const;
    // The attribute table in the tail ($23C0 + 64 bytes), when it has one.
    bool attributes(std::array<u8, 64>& out) const;
    bool operator==(const TextBlock& o) const { return lines == o.lines && tail == o.tail; }
};

constexpr int kCutsceneTexts = 9;       // bank 1 tbl_87B2 entries 1-9 (entry 0 is the title screen's attributes)
constexpr int kEndingCutscenes = 5;     // places for a still screen in the ending
constexpr int kCutsceneTimeFrames = 2;  // what one step of a cut-scene's time is (tbl_87BC_screen_time)
constexpr int kBigPictureItems = 0x33;  // object IDs $00-$32 (bank 2 tbl_AA8A / tbl_A8DC)
constexpr int kCreditsLineWidth = 24;
constexpr int kHiddenMessageSize = 0x70;  // bank 2 $8000, 7 rows of 16

// The pictures a cut-scene can show: tiles, tilemap with its sprites, palette and attributes. All are in bank 1 already, so
// any entry can use any of them; Morbius's two share a palette.
constexpr int kPortraits = 5;
enum Portrait { kPrincessOpening, kPrincessEnding, kShadaxPortrait, kMorbiusPortrait, kMorbiusDefeated };
const char* portraitName(int portrait);  // "?" for one the editor does not know

struct GameTexts {
    bool loaded = false;  // false: unknown code, leave the ROM's text alone

    // Cut-scenes (bank 1): text per tbl_87B2 entry 1-9, and the portraits' palettes (32 bytes each,
    // sub-palette 1 = text & border). cutscenePalOf: entry -> palette.
    std::array<TextBlock, kCutsceneTexts> cutscene;
    std::vector<std::array<u8, 32>> cutscenePals;
    std::vector<u16> cutscenePalAddr;  // where each is, in the original game (palettes stay in place)
    std::array<int, kCutsceneTexts> cutscenePalOf{};
    std::array<int, kCutsceneTexts> cutsceneOrder{};  // entries in ROM order (written back in that order)
    // Which portrait each entry shows (-1: pointers the editor does not know, left alone), how long it stays (bank 0
    // tbl_87BC_screen_time), and which screens are shown when (operands in bank 0). The opening shows the first
    // openingCutscenes[0] entries, a room scene, then the next openingCutscenes[1]. The ending has five places with an entry
    // (0-8) each, or -1 for no screen. False: unknown code, these are left alone.
    bool cutsceneScenesOk = false;
    std::array<int, kCutsceneTexts> cutscenePortrait{};
    std::array<u8, kCutsceneTexts> cutsceneTime{};
    std::array<int, 2> openingCutscenes{2, 3};
    std::array<int, kEndingCutscenes> endingCutscenes{};
    int openingTotal() const { return openingCutscenes[0] + openingCutscenes[1]; }

    // Title screen credits (bank 2): [0] page 1, [1] page 2; palette bank 0 tbl_BC90_title_palette_2 (first 16 bytes).
    std::array<TextBlock, 2> title;
    std::array<u8, 16> titlePal{};
    // The title picture with Shadax (bank 1 $8B57, 32 bytes; entry 0 of the cut-scene tables).
    bool titlePicturePalOk = false;
    std::array<u8, 32> titlePicturePal{};

    TextBlock gameOver, continues;  // bank 2 tbl_A7D5, tbl_A85E_continue_text
    TextBlock staffMessage;         // bank 2 tbl_8786_staff_pieces_text
    bool staffPalOk = false;
    std::array<u8, 3> staffPal{};   // its colours: LDA # operands in bank 0 (the staff's are the pause menu's)
    TextBlock endScreen;            // bank 1 tbl_BDBF_the_end_screen_text ("The end" and the statistics)

    // Ending credits (bank 1): 24-character lines; an empty line is a blank one. Palette bank 0 tbl_BC70_the_end_palette.
    std::vector<std::vector<u8>> credits;
    std::array<u8, 16> endPal{};

    // Big picture texts (bank 2), in ROM order, and the palettes (25 attribute bytes, then 16
    // palette bytes; only the palette is edited). Per object ID: which text / palette.
    std::vector<TextBlock> bigText;
    std::array<int, kBigPictureItems> bigTextOf{};
    std::vector<std::array<u8, 41>> bigPals;
    std::vector<u16> bigPalAddr;  // in the original game, like cutscenePalAddr
    std::array<int, kBigPictureItems> bigPalOf{};

    std::array<u8, kHiddenMessageSize> hidden{};  // plain ASCII, never shown by the game

    bool operator==(const GameTexts& o) const {
        return loaded == o.loaded && cutscene == o.cutscene && cutscenePals == o.cutscenePals && cutscenePalAddr == o.cutscenePalAddr && cutscenePalOf == o.cutscenePalOf && cutsceneOrder == o.cutsceneOrder &&
               cutsceneScenesOk == o.cutsceneScenesOk && cutscenePortrait == o.cutscenePortrait && cutsceneTime == o.cutsceneTime &&
               openingCutscenes == o.openingCutscenes && endingCutscenes == o.endingCutscenes &&
               titlePicturePalOk == o.titlePicturePalOk && titlePicturePal == o.titlePicturePal && staffPalOk == o.staffPalOk && staffPal == o.staffPal &&
               title == o.title && titlePal == o.titlePal && gameOver == o.gameOver && continues == o.continues &&
               staffMessage == o.staffMessage && endScreen == o.endScreen && credits == o.credits && endPal == o.endPal &&
               bigText == o.bigText && bigTextOf == o.bigTextOf && bigPals == o.bigPals && bigPalAddr == o.bigPalAddr && bigPalOf == o.bigPalOf && hidden == o.hidden;
    }
};

// Shows `portrait` in cut-scene `entry`, with its own palette and attributes. The text is not touched, and takes as much space.
bool setCutscenePortrait(GameTexts& t, int entry, int portrait);
// Swaps two entries: text, portrait and time. The ending keeps showing the same screens.
void swapCutscenes(GameTexts& t, int a, int b);
// The opening's list. These renumber entries, and return the entry's new number (-1: nothing done).
int moveInOpening(GameTexts& t, int entry, bool later);  // one step; past the end of a part it goes to the other side of the room scene
int removeFromOpening(GameTexts& t, int entry);          // the entry and its text stay in the ROM
int addToOpening(GameTexts& t, int entry);               // at the end
// The original game's portraits, times and ending (for files written before the editor could change them).
// The texts keep their attributes.
void setOriginalCutscenes(GameTexts& t);

// Space each part may use, and what it uses now.
struct TextSpace {
    const char* what;
    int used, capacity;
};
std::vector<TextSpace> textSpace(const GameTexts& t);

GameTexts readTexts(const Rom& rom);
bool textsConsistent(const GameTexts& t);  // the tables refer to texts/palettes that exist
bool writeTexts(Rom& rom, const GameTexts& t, std::string* error);  // fails (ROM untouched) when too long

// Text <-> character values. Characters outside the table are written as [XX] (hex); `"` becomes “
// at the start of a line or after a space and ” elsewhere (decoding writes [42]/[43] where that
// would come out differently). encodeText returns nothing (and the offending character in `bad`) for
// characters the font does not have.
std::string decodeText(const std::vector<u8>& chars);
std::optional<std::vector<u8>> encodeText(const std::string& text, std::string* bad = nullptr);
bool textCharAllowed(unsigned c);  // what can be typed (also [ ] and hex digits for escapes)

// The font: 8x8 2-bit pixels for character value `v` (bank 2 $9A0C; values $48-$5E on the ending's
// "The end" screen come from bank 1 $BB54). False when there is no glyph.
bool textGlyph(const Rom& rom, int v, bool endScreen, std::array<u8, 64>& px);

}  // namespace sol
