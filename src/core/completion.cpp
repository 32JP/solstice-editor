#include "core/completion.hpp"

#include <algorithm>
#include <array>

#include "core/layout.hpp"
#include "core/objects.hpp"
#include "core/world_layout.hpp"

namespace sol {

namespace {
constexpr RomAddr kNewGameRoom{0, 0x8D42};  // LDA #room, STA ram_current_room in sub_8D17_set_default_player_stats

// The item bit an object sets, 0 = none.
u8 itemOf(u8 objectId) {
    if (objectId >= 0xC0 && objectId <= 0xF2) return objectId;
    return isDetonator(objectId) ? detonatorItem(objectId) : 0;
}
}  // namespace

int newGameRoom(const Rom& rom) {
    const u16 lda = addrOfVerified(0, 0x8D41);
    if (rom.read(0, lda) != 0xA9 || rom.read(0, static_cast<u16>(lda + 2)) != 0x85 || rom.read(0, static_cast<u16>(lda + 3)) != 0x15) return 0;
    const int room = rom.read(0, kNewGameRoom);
    return room < RoomBankLayout::kRoomCount ? room : 0;
}

CompletionStats completionStats(const RoomBank& bank, int startRoom) {
    constexpr int kCount = RoomBankLayout::kRoomCount;
    CompletionStats s;
    s.startRoom = startRoom;
    std::array<bool, kCount> reached{};
    std::vector<int> todo{startRoom};
    reached[static_cast<std::size_t>(startRoom)] = true;
    auto enter = [&](int id) {
        if (id >= kCount || reached[static_cast<std::size_t>(id)]) return;  // $FE: the ending
        reached[static_cast<std::size_t>(id)] = true;
        todo.push_back(id);
    };
    while (!todo.empty()) {
        const int id = todo.back();
        todo.pop_back();
        const Room& r = bank.room(id);
        for (int k = 0; k < kExitSideCount; ++k) {
            const Exit& e = r.exits[static_cast<std::size_t>(k)];
            const auto side = static_cast<ExitSide>(k);
            const bool vertical = side == ExitSide::Hole || side == ExitSide::Ceiling;
            if (e.present && (vertical || (e.position >> 3) <= kMaxExitZ)) enter(e.destination);
        }
        if (teleporterCount(r))
            if (const auto to = teleporterDestination(bank.teleporters.entries, id)) enter(to->room);
    }

    std::array<bool, 256> placed{}, counted{};
    for (int id = 0; id < kCount; ++id) {
        const Room& r = bank.room(id);
        const bool in = reached[static_cast<std::size_t>(id)];
        if (in) s.rooms.push_back(id);
        else if (isPlaceholderRoom(r)) s.placeholders.push_back(id);
        else if (bank.aliasesOf(id).size() > 1) s.shared.push_back(id);
        else s.stray.push_back(id);
        for (const Sprite& o : r.sprites)
            if (const u8 item = itemOf(o.id)) {
                placed[item] = true;
                if (in) counted[item] = true;
            }
    }
    for (int i = 0xC0; i <= 0xFF; ++i) {
        if (i > 0xF2 && i < 0xFD) continue;  // no such items
        const auto k = static_cast<std::size_t>(i);
        (counted[k] ? s.items : placed[k] ? s.itemsOutOfReach : s.itemsNotPlaced).push_back(static_cast<u8>(i));
    }
    return s;
}

std::string completionItemName(const Rom& rom, u8 item, const ObjectEdits& e) {
    return item >= 0xFD ? triggerItemName(rom, item) : objectName(item, e);
}

int completionRate(int points, int fullPoints) {
    if (fullPoints <= 0) return 0;
    const int product = (points * 100) & 0xFFFF;
    const int rest = (product % fullPoints * 100) & 0xFFFF;
    return product / fullPoints * 100 + rest / fullPoints;
}

bool completionReadable(int points, int fullPoints, bool fixed) {
    return points <= kMaxCompletionPoints && fullPoints >= 1 && fullPoints <= kMaxCompletionPoints &&
           completionRate(points, fullPoints) <= (fixed ? kMaxCompletionShownFixed : kMaxCompletionShown);
}

void setFullCompletion(GameExtras& e, const CompletionStats& s) {
    const int rooms = static_cast<int>(s.rooms.size()), items = static_cast<int>(s.items.size());
    if (items) e.itemPoints = static_cast<u8>(std::min<int>(e.itemPoints, (kMaxCompletionPoints - rooms) / items));
    e.fullPoints = static_cast<u16>(s.points(e.itemPoints));
}

}  // namespace sol
