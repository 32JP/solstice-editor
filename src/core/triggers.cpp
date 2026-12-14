#include "core/triggers.hpp"

#include <algorithm>

#include "core/expand.hpp"
#include "core/objects.hpp"

namespace sol {

namespace {

constexpr int kBank0 = 0;

u8 rd(const Rom& rom, u16 a) { return rom.read(kBank0, a); }
// Where an address of the original game is now (see core/layout.hpp).
u16 at(u16 original) { return addrOfVerified(kBank0, original); }

// The code around the tables must be the original, or the addresses below mean something else. (In the expanded
// ROM the code is the expanded ROM's, which tablesInBank4() checks.)
bool codeLooksOriginal(const Rom& rom) {
    if (tablesInBank4(rom)) return true;
    return rd(rom, at(0x9CE9)) == 0xC9 && rd(rom, at(0x9CEE)) == 0xC9 && rd(rom, at(0x9D80)) == 0xC9 &&     // CMP #
           rd(rom, at(0x9CFE)) == 0xA9 && rd(rom, at(0x9CFF)) == (kExitTriggerTable & 0xFF) &&          // LDA #<tbl_9D42_exit_rules
           rd(rom, at(0x9D02)) == 0xA9 && rd(rom, at(0x9D03)) == (kExitTriggerTable >> 8) &&            // LDA #>tbl_9D42_exit_rules
           rd(rom, at(0x9D74)) == 0xA9 && rd(rom, at(0x9D75)) == (kObjectTriggerTable & 0xFF) &&        // LDA #<tbl_9DD3_object_rules
           rd(rom, at(0x9D78)) == 0xA9 && rd(rom, at(0x9D79)) == (kObjectTriggerTable >> 8);           // LDA #>tbl_9DD3_object_rules
}

std::vector<TriggerRule> readTable(const Rom& rom, int bank, u16 addr, int capacity) {
    std::vector<TriggerRule> out;
    for (int n = 0; n < capacity; ++n) {
        const u16 a = static_cast<u16>(addr + 4 * n);
        if (rom.read(bank, a) == 0xFF) break;
        out.push_back({rom.read(bank, a), rom.read(bank, static_cast<u16>(a + 1)), rom.read(bank, static_cast<u16>(a + 2)),
                       rom.read(bank, static_cast<u16>(a + 3))});
    }
    return out;
}

void writeTable(Rom& rom, int bank, u16 addr, int capacity, const std::vector<TriggerRule>& rules) {
    // Entries, the $FF end mark, and $FF over the bytes no longer used (never read by the game).
    u16 a = addr;
    for (const auto& r : rules) {
        rom.write(bank, a++, r.room);
        rom.write(bank, a++, r.item);
        rom.write(bank, a++, r.state);
        rom.write(bank, a++, r.mask);
    }
    const u16 end = static_cast<u16>(addr + 4 * capacity + 1);
    while (a < end) rom.write(bank, a++, 0xFF);
}

bool isKey(u8 item) { return item >= 0xD1 && item <= 0xD4; }
int detonatorNumber(u8 item) { return item == 0xFE ? 1 : item == 0xFF ? 2 : item == 0xFD ? 3 : 0; }

std::string itemEvent(const Rom& rom, u8 item) {
    return triggerItemName(rom, item) + (detonatorNumber(item) ? " is triggered" : " is collected");
}

std::string hex2(int v) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", v & 0xFF);
    return b;
}

int capacityOf(u16 table, u16 codeAfter) {
    return codeAfter > table ? (codeAfter - table - 1) / 4 : 0;
}

}  // namespace

