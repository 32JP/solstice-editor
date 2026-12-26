#pragma once
// Tools > Extras: small values and tables outside the rooms. See _misc/documentation/extras.txt.
//  - starting and after-continue potions and lives (operands in bank 0)
//  - palettes: Shadax (bank 0 tbl_B7D9), the pause menu (tbl_B7F9), the intro & ending rooms (tbl_86D5_intro_ending_room_palette)
//  - the "CSG Imagesoft Inc. presents" screen: its two tilemaps (bank 2 _off010_B2E8_49_presents_company /
//    _off010_B318_4A_presents_word, tiles bank 2 tbl_B058_presents_chr) and palettes (bank 0 tbl_BC30_presents_palette_before before, tbl_BC50_presents_palette_after after "presents" fades in)
//  - the completion rate: points per item and points for 100% (operands in bank 2; core/completion.hpp)
//  - the pause menu cheat: lives, potions, length and button sequence (bank 2 enter_cheat, tbl_BC3F)
// Each group is only read and written when the code around it is the original (its `ok` flag).
#include <array>
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

constexpr int kPotionMax = 4;      // the game keeps at most 4 of each potion
constexpr int kPresentsTiles = 41;  // bank 2 tbl_B058_presents_chr (incbin/chr/02___B058_B2E7.chr), $290 bytes

constexpr u8 kOriginalItemPoints = 5;
constexpr u16 kOriginalFullPoints = 512;

struct PresentsMap {
    u16 ppu = 0;  // nametable address of the top-left tile (fixed)
    int width = 0, rows = 0;
    std::vector<u8> tiles;  // width * rows
    bool operator==(const PresentsMap& o) const { return ppu == o.ppu && width == o.width && rows == o.rows && tiles == o.tiles; }
};

struct GameExtras {
    // Starting and continue values (bank 0).
    bool valuesOk = false;
    u8 startPotions = 2, continuePotions = 2;  // continuePotions is added to each (also when all staff pieces are found)
    u8 startLives = 4, continueLives = 3;

    // Palettes (bank 0), 32 bytes each as written to the PPU.
    bool palettesOk = false;
    std::array<u8, 32> playerPal{};  // tbl_B7D9: only sprite palette 0 (Shadax) is edited
    std::array<u8, 32> pausePal{};   // tbl_B7F9
    std::array<u8, 32> introPal{};   // tbl_86D5_intro_ending_room_palette

    // "CSG Imagesoft Inc. presents".
    bool presentsOk = false;
    PresentsMap logo, presents;
    std::array<u8, 32> presentsPal{}, presentsPalAfter{};  // tbl_BC30_presents_palette_before (also game over & continue), tbl_BC50_presents_palette_after
    // The sprite the game puts over the tilemap (operands in con_bsw_load_presents_tiles, bank 2 $B025-$B036): OAM Y
    // (drawn one line lower; $EF and up hide it), X and tile (sprite palette 0).
    u8 spriteX = 0x8A, spriteY = 0x64, spriteTile = 0x28;

    // Completion rate (bank 2): a visited room is 1 point, a picked up item or triggered detonator itemPoints, and
    // fullPoints are 100%.
    bool completionOk = false;
    u8 itemPoints = kOriginalItemPoints;
    u16 fullPoints = kOriginalFullPoints;

    // Cheat (bank 2).
    bool cheatOk = false;
    u8 cheatLives = 0x5A, cheatPotions = 4;
    std::vector<u8> cheatSequence;  // 0 = B, 1 = Start
    int cheatCapacity = 32;         // the table and the unused $FF bytes after it

    bool operator==(const GameExtras& o) const {
        return valuesOk == o.valuesOk && startPotions == o.startPotions && continuePotions == o.continuePotions &&
               startLives == o.startLives && continueLives == o.continueLives && palettesOk == o.palettesOk &&
               playerPal == o.playerPal && pausePal == o.pausePal && introPal == o.introPal && presentsOk == o.presentsOk &&
               logo == o.logo && presents == o.presents && presentsPal == o.presentsPal && presentsPalAfter == o.presentsPalAfter &&
               spriteX == o.spriteX && spriteY == o.spriteY && spriteTile == o.spriteTile &&
               completionOk == o.completionOk && itemPoints == o.itemPoints && fullPoints == o.fullPoints &&
               cheatOk == o.cheatOk && cheatLives == o.cheatLives && cheatPotions == o.cheatPotions &&
               cheatSequence == o.cheatSequence && cheatCapacity == o.cheatCapacity;
    }
};

GameExtras readExtras(const Rom& rom);
bool writeExtras(Rom& rom, const GameExtras& e, std::string* error);  // fails (ROM untouched) on bad values

// The presents screen's tiles: 8x8 2-bit pixels of tile `t` (0..kPresentsTiles-1).
bool presentsGlyph(const Rom& rom, int t, std::array<u8, 64>& px);

// "BSS BBS ..." (groups of three) and back; parse ignores spaces, false on other characters.
std::string cheatText(const std::vector<u8>& seq);
bool parseCheat(const std::string& text, std::vector<u8>& seq);

}  // namespace sol
