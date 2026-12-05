// Special block limits (core/room.hpp, _misc/documentation/special block limits.txt):
//  - the rules: original rooms are fine, 16 blocks fit and a 17th does not, 7 disappearing,
//    8 appearing, disappearing blocks take 40 bytes;
//  - the game: with Shadax dropped on the last block, the 16th escalator still moves him and the
//    17th does not; the 7th disappearing block gets its bit in $079B and the 8th does not.
// Usage: special_limits_test <rom>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "app/document.hpp"
#include "core/lint.hpp"
#include "core/patches.hpp"
#include "emu/nes.hpp"
#include "render/room_renderer.hpp"
#include "render/tile_solver.hpp"

using namespace sol;
using namespace sol::emu;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

static Nes boot(const std::vector<u8>& ines) {
    Nes nes;
    std::string err;
    nes.load(ines, &err);
    nes.setBreakpoint(0, RoomRenderer::kRoomEntryPc);
    for (int frame = 0; frame < 6000 && !nes.breakpointHit(); ++frame) {
        nes.setButtons(frame > 100 && frame % 60 < 4 ? kStart : 0);
        nes.runFrame();
    }
    nes.clearBreakpoint();
    nes.setButtons(0);
    return nes;
}

static SpecialBlock special(u8 type, int i) {
    SpecialBlock s;
    s.type = type;
    s.graphics = type == kSpecialDisappearing ? 0x05 : 0x03;
    const int k = i + 8;  // from the second row on: Shadax starts in the first
    s.xy = static_cast<u8>(((k % 7) << 4) | (k / 7));
    return s;
}

struct Drop {
    bool ok = false;
    int moved = 0;   // furthest Shadax got from the block (game pixels)
    u8 gone = 0;     // $079B: disappearing blocks touched
};

