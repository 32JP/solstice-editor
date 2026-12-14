// soltool — command-line companion of the Solstice level editor.
//
//   soltool roundtrip <rom> [--compact]   decode + re-encode rooms; verify the result
//   soltool jsontest  <rom>               ROM -> JSON -> ROM must be byte-identical
//   soltool dump      <rom> <out.json>    write all rooms as JSON
//   soltool stats     <rom>               space usage and data sanity checks
//   soltool render    <rom> <id|all> <dir>  render rooms through the emulator (PNG + contact sheets)
//   soltool edittest  <rom> <dir>         edit a room in memory and check the render changes
//   soltool exportasm <rom> <dir> [--dry-run]  write the editor's regions into the disassembly
//   soltool expand    <rom> <out.nes>     make a 128 KB ROM 256 KB (banks 4-7; core/expand.hpp)
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>

#include "core/layout.hpp"
#include <fstream>
#include <map>
#include <string>

#include "core/asm_export.hpp"
#include "core/climber_routes.hpp"
#include "core/expand.hpp"
#include "core/objects.hpp"
#include "core/room_json.hpp"
#include "core/png.hpp"
#include "core/roombank.hpp"
#include "render/room_renderer.hpp"

using namespace sol;

namespace {

int fail(const std::string& msg) {
    std::fprintf(stderr, "error: %s\n", msg.c_str());
    return 1;
}

bool loadBank(const char* path, Rom& rom, RoomBank& bank, std::string& err) {
    return rom.load(path, &err) && decodeRoomBank(rom, bank, &err);
}

int firstDifference(const Rom& a, const Rom& b) {
    const auto& x = a.bytes();
    const auto& y = b.bytes();
    for (std::size_t i = 0; i < x.size(); ++i)
        if (x[i] != y[i]) return static_cast<int>(i);
    return -1;
}

// Writes the editor-owned regions of a ROM into a disassembly folder (see core/asm_export.hpp).
int cmdExportAsm(const char* romPath, const char* dir, bool dryRun) {
    sol::Rom rom;
    std::string err;
    if (!rom.load(romPath, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    sol::AsmExportResult res;
    if (!sol::exportToDisassembly(rom, dir, &res, &err, dryRun)) {
        std::fprintf(stderr, "export failed: %s\n", err.c_str());
        return 1;
    }
    for (const auto& l : res.log) std::printf("%s\n", l.c_str());
    for (const auto& f : res.changedFiles) std::printf("%s %s\n", dryRun ? "would change" : "changed", f.c_str());
    if (res.changedFiles.empty()) std::printf("no changes\n");
    return 0;
}

int cmdRoundtrip(const char* path, bool compact) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);

    Rom out = rom;
    std::size_t freed = compact ? bank.dropRawChunks() : 0;
    if (!encodeRoomBank(bank, out, &err)) return fail(err);

    if (!compact) {
        int diff = firstDifference(rom, out);
        if (diff >= 0) return fail("ROM differs at file offset " + std::to_string(diff));
        std::printf("OK: %zu unique rooms re-encoded, ROM is byte-identical\n", bank.rooms.size());
        return 0;
    }
    RoomBank again;
    if (!decodeRoomBank(out, again, &err)) return fail("re-decode failed: " + err);
    if (again.idToRoom.size() != bank.idToRoom.size()) return fail("room count changed");
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
        if (again.room(id) != bank.room(id)) return fail("room " + std::to_string(id) + " changed after compaction");
    std::printf("OK: compacted, freed %zu bytes; %zu / %zu bytes used (%zu free)\n", freed, bank.usedBytes(),
                RoomBankLayout::capacity(), RoomBankLayout::capacity() - bank.usedBytes());
    return 0;
}

int cmdJsonTest(const char* path) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);
    RoomBank back;
    try {
        back = roomBankFromJson(nlohmann::json::parse(toJson(bank).dump()));
    } catch (const std::exception& e) {
        return fail(std::string("JSON: ") + e.what());
    }
    Rom out = rom;
    if (!encodeRoomBank(back, out, &err)) return fail(err);
    int diff = firstDifference(rom, out);
    if (diff >= 0) return fail("JSON round-trip differs at file offset " + std::to_string(diff));
    std::printf("OK: ROM -> JSON -> ROM is byte-identical\n");
    return 0;
}

