#include "core/roombank.hpp"

#include <algorithm>
#include <cstdio>
#include <map>

#include "core/expand.hpp"

namespace sol {

namespace {
std::string hex4(unsigned v) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "$%04X", v);
    return buf;
}
}  // namespace

std::string roomName(int id) {
    if (id == kIntroRoom) return "Intro";
    if (id == kEndingRoom) return "Ending";
    char buf[16];
    std::snprintf(buf, sizeof buf, "Room $%02X", static_cast<unsigned>(id));
    return buf;
}

CutsceneLoaders cutsceneLoaders(const Rom& rom) {
    CutsceneLoaders out;
    // Twice in a row: LDA #lo, STA $16, LDA #hi, STA $17, JMP loc_A764_analyze_room_data.
    auto loader = [&](unsigned a) {
        auto at = [&](unsigned k) { return rom.read(0, static_cast<u16>(a + k)); };
        return at(0) == 0xA9 && at(2) == 0x85 && at(3) == 0x16 && at(4) == 0xA9 && at(6) == 0x85 && at(7) == 0x17 && at(8) == 0x4C;
    };
    constexpr unsigned kSize = 11;
    for (unsigned a = 0x8000; a + 2 * kSize <= 0xFE00; ++a) {
        if (!loader(a) || !loader(a + kSize) ||
            rom.read16(0, static_cast<u16>(a + 9)) != rom.read16(0, static_cast<u16>(a + kSize + 9)))
            continue;
        out.found = true;
        for (unsigned k = 0; k < 2; ++k) {
            const unsigned c = a + k * kSize;
            out.code[k] = static_cast<u16>(c);
            out.room[k] = static_cast<u16>(rom.read(0, static_cast<u16>(c + 1)) | (rom.read(0, static_cast<u16>(c + 5)) << 8));
        }
        break;
    }
    return out;
}

u16 roomDataAddress(const Rom& rom, int id) {
    if (isCutsceneRoom(id)) {
        const CutsceneLoaders c = cutsceneLoaders(rom);
        return c.found ? c.room[static_cast<std::size_t>(id - kIntroRoom)] : u16{0};
    }
    if (id < 0 || id >= RoomBankLayout::kRoomCount) return 0;
    return static_cast<u16>(rom.read(Rom::kRoomBank, static_cast<u16>(RoomBankLayout::kPtrLo + id)) |
                            (rom.read(Rom::kRoomBank, static_cast<u16>(RoomBankLayout::kPtrHi + id)) << 8));
}

std::vector<int> RoomBank::aliasesOf(int id) const {
    if (isCutsceneRoom(id)) return {id};
    std::vector<int> ids;
    const int idx = idToRoom[static_cast<std::size_t>(id)];
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i)
        if (idToRoom[static_cast<std::size_t>(i)] == idx) ids.push_back(i);
    return ids;
}

std::size_t RoomBank::dropRawChunks() {
    std::size_t freed = 0;
    layout.erase(std::remove_if(layout.begin(), layout.end(),
                                [&](const Chunk& c) {
                                    if (auto* raw = std::get_if<RawChunk>(&c)) {
                                        freed += raw->bytes.size();
                                        return true;
                                    }
                                    return false;
                                }),
                 layout.end());
    return freed;
}

int RoomBank::dropCutsceneObjects() {
    int n = 0;
    for (int id : {kIntroRoom, kEndingRoom}) {
        n += static_cast<int>(room(id).sprites.size());
        room(id).sprites.clear();
    }
    return n;
}

Room blankRoom() {
    Room r;
    r.palette = {0x27, 0x17, 0x37};
    r.size = 0x18;  // 3x3
    return r;
}

void RoomBank::clearAll() {
    const Room intro = room(kIntroRoom), ending = room(kEndingRoom);
    rooms.assign(RoomBankLayout::kRoomCount, blankRoom());
    layout.clear();
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) {
        idToRoom[static_cast<std::size_t>(i)] = i;
        layout.emplace_back(RoomChunk{i});
    }
    for (int id : {kIntroRoom, kEndingRoom}) {
        const int index = static_cast<int>(rooms.size());
        rooms.push_back(id == kIntroRoom ? intro : ending);
        idToRoom[static_cast<std::size_t>(id)] = index;
        layout.emplace_back(RoomChunk{index});
    }
    if (routes.loaded) {
        routes.bodies.assign(kRouteCount, {});
        for (int i = 0; i < kRouteCount; ++i) routes.routeToBody[static_cast<std::size_t>(i)] = i;
    }
    triggers.exits.clear();
    triggers.objects.clear();
    triggers.staff5Room = triggers.staff6Room = kNoRoom;
    clearDemos(demos);
    if (teleporters.loaded) teleporters.entries.clear();
}

