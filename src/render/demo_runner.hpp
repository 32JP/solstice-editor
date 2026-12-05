#pragma once
// Title-screen gameplay demos in the embedded emulator: playing them, and recording an input movie
// (core/fm2.hpp) the way a demo would play it, for core/demos.hpp's compileDemo.
//
// init() boots the ROM without pressing anything until the title screen starts its first demo
// (bank 0 $80B1: JSR sub_87E3) and keeps that machine state. A run patches the demo's room and exit
// (and input) into its copy of the PRG and sets the demo number (ram_07A2_demo_number).
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/demos.hpp"
#include "emu/nes.hpp"

namespace sol {

class DemoRunner {
public:
    static constexpr RomAddr kDemoStartPc{0, 0x80B1};      // JSR sub_87E3_gameplay_demos_in_intro
    static constexpr RomAddr kTickPc{0, 0x8894};           // JSR sub_BBA0_demo_buttons (game loop)
    static constexpr RomAddr kTickDonePc{0, 0x8897};       // LDA ram_copy_buttons
    static constexpr RomAddr kPauseTickPc{0, 0x8AFD};      // JSR sub_BBA0_demo_buttons (an item's message)
    static constexpr RomAddr kPauseTickDonePc{0, 0x8B00};  // LDA ram_copy_buttons
    static constexpr RomAddr kRoomEntryPc{0, 0x880A};      // loc_880A_start_room: a demo reads a command here
    static constexpr RomAddr kRoomResetPc{0, 0x882E};      // STA ram_frm_cnt (frames in the room = 0)
    static constexpr RomAddr kEndPc{0, 0x889D};            // RTS: the demo gave $FF
    static constexpr RomAddr kJumpPc{0, 0xA4C9};           // LDA ram_jump_height: A starts a jump
    static constexpr u16 kExtraInput = 0x6000;       // checks only: input too long for the ROM (Nes::setExtraRom)

    bool init(const std::vector<u8>& ines, std::string* error = nullptr);
    bool ready() const { return ready_; }

    struct Run {
        bool ok = false;
        std::string error;
        std::vector<DemoEvent> events;  // from the first room entry on
        int ticks = 0;                  // tick events that are part of the movie (record) / before the end (play)
        int frames = 0;
        bool ended = false;             // play: the demo gave $FF
        DemoEvent start;                // record: Shadax when the movie's first frame starts
    };
    // Demo `slot` (1-7) entering `room` by `exit`, but the game gets the movie's buttons (Start and
    // Select left out). The movie's first frame is the one after the room has run `framesInRoom` frames
    // (Fm2Movie::framesInRoom). Two more ticks are recorded after the movie (positions only).
    Run record(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& movie, int framesInRoom) const;
    // Demo `slot` as the ROM has it, until it ends or `maxTicks`.
    Run play(const std::vector<u8>& prg, int slot, int maxTicks = 20000) const;
    // The same with `input` as the demo's commands (written at the start of the input data in the
    // emulator's copy only, or at kExtraInput when longer) and the given room/exit. With `stopAt`
    // (a recording) it stops at the first tick where Shadax is somewhere else.
    Run play(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& input, int maxTicks = 20000,
             const std::vector<DemoEvent>* stopAt = nullptr) const;

    // Commands for a recording (record()): compileDemo, then simplifications that are kept only when the
    // demo still takes Shadax along exactly the same path, tick for tick (played in the emulator):
    // A/B held for several ticks pressed for one, and a one-tick press held one tick longer when that
    // saves a command. Before that, held buttons are cut down to the ticks the game reacts to: B only
    // counts when pressed (the tick after a tick without it), A only where a jump starts (also the
    // jumps a held A gives on landing). Presses the path still needs (e.g. A+B for a drop and jump in
    // the air) are put back. `difference` is the first tick where the demo differs from the recording (-1: none).
    struct Made {
        std::vector<u8> input;
        int difference = -1;
        std::string differenceText;
        int trimmedTicks = 0;  // ticks that lost held A/B
        int simplified = 0;  // places changed
        int bytesSaved = 0;
    };
    Made make(const std::vector<u8>& prg, int slot, int room, int exit, const Run& recording) const;

    // Plays from a machine about to start a demo (e.g. stopped at kDemoStartPc).
    static Run playMachine(emu::Nes nes, int maxTicks = 20000, const std::vector<DemoEvent>* stopAt = nullptr);
    // Machine about to start demo `slot` (for watching it). Stops at kEndPc (breakpoint set).
    emu::Nes machine(const std::vector<u8>& prg, int slot) const;
    // Patched PRG copy: the slot's room/exit (and input at the start of the input data if not empty).
    static std::vector<u8> patched(const std::vector<u8>& prg, int slot, int room, int exit, const std::vector<u8>& input);

private:
    emu::Nes snapshot_;
    bool ready_ = false;
};

// First tick where `test` differs from `ref` (positions, room, entries), -1 if the first `ticks` agree.
int firstDifference(const std::vector<DemoEvent>& ref, const std::vector<DemoEvent>& test, int ticks, std::string* what);

}  // namespace sol