int cmdDump(const char* path, const char* outPath) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);
    std::ofstream f(outPath);
    if (!f) return fail(std::string("cannot write ") + outPath);
    f << toJson(bank).dump(1) << "\n";
    std::printf("wrote %s\n", outPath);
    return 0;
}

int cmdStats(const char* path) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);

    std::size_t raw = 0;
    for (const auto& c : bank.layout)
        if (auto* r = std::get_if<RawChunk>(&c)) {
            raw += r->bytes.size();
            std::printf("unreferenced data: %zu bytes at $%04X\n", r->bytes.size(), r->originalAddr);
        }
    std::printf("unique rooms: %zu, used %zu / %zu bytes (%zu in unreferenced data)\n", bank.rooms.size(),
                bank.usedBytes(), RoomBankLayout::capacity(), raw);
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        auto al = bank.aliasesOf(id);
        if (al.size() > 1 && al.front() == id) {
            std::printf("shared room body:");
            for (int a : al) std::printf(" $%02X", a);
            std::printf("\n");
        }
    }

    std::map<int, int> specialTypes, exitExtra, sizes;
    std::size_t maxBlocks = 0, maxSpecials = 0, maxSprites = 0, manual = 0;
    int badDest = 0;
    for (const auto& r : bank.rooms) {
        maxBlocks = std::max(maxBlocks, r.blocks.size());
        maxSpecials = std::max(maxSpecials, r.specials.size());
        maxSprites = std::max(maxSprites, r.sprites.size());
        for (const auto& b : r.blocks) manual += b.isAuto() ? 0 : 1;
        for (const auto& s : r.specials) ++specialTypes[s.type];
        ++exitExtra[r.exitMaskExtra];
        ++sizes[r.size];
        for (const auto& e : r.exits)
            if (e.present && e.destination >= RoomBankLayout::kRoomCount) ++badDest;
    }
    std::printf("max sprites %zu, max blocks %zu, max specials %zu, manual normal blocks %zu\n", maxSprites,
                maxBlocks, maxSpecials, manual);
    std::printf("special types:");
    for (auto [t, n] : specialTypes) std::printf(" $%02X x%d", t, n);
    std::printf("\nexit mask bits 6-7:");
    for (auto [t, n] : exitExtra) std::printf(" $%02X x%d", t, n);
    std::printf("\nexits pointing past $FC: %d\n", badDest);

    // Compare our size table with tbl_C12C in bank 0 (4 bytes per entry: PPU address, X, Y).
    int mismatches = 0;
    for (int s = 0; s < kRoomSizeCount; ++s) {
        const u16 a = static_cast<u16>(addrOf(0, 0xC12C) + s * 4);
        const int tx = rom.read(0, static_cast<u16>(a + 2)), ty = rom.read(0, static_cast<u16>(a + 3));
        const RoomDims d = roomDims(static_cast<u8>(s));
        if (d.x != tx || d.y != ty) {
            ++mismatches;
            std::printf("size $%02X: table %dx%d, docs %dx%d\n", s, tx, ty, d.x, d.y);
        }
    }
    std::printf("room size table vs docs: %d mismatches\n", mismatches);
    return 0;
}