std::size_t RoomBank::usedBytes() const {
    std::size_t n = 0;
    for (const auto& c : layout) {
        if (auto* rc = std::get_if<RoomChunk>(&c))
            n += rooms[static_cast<std::size_t>(rc->roomIndex)].encodedSize();
        else
            n += std::get<RawChunk>(c).bytes.size();
    }
    return n;
}

std::vector<std::string> RoomBank::tablesNotFound() const {
    std::vector<std::string> out;
    if (!creditsLoaded) out.emplace_back("credit checkpoints");
    if (!routes.loaded) out.emplace_back("climber routes");
    if (!triggers.loaded) out.emplace_back("key/detonator rules");
    if (!demos.loaded) out.emplace_back("gameplay demos");
    if (!teleporters.loaded) out.emplace_back("teleporters");
    if (!texts.loaded) out.emplace_back("texts");
    if (!extras.valuesOk) out.emplace_back("lives and potions");
    if (!extras.palettesOk) out.emplace_back("palettes");
    if (!extras.presentsOk) out.emplace_back("title logo");
    if (!extras.completionOk) out.emplace_back("completion rate");
    if (!extras.cheatOk) out.emplace_back("cheat code");
    if (!objectEdits.rangesOk) out.emplace_back("spike ball heights");
    if (!objectEdits.itemsOk) out.emplace_back("hats and potions");
    if (!objectEdits.climbersOk) out.emplace_back("climber graphics");
    return out;
}

std::vector<RoomRegion> roomRegions(const Rom& rom) {
    std::vector<RoomRegion> out = {{RoomBankLayout::kRegionStart, RoomBankLayout::kRegionEnd}};
    if (tablesInBank4(rom)) out.push_back({kRoomRegion2Start, kRoomRegion2End});
    return out;
}

std::size_t roomDataCapacity(const Rom& rom) {
    std::size_t n = 0;
    for (const auto& r : roomRegions(rom)) n += r.size();
    return n;
}

