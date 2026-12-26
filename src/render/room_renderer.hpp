#pragma once
// Pixel-exact room rendering by running Solstice's own room loader in the embedded emulator.
//
// init() boots the ROM headless, presses Start until the game reaches its room-entry code
// (bank 0 $8E3A: LDA ram_current_room / JSR sub_A754_load_room) and keeps that machine state as a
// snapshot. render() restores the snapshot, swaps in the (possibly edited) PRG data, sets
// the room ID and lets the game build and display the room.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"
#include "emu/nes.hpp"

namespace sol {

struct RoomRender {
    bool ok = false;
    std::string error;
    int framesEmulated = 0;
    std::vector<std::uint32_t> image;       // 256x240 RGBA, as the game displays it
    std::vector<std::uint32_t> background;  // 256x240 RGBA, background layer only
    emu::PpuState ppu;                      // full PPU state at capture (CHR-RAM, nametables, OAM, palette)
    int ntPage = 0;
    // Tile solving (see TileSolve): PRG with the solved bytes written in, and statistics.
    std::vector<std::uint8_t> solvedPrg;
    int tilesSolved = 0;   // bytes the game computed
    int tilesChanged = 0;  // of those, bytes that differed from the data
    int manualTilesFixed = 0;  // TileSolve::fixManualTiles: manual tiles that showed the wrong graphics
    // CHR tile allocator after all blocks were built ($81 = no block tiles used). The game
    // allocates block tiles upwards from $81; past $FF it wraps and overwrites wall/floor tiles.
    int tileCounter = -1;
    int tileCounterBeforeSpecials = -1;  // same, after normal blocks and exit graphics
    int tilesAllocated = 0;              // exact number of tile allocations (sub_AC01_allocate_chr_tile calls)
    bool tilesOverflowed() const { return tilesAllocated > kMaxBlockTiles; }
    int blockTilesUsed() const { return tilesAllocated; }
    static constexpr int kMaxBlockTiles = 0x100 - 0x81;  // $81-$FF
    // Objects the game hides when the room is entered (sub_9D6F_hide_objects: key $D1, detonators, room $E0's
    // five staff pieces). Bit k = the room's object k (game object slot k + 1). When any are hidden
    // and RoomRenderer::setShowHiddenObjects is on, allObjectsImage is the same frame rendered with
    // the hide check skipped (else empty).
    // With setShowHiddenObjects on (the editor's view) the meaning changes: hiddenObjects are all
    // objects that keys/detonators/staff pieces hide or reveal at some point (left out of image,
    // drawn in allObjectsImage), and triggered detonators ($2A/$2C/$2E) are never drawn.
    unsigned hiddenObjects = 0;
    std::vector<std::uint32_t> allObjectsImage;
    // Shadax (object slot 0) when the frame was captured: game X, Y, Z.
    std::array<std::uint8_t, 3> player{};
};

// The game's still screens (RoomRenderer::renderScreen). `index`:
//   Cutscene  1-9: the entry in the cut-scene tables (bank 1 tbl_87B2_cutscene_text_lo ...)
//   Item      $00-$32: object ID - $C0, the big picture shown when it is picked up ($15-$19: with 1-5 staff pieces)
//   Title     0 the title picture, 1 and 2 the credits (2 is shown first)
// Staff is the "all staff pieces collected" screen, TheEnd the ending's statistics before the credits scroll in.
enum class GameScreen { Cutscene, GameOver, Continue, Staff, Item, Title, TheEnd };
struct ScreenRender {
    bool ok = false;
    std::vector<std::uint32_t> image;  // 256x240, as the game displays it
    emu::PpuState ppu;
    int ntPage = 0;
    // Bit k: palette entry k (0-15 background, 16-31 sprites) is somewhere on the screen (the split marker's dot left out).
    std::uint32_t coloursUsed = 0;
    bool usesPalette(int sub) const { return ((coloursUsed >> (sub * 4 + 1)) & 7) != 0; }  // sub-palette 0-7
};

// Automatic tile numbers for special blocks (and manual normal blocks whose tiles are 0).
//
// While building a room the game composites each special-block tile, reuses an identical
// existing CHR tile or allocates a new one, and passes the resulting tile number (also the
// "after" tiles and sprite priorities of disappearing blocks) to an empty helper routine
// (sub_inc_0x007F0B_bank_3_no_op at $FEFB) right before it reads the stored number from the room data.
// With solving enabled the renderer traps that helper and writes the value into the room
// data, so the stored numbers always match what the game generates.
struct TileSolve {
    // CPU address ranges [first, second) in bank 3 that must keep their bytes (user-locked tiles).
    std::vector<std::pair<std::uint16_t, std::uint16_t>> locked;
    // Also check every manual normal-block tile against the tile the game would build there and
    // reset wrong ones to 0 (the game then picks a correct one). Hand-made sharing that is
    // correct is kept. Catches original glitches (room $0E) and numbering broken by edits.
    bool fixManualTiles = false;
};

class RoomRenderer {
public:
    static constexpr RomAddr kRoomEntryPc{0, 0x8E3A};   // bank 0
    static constexpr RomAddr kLoaderReturnPc{0, 0x8E3F};
    static constexpr std::uint16_t kCurrentRoomAddr = 0x0015;
    static constexpr std::uint16_t kStoreHelperPc = 0xFEFB;  // sub_inc_0x007F0B_bank_3_no_op
    static constexpr RomAddr kBlocksBuiltPc{0, 0xA81B};     // bank 0, after JSR sub_A826_build_special_blocks
    static constexpr RomAddr kSpecialsStartPc{0, 0xA818};   // bank 0, JSR sub_A826_build_special_blocks (special blocks)
    static constexpr RomAddr kAllocTilePc{0, 0xAC01};       // bank 0, sub_AC01_allocate_chr_tile: allocate a CHR tile
    static constexpr RomAddr kManualTilePc{0, 0xAB4F};      // bank 0, sub_AB4F_build_block_tile: one normal-block tile
    static constexpr RomAddr kManualProbePc{0, 0xAB5D};     // bank 0, tile built into RAM $BD-$CC

