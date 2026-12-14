#include "core/teleporters.hpp"

#include <algorithm>
#include <cstdlib>

#include "core/expand.hpp"
#include "core/roombank.hpp"
#include "core/triggers.hpp"

namespace sol {

TeleporterSite teleporterSite(const Rom& rom) {
    if (tablesInBank4(rom))
        return {kTablesBank, addrOf(kTablesBank, kBank4Teleporters), endOf(kTablesBank, kBank4TeleportersEnd),
                static_cast<std::size_t>(2 * kBank4TeleporterPairs)};
    return {0, kTeleporterTable, kTeleporterTableEnd, kMaxTeleporterEntries};
}

std::vector<TeleporterEntry> readTeleporterTable(const Rom& rom) {
    const TeleporterSite s = teleporterSite(rom);
    std::vector<TeleporterEntry> out;
    for (int pair = 0; pair < 32; ++pair) {
        const u16 a = static_cast<u16>(s.table + pair * 8);
        if (rom.read(s.bank, a) == 0xFF) break;
        for (int k = 0; k < 2; ++k) {
            const u16 e = static_cast<u16>(a + k * 4);
            out.push_back({rom.read(s.bank, e), rom.read(s.bank, static_cast<u16>(e + 1)), rom.read(s.bank, static_cast<u16>(e + 2)),
                           rom.read(s.bank, static_cast<u16>(e + 3))});
        }
    }
    return out;
}

Teleporters readTeleporters(const Rom& rom) {
    Teleporters t;
    t.entries = readTeleporterTable(rom);
    const TeleporterSite site = teleporterSite(rom);
    t.capacity = site.capacity;
    if (site.bank == kTablesBank) {  // the expanded ROM's code (tablesInBank4)
        t.loaded = t.entries.size() <= site.capacity;
        return t;
    }
    auto op = [&](u16 originalPc, u8 code, int offset) {
        const u16 pc = addrOfVerified(0, originalPc);
        return rom.read(0, pc) == code && rom.read16(0, static_cast<u16>(pc + 1)) == static_cast<u16>(kTeleporterTable + offset);
    };
    // The code at $9521 must use the table where it is expected, and it must fit its space.
    t.loaded = op(0x9523, 0xDD, 0) && op(0x9528, 0xDD, 4) && op(0x9532, 0xBD, 0) && op(0x9540, 0xBD, 1) &&
               op(0x955A, 0xBD, 0) && t.entries.size() <= kMaxTeleporterEntries;
    return t;
}

bool writeTeleporters(Rom& rom, const Teleporters& t, std::string* error) {
    if (!t.loaded) return true;
    const TeleporterSite s = teleporterSite(rom);
    if (t.entries.size() > s.capacity || t.entries.size() % 2) {
        if (error) *error = "the teleporter table must hold at most " + std::to_string(s.capacity / 2) + " pairs";
        return false;
    }
    u16 a = s.table;
    for (const auto& e : t.entries)
        for (u8 v : {e.room, e.x, e.y, e.z}) rom.write(s.bank, a++, v);
    // $FF everywhere: the game compares the first pair before it looks for the end of the table.
    while (a < s.end) rom.write(s.bank, a++, 0xFF);
    return true;
}

std::optional<TeleportTarget> teleporterDestination(const std::vector<TeleporterEntry>& t, int room) {
    for (std::size_t p = 0; p + 1 < t.size(); p += 2) {
        // $9523: the first entry is checked first, then the second (CMP tbl,X / CMP tbl+4,X).
        const TeleporterEntry* to = t[p].room == room ? &t[p + 1] : t[p + 1].room == room ? &t[p] : nullptr;
        if (to) return TeleportTarget{to->room, to->x, to->y, to->z};
    }
    return std::nullopt;
}

bool isTeleporter(const SpecialBlock& b) { return (b.type & 7) == kSpecialTeleporter; }

int teleporterCount(const Room& r) {
    return static_cast<int>(std::count_if(r.specials.begin(), r.specials.end(), isTeleporter));
}

std::vector<int> teleporterRooms(const RoomBank& bank) {
    std::vector<int> out;
    std::vector<bool> seen(bank.rooms.size(), false);
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const auto i = static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(id)]);
        if (seen[i]) continue;
        seen[i] = true;
        if (teleporterCount(bank.rooms[i])) out.push_back(id);
    }
    return out;
}