bool initRenderer(const Rom& rom, RoomRenderer& r) {
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    if (!r.init(rom.bytes(), &err)) {
        fail("renderer: " + err);
        return false;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
    std::printf("renderer booted in %lld ms\n", static_cast<long long>(ms.count()));
    return true;
}

std::vector<u8> prgOf(const Rom& rom) { return {rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end()}; }

// Writes contact sheets: 8x8 rooms per sheet at half resolution, room ID in the title order.
void writeSheets(const std::string& dir, const std::vector<std::vector<std::uint32_t>>& images) {
    constexpr int kW = 128, kH = 120, kCols = 8, kPer = 64;
    for (std::size_t first = 0; first < images.size(); first += kPer) {
        std::vector<std::uint32_t> sheet(static_cast<std::size_t>(kW * kCols * kH * kCols), 0xFF202020u);
        for (std::size_t i = first; i < images.size() && i < first + kPer; ++i) {
            const auto& img = images[i];
            if (img.empty()) continue;
            const int cx = static_cast<int>((i - first) % kCols) * kW, cy = static_cast<int>((i - first) / kCols) * kH;
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x)
                    sheet[static_cast<std::size_t>((cy + y) * kW * kCols + cx + x)] =
                        img[static_cast<std::size_t>(y * 2 * 256 + x * 2)];
        }
        char name[64];
        std::snprintf(name, sizeof name, "/sheet_%02zX-%02zX.png", first, std::min(first + kPer, images.size()) - 1);
        writePng(dir + name, kW * kCols, kH * kCols, sheet);
    }
}

int cmdRender(const char* path, const std::string& which, const std::string& dir) {
    Rom rom;
    std::string err;
    if (!rom.load(path, &err)) return fail(err);
    RoomRenderer renderer;
    if (!initRenderer(rom, renderer)) return 1;
    std::filesystem::create_directories(dir);

    std::vector<int> ids;
    if (which == "all")
        for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) ids.push_back(i);
    else
        ids.push_back(static_cast<int>(std::strtol(which.c_str(), nullptr, 16)));

    std::vector<std::vector<std::uint32_t>> images(which == "all" ? ids.size() : 0);
    int failures = 0;
    long long totalMs = 0;
    int maxFrames = 0;
    for (int id : ids) {
        const auto t0 = std::chrono::steady_clock::now();
        RoomRender r = renderer.render(id);
        totalMs += std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (!r.ok) {
            ++failures;
            std::fprintf(stderr, "room $%02X: %s\n", id, r.error.c_str());
            continue;
        }
        maxFrames = std::max(maxFrames, r.framesEmulated);
        char name[64];
        std::snprintf(name, sizeof name, "/room_%02X.png", id);
        writePng(dir + name, 256, 240, r.image);
        if (!images.empty()) images[static_cast<std::size_t>(id)] = std::move(r.image);
    }
    if (!images.empty()) writeSheets(dir, images);
    std::printf("rendered %zu rooms, %d failed, avg %.1f ms/room, max %d frames\n", ids.size() - static_cast<std::size_t>(failures),
                failures, ids.empty() ? 0.0 : static_cast<double>(totalMs) / static_cast<double>(ids.size()), maxFrames);
    return failures ? 1 : 0;
}

int cmdEditTest(const char* path, const std::string& dir) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);
    RoomRenderer renderer;
    if (!initRenderer(rom, renderer)) return 1;
    std::filesystem::create_directories(dir);

    const RoomRender before = renderer.render(0);
    if (!before.ok) return fail("original room 00: " + before.error);

    // Edit room 00: new palette, drop the top step, add a block in the far corner.
    bank.dropRawChunks();
    Room& room = bank.room(0);
    room.palette = {0x2A, 0x1A, 0x3A};
    room.blocks.pop_back();
    NormalBlock extra;
    extra.graphics = 0;
    extra.xy = 0x22;
    extra.z = 0;
    room.blocks.push_back(extra);
    Rom edited = rom;
    if (!encodeRoomBank(bank, edited, &err)) return fail(err);

    const RoomRender after = renderer.render(0, prgOf(edited));
    if (!after.ok) return fail("edited room 00: " + after.error);
    writePng(dir + "/edit_before.png", 256, 240, before.background);
    writePng(dir + "/edit_after.png", 256, 240, after.background);
    if (before.background == after.background) return fail("edited room renders identically to the original");

    // Other rooms must be unaffected by the repacking (spot-check a room after room 00 in the bank).
    const RoomRender other0 = renderer.render(0x10), other1 = renderer.render(0x10, prgOf(edited));
    if (!other0.ok || !other1.ok || other0.background != other1.background)
        return fail("room $10 changed after editing room 00");
    std::printf("OK: edited room 00 renders differently, room $10 unchanged\n");
    return 0;
}