TriggerSites triggerSites(const Rom& rom) {
    TriggerSites s;
    if (tablesInBank4(rom)) {
        const int b = kTablesBank;
        s.bank = b;
        s.exits = addrOf(b, kBank4ExitRules);
        s.exitsEnd = endOf(b, kBank4ExitRulesEnd);
        s.objects = addrOf(b, kBank4ObjectRules);
        s.objectsEnd = endOf(b, kBank4ObjectRulesEnd);
        s.staff6Room = addrOf(b, kBank4StaffChecks);
        s.staff6Exit = addrOf(b, static_cast<u16>(kBank4StaffChecks + 1));
        s.staff5Room = addrOf(b, static_cast<u16>(kBank4StaffChecks + 2));
        return s;
    }
    s.exits = kExitTriggerTable;
    s.exitsEnd = kExitTriggerTableEnd;
    s.objects = kObjectTriggerTable;
    s.objectsEnd = kObjectTriggerTableEnd;
    s.staff5Room = kStaff5RoomOperand;
    s.staff6Room = kStaff6RoomOperand;
    s.staff6Exit = kStaff6ExitOperand;
    return s;
}

int exitRuleCapacity(const Rom& rom) {
    const TriggerSites s = triggerSites(rom);
    return capacityOf(s.exits, s.exitsEnd);
}
int objectRuleCapacity(const Rom& rom) {
    const TriggerSites s = triggerSites(rom);
    return capacityOf(s.objects, s.objectsEnd);
}

TriggerTables readTriggerTables(const Rom& rom) {
    TriggerTables t;
    if (!codeLooksOriginal(rom)) return t;
    const TriggerSites s = triggerSites(rom);
    t.exits = readTable(rom, s.bank, s.exits, exitRuleCapacity(rom));
    t.objects = readTable(rom, s.bank, s.objects, objectRuleCapacity(rom));
    t.staff5Room = rom.read(s.bank, s.staff5Room);
    t.staff6Room = rom.read(s.bank, s.staff6Room);
    t.staff6Exit = rom.read(s.bank, s.staff6Exit);
    t.exitCapacity = exitRuleCapacity(rom);
    t.objectCapacity = objectRuleCapacity(rom);
    t.loaded = true;
    return t;
}

bool writeTriggerTables(Rom& rom, const TriggerTables& t, std::string* error) {
    if (!t.loaded) return true;
    const int exitCap = exitRuleCapacity(rom), objectCap = objectRuleCapacity(rom);
    if (static_cast<int>(t.exits.size()) > exitCap || static_cast<int>(t.objects.size()) > objectCap) {
        if (error)
            *error = "key/detonator tables hold " + std::to_string(exitCap) + " exit and " + std::to_string(objectCap) +
                     " object entries in this ROM";
        return false;
    }
    const TriggerSites s = triggerSites(rom);
    writeTable(rom, s.bank, s.exits, exitCap, t.exits);
    writeTable(rom, s.bank, s.objects, objectCap, t.objects);
    rom.write(s.bank, s.staff5Room, t.staff5Room);
    rom.write(s.bank, s.staff6Room, t.staff6Room);
    rom.write(s.bank, s.staff6Exit, t.staff6Exit);
    return true;
}

const std::vector<u8>& triggerItems() {
    static const std::vector<u8> items = {0xD1, 0xD2, 0xD3, 0xD4, 0xFE, 0xFF, 0xFD};
    return items;
}

std::string triggerItemName(const Rom& rom, u8 item) {
    if (const int d = detonatorNumber(item))
        return "Detonator #" + std::to_string(d) + " (" + hex2(0x29 + 2 * (d - 1)) + ")";
    if (isKey(item)) return "Key " + hex2(item) + " (" + objectInfo(rom, item).label + ")";
    return "item " + hex2(item);
}

std::string exitBitName(u8 bit) {
    switch (bit) {
        case kExitBitSW: return "SW";
        case kExitBitSE: return "SE";
        case kExitBitNE: return "NE";
        case kExitBitNW: return "NW";
        default: return hex2(bit);
    }
}

unsigned conditionalObjects(const TriggerTables& t, int roomId) {
    if (!t.loaded) return 0;
    if (t.staff5Room == roomId) return 7;
    unsigned m = 0;
    for (const auto& r : t.objects)
        if (r.room == roomId) m |= r.mask & 7u;
    return m;
}

