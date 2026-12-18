#pragma once
// Tools > Edit objects: what some object IDs are, changed for the whole game.
//  - up/down movers: the Z range of the spike balls $14, $15, $17-$19 (operands of their handlers, bank 0
//    $A018-$A033). The moving blocks $08, $16 and $24 are read too (for the indicators) but never written.
//  - hats and potions ($C0-$CF, $DB-$EA): which of the five items an ID is. An item is spread over six tables:
//    what it gives (bank 0 tbl_93D8/tbl_940B), its picture in the room (tbl_9BAD), and the big picture's tilemap and
//    place (bank 2 tbl_84E8/tbl_8533, tbl_8452/tbl_849D), colours (tbl_A8DC/tbl_A90F) and text (tbl_AA8A/tbl_AABD).
//  - wall climbers ($1C-$23, $38-$41): whose graphics they use (handler pointers bank 0 tbl_9EE5/tbl_9EA3, first
//    animation frame tbl_9C62). Their routes stay.
// Each group is only read and written when the code around it is the original (its `ok` flag).
// See _misc/documentation/object edits.txt.
#include <array>
#include <string>

#include "core/rom.hpp"
#include "core/texts.hpp"

namespace sol {

struct ZRange {
    u8 bottom = 0, top = 0;  // game Z: 8 = floor, 8 per block level
    bool operator==(const ZRange& o) const { return bottom == o.bottom && top == o.top; }
};
constexpr int kMinMoverZ = 0x08;  // the floor
constexpr int kMaxMoverZ = 0x80;  // the highest Z room data can place an object at (level 15)

// Potions in the order of ram_potion_amount.
enum class ItemKind : u8 { Green, Yellow, Purple, Blue, Hat };
constexpr int kItemKinds = 5;
enum class ClimberLook : u8 { Troll, Ghost, Skeleton, Spider };
constexpr int kClimberLooks = 4;

constexpr int kMoverCount = 8, kItemCount = 32, kClimberCount = 18;
extern const std::array<u8, kMoverCount> kMoverIds;  // the five spike balls first
// Index into ObjectEdits' arrays, -1 when `id` is not one of those objects; and back.
int moverIndex(u8 id);
int itemIndex(u8 id);
int climberIndex(u8 id);
u8 itemId(int index);
u8 climberId(int index);
bool isSpikeBall(u8 id);  // the movers that can be edited

struct ObjectEdits {
    bool rangesOk = false, itemsOk = false, climbersOk = false;
    // Hats can become potions and the other way round. That needs the game fix itemPictureTilesPatch() (the big
    // picture's tiles), written when an ID needs it and taken out again when none does.
    bool mixOk = false;
    std::array<ZRange, kMoverCount> ranges;
    std::array<ItemKind, kItemCount> items;
    std::array<ClimberLook, kClimberCount> climbers;
    ObjectEdits();  // the original game's

    bool operator==(const ObjectEdits& o) const {
        return rangesOk == o.rangesOk && itemsOk == o.itemsOk && climbersOk == o.climbersOk && mixOk == o.mixOk &&
               ranges == o.ranges && items == o.items && climbers == o.climbers;
    }
    bool mixesItems() const;  // a hat ID is a potion, or a potion ID a hat
};
const ObjectEdits& originalObjectEdits();

ObjectEdits readObjectEdits(const Rom& rom);
// Fails (ROM untouched) on bad values. Does not write the big pictures' texts and colours: those pointers belong to
// GameTexts (syncItemTexts).
bool writeObjectEdits(Rom& rom, const ObjectEdits& e, std::string* error);

// The big picture text and palette of each item ID follow what the item is.
void syncItemTexts(GameTexts& t, const ObjectEdits& e);
// Every item ID's text and palette are those of what it is (checked after reading a ROM).
bool itemTextsMatch(const GameTexts& t, const ObjectEdits& e);

const char* itemKindName(ItemKind k);           // "Blue potion", "Hat"
const char* climberLookName(ClimberLook l);     // "Troll"
std::array<u8, 2> itemKindColours(ItemKind k);  // the colours of an original placement

// An object's picture in the room: 16x24 pixels, values 0 (transparent) to 3. Colours 1, 2, 3 are the object's
// first colour, its second colour and black. `frame`: ram_obj_anim_id.
constexpr int kObjectPicW = 16, kObjectPicH = 24;
using ObjectPicture = std::array<u8, kObjectPicW * kObjectPicH>;
ObjectPicture objectPicture(const Rom& rom, u8 frame);
// The frame object `id` starts with.
u8 objectFirstFrame(const Rom& rom, u8 id, const ObjectEdits& e);

}  // namespace sol