// Re-derives every special block's tile numbers with the game's own solver and compares
// them with the stored ones. --normals also zeroes manual normal-block tiles first.
int cmdSolveTiles(const char* path, bool normals) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);
    RoomRenderer renderer;
    if (!initRenderer(rom, renderer)) return 1;

    RoomBank input = bank;
    if (normals)
        for (auto& r : input.rooms)
            for (auto& b : r.blocks)
                if (!b.isAuto()) b.tiles.fill(0);
    Rom built = rom;
    if (!encodeRoomBank(input, built, &err)) return fail(err);
    const std::vector<u8> prg = prgOf(built);

    int inconsistent = 0, unlikeOriginal = 0;
    int roomsChecked = 0, roomsDiffer = 0, specialDiff = 0, normalDiff = 0, specials = 0, manualNormals = 0;
    std::vector<bool> done(bank.rooms.size(), false);
    TileSolve solve;
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const auto idx = static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(id)]);
        if (done[idx]) continue;
        done[idx] = true;
        const Room& orig = bank.rooms[idx];
        if (orig.specials.empty() && (!normals || std::all_of(orig.blocks.begin(), orig.blocks.end(), [](const NormalBlock& b) { return b.isAuto(); })))
            continue;
        const RoomRender r = renderer.render(id, prg, &solve);
        if (!r.ok) return fail("room " + std::to_string(id) + ": " + r.error);
        Rom solved = built;
        std::copy(r.solvedPrg.begin(), r.solvedPrg.end(), solved.bytes().begin() + Rom::kHeaderSize);
        const u16 addr = static_cast<u16>(solved.read(Rom::kRoomBank, static_cast<u16>(RoomBankLayout::kPtrLo + id)) |
                                          (solved.read(Rom::kRoomBank, static_cast<u16>(RoomBankLayout::kPtrHi + id)) << 8));
        auto got = decodeRoom(solved, Rom::kRoomBank, addr, nullptr, &err);
        if (!got) return fail(err);
        ++roomsChecked;
        bool differ = false;
        for (std::size_t i = 0; i < orig.specials.size(); ++i) {
            ++specials;
            if (!(got->specials[i] == orig.specials[i])) {
                ++specialDiff;
                differ = true;
                const auto& a = orig.specials[i];
                const auto& b = got->specials[i];
                std::printf("room $%02X special %zu (type $%02X): stored", id, i + 1, a.type);
                for (u8 t : a.tiles) std::printf(" %02X", t);
                std::printf(" | solved");
                for (u8 t : b.tiles) std::printf(" %02X", t);
                std::printf("\n");
            }
        }
        if (normals)
            for (std::size_t i = 0; i < orig.blocks.size(); ++i) {
                if (orig.blocks[i].isAuto()) continue;
                ++manualNormals;
                if (got->blocks[i].tiles != orig.blocks[i].tiles) {
                    ++normalDiff;
                    differ = true;
                }
            }
        roomsDiffer += differ ? 1 : 0;

        // The solved data must render identically without the solver, and like the original room.
        const RoomRender plain = renderer.render(id, r.solvedPrg);
        const RoomRender original = renderer.render(id);
        if (!plain.ok || plain.background != r.background) {
            ++inconsistent;
            std::printf("room $%02X: solved data renders differently without the solver\n", id);
        }
        if (!original.ok || plain.background != original.background) {
            ++unlikeOriginal;
            std::printf("room $%02X: solved room looks different from the original\n", id);
            char name[64];
            std::snprintf(name, sizeof name, "solve_%02X_original.png", id);
            writePng(name, 256, 240, original.background);
            std::snprintf(name, sizeof name, "solve_%02X_solved.png", id);
            writePng(name, 256, 240, plain.background);
        }
    }
    std::printf("image checks: %d inconsistent, %d unlike the original\n", inconsistent, unlikeOriginal);
    std::printf("rooms checked %d (differ %d); special blocks %d (differ %d)", roomsChecked, roomsDiffer, specials, specialDiff);
    if (normals) std::printf("; manual normal blocks %d (differ %d)", manualNormals, normalDiff);
    std::printf("\n");
    return 0;
}

