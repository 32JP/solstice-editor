#pragma once
// The completion rate the game shows (pause menu, game over, "The end"): bank 2, $8122-$8277.
//
//   points = rooms visited x 1 + items picked up x GameExtras::itemPoints      (originally 5)
//   rate   = points x 100 / GameExtras::fullPoints, rounded down to 0.01%      (originally 512)
//
// Every room ID with its visited bit set counts, and every item bit ($C0-$FF): hats, potions, boots, keys, staff
// pieces, credits, and triggered detonators ($FD-$FF), which the game cannot tell from items here. The original has 252
// rooms and 52 items that can be reached: 252 + 52 x 5 = 512, so 100.00%.
// See _misc/documentation/extras.txt.
#include <string>
#include <vector>

#include "core/extras.hpp"
#include "core/roombank.hpp"

namespace sol {

// 16-bit math: the game multiplies the points (and what the division leaves over) by 100.
constexpr int kMaxCompletionPoints = 655;
// Highest rate the three places can show, in 0.01%. In the original the tens digit goes up to 10; with
// completionRatePatch() the game's conversion to digits is the limit (signed bytes).
constexpr int kMaxCompletionShown = 10999, kMaxCompletionShownFixed = 13799;

// What can be collected in the rooms as they are.
struct CompletionStats {
    int startRoom = 0;
    std::vector<int> rooms;  // can be entered: from the starting room through exits and linked teleporters
    std::vector<u8> items;   // item bits ($C0-$FF) placed in those rooms, each once
    // Not counted.
    std::vector<int> placeholders;    // empty rooms
    std::vector<int> shared;          // share their data with another room ID (the original's $A2)
    std::vector<int> stray;           // the others that cannot be entered
    std::vector<u8> itemsOutOfReach;  // placed, but only in rooms that cannot be entered
    std::vector<u8> itemsNotPlaced;

    int points(int itemPoints) const { return static_cast<int>(rooms.size()) + static_cast<int>(items.size()) * itemPoints; }
};
CompletionStats completionStats(const RoomBank& bank, int startRoom);
// The room a new game starts in (bank 0 $8D42).
int newGameRoom(const Rom& rom);
// "Detonator #1", "Magic boots", ...
std::string completionItemName(const Rom& rom, u8 item, const ObjectEdits& e);

// The rate the game works out for `points`, in 0.01%, with its 16-bit overflows.
int completionRate(int points, int fullPoints);
// Whether the game shows that rate correctly (`fixed`: with completionRatePatch(); without it the game over screen still
// leaves out the hundreds).
bool completionReadable(int points, int fullPoints, bool fixed = false);

// Sets fullPoints so that everything in `s` gives exactly 100.00%. itemPoints stays, unless that would be more points
// than the game can count: then it becomes the highest that is not.
void setFullCompletion(GameExtras& e, const CompletionStats& s);

}  // namespace sol
