#include "render/tile_solver.hpp"

namespace sol {

TileSolveResult solveRoomTiles(const RoomRenderer& renderer, const Rom& base, RoomBank& bank, int id, bool fixManual) {
    TileSolveResult out;
    Rom built = base;
    if (!encodeRoomBank(bank, built, &out.error)) return out;

    const int b = Rom::kRoomBank;
    const u16 addr = static_cast<u16>(built.read(b, static_cast<u16>(RoomBankLayout::kPtrLo + id)) |
                                      (built.read(b, static_cast<u16>(RoomBankLayout::kPtrHi + id)) << 8));
    Room& room = bank.room(id);

    TileSolve solve;
    solve.fixManualTiles = fixManual;
    for (std::size_t i = 0; i < room.specials.size(); ++i)
        if (room.specials[i].lockTiles) {
            const auto start = static_cast<u16>(addr + specialBlockOffset(room, i));
            solve.locked.emplace_back(start, static_cast<u16>(start + specialBlockSize(room.specials[i])));
        }

    const std::vector<u8> prg(built.bytes().begin() + Rom::kHeaderSize, built.bytes().end());
    out.render = renderer.render(id, prg, &solve);
    if (!out.render.ok) {
        out.error = out.render.error;
        return out;
    }

    Rom solvedRom = built;
    std::copy(out.render.solvedPrg.begin(), out.render.solvedPrg.end(),
              solvedRom.bytes().begin() + static_cast<std::ptrdiff_t>(Rom::kHeaderSize));
    auto solved = decodeRoom(solvedRom, b, addr, nullptr, &out.error);
    if (!solved || solved->specials.size() != room.specials.size() || solved->blocks.size() != room.blocks.size()) {
        if (out.error.empty()) out.error = "solved room does not match the edited room";
        return out;
    }

    auto copyTiles = [&](BlockTiles& dst, const BlockTiles& src) {
        for (std::size_t k = 0; k < dst.size(); ++k)
            if (dst[k] != src[k]) {
                dst[k] = src[k];
                ++out.changed;
            }
    };
    for (std::size_t i = 0; i < room.specials.size(); ++i) {
        SpecialBlock& s = room.specials[i];
        if (s.lockTiles) continue;
        const SpecialBlock& g = solved->specials[i];
        copyTiles(s.tiles, g.tiles);
        if (s.hasExtraTiles()) {
            copyTiles(s.priority, s.objectsOverAfter ? BlockTiles{} : g.priority);
            copyTiles(s.before, g.before);
        }
    }
    for (std::size_t i = 0; i < room.blocks.size(); ++i)
        if (!room.blocks[i].isAuto()) copyTiles(room.blocks[i].tiles, solved->blocks[i].tiles);

    out.ok = true;
    return out;
}

TileOptimizeResult optimizeRoomTiles(const RoomRenderer& renderer, const Rom& base, const RoomBank& bank, int id) {
    TileOptimizeResult out;
    RoomBank current = bank;
    TileSolveResult now = solveRoomTiles(renderer, base, current, id);
    if (!now.ok) {
        out.error = now.error;
        return out;
    }
    out.tilesBefore = out.tilesAfter = now.render.blockTilesUsed();
    current = bank;
    const int limit = RoomRender::kMaxBlockTiles;

    // Accepts `trial` if it builds (fits in the room bank) and needs fewer tiles.
    auto attempt = [&](RoomBank trial, int converted) {
        TileSolveResult r = solveRoomTiles(renderer, base, trial, id);
        if (!r.ok || r.render.blockTilesUsed() >= out.tilesAfter) return false;
        out.improved = true;
        out.tilesAfter = r.render.blockTilesUsed();
        out.blocksConverted += converted;
        current = std::move(trial);
        return true;
    };

    // 1. Let the game re-pick existing manual tiles (costs no ROM space).
    {
        RoomBank trial = current;
        bool any = false;
        for (auto& b : trial.room(id).blocks)
            if (!b.isAuto()) {
                b.tiles.fill(0);
                any = true;
            }
        if (any) attempt(std::move(trial), 0);
    }
    // 2. Convert automatic blocks to game-picked shared tiles one at a time (each costs 12 bytes
    //    of room data), keeping only conversions that save tiles, until the room fits.
    bool progress = true;
    while (out.tilesAfter > limit && progress) {
        progress = false;
        const std::size_t n = current.room(id).blocks.size();
        for (std::size_t i = 0; i < n && out.tilesAfter > limit; ++i) {
            if (!current.room(id).blocks[i].isAuto()) continue;
            RoomBank trial = current;
            NormalBlock& b = trial.room(id).blocks[i];
            b.tileMode = static_cast<u8>(b.tileMode & 0x7F);
            b.tiles.fill(0);
            if (attempt(std::move(trial), 1)) progress = true;
        }
    }
    out.fits = out.tilesAfter <= limit;
    if (out.improved) {
        solveRoomTiles(renderer, base, current, id);  // fill in the final tile numbers
        out.bank = std::move(current);
    }
    return out;
}

ManualTileCheck checkManualTiles(const RoomRenderer& renderer, const Rom& base, const RoomBank& bank, int id) {
    ManualTileCheck out;
    bool manual = false;
    for (const auto& b : bank.room(id).blocks) manual |= !b.isAuto();
    if (!manual) {
        out.ok = true;
        return out;
    }
    RoomBank fixed = bank;
    TileSolveResult r = solveRoomTiles(renderer, base, fixed, id, true);
    if (!r.ok) {
        out.error = r.error;
        return out;
    }
    out.ok = true;
    out.tilesFixed = r.render.manualTilesFixed;
    if (out.tilesFixed == 0) return out;

    auto prgOf = [&](const RoomBank& b) {
        Rom built = base;
        std::string err;
        encodeRoomBank(b, built, &err);
        return std::vector<u8>(built.bytes().begin() + Rom::kHeaderSize, built.bytes().end());
    };
    const RoomRender before = renderer.render(id, prgOf(bank));
    const RoomRender after = renderer.render(id, prgOf(fixed));
    if (!before.ok || !after.ok) {
        out.ok = false;
        out.error = before.ok ? after.error : before.error;
        return out;
    }
    for (std::size_t i = 0; i < before.background.size(); ++i) out.pixelsChanged += before.background[i] != after.background[i];
    out.tilesBefore = before.blockTilesUsed();
    out.tilesAfter = after.blockTilesUsed();
    out.fits = !after.tilesOverflowed();
    out.bank = std::move(fixed);
    return out;
}

bool hasKeyLockedFrontExit(const Rom& base, int id) {
    for (unsigned a = RoomRenderer::kExitRevealTable, n = 0; n < 64; a += 4, ++n) {
        const u8 room = base.read(0, static_cast<u16>(a));
        if (room == 0xFF) break;
        if (room == id && (base.read(0, static_cast<u16>(a + 3)) & 0x03)) return true;  // SW = 01, SE = 02
    }
    return false;
}

int keyStateTileErrors(RoomRenderer& renderer, const std::vector<u8>& prg, int id) {
    const bool reveal = renderer.revealHiddenExits();
    renderer.setRevealHiddenExits(false);  // exits closed, as before the key is picked up
    TileSolve solve;                       // no locks: count every stored byte the game disagrees with
    const RoomRender r = renderer.render(id, prg, &solve);
    renderer.setRevealHiddenExits(reveal);
    return r.ok ? r.tilesChanged : -1;
}

}  // namespace sol
