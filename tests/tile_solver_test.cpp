// Tests for automatic block tile numbers (render/tile_solver).
#include <cstdio>
#include <string>

#include "core/patches.hpp"
#include "core/png.hpp"
#include "core/roombank.hpp"
#include "render/tile_solver.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static std::vector<u8> prgOf(const Rom& base, const RoomBank& bank) {
    Rom built = base;
    std::string err;
    if (!encodeRoomBank(bank, built, &err)) return {};
    return {built.bytes().begin() + Rom::kHeaderSize, built.bytes().end()};
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: tile_solver_test <rom> <outdir>\n");
        return 2;
    }
    const std::string outDir = argv[2];
    Rom rom;
    RoomBank original;
    std::string err;
    CHECK(rom.load(argv[1], &err) && decodeRoomBank(rom, original, &err));
    original.dropRawChunks();  // the bank is full; free the unused bytes so blocks can be added (as the editor does)
    RoomRenderer renderer;
    CHECK(renderer.init(rom.bytes(), &err));

    // 1. Unedited rooms: solving changes nothing (the original numbers are what the game generates).
    for (int id : {0x0D, 0x0E, 0x19, 0xB2, 0xDF}) {
        RoomBank bank = original;
        TileSolveResult r = solveRoomTiles(renderer, rom, bank, id);
        CHECK(r.ok);
        CHECK(r.changed == 0);
        CHECK(!r.render.tilesOverflowed());
    }

    // 2. A new special block with blank tiles gets correct numbers.
    const int room = 0x00;  // 6 normal blocks, no special blocks
    for (u8 type : {kSpecialSpikes, kSpecialEscalatorSE, kSpecialDisappearing, kSpecialAppearing}) {
        RoomBank bank = original;
        SpecialBlock s;
        s.type = type;
        s.graphics = type == kSpecialSpikes ? 0x0A : 0x00;
        s.xy = 0x02;
        s.z = 0;
        bank.room(room).specials.push_back(s);

        TileSolveResult r = solveRoomTiles(renderer, rom, bank, room);
        CHECK(r.ok);
        CHECK(r.changed > 0);
        const SpecialBlock& got = bank.room(room).specials.back();
        // Block tiles live at $80+. A disappearing block's first 12 numbers are the tiles left
        // behind (floor/wall underneath, usually below $80); its block tiles are in `before`.
        for (u8 t : got.hasExtraTiles() ? got.before : got.tiles) CHECK(t >= 0x80);

        // The solved data renders the same without the solver.
        const RoomRender plain = renderer.render(room, prgOf(rom, bank));
        CHECK(plain.ok && plain.background == r.render.background);

        // Before solving, the blank numbers produce different (broken) graphics.
        RoomBank blank = original;
        blank.room(room).specials.push_back(s);
        const RoomRender broken = renderer.render(room, prgOf(rom, blank));
        if (type != kSpecialAppearing) CHECK(broken.ok && broken.background != plain.background);

        // A spikes block looks exactly like the same graphics placed as an automatic normal block.
        if (type == kSpecialSpikes) {
            RoomBank asNormal = original;
            NormalBlock n;
            n.graphics = s.graphics;
            n.xy = s.xy;
            n.z = s.z;
            asNormal.room(room).blocks.push_back(n);
            const RoomRender reference = renderer.render(room, prgOf(rom, asNormal));
            CHECK(reference.ok && reference.background == plain.background);
            writePng(outDir + "/tile_solver_special.png", 256, 240, plain.image);
            writePng(outDir + "/tile_solver_blank.png", 256, 240, broken.image);
        }
    }

    // 3. Locked tile numbers are left alone.
    {
        RoomBank bank = original;
        SpecialBlock s;
        s.type = kSpecialSpikes;
        s.graphics = 0x0A;
        s.xy = 0x02;
        s.tiles.fill(0x42);
        s.lockTiles = true;
        bank.room(room).specials.push_back(s);
        TileSolveResult r = solveRoomTiles(renderer, rom, bank, room);
        CHECK(r.ok);
        for (u8 t : bank.room(room).specials.back().tiles) CHECK(t == 0x42);
    }

    // 4. Manual normal blocks: 0 = let the game pick; other numbers are kept.
    {
        RoomBank bank = original;
        NormalBlock n;
        n.tileMode = 0x00;  // manual, all tiles 0
        n.xy = 0x02;
        bank.room(room).blocks.push_back(n);
        TileSolveResult r = solveRoomTiles(renderer, rom, bank, room);
        CHECK(r.ok);
        for (u8 t : bank.room(room).blocks.back().tiles) CHECK(t >= 0x80);
        const RoomRender plain = renderer.render(room, prgOf(rom, bank));
        CHECK(plain.ok && plain.background == r.render.background);
    }

    // 5. Running out of CHR tiles is detected (room $DF with all manual tiles re-picked by the game).
    {
        RoomBank bank = original;
        for (auto& b : bank.room(0xDF).blocks)
            if (!b.isAuto()) b.tiles.fill(0);
        TileSolveResult r = solveRoomTiles(renderer, rom, bank, 0xDF);
        CHECK(r.ok);
        CHECK(r.render.tilesOverflowed());
    }

    // 6. Converting automatic blocks to game-picked shared tiles keeps the picture identical.
    {
        RoomBank bank = original;
        for (auto& b : bank.room(room).blocks) {
            b.tileMode = 0x00;
            b.tiles.fill(0);
        }
        TileSolveResult r = solveRoomTiles(renderer, rom, bank, room);
        CHECK(r.ok);
        const RoomRender orig = renderer.render(room);
        const RoomRender shared = renderer.render(room, prgOf(rom, bank));
        CHECK(orig.ok && shared.ok && orig.background == shared.background);
        CHECK(shared.blockTilesUsed() < orig.blockTilesUsed());
    }

    // 7. Overflow optimizer: a room full of automatic blocks is brought back under 127 tiles.
    {
        RoomBank bank = original;
        Room& r = bank.room(0x11);  // 7x7
        r.blocks.clear();
        r.specials.clear();
        for (int lo = 0; lo < 4; ++lo)
            for (int hi = 0; hi < 4; ++hi) {
                NormalBlock b;
                b.xy = static_cast<u8>((hi << 4) | lo);
                b.z = static_cast<u8>((lo + hi) % 2);
                r.blocks.push_back(b);
            }
        RoomBank solvedBank = bank;
        TileSolveResult before = solveRoomTiles(renderer, rom, solvedBank, 0x11);
        CHECK(before.ok && before.render.tilesOverflowed());
        TileOptimizeResult opt = optimizeRoomTiles(renderer, rom, bank, 0x11);
        CHECK(opt.improved && opt.fits);
        CHECK(opt.tilesAfter <= RoomRender::kMaxBlockTiles && opt.tilesAfter < opt.tilesBefore);
        CHECK(opt.blocksConverted > 0 && opt.blocksConverted < 16);
        std::printf("optimizer: %d -> %d block tiles\n", opt.tilesBefore, opt.tilesAfter);
        if (!opt.improved) return 1;
        const RoomRender after = renderer.render(0x11, prgOf(rom, opt.bank));
        CHECK(after.ok && !after.tilesOverflowed());
        writePng(outDir + "/tile_solver_optimized.png", 256, 240, after.image);
    }

    // 8. Key-locked exits: room $B2's teleporter is garbled while its exit is closed; the game fix
    //    repairs it, and changes nothing visible in any room with exits open or closed.
    {
        CHECK(hasKeyLockedFrontExit(rom, 0xB2));
        CHECK(!hasKeyLockedFrontExit(rom, 0xB1));  // NW exit: does not shift tiles
        const std::vector<u8> plainPrg(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
        CHECK(keyStateTileErrors(renderer, plainPrg, 0xB2) > 0);
        Rom patched = rom;
        CHECK(patchState(rom, keyExitTilePatch()) == PatchState::NotApplied);
        CHECK(applyPatch(patched, keyExitTilePatch(), &err));
        CHECK(patchState(patched, keyExitTilePatch()) == PatchState::Applied);
        const std::vector<u8> patchedPrg(patched.bytes().begin() + Rom::kHeaderSize, patched.bytes().end());
        CHECK(keyStateTileErrors(renderer, patchedPrg, 0xB2) == 0);

        int different = 0;
        for (bool open : {true, false}) {
            renderer.setRevealHiddenExits(open);
            for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
                if (!open && id == 0xB2) continue;  // the one room the fix is meant to change
                const RoomRender a = renderer.render(id), b = renderer.render(id, patchedPrg);
                if (!a.ok || !b.ok || a.image != b.image) ++different;
            }
        }
        renderer.setRevealHiddenExits(true);
        CHECK(different == 0);
        renderer.setRevealHiddenExits(false);
        writePng(outDir + "/tile_solver_b2_closed_fixed.png", 256, 240, renderer.render(0xB2, patchedPrg).image);
        renderer.setRevealHiddenExits(true);
    }

    // 9. Manual tiles that show the wrong graphics.
    {
        // Room $0E (original glitch: cut-off spike tips) is corrected and still fits.
        ManualTileCheck c = checkManualTiles(renderer, rom, original, 0x0E);
        CHECK(c.ok && c.tilesFixed > 0 && c.pixelsChanged > 0 && c.fits);
        if (c.tilesFixed > 0) {
            ManualTileCheck again = checkManualTiles(renderer, rom, c.bank, 0x0E);
            CHECK(again.ok && again.tilesFixed == 0);  // the correction is stable
        }
        // Room $DF: correcting it would need more than 127 tiles -> reported as not fitting.
        ManualTileCheck df = checkManualTiles(renderer, rom, original, 0xDF);
        CHECK(df.ok && !df.fits);
        // Room $28: differences only in hidden cells -> no visible change (the editor leaves it).
        ManualTileCheck r28 = checkManualTiles(renderer, rom, original, 0x28);
        CHECK(r28.ok && r28.pixelsChanged == 0);
        // Most rooms are fine.
        ManualTileCheck r19 = checkManualTiles(renderer, rom, original, 0x19);
        CHECK(r19.ok && r19.tilesFixed == 0);

        // An edit that shifts tile numbering (new automatic block drawn before the manual ones)
        // garbles hand-numbered blocks; the check repairs it.
        int target = -1;
        for (int id = 0; id < RoomBankLayout::kRoomCount && target < 0; ++id) {
            const Room& r = original.room(id);
            int manual = 0;
            for (const auto& b : r.blocks) manual += b.isAuto() ? 0 : 1;
            if (manual >= 3 && checkManualTiles(renderer, rom, original, id).tilesFixed == 0) target = id;
        }
        CHECK(target >= 0);
        if (target >= 0) {
            RoomBank edited = original;
            NormalBlock extra;  // automatic tiles, inserted first so later numbers shift
            extra.xy = 0x00;
            extra.z = 6;
            edited.room(target).blocks.insert(edited.room(target).blocks.begin(), extra);
            ManualTileCheck e = checkManualTiles(renderer, rom, edited, target);
            CHECK(e.ok && e.tilesFixed > 0 && e.pixelsChanged > 0);
            if (e.tilesFixed > 0) CHECK(checkManualTiles(renderer, rom, e.bank, target).tilesFixed == 0);
            std::printf("manual tiles: room $%02X after inserting a block: %d numbers corrected, %d px\n", target,
                        e.tilesFixed, e.pixelsChanged);
        }
    }

    if (failures == 0) std::printf("OK: tile solver tests passed\n");
    return failures ? 1 : 0;
}