    // ines: full ROM image used to boot. Returns false (with error) if the game never reaches a room.
    bool init(const std::vector<std::uint8_t>& ines, std::string* error = nullptr);
    bool ready() const { return ready_; }

    // The game fix that shows rooms while they are built is left out here and everywhere in this class and DemoRunner
    // (removeVisibleBuild): the same rooms, faster.
    // prg: PRG data (without iNES header) to run with; empty = the boot ROM.
    // roomId can also be a cut-scene room (kIntroRoom, kEndingRoom): drawn with the cut-scenes' palette, without the
    // sprites the cut-scenes put in it.
    RoomRender render(int roomId, const std::vector<std::uint8_t>& prg = {}) const;
    // Same, solving tile numbers on the way (result in RoomRender::solvedPrg).
    RoomRender render(int roomId, const std::vector<std::uint8_t>& prg, const TileSolve* solve) const;

    // Draws one of the game's still screens by running its routine from the snapshot (screen_renderer.cpp).
    ScreenRender renderScreen(GameScreen screen, int index = 0, const std::vector<std::uint8_t>& prg = {}) const;

    // Renders the full selected nametable page (no sprites, no scroll) from a PPU state.
    static void renderBackground(const emu::PpuState& ppu, int page, std::vector<std::uint32_t>& out);

    // When on (default), exits that keys/detonators reveal are shown open: the "Keys and
    // detonators" table (bank 0 $9D42) is patched in the emulator's copy of the ROM only.
    // The original special-block tile numbers were generated in this state (e.g. room $B2).
    void setRevealHiddenExits(bool on) { revealExits_ = on; }
    bool revealHiddenExits() const { return revealExits_; }
    // Frames to keep running after the normal capture point (to watch objects move; 0 = default).
    void setExtraFrames(int frames) { extraFrames_ = frames; }
    // Leave Shadax out of the picture in every room except the starting room $00 (his object
    // slot's ID, ram $073C, is cleared while the captured frames run).
    void setHidePlayer(bool on) { hidePlayer_ = on; }
    static constexpr int kStartRoom = 0x00;