unsigned conditionalExits(const TriggerTables& t, int roomId) {
    if (!t.loaded) return 0;
    if (t.staff6Room == roomId) return t.staff6Exit & 0x0Fu;  // the exit table is not used there
    unsigned m = 0;
    for (const auto& r : t.exits)
        if (r.room == roomId) m |= r.mask & 0x0Fu;
    return m;
}

std::vector<std::string> describeObjectTriggers(const Rom& rom, const TriggerTables& t, int roomId, int index) {
    std::vector<std::string> out;
    if (!t.loaded || index < 0 || index > 2) return out;
    if (t.staff5Room == roomId) out.push_back("Hidden until 5 staff pieces are collected");
    for (const auto& r : t.objects)
        if (r.room == roomId && (r.mask & (1u << index)))
            out.push_back((r.state == 0 ? "Hidden until " : "Hidden after ") + itemEvent(rom, r.item));
    return out;
}

std::vector<std::string> describeExitTriggers(const Rom& rom, const TriggerTables& t, int roomId, u8 exitBit) {
    std::vector<std::string> out;
    if (!t.loaded) return out;
    if (t.staff6Room == roomId) {
        if (t.staff6Exit == exitBit) out.push_back("Hidden until all 6 staff pieces are collected");
        return out;
    }
    for (const auto& r : t.exits)
        if (r.room == roomId && r.mask == exitBit)
            out.push_back((r.state == 0 ? "Hidden until " : "Hidden after ") + itemEvent(rom, r.item));
    return out;
}

bool isDetonator(u8 id) { return id == 0x29 || id == 0x2B || id == 0x2D; }
bool isTriggeredDetonator(u8 id) { return id == 0x2A || id == 0x2C || id == 0x2E; }
u8 triggeredDetonatorFor(u8 detonatorId) { return static_cast<u8>(detonatorId + 1); }
u8 detonatorItem(u8 detonatorId) { return detonatorId == 0x29 ? 0xFE : detonatorId == 0x2B ? 0xFF : 0xFD; }

std::vector<int> objectIndexMapping(const std::vector<Sprite>& before, const std::vector<Sprite>& after) {
    const std::size_t n = before.size(), m = after.size();
    std::vector<int> map(n, -1);
    if (m >= n) {
        // Same objects in another order (draw order changed): follow them.
        bool same = m == n;
        std::vector<bool> used(m, false);
        if (same)
            for (std::size_t i = 0; i < n && same; ++i) {
                std::size_t j = 0;
                while (j < m && (used[j] || !(after[j] == before[i]))) ++j;
                if (j == m) same = false;
                else used[j] = true, map[i] = static_cast<int>(j);
            }
        if (!same)  // edited in place or objects appended
            for (std::size_t i = 0; i < n; ++i) map[i] = static_cast<int>(i);
        return map;
    }
    // Objects removed (the editor removes one at a time): find which one, the others keep their order.
    auto mapWithout = [&](std::size_t r) {
        for (std::size_t i = 0, j = 0; i < n; ++i) map[i] = i == r ? -1 : static_cast<int>(j++);
    };
    if (m + 1 == n) {
        for (std::size_t r = 0; r < n; ++r) {
            bool ok = true;
            for (std::size_t i = 0, j = 0; i < n && ok; ++i)
                if (i != r) ok = before[i] == after[j++];
            if (ok) {
                mapWithout(r);
                return map;
            }
        }
        std::size_t r = 0;  // also edited: the first one that differs
        while (r < m && before[r] == after[r]) ++r;
        mapWithout(r);
        return map;
    }
    for (std::size_t i = 0; i < m; ++i) map[i] = static_cast<int>(i);  // several removed: keep the first ones
    return map;
}