// Room $01 (7x7) with `n` specials of `type`; Shadax dropped on the last one.
static Drop dropOnLast(const Document& doc, const Nes& base, u8 type, int n) {
    Drop out;
    RoomBank b = doc.bank();
    b.clearAll();
    Room& r = b.room(1);
    r = blankRoom();
    r.size = 0;
    for (int i = 0; i < n; ++i) r.specials.push_back(special(type, i));
    Rom rom = doc.baseRom();
    std::string err;
    if (!encodeRoomBank(b, rom, &err)) {
        std::printf("%s\n", err.c_str());
        return out;
    }
    Nes nes = base;
    nes.prg().assign(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
    nes.poke(0x15, 1);
    nes.poke(0x07A2, 0);  // not a title-screen demo
    nes.poke(0x07B6, 0);
    const SpecialBlock& last = r.specials.back();
    const int x = (last.xy >> 4) * 16 + 12, y = (last.xy & 15) * 16 + 12;
    auto frame = [&] {
        for (int guard = 0; !nes.runFrame(); ++guard) {
            if (!nes.breakpointHit() || guard > 10) return false;
            nes.resume();
        }
        return true;
    };
    for (int i = 0; i < 3; ++i) {
        nes.poke(0x2D, static_cast<u8>(x)), nes.poke(0x31, static_cast<u8>(y)), nes.poke(0x35, 0x30);
        if (!frame()) return out;
    }
    for (int i = 0; i < 400; ++i) {
        if (!frame()) return out;
        out.moved = std::max(out.moved, std::abs(nes.ram()[0x2D] - x) + std::abs(nes.ram()[0x31] - y));
        out.gone |= nes.ram()[0x079B];
    }
    out.ok = nes.ram()[0x15] == 1;
    return out;
}

struct PpuRun {
    bool ok = false;
    u32 busy = 0;      // $2007 accesses while rendering was on
    u16 busyPc = 0;
    bool flagSet = false;  // the detonator's "triggered" bit in CHR-RAM
};

// Room $01 with 16 escalators (Shadax riding the last, so sub_9482_special_block_check does the most work), a detonator
// triggered after a few frames: $079C = $FE (detonator #1), which the main loop stores as a bit in
// CHR-RAM through $2006/$2007 (bank 2 $8065): $FE - $C0 = $3E -> $1FC8 + 7 = $1FCF, bit $02.
static PpuRun detonatorRun(const Document& doc, const Nes& base, bool patch) {
    PpuRun out;
    RoomBank b = doc.bank();
    b.clearAll();
    Room& r = b.room(1);
    r = blankRoom();
    r.size = 0;
    for (int i = 0; i < 16; ++i) r.specials.push_back(special(kSpecialEscalatorSE, i));
    Rom rom = doc.baseRom();
    std::string err;
    if (patch && !applyPatch(rom, specialTimingPatch(), &err)) return out;
    if (!encodeRoomBank(b, rom, &err)) return out;
    Nes nes = base;
    nes.prg().assign(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
    nes.poke(0x15, 1);
    nes.poke(0x07A2, 0);
    nes.poke(0x07B6, 0);
    const SpecialBlock& last = r.specials.back();
    const int x = (last.xy >> 4) * 16 + 12, y = (last.xy & 15) * 16 + 12;
    auto frame = [&] {
        for (int guard = 0; !nes.runFrame(); ++guard) {
            if (!nes.breakpointHit() || guard > 10) return false;
            nes.resume();
        }
        return true;
    };
    for (int i = 0; i < 3; ++i) {
        nes.poke(0x2D, static_cast<u8>(x)), nes.poke(0x31, static_cast<u8>(y)), nes.poke(0x35, 0x30);
        if (!frame()) return out;
    }
    for (int i = 0; i < 20; ++i)
        if (!frame()) return out;
    const u32 before = nes.ppu().busyAccesses;
    nes.poke(0x079C, 0xFE);
    for (int i = 0; i < 60; ++i)
        if (!frame()) return out;
    out.busy = nes.ppu().busyAccesses - before;
    out.busyPc = nes.ppu().busyAccessPc;
    out.flagSet = (nes.ppu().chr[0x1FCF] & 0x02) != 0 && nes.ram()[0x079C] == 0;
    out.ok = nes.ram()[0x15] == 1;
    return out;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    std::string err;
    if (!doc.open(argv[1], &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }

    // The original rooms are all within the limits.
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
        if (const auto p = specialLimitProblems(doc.bank().room(id)); !p.empty()) {
            std::printf("room %02X: %s\n", id, p.front().c_str());
            ++failures;
        }

    // Object priority (type bit 6): only escalators, spikes and teleporters; the originals use it in
    // rooms $50, $B1 and $C8 only, all allowed types.
    {
        for (u8 t = 0; t < 8; ++t)
            CHECK(specialAllowsObjectPriority(static_cast<u8>(t | kSpecialObjectPriority)) ==
                  (t != kSpecialDisappearing && t != kSpecialAppearing));
        std::string rooms;
        for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
            for (const auto& s : doc.bank().room(id).specials)
                if (s.type & kSpecialObjectPriority) {
                    CHECK(specialAllowsObjectPriority(s.type));
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "%02X ", id);
                    if (rooms.find(buf) == std::string::npos) rooms += buf;
                }
        std::printf("object priority in the original rooms: %s\n", rooms.c_str());
        CHECK(rooms == "50 B1 C8 ");
        RoomBank b = doc.bank();
        auto errors = [&] {
            int n = 0;
            for (const auto& i : lintRoom(b, 1)) n += i.level == LintIssue::Level::Error && i.text.find("object priority") != std::string::npos;
            return n;
        };
        b.room(1) = blankRoom();
        b.room(1).specials = {special(kSpecialSpikes | kSpecialObjectPriority, 0), special(kSpecialEscalatorNE | kSpecialObjectPriority, 1)};
        CHECK(errors() == 0);
        b.room(1).specials.push_back(special(kSpecialAppearing | kSpecialObjectPriority, 2));
        CHECK(errors() == 1);
    }

    // "Object priority after touching" (disappearing blocks): the 12 priority bytes are the depth of
    // what is behind the block, which the game works out; with the option they stay $00.
    {
        RoomRenderer rr;
        CHECK(rr.init(doc.baseRom().bytes(), &err));
        int id = -1;
        std::size_t k = 0;
        for (int r = 0; r < RoomBankLayout::kRoomCount && id < 0; ++r)
            for (std::size_t i = 0; i < doc.bank().room(r).specials.size(); ++i) {
                const auto& s = doc.bank().room(r).specials[i];
                if (s.hasExtraTiles() && !s.objectsOverAfter) {
                    id = r, k = i;
                    break;
                }
            }
        CHECK(id >= 0);
        int zeroOriginals = 0, all = 0;
        for (int r = 0; r < RoomBankLayout::kRoomCount; ++r)
            for (const auto& s : doc.bank().room(r).specials)
                if (s.hasExtraTiles()) ++all, zeroOriginals += s.objectsOverAfter;
        std::printf("disappearing blocks: %d of %d have all priority bytes $00; room %02X block %zu does not\n", zeroOriginals, all, id,
                    k + 1);
        if (id >= 0) {
            const BlockTiles original = doc.bank().room(id).specials[k].priority;
            RoomBank b = doc.bank();
            b.room(id).specials[k].objectsOverAfter = true;
            CHECK(solveRoomTiles(rr, doc.baseRom(), b, id).ok && b.room(id).specials[k].priority == BlockTiles{});
            b.room(id).specials[k].objectsOverAfter = false;  // back to the game's depths
            CHECK(solveRoomTiles(rr, doc.baseRom(), b, id).ok && b.room(id).specials[k].priority == original);
            // Encoding: the option writes $00 even if the bytes were not cleared (locked tiles).
            b.room(id).specials[k].objectsOverAfter = true;
            b.room(id).specials[k].priority = original;
            Rom rom = doc.baseRom();
            CHECK(encodeRoomBank(b, rom, &err));
            RoomBank back;
            CHECK(decodeRoomBank(rom, back, &err) && back.room(id).specials[k].objectsOverAfter &&
                  back.room(id).specials[k].priority == BlockTiles{});
        }
    }

    // The rules.
    {
        Room r = blankRoom();
        for (int i = 0; i < 16; ++i) {
            CHECK(specialFits(r, static_cast<int>(r.specials.size()), kSpecialEscalatorSE, nullptr));
            r.specials.push_back(special(kSpecialEscalatorSE, i));
        }
        CHECK(specialUsage(r).bytes == 4 + 15 * 16 && specialUsage(r).firstUnchecked < 0);
        std::string why;
        CHECK(!specialFits(r, 16, kSpecialSpikes, &why) && !why.empty());
        r.specials.push_back(special(kSpecialSpikes, 16));
        CHECK(specialUsage(r).firstUnchecked == 16 && specialLimitProblems(r).size() == 1);
        // A different type for a block that already fits is fine.
        r.specials.pop_back();
        CHECK(specialFits(r, 3, kSpecialSpikes, nullptr));
        // ...but not a disappearing one (40 bytes): blocks after it no longer fit.
        CHECK(!specialFits(r, 3, kSpecialDisappearing, nullptr));
        CHECK(specialFits(r, 15, kSpecialDisappearing, nullptr));  // the last block's size does not count
    }
    {
        Room r = blankRoom();
        for (int i = 0; i < kMaxDisappearing; ++i) {
            CHECK(specialFits(r, i, kSpecialDisappearing, nullptr));
            r.specials.push_back(special(kSpecialDisappearing, i));
        }
        std::string why;
        CHECK(!specialFits(r, kMaxDisappearing, kSpecialDisappearing, &why) && why.find("disappearing") != std::string::npos);
        CHECK(specialUsage(r).bytes == 4 + 6 * 40);
        CHECK(!specialFits(r, kMaxDisappearing, kSpecialSpikes, nullptr));  // 7 * 40 bytes: nothing fits after them
        // Disappearing blocks first: 5 of them leave room for 4 more blocks; last, more fit.
        Room mixed = blankRoom();
        for (int i = 0; i < 5; ++i) mixed.specials.push_back(special(kSpecialDisappearing, i));
        for (int i = 0; i < 4; ++i) mixed.specials.push_back(special(kSpecialAppearing, 5 + i));
        CHECK(specialLimitProblems(mixed).empty());
        mixed.specials.push_back(special(kSpecialAppearing, 9));
        const auto p = specialLimitProblems(mixed);
        CHECK(p.size() == 1 && p.front().find("last in the list") != std::string::npos);
    }
    {
        Room r = blankRoom();
        for (int i = 0; i < kMaxAppearing; ++i) r.specials.push_back(special(kSpecialAppearing, i));
        CHECK(specialLimitProblems(r).empty());
        CHECK(!specialFits(r, kMaxAppearing, kSpecialAppearing, nullptr));
        CHECK(specialFits(r, kMaxAppearing, kSpecialSpikes, nullptr));
    }

    // The game.
    const Nes base = boot(doc.baseRom().bytes());
    const Drop e16 = dropOnLast(doc, base, kSpecialEscalatorSE, 16), e17 = dropOnLast(doc, base, kSpecialEscalatorSE, 17);
    std::printf("escalators: 16th moved Shadax %d, 17th %d\n", e16.moved, e17.moved);
    CHECK(e16.ok && e17.ok && e16.moved > 6 && e17.moved <= 6);
    const Drop d7 = dropOnLast(doc, base, kSpecialDisappearing, 7), d8 = dropOnLast(doc, base, kSpecialDisappearing, 8);
    std::printf("disappearing: $079B after touching the 7th %02X, the 8th %02X\n", d7.gone, d8.gone);
    CHECK(d7.ok && d8.ok && d7.gone == 0x02 && d8.gone == 0x00);

    // VRAM access only while the screen is off: a real PPU (and puNES) breaks $2007 accesses while
    // rendering is on. The detonator flag write must stay before rendering is turned back on, with
    // and without the special-timing patch.
    for (bool patch : {false, true}) {
        const PpuRun det = detonatorRun(doc, base, patch);
        std::printf("detonator %s the patch: flag %s, %u VRAM accesses while rendering (last at $%04X)\n",
                    patch ? "with" : "without", det.flagSet ? "set" : "NOT set", det.busy, det.busyPc);
        CHECK(det.ok && det.flagSet && det.busy == 0);
    }
    // The title screen's gameplay demos (no input): the patch adds no VRAM access while rendering.
    {
        Rom patched = doc.baseRom();
        CHECK(applyPatch(patched, specialTimingPatch(), &err));
        u32 busy[2] = {};
        for (int k = 0; k < 2; ++k) {
            Nes nes;
            nes.load(k ? patched.bytes() : doc.baseRom().bytes(), &err);
            for (int f = 0; f < 12000; ++f) nes.runFrame();
            busy[k] = nes.ppu().busyAccesses;
        }
        std::printf("title-screen demos, 12000 frames: %u VRAM accesses while rendering without the patch, %u with it\n", busy[0], busy[1]);
        CHECK(busy[1] == busy[0]);
    }

    // Time: with Shadax on an escalator late in the list, the game's work below the room (rendering
    // off) runs into the next frame and the picture shifts. A user's room: 16 escalators on the
    // checkerboard of a 7x7 room. Moving the escalator to the front of the list fixes it.
    {
        static const SpecialBlock kRoom[16] = {
            {0x03, 0x00, 0, 0x00, {}, {}, {}, false}, {0x04, 0x20, 0, 0x01, {}, {}, {}, false}, {0x03, 0x40, 0, 0x02, {}, {}, {}, false},
            {0x04, 0x60, 0, 0x03, {}, {}, {}, false}, {0x03, 0x02, 0, 0x00, {}, {}, {}, false}, {0x03, 0x04, 0, 0x00, {}, {}, {}, false},
            {0x04, 0x22, 0, 0x01, {}, {}, {}, false}, {0x04, 0x24, 0, 0x01, {}, {}, {}, false}, {0x03, 0x42, 0, 0x02, {}, {}, {}, false},
            {0x03, 0x44, 0, 0x02, {}, {}, {}, false}, {0x04, 0x62, 0, 0x03, {}, {}, {}, false}, {0x03, 0x64, 0, 0x00, {}, {}, {}, false},
            {0x03, 0x06, 0, 0x00, {}, {}, {}, false}, {0x04, 0x26, 0, 0x01, {}, {}, {}, false}, {0x03, 0x46, 0, 0x02, {}, {}, {}, false},
            {0x04, 0x66, 0, 0x03, {}, {}, {}, false}};
        RoomRenderer rr;
        CHECK(rr.init(doc.baseRom().bytes(), &err));
        auto test = [&](const std::vector<SpecialBlock>& specials, int index, bool patch = false, bool trolls = false) {
            RoomBank b = doc.bank();
            b.clearAll();
            Room& r = b.room(1);
            r = blankRoom();
            r.size = 0;
            r.palette = {0x27, 0x17, 0x37};
            r.nwWallGraphics = r.neWallGraphics = 0x04;
            r.primaryFloor = 0x02;
            r.exits[static_cast<std::size_t>(ExitSide::NW)] = {true, 0x02, 0x02};
            r.exits[static_cast<std::size_t>(ExitSide::SE)] = {true, 0x0B, 0x03};
            r.specials = specials;
            if (trolls)  // as in the user's room: they walk into Shadax, and he dies on the escalators
                for (u8 xy : {0x86, 0x0A, 0xAC}) r.sprites.push_back(Sprite{0x0E, xy, 0x00, {0x17, 0x2A}});
            Rom rom = doc.baseRom();
            if (patch && !applyPatch(rom, specialTimingPatch(), &err)) return RoomRenderer::SpecialTest{};
            if (!encodeRoomBank(b, rom, &err)) return RoomRenderer::SpecialTest{};
            const std::vector<u8> prg(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
            // The tile numbers the game generates, as the editor fills them in.
            const TileSolve solve;
            const RoomRender shown = rr.render(1, prg, &solve);
            const SpecialBlock& s = specials[static_cast<std::size_t>(index)];
            return rr.testSpecialBlock(1, shown.ok ? shown.solvedPrg : prg, s.xy >> 4, s.xy & 0x0F, s.z);
        };
        std::vector<SpecialBlock> room(std::begin(kRoom), std::end(kRoom));
        // The patch: the same room, every escalator is fine.
        {
            Rom r = doc.baseRom();
            CHECK(patchState(r, specialTimingPatch()) == PatchState::NotApplied);
            CHECK(applyPatch(r, specialTimingPatch(), &err) && patchState(r, specialTimingPatch()) == PatchState::Applied);
            CHECK(revertPatch(r, specialTimingPatch()) && r.bytes() == doc.baseRom().bytes());
            int bad = 0, worst = 0, fewestPasses = 999;
            for (int i = 0; i < 16; ++i) {
                const auto t = test(room, i, true);
                CHECK(t.ok);
                bad += t.late > 0;
                worst = std::max(worst, t.worstCycles);
                fewestPasses = std::min(fewestPasses, t.passes);
            }
            std::printf("with the patch: %d of 16 escalators late, longest screen-off stretch %d cycles, at least %d main-loop passes "
                        "in 150 frames\n", bad, worst, fewestPasses);
            CHECK(bad == 0);
            CHECK(fewestPasses >= 74);  // 30 fps: no frames lost
            int badTrolls = 0, badTrollsUnpatched = 0;
            for (int i = 0; i < 16; ++i) {
                badTrolls += test(room, i, true, true).late > 0;
                badTrollsUnpatched += test(room, i, false, true).late > 0;
            }
            std::printf("with 3 trolls: %d of 16 escalators late without the patch, %d with it\n", badTrollsUnpatched, badTrolls);
            CHECK(badTrollsUnpatched > 0 && badTrolls == 0);
        }
        // The option in the document: on writes the patch into the built ROM, off restores the original.
        {
            Document d;
            CHECK(d.open(argv[1], &err) && !d.specialTimingPatchEnabled() && d.canToggleSpecialTimingPatch());
            std::string notice;
            d.setSpecialTimingPatch(true);
            CHECK(d.rebuild(&err, &notice) && patchState(d.builtRom(), specialTimingPatch()) == PatchState::Applied);
            d.setSpecialTimingPatch(false);
            CHECK(d.rebuild(&err, &notice) && patchState(d.builtRom(), specialTimingPatch()) == PatchState::NotApplied);
            CHECK(!d.upgradedSpecialTimingPatch());
        }
        // A ROM saved with the first version (detonator flag written while rendering): opened with the
        // fix on, saved with the current version.
        {
            Rom v1 = doc.baseRom();
            CHECK(applyPatch(v1, specialTimingPatchV1(), &err) && patchState(v1, specialTimingPatch()) == PatchState::Conflict);
            const std::string path = std::string(argv[1]) + ".v1-test.nes";
            CHECK(v1.save(path, &err));
            Document d;
            std::string notice;
            CHECK(d.open(path, &err) && d.upgradedSpecialTimingPatch() && d.specialTimingPatchEnabled() && d.canToggleSpecialTimingPatch());
            CHECK(d.dirty());
            CHECK(d.rebuild(&err, &notice) && patchState(d.builtRom(), specialTimingPatch()) == PatchState::Applied);
            d.setSpecialTimingPatch(false);
            Document plain;
            CHECK(plain.open(argv[1], &err) && plain.rebuild(&err, &notice));
            CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == plain.builtRom().bytes());
            std::remove(path.c_str());
        }
        const auto first = test(room, 0), last = test(room, 15);
        std::printf("escalator 1 of 16: worst %d cycles, late %d of %d; escalator 16: worst %d cycles (from line %d), late %d of %d\n",
                    first.worstCycles, first.late, first.passes, last.worstCycles, last.splitLine, last.late, last.passes);
        CHECK(first.ok && first.late == 0);
        CHECK(last.ok && last.late > 0);
        std::rotate(room.begin(), room.begin() + 15, room.end());  // the 16th first
        const auto moved = test(room, 0);
        std::printf("the same escalator first in the list: worst %d cycles, late %d of %d\n", moved.worstCycles, moved.late, moved.passes);
        CHECK(moved.ok && moved.late == 0);
        // The reorder: escalators and spikes first, disappearing last, stable.
        Room r = blankRoom();
        r.specials = {special(kSpecialDisappearing, 0), special(kSpecialAppearing, 1), special(kSpecialSpikes, 2), special(kSpecialEscalatorSE, 3),
                      special(kSpecialSpikes, 4)};
        const std::vector<int> to = sortSpecialsForSpeed(r);
        CHECK(to == std::vector<int>({4, 3, 1, 0, 2}));
        CHECK(r.specials[0].type == kSpecialEscalatorSE && r.specials[1].type == kSpecialSpikes && r.specials[4].type == kSpecialDisappearing);
        CHECK(sortSpecialsForSpeed(r).empty());
        CHECK(firstLateSpecial(r, 10) < 0 && firstLateSpecial(r, 1) == 1);
    }

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
