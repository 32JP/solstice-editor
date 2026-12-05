#pragma once
// Exits and objects that keys, detonators and staff pieces hide or reveal (bank 0).
//
//  - 5 staff pieces (sub_9D6F_hide_objects, CMP #room at $9D81): every object of one room is hidden until 5 staff
//    pieces are collected. The object table below is not used for that room once they are.
//  - 6 staff pieces (sub_9CE4_check_hidden_exit, CMP #room at $9CEA, CMP #exit at $9CEF): one exit of one room is hidden
//    until all 6 pieces are collected. The exit table is not used for that room.
//  - Exit table tbl_9D42_exit_rules (11 entries of room, item, state, exit + $FF): in that room the exit is hidden
//    while the item's picked state ($00 = not yet, $FF = picked/triggered) equals the state byte. Only
//    the first entry of a room whose state matches counts.
//  - Object table tbl_9DD3_object_rules (9 entries of room, item, state, slots + $FF): same test; every matching
//    entry hides the object slots in its bit mask (bit 0 = the room's first object).
// Items are bonus IDs ($C0 + index): keys $D1-$D4, detonators $FE (#1, object $29), $FF (#2, $2B) and
// $FD (#3, $2D). The tables are followed by code, so they cannot grow.
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"
#include "core/room.hpp"

namespace sol {


constexpr RomAddr kExitTriggerTable{0, 0x9D42};
constexpr RomAddr kObjectTriggerTable{0, 0x9DD3};
constexpr int kExitTriggerCapacity = 11;
constexpr int kObjectTriggerCapacity = 9;
constexpr RomAddr kStaff5RoomOperand{0, 0x9D81};
constexpr RomAddr kStaff6RoomOperand{0, 0x9CEA};
constexpr RomAddr kStaff6ExitOperand{0, 0x9CEF};
constexpr u8 kNoRoom = 0xFF;  // never the current room: the check is off

// Exit bits as the game passes them to sub_9CE4_check_hidden_exit.
constexpr u8 kExitBitSW = 0x01, kExitBitSE = 0x02, kExitBitNE = 0x04, kExitBitNW = 0x08;

struct TriggerRule {
    u8 room = 0;
    u8 item = 0xD1;
    u8 state = 0x00;  // $00: hidden until the item is collected; $FF: hidden once it is
    u8 mask = 0;      // exit bit (exit rules) or object slot bits (object rules)
    bool operator==(const TriggerRule& o) const {
        return room == o.room && item == o.item && state == o.state && mask == o.mask;
    }
};

struct TriggerTables {
    bool loaded = false;
    std::vector<TriggerRule> exits;
    std::vector<TriggerRule> objects;
    u8 staff5Room = 0xE0;
    u8 staff6Room = 0xF3;
    u8 staff6Exit = kExitBitNW;
    bool operator==(const TriggerTables& o) const {
        return loaded == o.loaded && exits == o.exits && objects == o.objects && staff5Room == o.staff5Room &&
               staff6Room == o.staff6Room && staff6Exit == o.staff6Exit;
    }
};

TriggerTables readTriggerTables(const Rom& rom);
// Fails (ROM untouched) when a table has more entries than fit.
bool writeTriggerTables(Rom& rom, const TriggerTables& t, std::string* error);

// Items rules can use, in menu order, and their names ("Key $D2 (top right)", "Detonator #1").
const std::vector<u8>& triggerItems();
std::string triggerItemName(const Rom& rom, u8 item);
std::string exitBitName(u8 bit);  // "NW" ...

// Object slots (bit k = object k) that change state in a room, and exits (bits) that do.
unsigned conditionalObjects(const TriggerTables& t, int roomId);
unsigned conditionalExits(const TriggerTables& t, int roomId);
// Sentences for the tooltip/panel: "Hidden until Key $D1 is collected" etc.
std::vector<std::string> describeObjectTriggers(const Rom& rom, const TriggerTables& t, int roomId, int index);
std::vector<std::string> describeExitTriggers(const Rom& rom, const TriggerTables& t, int roomId, u8 exitBit);

// Detonator pairs: detonator $29/$2B/$2D, triggered detonator $2A/$2C/$2E, item $FE/$FF/$FD.
bool isDetonator(u8 id);
bool isTriggeredDetonator(u8 id);
u8 triggeredDetonatorFor(u8 detonatorId);
u8 detonatorItem(u8 detonatorId);  // $FE/$FF/$FD

// How the objects of a room moved between two versions of its list: newIndex[old] (-1 = removed).
// Handles one removal, appended objects and reordering (what the editor's edits do).
std::vector<int> objectIndexMapping(const std::vector<Sprite>& before, const std::vector<Sprite>& after);
// Rewrites the object rules of the given room IDs for that mapping (rules left without objects go).
void remapObjectRules(TriggerTables& t, const std::vector<int>& roomIds, const std::vector<int>& newIndex);

// Keeps every detonator's triggered detonator in step: added right before it (the original order),
// at the same position, removed with it. New pairs get the two rules the original rooms use
// (triggered one hidden until the detonator is triggered, detonator hidden after). Returns a message
// when something could not be done (room full, table full), else empty.
std::string syncDetonatorPairs(Room& room, TriggerTables& t, const std::vector<int>& roomIds);

}  // namespace sol