bool decodeRoomBank(const Rom& rom, RoomBank& out, std::string* error) {
    using L = RoomBankLayout;
    const int bank = Rom::kRoomBank;
    out = RoomBank{};

    // The game must read the rooms where the editor writes them: the pointer tables at $8000/$80FD (used at
    // $FECC/$FED1, which never move), and the region from the first room to the climber route step's code ($E5F2, its
    // entry in the bank switch table at $FFCA), with the two cut-scene rooms in it. A ROM whose code differs there is
    // refused rather than written over.
    const CutsceneLoaders loaders = cutsceneLoaders(rom);
    auto refuse = [&](const std::string& what) {
        if (error)
            *error = "the room data is not where the original game has it (" + what +
                     "). This ROM's code was changed, so the editor does not open it: rooms written into it would "
                     "overwrite other data. If it was built from a disassembly, open that folder instead (File > Open "
                     "disassembly folder)";
        return false;
    };
    auto refuseCutscene = [&](u16 addr) {
        return refuse((addr == loaders.room[0] ? "the intro room is at " : "the ending room is at ") + hex4(addr) +
                      ", which is not room data of its own");
    };
    if (rom.read(bank, 0xFECC) != 0xBD || rom.read16(bank, 0xFECD) != L::kPtrLo || rom.read(bank, 0xFED1) != 0xBD ||
        rom.read16(bank, 0xFED2) != L::kPtrHi)
        return refuse("the room pointer code at bank 3 $FECC differs");
    if (!loaders.found) return refuse("the code that loads the intro and ending rooms was not found");
    if (!rom.expanded() && rom.read16(bank, 0xFFCA) + 1 < L::kRegionEnd)
        return refuse("the climber route code after the rooms is at " + hex4(rom.read16(bank, 0xFFCA) + 1u) +
                      ", the original game has it at " + hex4(L::kRegionEnd));

    const std::vector<RoomRegion> regions = roomRegions(rom);
    std::array<u16, kRoomSlots> ptr{};
    std::map<u16, int> addrToIndex;  // sorted by address
    for (int i = 0; i < kRoomSlots; ++i) {
        ptr[static_cast<std::size_t>(i)] = isCutsceneRoom(i) ? loaders.room[static_cast<std::size_t>(i - kIntroRoom)] : roomDataAddress(rom, i);
        const u16 p = ptr[static_cast<std::size_t>(i)];
        bool inside = false;
        for (const auto& r : regions) inside = inside || (p >= r.start && p < r.end);
        if (isCutsceneRoom(i) && (!inside || addrToIndex.count(p))) return refuseCutscene(p);
        if (!inside) {
            if (error) *error = "room pointer " + std::to_string(i) + " = " + hex4(p) + " outside room region";
            return false;
        }
        addrToIndex.emplace(p, 0);
    }

    // Each region in address order: rooms, the bytes between them, and its rest (unless that is all $FF: free).
    auto isCutsceneAddr = [&](u16 a) { return a == loaders.room[0] || a == loaders.room[1]; };
    for (std::size_t ri = 0; ri < regions.size(); ++ri) {
        const RoomRegion& reg = regions[ri];
        u16 cursor = reg.start, previous = 0;
        for (auto it = addrToIndex.lower_bound(reg.start); it != addrToIndex.end() && it->first < reg.end; ++it) {
            const u16 addr = it->first;
            if (addr < cursor) {
                if (isCutsceneAddr(addr) || isCutsceneAddr(previous)) return refuseCutscene(isCutsceneAddr(addr) ? addr : previous);
                if (error) *error = "overlapping room data at " + hex4(addr);
                return false;
            }
            if (addr > cursor) {
                RawChunk raw;
                raw.originalAddr = cursor;
                for (u16 a = cursor; a < addr; ++a) raw.bytes.push_back(rom.read(bank, a));
                out.layout.emplace_back(std::move(raw));
            }
            u16 end = 0;
            auto room = decodeRoom(rom, bank, addr, &end, error);
            if (!room) return isCutsceneAddr(addr) ? refuseCutscene(addr) : false;
            it->second = static_cast<int>(out.rooms.size());
            out.rooms.push_back(std::move(*room));
            out.layout.emplace_back(RoomChunk{it->second});
            cursor = end;
            previous = addr;
        }
        if (cursor > reg.end) {
            if (error) *error = "last room runs past region end (" + hex4(cursor) + ")";
            return false;
        }
        if (cursor < reg.end) {
            RawChunk raw;
            raw.originalAddr = cursor;
            bool allFF = true;
            for (u16 a = cursor; a < reg.end; ++a) {
                raw.bytes.push_back(rom.read(bank, a));
                allFF = allFF && raw.bytes.back() == 0xFF;
            }
            if (!allFF) out.layout.emplace_back(std::move(raw));
        }
    }
    out.capacity = roomDataCapacity(rom);
    for (int i = 0; i < kRoomSlots; ++i)
        out.idToRoom[static_cast<std::size_t>(i)] = addrToIndex.at(ptr[static_cast<std::size_t>(i)]);
    out.creditsLoaded = creditTableFound(rom);
    if (out.creditsLoaded) out.credits = readCreditTable(rom);
    out.routes = readClimberRoutes(rom);
    out.triggers = readTriggerTables(rom);
    out.demos = readDemos(rom);
    out.teleporters = readTeleporters(rom);
    out.texts = readTexts(rom);
    out.extras = readExtras(rom);
    out.objectEdits = readObjectEdits(rom);
    if (!itemTextsMatch(out.texts, out.objectEdits)) out.objectEdits.itemsOk = out.objectEdits.mixOk = false;
    return true;
}

