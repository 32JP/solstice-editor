#pragma once
// Title-screen gameplay demos (bank 0 tables at $BAB2, input data at $BACE-$BB9F).
// See _misc/documentation/gameplay demos.txt. Demo 7 is never played and shares demo 1's input data.
//
// Input data: two-byte commands (button or $FE wait, then distance/time); a single $FF ends it.
#include <array>
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"

namespace sol {

constexpr int kDemoCount = 7;
constexpr RomAddr kDemoRooms{0, 0xBAB2};
constexpr RomAddr kDemoExits{0, 0xBAB9};
constexpr RomAddr kDemoPtrLo{0, 0xBAC0};
constexpr RomAddr kDemoPtrHi{0, 0xBAC7};
constexpr RomAddr kDemoPoolStart{0, 0xBACE};
constexpr RomEnd kDemoPoolEnd{0, 0xBBA0};  // exclusive; code follows
// Where the tables are in `rom`: bank 0 as above, or bank 4 in the expanded ROM (core/expand.hpp: 2 KB of input).
struct DemoSites {
    int bank = 0;
    u16 rooms = 0, exits = 0, ptrLo = 0, ptrHi = 0, pool = 0, poolEnd = 0;
};
DemoSites demoSites(const Rom& rom);
// Bytes of input all demos share in `rom`.
int demoPoolSize(const Rom& rom);

struct Demos {
    bool loaded = false;  // false: unknown code, leave the ROM's demos alone
    std::array<u8, kDemoCount> room{};
    std::array<u8, kDemoCount> exit{};          // 1 SW, 2 SE, 4 NE, 8 NW
    std::array<int, kDemoCount> inputOf{};      // demo -> index into inputs
    std::vector<std::vector<u8>> inputs;        // raw bytes including the final $FF
    int poolSize = 0xBBA0 - 0xBACE;             // input bytes the ROM it was read from has (demoPoolSize())
    int bytesUsed() const;
    bool operator==(const Demos& o) const {
        return loaded == o.loaded && room == o.room && exit == o.exit && inputOf == o.inputOf && inputs == o.inputs;
    }
};

// --- Making demo input from a recording (core/fm2.hpp, render/demo_runner.hpp) -------------------
//
// The demo player (sub_BBA0_demo_buttons) runs once per game tick and gives the game its buttons:
//   - waiting ($FE n): the tick the command is read gives the previous command's buttons again,
//     then n-1 ticks nothing; the next command is read on the tick the count runs out;
//   - A/B (or any value with $40/$80): one tick, the next command is read on the following tick;
//   - a direction holds until Shadax's coordinate equals the second byte: Y for right ($01, Y+2 a
//     tick) and left ($02), X for down ($04, X+2) and up ($08). The check comes before he moves;
//   - $FF ends the demo. Every room entry (also a restart after death, or the end of an item's
//     message) reads one more command whose buttons are not used (loc_880A_start_room), and starting the demo
//     reads one (sub_BA8F_start_demo).
// Value $00 with a coordinate acts as a direction that gives no buttons.
struct DemoEvent {
    enum Kind : u8 { Tick, PauseTick, RoomEntry };  // PauseTick: an item's message waits for A ($8AF4)
    Kind kind = Tick;
    u8 buttons = 0;  // what the game got (ram_copy_buttons)
    u8 x = 0, y = 0, z = 0, room = 0;  // Shadax before the tick
    u8 lastDir = 0;  // ram_07B6_held_direction before the tick: the direction he kept walking in
    bool jumped = false;  // recording: a jump started on this tick ($A4C9), so A was needed here
    u8 facing = 0;        // Shadax's direction (ram_obj_direction_1 bits 0-1)
    std::array<u8, 9> others{};  // object slots 1-3: X, Y, Z each (what he pushes, carries or meets)
    // Same place: room, Shadax (also where he faces) and the other objects.
    bool samePlace(const DemoEvent& o) const {
        return kind == o.kind && room == o.room && x == o.x && y == o.y && z == o.z && facing == o.facing && others == o.others;
    }
    bool operator==(const DemoEvent& o) const {
        return kind == o.kind && buttons == o.buttons && x == o.x && y == o.y && z == o.z && room == o.room;
    }
};

// What the demo has to give the game, tick by tick: Start/Select are left out, two directions become
// the one the game moved in, and only A counts while an item's message waits.
std::vector<DemoEvent> normalizeDemoEvents(std::vector<DemoEvent> ev);
// Commands (ending with $FF) that give the game the buttons of the first `ticks` tick events of
// `ev` (normalized), tick for tick. Events after those give Shadax's positions after the last tick.
std::vector<u8> compileDemo(const std::vector<DemoEvent>& ev, int ticks);
// The demo player run against recorded positions: the buttons it gives per tick event, up to
// `ticks` ticks or $FF. Returns the tick on which it read $FF (-1: not within the events).
int simulateDemo(const std::vector<u8>& input, const std::vector<DemoEvent>& ev, int ticks, std::vector<u8>* buttons);
// One command in words ("walk down until X = $3C").
std::string describeDemoCommand(u8 cmd, u8 arg);

Demos readDemos(const Rom& rom);
bool writeDemos(Rom& rom, const Demos& d, std::string* error);  // fails (ROM untouched) when too long
// Demo `slot` (1-7) gets `input`. Input it shares with another played demo is split off; the unused
// demo 7 keeps sharing.
void setDemoInput(Demos& d, int slot, const std::vector<u8>& input);
// Demo `slot` plays the same as `other` (room, exit and input: no bytes of its own).
void repeatDemo(Demos& d, int slot, int other);
// Leaves out input data no demo uses.
void pruneDemoInputs(Demos& d);
// Every demo: room $00, exit $01, stand still and end.
void clearDemos(Demos& d);

}  // namespace sol