void remapObjectRules(TriggerTables& t, const std::vector<int>& roomIds, const std::vector<int>& newIndex) {
    bool identity = true;
    for (std::size_t k = 0; k < newIndex.size(); ++k) identity &= newIndex[k] == static_cast<int>(k);
    if (identity) return;
    for (auto it = t.objects.begin(); it != t.objects.end();) {
        if (std::find(roomIds.begin(), roomIds.end(), it->room) == roomIds.end()) {
            ++it;
            continue;
        }
        u8 mask = 0;
        for (int k = 0; k < 3; ++k) {
            if (!(it->mask & (1u << k))) continue;
            if (k >= static_cast<int>(newIndex.size())) mask |= static_cast<u8>(1u << k);  // no object there
            else if (newIndex[static_cast<std::size_t>(k)] >= 0)
                mask |= static_cast<u8>(1u << newIndex[static_cast<std::size_t>(k)]);
        }
        mask |= it->mask & 0xF8;
        if ((it->mask & 7) && !(mask & 7)) {
            it = t.objects.erase(it);
            continue;
        }
        it->mask = mask;
        ++it;
    }
}

std::string syncDetonatorPairs(Room& room, TriggerTables& t, const std::vector<int>& roomIds) {
    std::string message;
    auto& sp = room.sprites;
    auto hasDetonatorFor = [&](u8 triggered) {
        return std::any_of(sp.begin(), sp.end(), [&](const Sprite& s) { return isDetonator(s.id) && triggeredDetonatorFor(s.id) == triggered; });
    };
    // 1. Triggered detonators whose detonator is gone (or extra copies) go too.
    for (int i = static_cast<int>(sp.size()) - 1; i >= 0; --i) {
        const u8 id = sp[static_cast<std::size_t>(i)].id;
        if (!isTriggeredDetonator(id)) continue;
        bool keep = hasDetonatorFor(id);
        for (int k = 0; k < i && keep; ++k) keep = sp[static_cast<std::size_t>(k)].id != id;
        if (keep) continue;
        std::vector<int> map(sp.size());
        for (std::size_t k = 0; k < sp.size(); ++k)
            map[k] = static_cast<int>(k) < i ? static_cast<int>(k) : static_cast<int>(k) == i ? -1 : static_cast<int>(k) - 1;
        sp.erase(sp.begin() + i);
        if (t.loaded) remapObjectRules(t, roomIds, map);
    }
    // 2. Every detonator has its triggered detonator at the same place.
    for (std::size_t d = 0; d < sp.size(); ++d) {
        if (!isDetonator(sp[d].id)) continue;
        const u8 tid = triggeredDetonatorFor(sp[d].id);
        auto it = std::find_if(sp.begin(), sp.end(), [&](const Sprite& s) { return s.id == tid; });
        if (it != sp.end()) {
            it->xy = sp[d].xy;
            it->dirZ = sp[d].dirZ;
            continue;
        }
        if (sp.size() >= 3) {
            message = "The room is full: the triggered detonator for this detonator needs one of its 3 objects.";
            continue;
        }
        Sprite trig = sp[d];
        trig.id = tid;
        std::vector<int> map(sp.size());
        for (std::size_t k = 0; k < sp.size(); ++k) map[k] = static_cast<int>(k < d ? k : k + 1);
        sp.insert(sp.begin() + static_cast<std::ptrdiff_t>(d), trig);
        if (t.loaded && !roomIds.empty()) {
            remapObjectRules(t, roomIds, map);
            const u8 item = detonatorItem(sp[d + 1].id);
            const TriggerRule hideTriggered{static_cast<u8>(roomIds.front()), item, 0x00, static_cast<u8>(1u << d)};
            const TriggerRule hideDetonator{static_cast<u8>(roomIds.front()), item, 0xFF, static_cast<u8>(1u << (d + 1))};
            for (const auto& r : {hideTriggered, hideDetonator}) {
                if (std::find(t.objects.begin(), t.objects.end(), r) != t.objects.end()) continue;
                if (static_cast<int>(t.objects.size()) >= t.objectCapacity) {
                    message = "The object table is full (" + std::to_string(t.objectCapacity) +
                              " entries): add the detonator's hide rules by hand after removing others.";
                    continue;
                }
                t.objects.push_back(r);
            }
        }
        ++d;  // skip the detonator, now one further
    }
    return message;
}

}  // namespace sol