namespace {
// Each piece into the first region with room for it: the bytes of each region and the address of each room.
bool packRooms(const RoomBank& bank, const Rom& rom, const std::vector<RoomRegion>& regions, std::vector<std::vector<u8>>& blob,
               std::vector<long>& roomAddr, std::string* error) {
    blob.assign(regions.size(), {});
    roomAddr.assign(bank.rooms.size(), -1);
    for (const auto& c : bank.layout) {
        const RoomChunk* rc = std::get_if<RoomChunk>(&c);
        const std::vector<u8> bytes = rc ? encodeRoom(bank.rooms[static_cast<std::size_t>(rc->roomIndex)]) : std::get<RawChunk>(c).bytes;
        std::size_t ri = 0;
        while (ri < regions.size() && blob[ri].size() + bytes.size() > regions[ri].size()) ++ri;
        if (ri == regions.size()) {
            if (error) {
                const std::size_t cap = roomDataCapacity(rom), used = bank.usedBytes();
                *error = used > cap ? "room data needs " + std::to_string(used) + " bytes but only " + std::to_string(cap) + " are available"
                                    : "room data does not fit: " + std::to_string(cap - used) +
                                          " bytes are free, but split between the room data regions";
            }
            return false;
        }
        if (rc) roomAddr[static_cast<std::size_t>(rc->roomIndex)] = static_cast<long>(regions[ri].start + blob[ri].size());
        blob[ri].insert(blob[ri].end(), bytes.begin(), bytes.end());
    }
    return true;
}
}  // namespace

bool roomDataFits(const RoomBank& bank, const Rom& rom, std::string* error) {
    std::vector<std::vector<u8>> blob;
    std::vector<long> roomAddr;
    return packRooms(bank, rom, roomRegions(rom), blob, roomAddr, error);
}

bool encodeRoomBank(const RoomBank& bank, Rom& rom, std::string* error) {
    using L = RoomBankLayout;
    const int b = Rom::kRoomBank;

    const std::vector<RoomRegion> regions = roomRegions(rom);
    std::vector<std::vector<u8>> blob;
    std::vector<long> roomAddr;
    if (!packRooms(bank, rom, regions, blob, roomAddr, error)) return false;
    for (int i = 0; i < kRoomSlots; ++i) {
        const long a = roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(i)])];
        if (a < 0) {
            if (error) *error = roomName(i) + " refers to a room missing from the layout";
            return false;
        }
    }
    const CutsceneLoaders loaders = cutsceneLoaders(rom);
    if (!loaders.found) {
        if (error) *error = "the code that loads the intro and ending rooms was not found";
        return false;
    }

    GameTexts texts = bank.texts;
    syncItemTexts(texts, bank.objectEdits);
    {
        Rom probe = rom;  // check the routes fit before touching the ROM
        if (!writeClimberRoutes(probe, bank.routes, error)) return false;
        if (!writeTriggerTables(probe, bank.triggers, error)) return false;
        if (!writeDemos(probe, bank.demos, error)) return false;
        if (!writeTeleporters(probe, bank.teleporters, error)) return false;
        if (!writeTexts(probe, texts, error)) return false;
        if (!writeExtras(probe, bank.extras, error)) return false;
        if (!writeObjectEdits(probe, bank.objectEdits, error)) return false;
    }
    writeTexts(rom, texts, nullptr);
    writeExtras(rom, bank.extras, nullptr);
    writeObjectEdits(rom, bank.objectEdits, nullptr);
    writeClimberRoutes(rom, bank.routes, nullptr);
    writeTriggerTables(rom, bank.triggers, nullptr);
    writeDemos(rom, bank.demos, nullptr);
    writeTeleporters(rom, bank.teleporters, nullptr);
    for (std::size_t ri = 0; ri < regions.size(); ++ri)
        for (std::size_t i = 0; i < regions[ri].size(); ++i)
            rom.write(b, static_cast<u16>(regions[ri].start + i), i < blob[ri].size() ? blob[ri][i] : 0xFF);
    if (bank.creditsLoaded) writeCreditTable(rom, bank.credits);
    for (int i = 0; i < L::kRoomCount; ++i) {
        const auto a = static_cast<u16>(roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(i)])]);
        rom.write(b, static_cast<u16>(L::kPtrLo + i), static_cast<u8>(a & 0xFF));
        rom.write(b, static_cast<u16>(L::kPtrHi + i), static_cast<u8>(a >> 8));
    }
    for (std::size_t k = 0; k < 2; ++k) {
        const auto a = static_cast<u16>(roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(kIntroRoom) + k])]);
        rom.write(0, static_cast<u16>(loaders.code[k] + 1), static_cast<u8>(a & 0xFF));
        rom.write(0, static_cast<u16>(loaders.code[k] + 5), static_cast<u8>(a >> 8));
    }
    return true;
}

}  // namespace sol