// Prints the positions of object slots 1-3 while the room runs (changes only), for checking
// how objects move in the real game.
int cmdTrace(const char* romPath, const char* roomHex, int frames) {
    Rom rom;
    std::string err;
    if (!rom.load(romPath, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    RoomRenderer r;
    if (!r.init(rom.bytes(), &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const int room = static_cast<int>(std::strtol(roomHex, nullptr, 16));
    const auto t = r.traceObjects(room, {}, frames);
    for (std::size_t f = 0; f < t.size(); ++f) {
        if (f > 0 && t[f] == t[f - 1]) continue;
        std::printf("%5zu", f);
        for (int k = 0; k < 4; ++k) {
            const auto& o = t[f][static_cast<std::size_t>(k)];
            std::printf("  %d:%s%3d,%3d,%3d", k, o.active ? " " : "-", o.x, o.y, o.z);
        }
        std::printf("\n");
    }
    return 0;
}

// Which wall pattern bits and secondary floor bits change the picture, per room size.
int cmdBitVis(const char* path) {
    Rom rom;
    RoomBank bank;
    std::string err;
    if (!loadBank(path, rom, bank, err)) return fail(err);
    RoomRenderer renderer;
    if (!initRenderer(rom, renderer)) return 1;
    renderer.setHidePlayer(true);
    bank.dropRawChunks();
    Room& room = bank.room(0x10);
    room.blocks.clear();
    room.specials.clear();
    room.sprites.clear();
    for (auto& e : room.exits) e.present = false;
    room.nwWallGraphics = room.neWallGraphics = 0;
    room.primaryFloor = 0x00;
    room.secondaryFloor = 0x02;
    auto shot = [&] {
        Rom edited = rom;
        std::string e;
        if (!encodeRoomBank(bank, edited, &e)) return std::vector<std::uint32_t>{};
        return renderer.render(0x10, prgOf(edited)).background;
    };
    for (int size = 0; size < kRoomSizeCount; ++size) {
        room.size = static_cast<u8>(size);
        room.nwWallPattern = room.neWallPattern = 0;
        room.secondaryRows = {};
        const auto base = shot();
        const RoomDims d = roomDims(room.size);
        std::printf("%02X %dx%d", size, d.x, d.y);
        std::printf(" NW ");
        for (int b = 7; b >= 0; --b) { room.nwWallPattern = static_cast<u8>(1 << b); std::putchar(shot() != base ? '1' : '.'); }
        room.nwWallPattern = 0;
        std::printf(" NE ");
        for (int b = 7; b >= 0; --b) { room.neWallPattern = static_cast<u8>(1 << b); std::putchar(shot() != base ? '1' : '.'); }
        room.neWallPattern = 0;
        std::printf(" rows");
        for (int k = 0; k < 7; ++k) {
            std::putchar(' ');
            for (int b = 7; b >= 0; --b) {
                room.secondaryRows[static_cast<std::size_t>(k)] = static_cast<u8>(1 << b);
                std::putchar(shot() != base ? '1' : '.');
            }
            room.secondaryRows = {};
        }
        std::printf("%c", 10);
    }
    return 0;
}

// Prints the visible OAM entries of a rendered room (y, tile, attributes, x).
int cmdOam(const char* romPath, const char* roomHex) {
    Rom rom;
    std::string err;
    if (!rom.load(romPath, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    RoomRenderer r;
    if (!r.init(rom.bytes(), &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const int room = static_cast<int>(std::strtol(roomHex, nullptr, 16));
    const RoomRender out = r.render(room, {});
    r.setHidePlayer(true);
    const RoomRender hidden = r.render(room, {});
    int diff = 0;
    for (std::size_t i = 0; i < out.image.size() && i < hidden.image.size(); ++i) diff += out.image[i] != hidden.image[i];
    auto visible = [](const RoomRender& rr) {
        int n = 0;
        for (int i = 0; i < 64; ++i) n += rr.ppu.oam[static_cast<std::size_t>(i * 4)] < 0xEF;
        return n;
    };
    std::printf("pixels that change with Shadax hidden: %d, sprites %d -> %d\n", diff, visible(out), visible(hidden));
    for (int i = 0; i < 64; ++i) {
        const auto* e = &out.ppu.oam[static_cast<std::size_t>(i * 4)];
        if (e[0] >= 0xEF) continue;
        std::printf("%2d: y %3d tile %02X attr %02X x %3d\n", i, e[0], e[1], e[2], e[3]);
    }
    return 0;
}

// Compares the editor's climber height model (followClimberTerrain) with the game: runs every
// room that has wall climbers and checks each frame where a climber stands still in Z.
int cmdClimbCheck(const char* romPath, int frames, const char* onlyRoom) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Rom rom;
    std::string err;
    if (!rom.load(romPath, &err)) return 1;
    RoomBank bank;
    if (!decodeRoomBank(rom, bank, &err)) return 1;
    RoomRenderer r;
    if (!r.init(rom.bytes(), &err)) return 1;
    int bad = 0;
    for (int room = 0; room < RoomBankLayout::kRoomCount; ++room) {  // room IDs $00-$FC
        if (onlyRoom && room != std::strtol(onlyRoom, nullptr, 16)) continue;
        const Room& rm = bank.room(room);
        bool any = false;
        for (const auto& s : rm.sprites) any |= objectInfo(rom, s.id).move == ObjMove::Climber;
        if (!any) continue;
        auto t = r.traceObjects(room, {}, frames);
        if (static_cast<int>(t.size()) < frames / 2) t = r.traceObjects(room, {}, frames, false);
        for (std::size_t k = 0; k < rm.sprites.size() && k < 3; ++k) {
            const Sprite& s = rm.sprites[k];
            const ObjectInfo info = objectInfo(rom, s.id);
            if (info.move != ObjMove::Climber) continue;
            // Model.
            const int maxX = 16 * 16, maxY = 16 * 16;  // walls are not hit by the original routes
            RouteSimulation sim = simulateClimberRoute(bank.routes.route(info.route), (s.dirZ >> 4) & 3, objectGameX(s.xy),
                                                       objectGameY(s.xy), maxX, maxY);
            followClimberTerrain(sim, rm, objectGameZ(s.dirZ));
            std::map<std::pair<int, int>, std::vector<int>> zs;
            for (const auto& seg : sim.segments)
                for (std::size_t i = 0; i + 1 < seg.path.size(); ++i) {
                    const auto a = seg.path[i], b = seg.path[i + 1];
                    if (a.x == b.x && a.y == b.y) {
                        for (int z = std::min(a.z, b.z); z <= std::max(a.z, b.z); ++z) zs[{a.x, a.y}].push_back(z);
                        continue;
                    }
                    const int n = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
                    for (int j = 0; j <= n; ++j)
                        zs[{a.x + (b.x - a.x) * j / n, a.y + (b.y - a.y) * j / n}].push_back(a.z + (b.z - a.z) * j / n);
                }
            int checked = 0, wrong = 0;
            // Follow the object by ID and nearest position: the game reorders its slots.
            int px = objectGameX(s.xy), py = objectGameY(s.xy), pz = objectGameZ(s.dirZ);
            for (std::size_t f = 0; f < t.size(); ++f) {
                int slot = -1, best = 1 << 30;
                for (int q = 1; q < 4; ++q) {
                    const auto& c = t[f][static_cast<std::size_t>(q)];
                    if (!c.active || c.id != s.id) continue;
                    const int d = std::abs(c.x - px) + std::abs(c.y - py) + std::abs(c.z - pz);
                    if (d < best) best = d, slot = q;
                }
                if (slot < 0 || best > 12) break;  // gone (or the room restarted)
                const auto& o = t[f][static_cast<std::size_t>(slot)];
                px = o.x, py = o.y, pz = o.z;
                ++checked;
                const auto it = zs.find({o.x, o.y});
                const bool ok = it != zs.end() && std::find(it->second.begin(), it->second.end(), o.z) != it->second.end();
                if (!ok) {
                    if (wrong < 6) {
                        std::printf("  room $%02X obj %zu: frame %zu at %d,%d game z %d, model", room, k + 1, f, o.x, o.y, o.z);
                        if (it != zs.end())
                            for (int z : it->second) std::printf(" %d", z);
                        else
                            std::printf(" (not on path)");
                        std::printf("\n");
                    }
                    ++wrong;
                }
            }
            std::printf("room $%02X obj %zu ($%02X route $%02X): %d frames checked, %d differ\n", room, k + 1, s.id,
                        info.route, checked, wrong);
            // A frame or two mid-fall may differ (gravity accumulator). In room $A4 another object
            // keeps pushing the climber back, which the editor does not model.
            if (wrong * 50 > checked && room != 0xA4) ++bad;
        }
    }
    return bad ? 1 : 0;
}

int cmdExpand(const char* in, const char* out) {
    Rom rom;
    std::string err;
    if (!rom.load(in, &err) || !expandRom(rom, &err) || !rom.save(out, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("wrote %s: %zu bytes (256 KB)\n", out, rom.bytes().size());
    return 0;
}

void usage() {
    std::fprintf(stderr,
                 "usage:\n"
                 "  soltool roundtrip <rom> [--compact]\n"
                 "  soltool jsontest  <rom>\n"
                 "  soltool dump      <rom> <out.json>\n"
                 "  soltool stats     <rom>\n"
                 "  soltool exportasm <rom> <disassembly folder> [--dry-run]\n"
                 "  soltool expand    <rom> <out.nes>\n");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        usage();
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "roundtrip") return cmdRoundtrip(argv[2], argc > 3 && std::strcmp(argv[3], "--compact") == 0);
    if (cmd == "jsontest") return cmdJsonTest(argv[2]);
    if (cmd == "exportasm" && argc >= 4) return cmdExportAsm(argv[2], argv[3], argc > 4 && std::strcmp(argv[4], "--dry-run") == 0);
    if (cmd == "dump" && argc >= 4) return cmdDump(argv[2], argv[3]);
    if (cmd == "trace" && argc >= 5) return cmdTrace(argv[2], argv[3], std::atoi(argv[4]));
    if (cmd == "climbcheck") return cmdClimbCheck(argv[2], argc > 3 ? std::atoi(argv[3]) : 2000, argc > 4 ? argv[4] : nullptr);
    if (cmd == "bitvis") return cmdBitVis(argv[2]);
    if (cmd == "oam" && argc >= 4) return cmdOam(argv[2], argv[3]);
    if (cmd == "stats") return cmdStats(argv[2]);
    if (cmd == "render" && argc >= 5) return cmdRender(argv[2], argv[3], argv[4]);
    if (cmd == "solvetiles") return cmdSolveTiles(argv[2], argc > 3 && std::strcmp(argv[3], "--normals") == 0);
    if (cmd == "edittest" && argc >= 4) return cmdEditTest(argv[2], argv[3]);
    if (cmd == "expand" && argc >= 4) return cmdExpand(argv[2], argv[3]);
    usage();
    return 2;
}