    // Runs the room for `frames` frames after it is loaded (no buttons pressed) and records the
    // game position of object slots 0-3 every frame (slot 0 = Shadax, 1.. = the room's objects).
    // parkPlayer keeps Shadax out of the objects' way (in rooms he enters through the ceiling
    // that makes the game leave the room; the trace stops when the room changes).
    struct ObjectPos {
        int x = 0, y = 0, z = 0;
        bool active = false;
        int id = 0;  // ram_obj_id (slots can change order while the room runs)
        bool operator==(const ObjectPos& o) const { return x == o.x && y == o.y && z == o.z && active == o.active && id == o.id; }
    };
    std::vector<std::array<ObjectPos, 4>> traceObjects(int roomId, const std::vector<std::uint8_t>& prg, int frames,
                                                         bool parkPlayer = true) const;
    // Plays: enters `roomId`, puts Shadax at game position x/y/z, lets him settle, taps `button` and runs
    // `frames` more frames. Used to check teleporters against the game.
    struct PlayResult {
        bool ok = false;
        int room = -1;              // where he ends up
        int roomLoads = 0;          // rooms entered after the button press
        ObjectPos settled, end;     // before the press, and at the end
        std::uint8_t teleportFlag = 0;  // ram_0799_death_or_teleport at the end (0 = the game has control again)
        std::vector<std::uint32_t> image;
    };
    PlayResult playRoom(int roomId, const std::vector<std::uint8_t>& prg, int x, int y, int z, std::uint8_t button, int frames) const;
    // Shadax standing on a special block (block X/Y in whole blocks, Z in block levels; the blue
    // potion on so objects cannot kill him) for `frames` frames. Below the room the main loop turns
    // rendering off at the sprite 0 hit ($8922), runs the special block check for Shadax and its
    // effect, and turns rendering back on with $2006 = $2340 ($8967). When that runs into the next
    // frame, the picture is drawn from the wrong place: the room shakes and sprites break up.
    // See _misc/documentation/special block limits.txt.
    struct SpecialTest {
        bool ok = false;
        int passes = 0;      // main-loop passes measured
        int late = 0;        // of those, rendering came back on in the next frame
        int worstCycles = 0; // longest rendering-off stretch (CPU cycles)
        int splitLine = -1;  // scanline where rendering was turned off
        bool stayed = true;  // Shadax was still in the room at the end
    };
    SpecialTest testSpecialBlock(int roomId, const std::vector<std::uint8_t>& prg, int blockX, int blockY, int blockZ, int frames = 150) const;
    // Shadax standing at x/y/z in a room: the picture with and without him (his sprite is the difference).
    struct PlayerImages {
        bool ok = false;
        ObjectPos at;
        std::vector<std::uint32_t> with, without;
    };
    PlayerImages playerImages(int roomId, const std::vector<std::uint8_t>& prg, int x, int y, int z) const;
    static constexpr RomAddr kExitRevealTable{0, 0x9D42};  // bank 0, 4-byte entries, $FF ends
    // Also render the room with every object shown when the game hides some (see RoomRender).
    void setShowHiddenObjects(bool on) { showHidden_ = on; }
    static constexpr RomAddr kHideObjectsPc{0, 0x9D6F};    // bank 0, sub_9D6F_hide_objects
    // Whether sub_9D6F_hide_objects can hide objects in this room (room $E0 check or a tbl_9DD3_object_rules entry).
    static bool roomMayHideObjects(const std::vector<std::uint8_t>& prg, int roomId);
    // Object slots (bit k = object k) that keys/detonators/staff pieces hide or reveal in a room.
    static unsigned conditionalObjectSlots(const std::vector<std::uint8_t>& prg, int roomId);

    // Exits: -1 = the game's own check (default). Otherwise sub_9CE4_check_hidden_exit is replaced (emulator copy only)
    // so that exactly the exits in this mask (1 SW, 2 SE, 4 NE, 8 NW) are hidden; 0 shows them all.
    void setExitMask(int mask) { exitMask_ = mask; }
    static constexpr RomAddr kExitCheckPc{0, 0x9CE4};  // bank 0, sub_9CE4_check_hidden_exit

private:
    static void checkManualTile(emu::Nes& nes, RoomRender& out);
    enum class ObjectMode { Game, EditorHidden, EditorShown };
    RoomRender renderImpl(int roomId, const std::vector<std::uint8_t>& prg, const TileSolve* solve, ObjectMode mode) const;
    emu::Nes snapshot_;
    bool ready_ = false;
    bool revealExits_ = true;
    int extraFrames_ = 0;
    bool showHidden_ = false;
    int exitMask_ = -1;
    bool hidePlayer_ = false;
};

}  // namespace sol
