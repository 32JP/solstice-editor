#include "render/room_renderer.hpp"

#include "core/patches.hpp"
#include "core/roombank.hpp"
#include "core/triggers.hpp"

#include <algorithm>

namespace sol {

using namespace emu;

bool RoomRenderer::init(const std::vector<std::uint8_t>& ines, std::string* error) {
    ready_ = false;
    Nes nes;
    if (!nes.load(ines, error)) return false;
    removeVisibleBuild(nes.prg());
    nes.setBreakpoint(0, kRoomEntryPc);
    for (int frame = 0; frame < 6000; ++frame) {
        // Tap Start once a second to get past the logo, title and intro.
        nes.setButtons(frame > 100 && frame % 60 < 4 ? kStart : 0);
        bool completed = nes.runFrame();
        if (nes.breakpointHit()) {
            nes.clearBreakpoint();
            nes.setButtons(0);
            snapshot_ = nes;
            ready_ = true;
            return true;
        }
        if (!completed) {
            if (error) *error = "emulator jammed during boot (opcode " + std::to_string(nes.cpu().jamOpcode) + ")";
            return false;
        }
    }
    if (error) *error = "game did not reach a room within 6000 frames";
    return false;
}

RoomRender RoomRenderer::render(int roomId, const std::vector<std::uint8_t>& prg) const {
    return render(roomId, prg, nullptr);
}

// Called at sub_AB4F_build_block_tile for each tile of a normal block. For manual tiles with a stored number T:
//   - T >= counter: the game creates a new tile at the counter and draws T, so T must equal it;
//   - T <  counter: the game reuses tile T as is, so T must look exactly like the tile the game
//                   would build here (block graphics over what is underneath).
// The second case is checked on a copy of the machine: with the stored byte set to 0 the game
// takes its "find or create" path, and at $AB5D the tile it built is in RAM $BD-$CC.
// Wrong tiles are set to 0, so that path fills in a correct number (via the store helper).
void RoomRenderer::checkManualTile(Nes& nes, RoomRender& out) {
    const auto& ram = nes.ram();
    if (ram[0x07] & 0x80) return;  // automatic tiles: the game always builds them
    const unsigned addr = (ram[0x1A] | (ram[0x1B] << 8)) + nes.cpu().y;
    if (addr < 0x8000) return;
    auto& byte = nes.prg()[static_cast<std::size_t>(Rom::kRoomBank) * 0x8000 + (addr - 0x8000)];
    const u8 t = byte, counter = ram[0x00];
    if (t == 0) return;  // already "let the game pick"
    bool wrong;
    if (t >= counter) {
        wrong = t != counter;
    } else {
        Nes probe = nes;
        probe.prg()[static_cast<std::size_t>(Rom::kRoomBank) * 0x8000 + (addr - 0x8000)] = 0;
        probe.setBreakpoint(0, kManualProbePc);
        probe.resume();
        for (int i = 0; i < 4 && !probe.breakpointHit(); ++i) probe.runFrame();
        if (!probe.breakpointHit()) return;  // could not tell; leave it
        const auto& chr = probe.ppu().chr;
        wrong = false;
        for (int i = 0; i < 16; ++i)
            if (chr[static_cast<std::size_t>(t) * 16 + static_cast<std::size_t>(i)] != probe.ram()[static_cast<std::size_t>(0xBD + i)]) {
                wrong = true;
                break;
            }
    }
    if (wrong) {
        byte = 0;
        ++out.manualTilesFixed;
    }
}

namespace {
// The key/detonator tables of a PRG image (bank 0, or bank 4 in the expanded ROM; core/triggers.hpp).
TriggerTables triggersOf(const std::vector<std::uint8_t>& prg) {
    Rom rom;
    rom.bytes().assign(Rom::kHeaderSize, 0);
    rom.bytes().insert(rom.bytes().end(), prg.begin(), prg.end());
    return readTriggerTables(rom);
}
}  // namespace

bool RoomRenderer::roomMayHideObjects(const std::vector<std::uint8_t>& prg, int roomId) {
    if (prg.size() < 0x8000) return false;
    const TriggerTables t = triggersOf(prg);
    if (!t.loaded) return false;  // routine moved/patched: unknown
    if (t.staff5Room == roomId) return true;  // the 5 staff pieces room
    for (const auto& r : t.objects)  // the game has no entry limit ($FF ends it)
        if (r.room == roomId) return true;
    return false;
}

unsigned RoomRenderer::conditionalObjectSlots(const std::vector<std::uint8_t>& prg, int roomId) {
    if (prg.size() < 0x8000) return 0;
    const TriggerTables t = triggersOf(prg);
    if (!t.loaded) return 0;
    if (t.staff5Room == roomId) return 7;
    unsigned m = 0;
    for (const auto& r : t.objects)
        if (r.room == roomId) m |= r.mask & 7u;
    return m;
}

namespace {
// The cut-scene rooms are loaded through a room ID no rule looks at: its pointer leads to them, and their own palette is
// replaced by the one the cut-scenes use (bank 0 tbl_86D5_intro_ending_room_palette). In the emulator's copy only: the
// bank 3 bytes changed are returned, so that solved room data can be taken without them.
int standInForCutscene(std::vector<std::uint8_t>& prg, int roomId, std::vector<std::pair<std::size_t, std::uint8_t>>& replaced) {
    Rom rom;
    rom.bytes().assign(Rom::kHeaderSize, 0);
    rom.bytes().insert(rom.bytes().end(), prg.begin(), prg.end());
    const u16 addr = roomDataAddress(rom, roomId);
    if (addr < 0x8000) return -1;
    const TriggerTables t = readTriggerTables(rom);
    int id = RoomBankLayout::kRoomCount - 1;
    auto used = [&](int r) {
        auto has = [&](const std::vector<TriggerRule>& rules) {
            return std::any_of(rules.begin(), rules.end(), [&](const TriggerRule& x) { return x.room == r; });
        };
        return has(t.exits) || has(t.objects) || t.staff5Room == r || t.staff6Room == r;
    };
    while (id > 1 && used(id)) --id;
    auto put = [&](unsigned a, std::uint8_t v) {
        const std::size_t at = static_cast<std::size_t>(Rom::kRoomBank) * 0x8000 + (a - 0x8000);
        replaced.push_back({at, prg[at]});
        prg[at] = v;
    };
    constexpr RomAddr kPlayerPal{0, 0xB7D9}, kCutscenePal{0, 0x86D5};  // the first is written when a room is loaded
    const std::size_t from = kCutscenePal - 0x8000u, to = kPlayerPal - 0x8000u;
    for (unsigned k = 0; k < 3; ++k) put(addr + k, prg[from + 1 + k]);
    prg[to] = prg[from];
    prg[to + 16] = prg[from + 16];
    put(static_cast<unsigned>(RoomBankLayout::kPtrLo + id), static_cast<std::uint8_t>(addr & 0xFF));
    put(static_cast<unsigned>(RoomBankLayout::kPtrHi + id), static_cast<std::uint8_t>(addr >> 8));
    return id;
}
}  // namespace

RoomRender RoomRenderer::render(int roomId, const std::vector<std::uint8_t>& prg, const TileSolve* solve) const {
    if (!showHidden_) return renderImpl(roomId, prg, solve, ObjectMode::Game);
    // Editor view: objects that change state are rendered separately so they can be drawn see-through.
    RoomRender out = renderImpl(roomId, prg, solve, ObjectMode::EditorHidden);
    if (!out.ok || !out.hiddenObjects) return out;
    const std::vector<std::uint8_t>& run = solve ? out.solvedPrg : prg;
    RoomRender all = renderImpl(roomId, run, nullptr, ObjectMode::EditorShown);
    if (all.ok) out.allObjectsImage = std::move(all.image);
    return out;
}

RoomRender RoomRenderer::renderImpl(int roomId, const std::vector<std::uint8_t>& prg, const TileSolve* solve,
                                    ObjectMode mode) const {
    RoomRender out;
    if (!ready_) {
        out.error = "renderer not initialised";
        return out;
    }
    Nes nes = snapshot_;
    if (!prg.empty()) {
        if (prg.size() != nes.prg().size()) {
            out.error = "PRG size mismatch";
            return out;
        }
        nes.prg() = prg;
        removeVisibleBuild(nes.prg());
    }
    const bool cutscene = isCutsceneRoom(roomId);
    std::vector<std::pair<std::size_t, std::uint8_t>> replaced;
    if (cutscene && (roomId = standInForCutscene(nes.prg(), roomId, replaced)) < 0) {
        out.error = "the code that loads the intro and ending rooms was not found";
        return out;
    }
    nes.poke(kCurrentRoomAddr, static_cast<std::uint8_t>(roomId));
    if (roomId == kStartRoom) {
        // As a new game starts him (sub_8D17_set_default_player_stats): X 8, Y 8, Z $40, and no
        // entry side. The snapshot's entry side would put him at the room's SE exit, if it has one.
        nes.poke(0x2D, 8);
        nes.poke(0x31, 8);
        nes.poke(0x35, 0x40);
        nes.poke(0x0768, 0);
        nes.poke(0x0769, 0);
    }
    if (revealExits_) {
        // Entry: room, item, status, exit bit. The exit is hidden while the item's picked state
        // ($00/$FF) equals the status byte, so $01 never matches and the exit is always shown.
        for (std::size_t a = kExitRevealTable - 0x8000u; a + 3 < 0x8000; a += 4) {  // no entry limit, as in the game
            if (nes.prg()[a] == 0xFF) break;
            nes.prg()[a + 2] = 0x01;
        }
    }
    if (exitMask_ >= 0 && nes.prg()[kExitCheckPc - 0x8000u] == 0x48) {
        // sub_9CE4_check_hidden_exit gets A = the exit's bit and returns Z set to hide it. Replace it with:
        // AND #mask / BEQ +3 / LDA #$00 / RTS / LDA #$FF / RTS
        const std::uint8_t stub[] = {0x29, static_cast<std::uint8_t>(exitMask_ & 0x0F), 0xF0, 0x03, 0xA9, 0x00, 0x60, 0xA9, 0xFF, 0x60};
        std::copy(std::begin(stub), std::end(stub), nes.prg().begin() + (kExitCheckPc - 0x8000u));
    }
    const unsigned conditional = mode == ObjectMode::Game ? 0 : conditionalObjectSlots(nes.prg(), roomId);
    const bool mayHide = roomMayHideObjects(nes.prg(), roomId);
    if (mode != ObjectMode::Game) nes.prg()[kHideObjectsPc - 0x8000u] = 0x60;  // RTS: the editor decides

    // 1. Let the loader run until it returns to sub_8E09_start_room. When solving tiles, every call of the
    //    game's (empty) data-store helper writes its A register into the room data being read.
    nes.setBreakpoint(0, kLoaderReturnPc);
    nes.addBreakpoint(0, kBlocksBuiltPc);
    nes.addBreakpoint(0, kSpecialsStartPc);
    nes.addBreakpoint(0, kAllocTilePc);
    if (solve) nes.addBreakpoint(-1, kStoreHelperPc);
    if (solve && solve->fixManualTiles) nes.addBreakpoint(0, kManualTilePc);
    int frames = 0;
    for (;;) {
        if (frames++ > 300) {
            out.error = "room loader did not return";
            return out;
        }
        bool completed = nes.runFrame();
        while (nes.breakpointHit() && nes.breakpointAddr() != kLoaderReturnPc) {
            if (nes.breakpointAddr() == kAllocTilePc) {
                if (out.tileCounter < 0) ++out.tilesAllocated;  // only while blocks are being built
                nes.resume();
                completed = nes.runFrame();
                continue;
            }
            if (nes.breakpointAddr() == kManualTilePc) {
                checkManualTile(nes, out);
                nes.resume();
                completed = nes.runFrame();
                continue;
            }
            if (nes.breakpointAddr() == kBlocksBuiltPc || nes.breakpointAddr() == kSpecialsStartPc) {
                (nes.breakpointAddr() == kBlocksBuiltPc ? out.tileCounter : out.tileCounterBeforeSpecials) =
                    nes.ram()[0x00];  // ram_0000_t04
                nes.resume();
                completed = nes.runFrame();
                continue;
            }
            const auto& ram = nes.ram();
            const unsigned addr = (ram[0x1A] | (ram[0x1B] << 8)) + nes.cpu().y;
            const bool locked = std::any_of(solve->locked.begin(), solve->locked.end(), [&](const auto& r) {
                return addr >= r.first && addr < r.second;
            });
            if (addr >= 0x8000 && addr <= 0xFFFF && !locked) {
                auto& byte = nes.prg()[static_cast<std::size_t>(Rom::kRoomBank) * 0x8000 + (addr - 0x8000)];
                if (byte != nes.cpu().a) ++out.tilesChanged;
                byte = nes.cpu().a;
                ++out.tilesSolved;
            }
            nes.resume();
            completed = nes.runFrame();
        }
        if (nes.breakpointHit()) break;  // loader returned
        if (!completed && !nes.breakpointHit()) {
            out.error = "emulator jammed in room loader";
            return out;
        }
    }
    nes.clearBreakpoint();
    if (mode != ObjectMode::Game) {
        // Triggered detonators are never drawn; objects that change state only in the "shown" run.
        auto& ram = nes.ram();
        const int count = ram[0x07AF];
        unsigned hide = 0, triggered = 0;
        for (int k = 0; k < count && k < 3; ++k) {
            const std::uint8_t id = ram[static_cast<std::size_t>(0x073C + k + 1)];
            if (id == 0x2A || id == 0x2C || id == 0x2E) triggered |= 1u << k;
        }
        out.hiddenObjects = conditional & ~triggered & ((1u << std::min(count, 3)) - 1);
        hide = triggered | (mode == ObjectMode::EditorHidden ? out.hiddenObjects : 0u);
        for (int k = 0; k < 3; ++k) {
            if (!(hide & (1u << k))) continue;
            const int x = k + 1;  // what sub_9E92_remove_object does to the slot
            nes.poke(static_cast<std::uint16_t>(0x073C + x), 0);
            nes.poke(static_cast<std::uint16_t>(0x2D + x), 0);
            nes.poke(static_cast<std::uint16_t>(0x31 + x), 0);
            nes.poke(static_cast<std::uint16_t>(0x35 + x), static_cast<std::uint8_t>(x << 4));
        }
    } else if (mayHide) {
        // sub_9D6F_hide_objects has run: hidden objects have their slot ID cleared (sub_9E92_remove_object). The room's
        // objects fill slots 1..n in data order (sub_9AB4), so compare against the data count.
        const int count = nes.ram()[0x07AF];  // ram_obj_counter
        for (int k = 0; k < count && k < 8; ++k)
            if (nes.ram()[static_cast<std::size_t>(0x073C + k + 1)] == 0) out.hiddenObjects |= 1u << k;
    }
    if (solve) {
        // Only bank 3 (room data) carries solved bytes; other banks keep the caller's data
        // (the exit-reveal patch in bank 0 must not leak out).
        out.solvedPrg = prg.empty() ? snapshot_.prg() : prg;
        const std::size_t b3 = static_cast<std::size_t>(Rom::kRoomBank) * 0x8000;
        std::copy(nes.prg().begin() + static_cast<std::ptrdiff_t>(b3), nes.prg().begin() + static_cast<std::ptrdiff_t>(b3 + 0x8000),
                  out.solvedPrg.begin() + static_cast<std::ptrdiff_t>(b3));
        for (const auto& [at, was] : replaced) out.solvedPrg[at] = was;
    }

    // 2. Run until the screen is switched on; the game places the object sprites in OAM
    //    three frames later, so capture on the fourth frame after the room becomes visible.
    const int kSpriteDelayFrames = 4 + extraFrames_;
    int shown = -1;
    const bool hidePlayer = cutscene || (hidePlayer_ && roomId != kStartRoom);
    for (int i = 0; i < 120 + extraFrames_; ++i, ++frames) {
        // Shadax is object slot 0: with its ID cleared the game does not draw him (as sub_9E92_remove_object
        // does for hidden objects). Sprite tiles are handed out in drawing order, so blanking
        // particular tiles would hide whichever object happens to be drawn first.
        if (hidePlayer) nes.poke(0x073C, 0);
        if (!nes.runFrame()) {
            out.error = "emulator jammed after room load";
            return out;
        }
        if (nes.ppu().mask & 0x08) {
            if (shown < 0) shown = i;
            if (i - shown >= kSpriteDelayFrames) break;
        }
    }
    if (shown < 0) {
        out.error = "room never became visible";
        return out;
    }
    out.framesEmulated = frames;
    out.player = {nes.ram()[0x2D], nes.ram()[0x31], nes.ram()[0x35]};
    nes.frameToRgba(out.image);
    out.ppu = nes.ppu();
    out.ntPage = nes.ntPage();
    renderBackground(out.ppu, out.ntPage, out.background);
    out.ok = true;
    return out;
}

std::vector<std::array<RoomRenderer::ObjectPos, 4>> RoomRenderer::traceObjects(int roomId, const std::vector<std::uint8_t>& prg,
                                                                               int frames, bool parkPlayer) const {
    std::vector<std::array<ObjectPos, 4>> out;
    if (!ready_) return out;
    Nes nes = snapshot_;
    if (!prg.empty() && prg.size() == nes.prg().size()) nes.prg() = prg;
    removeVisibleBuild(nes.prg());
    nes.poke(kCurrentRoomAddr, static_cast<std::uint8_t>(roomId));
    nes.setBreakpoint(0, kLoaderReturnPc);
    for (int i = 0; i < 300 && !nes.breakpointHit(); ++i)
        if (!nes.runFrame() && !nes.breakpointHit()) return out;
    if (!nes.breakpointHit()) return out;
    nes.clearBreakpoint();
    for (int f = 0; f < frames; ++f) {
        if (parkPlayer) {
            // Keep Shadax high above the middle of the room so he never meets the objects.
            nes.poke(0x2D, 40);
            nes.poke(0x31, 40);
            nes.poke(0x35, 0x60);
        }
        if (!nes.runFrame() || nes.ram()[kCurrentRoomAddr] != roomId) break;  // stop when Shadax leaves
        std::array<ObjectPos, 4> row{};
        const auto& ram = nes.ram();
        for (int k = 0; k < 4; ++k) {
            row[static_cast<std::size_t>(k)] = {ram[0x2D + static_cast<std::size_t>(k)], ram[0x31 + static_cast<std::size_t>(k)],
                                                ram[0x35 + static_cast<std::size_t>(k)], ram[0x073C + static_cast<std::size_t>(k)] != 0, ram[0x073C + static_cast<std::size_t>(k)]};
        }
        out.push_back(row);
    }
    return out;
}

RoomRenderer::SpecialTest RoomRenderer::testSpecialBlock(int roomId, const std::vector<std::uint8_t>& prg, int blockX, int blockY,
                                                         int blockZ, int frames) const {
    SpecialTest out;
    if (!ready_) return out;
    Nes nes = snapshot_;
    if (!prg.empty() && prg.size() == nes.prg().size()) nes.prg() = prg;
    removeVisibleBuild(nes.prg());
    nes.poke(kCurrentRoomAddr, static_cast<std::uint8_t>(roomId));
    nes.poke(0x07A2, 0);  // not a title-screen demo: the game plays
    nes.poke(0x07B6, 0);
    nes.poke(0x07B8, 0xFF);  // blue potion: objects do not kill him
    // The middle of the block's top, a little above it.
    const std::uint8_t x = static_cast<std::uint8_t>(blockX * 16 + 12), y = static_cast<std::uint8_t>(blockY * 16 + 12);
    const std::uint8_t z = static_cast<std::uint8_t>(std::min(0xF0, (blockZ + 1) * 16 + 24));
    auto run = [&] {
        for (int guard = 0; !nes.runFrame(); ++guard) {
            if (!nes.breakpointHit() || guard > 64) return false;
            nes.resume();
        }
        return true;
    };
    nes.setBreakpoint(0, kLoaderReturnPc);
    for (int i = 0; i < 300 && !nes.breakpointHit(); ++i)
        if (!nes.runFrame() && !nes.breakpointHit()) return out;
    if (!nes.breakpointHit()) return out;
    nes.clearBreakpoint();
    // Put him there and let the room settle.
    for (int i = 0; i < 40; ++i) {
        if (i % 10 == 0) {
            nes.poke(0x2D, x), nes.poke(0x31, y);
            if (i == 0) nes.poke(0x35, z);
        }
        if (!run()) return out;
    }
    // Both of the main loop's screen-off stretches below the room: after the logic frame's sprite 0
    // hit ($8922 -> STA $2001 at $8967; the "special block check after the screen is back on" patch
    // moves it to $8950) and after the drawing frame's ($8992 -> $89E4). The first STA $2001 in
    // $8931-$8967 is where rendering comes back on.
    const auto& code = nes.prg();
    const std::uint16_t loopStart = addrOf(0, 0x8931), loopOn = addrOf(0, 0x8967);
    std::uint16_t kOn = loopOn;
    for (std::uint16_t a = loopStart; a < loopOn; ++a)
        if (code[a - 0x8000] == 0x8D && code[a - 0x7FFF] == 0x01 && code[a - 0x7FFE] == 0x20) {
            kOn = a;
            break;
        }
    const std::uint16_t kOff = addrOf(0, 0x8922), kOff2 = addrOf(0, 0x8992), kOn2 = addrOf(0, 0x89E4);
    nes.setBreakpoint(0, kOff);
    nes.addBreakpoint(0, kOn);
    nes.addBreakpoint(0, kOff2);
    nes.addBreakpoint(0, kOn2);
    std::uint64_t offAt = 0, offFrame = 0;
    bool off = false;
    for (int f = 0; f < frames; ++f) {
        if (f % 16 == 0) nes.poke(0x2D, x), nes.poke(0x31, y);  // escalators carry him away: back on the block
        for (int guard = 0;; ++guard) {
            const bool done = nes.runFrame();
            if (nes.breakpointHit()) {
                const std::uint16_t a = nes.breakpointAddr();
                if (a == kOff || a == kOff2) {
                    off = true;
                    offAt = nes.cpu().cycles, offFrame = nes.ppu().frame;
                    if (a == kOff) out.splitLine = nes.ppu().scanline;
                } else if (off) {
                    off = false;
                    if (a == kOn) ++out.passes;
                    out.worstCycles = std::max(out.worstCycles, static_cast<int>(nes.cpu().cycles - offAt));
                    if (nes.ppu().frame != offFrame || nes.ppu().scanline >= 261) ++out.late;
                }
                nes.resume();
                if (guard > 64) return out;
                continue;
            }
            if (done) break;
            return out;
        }
    }
    out.stayed = nes.ram()[kCurrentRoomAddr] == roomId;
    out.ok = out.passes > 0;
    return out;
}

RoomRenderer::PlayResult RoomRenderer::playRoom(int roomId, const std::vector<std::uint8_t>& prg, int x, int y, int z,
                                                std::uint8_t button, int frames) const {
    PlayResult out;
    if (!ready_) return out;
    Nes nes = snapshot_;
    if (!prg.empty() && prg.size() == nes.prg().size()) nes.prg() = prg;
    removeVisibleBuild(nes.prg());
    nes.poke(kCurrentRoomAddr, static_cast<std::uint8_t>(roomId));
    auto put = [&] {
        nes.poke(0x2D, static_cast<std::uint8_t>(x));
        nes.poke(0x31, static_cast<std::uint8_t>(y));
        nes.poke(0x35, static_cast<std::uint8_t>(z));
    };
    auto pos = [&] {
        const auto& r = nes.ram();
        return ObjectPos{r[0x2D], r[0x31], r[0x35], r[0x073C] != 0, r[0x073C]};
    };
    nes.setBreakpoint(0, kLoaderReturnPc);
    for (int i = 0; i < 300 && !nes.breakpointHit(); ++i)
        if (!nes.runFrame() && !nes.breakpointHit()) return out;
    if (!nes.breakpointHit()) return out;
    nes.resume();
    auto run = [&](int n) {
        for (int i = 0; i < n; ++i)
            while (!nes.runFrame()) {
                if (!nes.breakpointHit()) return false;
                ++out.roomLoads;
                nes.resume();
            }
        return true;
    };
    nes.poke(0x07A2, 0);  // the snapshot may be a title-screen demo: real input
    nes.poke(0x07B6, 0);
    if (!run(120)) return out;
    for (int i = 0; i < 30; ++i) {
        put();
        if (!run(1)) return out;
    }
    if (!run(60)) return out;
    out.settled = pos();
    out.roomLoads = 0;
    nes.setButtons(button);
    if (!run(4)) return out;
    nes.setButtons(0);
    if (!run(frames)) return out;
    out.ok = true;
    out.room = nes.ram()[kCurrentRoomAddr];
    out.end = pos();
    out.teleportFlag = nes.ram()[0x0799];
    nes.frameToRgba(out.image);
    return out;
}

RoomRenderer::PlayerImages RoomRenderer::playerImages(int roomId, const std::vector<std::uint8_t>& prg, int x, int y, int z) const {
    PlayerImages out;
    if (!ready_) return out;
    Nes nes = snapshot_;
    if (!prg.empty() && prg.size() == nes.prg().size()) nes.prg() = prg;
    removeVisibleBuild(nes.prg());
    nes.poke(kCurrentRoomAddr, static_cast<std::uint8_t>(roomId));
    nes.poke(0x07A2, 0);  // not a title-screen demo
    nes.poke(0x07B6, 0);
    nes.clearBreakpoint();
    for (int i = 0; i < 210; ++i) {
        if (i >= 120 && i < 150) {
            nes.poke(0x2D, static_cast<std::uint8_t>(x));
            nes.poke(0x31, static_cast<std::uint8_t>(y));
            nes.poke(0x35, static_cast<std::uint8_t>(z));
        }
        if (!nes.runFrame()) return out;
    }
    const auto& r = nes.ram();
    out.at = {r[0x2D], r[0x31], r[0x35], r[0x073C] != 0, r[0x073C]};
    Nes hidden = nes;
    for (int i = 0; i < 4; ++i) {
        hidden.poke(0x073C, 0);
        if (!nes.runFrame() || !hidden.runFrame()) return out;
    }
    nes.frameToRgba(out.with);
    hidden.frameToRgba(out.without);
    out.ok = true;
    return out;
}

void RoomRenderer::renderBackground(const PpuState& ppu, int page, std::vector<std::uint32_t>& out) {
    out.assign(Nes::kWidth * Nes::kHeight, 0);
    const std::size_t base = static_cast<std::size_t>(page) * 0x400;
    const unsigned table = (ppu.ctrl & 0x10) ? 0x1000u : 0u;
    for (int ty = 0; ty < 30; ++ty)
        for (int tx = 0; tx < 32; ++tx) {
            const u8 tile = ppu.vram[base + static_cast<std::size_t>(ty * 32 + tx)];
            const u8 at = ppu.vram[base + 0x3C0 + static_cast<std::size_t>((ty / 4) * 8 + tx / 4)];
            const int shift = ((ty & 2) << 1) | (tx & 2);
            const int pal = (at >> shift) & 3;
            for (int row = 0; row < 8; ++row) {
                const u8 lo = ppu.chr[table + tile * 16u + static_cast<unsigned>(row)];
                const u8 hi = ppu.chr[table + tile * 16u + static_cast<unsigned>(row) + 8];
                for (int col = 0; col < 8; ++col) {
                    const int bit = 7 - col;
                    const int pix = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                    const u8 c = pix ? ppu.palette[static_cast<std::size_t>(pal * 4 + pix)] : ppu.palette[0];
                    out[static_cast<std::size_t>((ty * 8 + row) * Nes::kWidth + tx * 8 + col)] = Nes::colorRgba(c);
                }
            }
        }
}

}  // namespace sol
