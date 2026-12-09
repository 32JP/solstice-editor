#include "core/credits.hpp"

#include <algorithm>

#include "core/objects.hpp"
#include "core/roombank.hpp"

namespace sol {

CreditTable readCreditTable(const Rom& rom) {
    CreditTable t{};
    for (int i = 0; i < kCreditCount; ++i) {
        const u16 a = static_cast<u16>(kCreditTableAddr + i * 4);
        t[static_cast<std::size_t>(i)] = {rom.read(0, a), rom.read(0, static_cast<u16>(a + 1)),
                                          rom.read(0, static_cast<u16>(a + 2)), rom.read(0, static_cast<u16>(a + 3))};
    }
    return t;
}

bool creditTableFound(const Rom& rom) {
    auto op = [&](u16 originalPc, int offset) {
        const u16 pc = addrOfVerified(0, originalPc);
        return rom.read(0, pc) == 0xBD && rom.read16(0, static_cast<u16>(pc + 1)) == static_cast<u16>(kCreditTableAddr + offset);
    };
    return op(0x95E6, 0) && op(0x95EB, 1) && op(0x95F3, 2) && op(0x95FB, 3);
}

void writeCreditTable(Rom& rom, const CreditTable& table) {
    for (int i = 0; i < kCreditCount; ++i) {
        const u16 a = static_cast<u16>(kCreditTableAddr + i * 4);
        const auto& c = table[static_cast<std::size_t>(i)];
        rom.write(0, a, c.room);
        rom.write(0, static_cast<u16>(a + 1), c.x);
        rom.write(0, static_cast<u16>(a + 2), c.y);
        rom.write(0, static_cast<u16>(a + 3), c.z);
    }
}

std::vector<CreditPlacement> findCredits(const RoomBank& bank) {
    std::vector<CreditPlacement> out;
    std::vector<bool> seen(bank.rooms.size(), false);
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const auto idx = static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(id)]);
        if (seen[idx]) continue;
        seen[idx] = true;
        const Room& r = bank.rooms[idx];
        for (std::size_t s = 0; s < r.sprites.size(); ++s) {
            const int c = r.sprites[s].id - kFirstCreditId;
            if (c >= 0 && c < kCreditCount) out.push_back({c, id, static_cast<int>(s)});
        }
    }
    return out;
}

CreditCheckpoint checkpointFor(const RoomBank& bank, int room, int sprite) {
    const Room& r = bank.room(room);
    const Sprite& s = r.sprites[static_cast<std::size_t>(sprite)];
    CreditCheckpoint c;
    c.room = static_cast<u8>(room);
    c.x = static_cast<u8>(objectGameX(s.xy));
    c.y = static_cast<u8>(objectGameY(s.xy));
    // Respawn height: top of the highest block under the credit.
    const int top = supportLevelBelow(r, s.xy, s.dirZ & 0x0F) - 1;
    c.z = static_cast<u8>(0x18 + 8 * (top + 1));
    return c;
}

int supportLevelBelow(const Room& r, u8 xy, int level) {
    const int lo = xy & 0x0F, hi = xy >> 4;
    int top = -1;
    auto covers = [&](u8 bxy) {
        const int blo = bxy & 0x0F, bhi = bxy >> 4;
        return (blo == lo / 2 || blo == (lo + 1) / 2) && (bhi == hi / 2 || bhi == (hi + 1) / 2);
    };
    for (const auto& b : r.blocks)
        if (covers(b.xy) && b.z < level) top = std::max(top, static_cast<int>(b.z));
    for (const auto& b : r.specials)
        if (covers(b.xy) && b.z < level) top = std::max(top, static_cast<int>(b.z));
    return top + 1;
}

int syncCreditTable(RoomBank& bank) {
    const auto placed = findCredits(bank);
    int changed = 0;
    for (int c = 0; c < kCreditCount; ++c) {
        int count = 0;
        const CreditPlacement* p = nullptr;
        for (const auto& pl : placed)
            if (pl.credit == c) {
                ++count;
                p = &pl;
            }
        if (count != 1) continue;
        const CreditCheckpoint want = checkpointFor(bank, p->room, p->sprite);
        if (bank.credits[static_cast<std::size_t>(c)] != want) {
            bank.credits[static_cast<std::size_t>(c)] = want;
            ++changed;
        }
    }
    return changed;
}

}  // namespace sol