static bool sameRoom(const RoomBank& bank, int a, int b) {
    if (a >= RoomBankLayout::kRoomCount || b >= RoomBankLayout::kRoomCount) return a == b;
    return bank.idToRoom[static_cast<std::size_t>(a)] == bank.idToRoom[static_cast<std::size_t>(b)];
}

int teleporterPairOf(const RoomBank& bank, const Teleporters& t, int id) {
    for (std::size_t i = 0; i < t.entries.size(); ++i)
        if (sameRoom(bank, t.entries[i].room, id)) return static_cast<int>(i / 2);
    return -1;
}

TeleporterEntry teleporterEntryFor(int room, const SpecialBlock& b) {
    return {static_cast<u8>(room), static_cast<u8>((b.xy >> 4) * 16 + 12), static_cast<u8>((b.xy & 0x0F) * 16 + 12),
            static_cast<u8>(b.z * 8 + 16)};
}

bool linkTeleporters(const RoomBank& bank, Teleporters& t, int a, int b, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (!t.loaded) return fail("this ROM's teleporter code or table is not the known one");
    if (t.entries.size() + 2 > t.capacity) return fail("the teleporter table is full");
    if (sameRoom(bank, a, b)) return fail("a teleporter cannot lead to its own room");
    if (teleporterPairOf(bank, t, a) >= 0 || teleporterPairOf(bank, t, b) >= 0) return fail("the room is already linked");
    std::vector<TeleporterEntry> add;
    for (int id : {a, b})
        for (const auto& s : bank.room(id).specials)
            if (isTeleporter(s)) {
                add.push_back(teleporterEntryFor(id, s));
                break;
            }
    if (add.size() != 2) return fail("both rooms need a teleporter block");
    t.entries.insert(t.entries.end(), add.begin(), add.end());
    return true;
}

void removeTeleporterPair(Teleporters& t, int pair) {
    const auto i = static_cast<std::size_t>(pair) * 2;
    if (pair < 0 || i + 2 > t.entries.size()) return;
    t.entries.erase(t.entries.begin() + static_cast<std::ptrdiff_t>(i), t.entries.begin() + static_cast<std::ptrdiff_t>(i + 2));
}

void removeTeleporterPairsOf(const RoomBank& bank, Teleporters& t, int id) {
    if (!t.loaded) return;
    for (int p; (p = teleporterPairOf(bank, t, id)) >= 0;) removeTeleporterPair(t, p);
}

int syncTeleporterTable(const RoomBank& bank, Teleporters& t) {
    if (!t.loaded) return 0;
    int changed = 0;
    for (auto& e : t.entries) {
        if (e.room >= RoomBankLayout::kRoomCount) continue;
        const SpecialBlock* first = nullptr;
        bool there = false;
        for (const auto& s : bank.room(e.room).specials) {
            if (!isTeleporter(s)) continue;
            if (!first) first = &s;
            const TeleporterEntry w = teleporterEntryFor(e.room, s);
            there |= (e.x - 4) / 16 == (w.x - 4) / 16 && (e.y - 4) / 16 == (w.y - 4) / 16 && e.z == w.z;
        }
        if (!first || there) continue;
        e = teleporterEntryFor(e.room, *first);
        ++changed;
    }
    return changed;
}

std::vector<TeleporterArrival> teleporterArrivals(const RoomBank& bank, const Teleporters& t, int id) {
    std::vector<TeleporterArrival> out;
    for (std::size_t i = 0; i < t.entries.size(); ++i) {
        if ((i ^ 1) >= t.entries.size()) break;
        const int from = t.entries[i ^ 1].room;
        if (!sameRoom(bank, t.entries[i].room, id) || from >= RoomBankLayout::kRoomCount) continue;
        if (!teleporterCount(bank.room(from))) continue;
        std::size_t to = t.entries.size();  // as teleporterDestination
        for (std::size_t p = 0; p + 1 < t.entries.size() && to == t.entries.size(); p += 2)
            to = t.entries[p].room == from ? p + 1 : t.entries[p + 1].room == from ? p : to;
        if (to == i) out.push_back({static_cast<int>(i), from, !teleporterCount(bank.room(id))});
    }
    return out;
}

