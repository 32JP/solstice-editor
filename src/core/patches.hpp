#pragma once
// Small game-code patches the editor can apply to the ROM. Each patch lists every byte it
// changes together with the original bytes, so the editor can tell whether a ROM is
// unpatched, patched, or something else (a modified disassembly) before touching it.
// Every patch must also be documented in _misc/GAME_CODE_CHANGES.md (bytes, code, reason).
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

// Addresses are those of the original game; where the opened disassembly moved code, the edit is
// made where that code is now (core/layout.hpp), and so are the ROM addresses inside the bytes
// (the 16-bit operands at the offsets in originalAbs / patchedAbs).
struct PatchEdit {
    int bank;
    u16 addr;
    std::vector<u8> original;
    std::vector<u8> patched;
    std::vector<std::size_t> originalAbs = {};
    std::vector<std::size_t> patchedAbs = {};
};
// `e` where the code is now: its address and the addresses in its bytes moved.
PatchEdit relocatedEdit(const PatchEdit& e);

// The patched code as ca65 source, for the ASM export: each block replaces bank `bank`
// [start, end) and must assemble to exactly the patched bytes there (the export checks this).
// Symbols of the disassembly are written "{name@XXXX}": the export uses `name` if the disassembly
// still defines it, otherwise the name it has now (ram_*: the bank_ram.inc symbol equal to $XXXX;
// others: the code label at CPU address $XXXX). So renaming labels in the disassembly never breaks
// the fixes.
struct PatchAsmBlock {
    int bank;
    u16 start, end;  // in the original game (see PatchEdit)
    const char* code;  // one line per line of text
};

struct CodePatch {
    const char* id;
    const char* title;
    const char* description;
    std::vector<PatchEdit> edits;
    const char* asmSymbol = nullptr;  // switch in bank_val.inc (1 = patched code, 0 = original)
    std::vector<PatchAsmBlock> asmBlocks;
};

enum class PatchState { NotApplied, Applied, Conflict };

PatchState patchState(const Rom& rom, const CodePatch& patch);
bool applyPatch(Rom& rom, const CodePatch& patch, std::string* error);
// Puts the original bytes back (only when the patch is applied as a whole).
bool revertPatch(Rom& rom, const CodePatch& patch);

// "Stable tiles for key-locked exits".
//
// A visible SE/SW exit makes the room loader allocate 4 CHR tiles for its threshold graphics
// (sub_AA64_SW_SE_exit_tiles), after the normal blocks and before the special blocks. When a key/detonator
// keeps that exit hidden, those 4 tiles are not allocated, so every special block's tiles
// land 4 numbers lower than the numbers stored in the room data and show up as garbage
// (room $B2's teleporter in the original game). The patch marks a hidden front exit with
// $FE (instead of $FF) and lets the exit-graphics step advance the tile counter by 4 without
// drawing anything, so special-block tile numbers are identical in both states. Rooms look
// and behave exactly as before; only the tile numbering of the hidden state changes.
const CodePatch& keyExitTilePatch();

// "Special block check after the screen is back on".
//
// Below the room, the main loop turns rendering off at the sprite 0 hit ($8922), then runs the
// special block check for Shadax and its effect (sub_9482_special_block_check: escalator push, spikes, ...) and the
// death / teleport step (sub_9694_check_death_or_teleport), and only then turns rendering back on ($8959-$8969). With
// Shadax on an escalator late in the special block list that takes too long: rendering comes
// back on in the next frame, the room shakes and sprites break up
// (_misc/documentation/special block limits.txt). The patch turns rendering back on first and
// runs the same code afterwards, while the game waits for the next frame anyway (bank 0
// $8931-$8969: the same 57 bytes reordered). The bonus/detonator flag write in the same bytes uses
// $2007 and stays before rendering is turned on.
const CodePatch& specialTimingPatch();
// The first version (2026-11-30): it also moved the bonus/detonator flag write after rendering is
// on, which breaks detonators on a real PPU. Only used to recognise and upgrade ROMs saved with it.
const CodePatch& specialTimingPatchV1();

// "Big picture tiles by picture".
//
// The picture shown for a collected item has its tiles in one of two sets in bank 3, and bank 2 $A59C picks the set by
// the item's number (hats, boots and keys < $15 <= staff pieces, potions, credits). With a hat ID that is a potion, or a
// potion ID that is a hat, the picture would be drawn with the other set's tiles. The patch picks the set by the page of
// the picture's tilemap instead. Written by writeObjectEdits() (core/object_edits.hpp) when an item needs it, and taken
// out again when none does.
const CodePatch& itemPictureTilesPatch();

// "Keep items after a continue" (Tools > Extras > Extra).
//
// The game keeps one bit per picked-up item and triggered detonator at CHR-RAM $1FC8-$1FCF, and a copy of them for each
// credit, made when it was picked up. Continuing with a credit (sub_957D_use_credit) writes its copy back over the
// bits, so everything picked up after that credit is lost, and then gives the boots, keys and staff pieces the bits
// say. The patch leaves out that write (bank 0 $9626, 3 bytes): the bits stay as they were at the game over, and the
// code after it gives everything back. The credit is still used up; a new game still clears all of it.
const CodePatch& keepItemsPatch();

// The current patches (not the old versions kept for upgrading).
std::vector<const CodePatch*> currentCodePatches();

}  // namespace sol