bool teleporterOneWay(const RoomBank& bank, const Teleporters& t, int id) {
    const auto to = teleporterDestination(t.entries, id);
    if (!to || to->room >= RoomBankLayout::kRoomCount) return false;
    if (!teleporterCount(bank.room(to->room))) return true;
    const auto back = teleporterDestination(t.entries, to->room);
    return !back || !sameRoom(bank, back->room, id);
}

int objectHeight(const Rom& rom, u8 id) {
    return (id == 0 || id >= 0x80 ? 0x07 : rom.read(0, static_cast<u16>(addrOf(0, 0x9CA2) + id))) + 1;
}

int arrivalConflicts(const Rom& rom, const Room& r, const TeleporterEntry& e, std::string* what) {
    int n = 0;
    auto add = [&](const char* name) {
        if (!n++ && what) *what = name;
    };
    auto inBlock = [&](u8 xy, int z) {
        const int bottom = 8 + 8 * z;
        return std::abs((xy >> 4) * 16 + 12 - e.x) < 12 && std::abs((xy & 0x0F) * 16 + 12 - e.y) < 12 && bottom < e.z + kShadaxHeight &&
               e.z < bottom + 8;
    };
    for (const auto& b : r.blocks)
        if (b.z <= kMaxBlockZ && inBlock(b.xy, b.z)) add("a block");
    for (const auto& b : r.specials)
        if (inBlock(b.xy, b.z)) add("a special block");
    for (const auto& s : r.sprites) {
        if (isTriggeredDetonator(s.id)) continue;  // follows its detonator
        const int bottom = 8 + 8 * (s.dirZ & 0x0F);
        if (std::abs((s.xy >> 4) * 8 + 12 - e.x) < 7 && std::abs((s.xy & 0x0F) * 8 + 12 - e.y) < 7 && bottom < e.z + kShadaxHeight &&
            e.z < bottom + objectHeight(rom, s.id))
            add("an object");
    }
    return n;
}

int objectBlockOverlaps(const Rom& rom, const Room& r, std::string* what) {
    int n = 0;
    for (std::size_t o = 0; o < r.sprites.size(); ++o) {
        const Sprite& s = r.sprites[o];
        if (isTriggeredDetonator(s.id)) continue;
        const int x = (s.xy >> 4) * 8 + 12, y = (s.xy & 0x0F) * 8 + 12, bottom = 8 + 8 * (s.dirZ & 0x0F);
        const int top = bottom + objectHeight(rom, s.id);
        auto hit = [&](u8 xy, int z) {
            const int bz = 8 + 8 * z;
            return std::abs((xy >> 4) * 16 + 12 - x) < 12 && std::abs((xy & 0x0F) * 16 + 12 - y) < 12 && bz < top && bottom < bz + 8;
        };
        auto add = [&](const char* kind, std::size_t i) {
            if (!n++ && what) *what = "object " + std::to_string(o + 1) + " and " + kind + " " + std::to_string(i + 1);
        };
        for (std::size_t i = 0; i < r.blocks.size(); ++i)
            if (r.blocks[i].z <= kMaxBlockZ && hit(r.blocks[i].xy, r.blocks[i].z)) add("block", i);
        for (std::size_t i = 0; i < r.specials.size(); ++i)
            if (hit(r.specials[i].xy, r.specials[i].z)) add("special block", i);
    }
    return n;
}

int arrivalConflicts(const Rom& rom, const RoomBank& bank, int id, std::string* what) {
    int n = 0;
    for (const auto& a : teleporterArrivals(bank, bank.teleporters, id)) {
        std::string w;
        n += arrivalConflicts(rom, bank.room(id), bank.teleporters.entries[static_cast<std::size_t>(a.entry)], &w);
        if (what && what->empty()) *what = w;
    }
    return n;
}

}  // namespace sol
