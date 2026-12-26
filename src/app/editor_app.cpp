#include "app/editor_app.hpp"

#include "core/asm_export.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "app/widgets.hpp"
#include "core/names.hpp"
#include "core/room_json.hpp"
#include "render/tile_solver.hpp"
#include "imgui.h"

#include "core/original_defaults.hpp"

namespace sol {

namespace {

constexpr ImU32 kHoverCol = IM_COL32(255, 255, 0, 255);
constexpr ImU32 kSelectCol = IM_COL32(0, 255, 255, 255);
constexpr ImU32 kGhostCol = IM_COL32(120, 255, 120, 230);
constexpr ImU32 kOutlineCol = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kSpecialCol = IM_COL32(255, 120, 255, 140);
constexpr ImU32 kGridCol = IM_COL32(255, 255, 255, 90);

ImTextureID texId(SDL_Texture* t) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(t)); }

std::string suggestedSavePath(const std::string& romPath) {
    const auto dot = romPath.find_last_of('.');
    const auto slash = romPath.find_last_of("/\\");
    const std::string stem = (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ? romPath.substr(0, dot) : romPath;
    return stem + "_edited.nes";
}

}  // namespace

EditorApp::~EditorApp() {
    for (SDL_Texture* t : {roomTex_, bgTex_, chrTex_, playerTex_, demoTex_, screenTex_})
        if (t) SDL_DestroyTexture(t);
}

std::string EditorApp::windowTitle() const {
    if (!loaded_) return "Solstice Editor";
    return std::string("Solstice Editor - ") + doc_.path() + (projectDir_.empty() ? "" : " (disassembly)") +
           (doc_.dirty() ? " *" : "");
}

void EditorApp::setStatus(const std::string& s, bool error) {
    status_ = s;
    statusError_ = error;
}

bool EditorApp::openRom(const std::string& path) {
    {
        std::error_code ec;
        if (std::filesystem::is_directory(std::filesystem::u8path(path), ec)) return openProject(path);
    }
    Document doc;
    std::string err;
    clearLayout();  // a .nes file: the original game's addresses
    if (!doc.open(path, &err) || !adoptDocument(std::move(doc), path)) {
        if (!err.empty()) setStatus(err, true);
        setLayout(projectLabels_);  // still the document that was open
        return false;
    }
    projectDir_.clear();
    projectMoved_.clear();
    projectLabels_.clear();
    if (const std::string note = tablesNote(); !note.empty()) setStatus(status_ + (status_.empty() || status_.back() == '.' ? "" : ".") + note, true);
    return true;
}

bool EditorApp::adoptDocument(Document&& doc, const std::string& path) {
    std::string err;
    RoomRenderer renderer;
    if (!renderer.init(doc.baseRom().bytes(), &err)) {
        setStatus("emulator: " + err, true);
        return false;
    }
    doc_ = std::move(doc);
    renderer_ = std::move(renderer);
    screenKind_ = -1;
    renderer_.setHidePlayer(true);  // Shadax only in the starting room
    iso_.load(doc_.baseRom());
    makePlayerTexture();
    teleRemoval_ = {};
    demoRunner_ = DemoRunner{};
    demoRunnerTried_ = false;
    demoViewOn_ = false;
    demoImport_ = {};
    loaded_ = true;
    newSpecialGraphics_ = defaultSpecialGraphics(newSpecialType_);
    map_ = {};
    mapEdit_ = mapEditResume_ = false;
    cancelMapDrag();
    savePath_.clear();
    loadAutoCompletion(path);
    back_.clear();
    forward_.clear();
    current_ = -1;
    renderedVersion_ = ~0u;
    selectRoom(0, false);
    setStatus("Opened " + path);
    if (doc_.movedTablesOnOpen())
        setStatus("Opened " + path + ". It was made 256 KB by an earlier version of the editor: its tables are now in bank 4 and the "
                  "key/credit pictures in bank 5, which gives bank 3 more room for rooms. Save to keep the change.");
    if (doc_.upgradedSpecialTimingPatch())
        setStatus("Opened " + path + ". It has the first version of the special-timing fix, which breaks detonators "
                  "on real hardware: replaced with the fixed version, save to write it.");
    {
        std::error_code ec;
        const auto abs = std::filesystem::absolute(std::filesystem::u8path(path), ec);
        const auto u = (ec ? std::filesystem::u8path(path) : abs).lexically_normal().u8string();
        lastRom_.assign(u.begin(), u.end());
        saveSettings();
    }
    return true;
}

void EditorApp::selectRoom(int id, bool recordHistory) {
    if (!loaded_ || id < 0 || id >= kRoomSlots) return;
    if (isCutsceneRoom(id) && mapEdit_) {  // no world map there
        mapEditResumeAuto_ = mapEditAuto_;
        leaveMapEdit();
        mapEditResume_ = true;
    }
    if (recordHistory && current_ >= 0 && current_ != id) {
        back_.push_back(current_);
        forward_.clear();
    }
    current_ = id;
    hovered_ = selected_ = Pick{};
    multi_.clear();
    dragging_ = boxSelecting_ = false;
    doc_.endCoalescing();
    scrollListToCurrent_ = true;
    refreshRender();  // may update the room's tile numbers, so take the working copy afterwards
    work_ = doc_.bank().room(id);
    floorOverride_ = id == 0xE5 && isOriginalE5Floor(work_);
    if (isCutsceneRoom(id)) {
        if (!isBlockTool()) setTool(Tool::SelectBlocks);  // no objects there
    } else if (mapEditResume_) {
        mapEditResume_ = false;
        if (showWorldMap_ && !mapMinimized_) {
            enterMapEdit();
            mapEditAuto_ = mapEditResumeAuto_;
        }
    }
}

bool EditorApp::prepareBuiltRom() {
    // Every modified room gets game-generated tile numbers before it is written.
    renderer_.setRevealHiddenExits(true);
    for (int id = 0; id < kRoomSlots; ++id) {
        if (!doc_.roomModified(id) || doc_.bank().aliasesOf(id).front() != id) continue;
        TileSolveResult sr = solveRoomTiles(renderer_, doc_.buildBase(), doc_.bank(), id);
        if (!sr.ok) {
            setStatus(roomName(id) + ": " + sr.error, true);
            return false;
        }
    }
    // Rooms whose key-locked exit would garble special blocks get the game fix.
    applyAutoCompletion();
    std::string e, n;
    doc_.rebuild(&e, &n);
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) checkKeyExitTiles(id, nullptr);
    renderedVersion_ = ~0u;  // tile numbers may have changed
    return true;
}

bool EditorApp::saveRomTo(const std::string& path) {
    if (savingBlocked() || !prepareBuiltRom()) return false;
    std::string err;
    if (!doc_.saveRom(path, &err)) {
        setStatus(err, true);
        return false;
    }
    savePath_ = path;
    rememberAutoCompletion(path);
    setStatus("Saved " + path);
    return true;
}

bool EditorApp::exportAsmTo(const std::string& dir) {
    {
        // Checked first, so a wrong folder does not solve tiles or turn on fixes for nothing.
        std::error_code ec;
        const auto d = std::filesystem::u8path(dir);
        if (!std::filesystem::exists(d / "bank_FF.asm", ec) || !std::filesystem::exists(d / "preparations.lua", ec)) {
            setStatus("Export to the disassembly failed: " + dir + " is not the Solstice disassembly (no bank_FF.asm / preparations.lua)", true);
            return false;
        }
    }
    if (savingBlocked() || !prepareBuiltRom()) return false;
    std::string err;
    AsmExportResult res;
    if (!exportToDisassembly(doc_.builtRom(), dir, &res, &err)) {
        setStatus("Export to the disassembly failed: " + err, true);
        return false;
    }
    asmDir_ = dir;
    rememberAutoCompletion(dir);
    saveSettings();
    if (res.changedFiles.empty()) {
        setStatus("The disassembly in " + dir + " already builds this ROM; nothing changed.");
    } else {
        std::string files;
        for (const auto& f : res.changedFiles) files += (files.empty() ? "" : ", ") + f;
        setStatus("Exported to " + dir + " (" + files + "); assemble.bat now builds this ROM.");
    }
    // Into another folder than the open one: Save would still write to the open one, so ask which to keep.
    std::error_code ec;
    const std::string open = projectDir_.empty() ? doc_.path() : projectDir_;
    if (!std::filesystem::equivalent(std::filesystem::u8path(dir), std::filesystem::u8path(open), ec)) {
        exportedDir_ = dir;
        openExportSwitchPopup_ = true;
    }
    return true;
}

void EditorApp::drawExportSwitchPopup() {
    const char* const title = "Switch to the exported disassembly?";
    if (openExportSwitchPopup_) {
        ImGui::OpenPopup(title);
        openExportSwitchPopup_ = false;
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool project = !projectDir_.empty();
    const std::string open = project ? projectDir_ : (savePath_.empty() ? doc_.path() : savePath_);
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
    ImGui::TextUnformatted(("Your edits are now in " + exportedDir_ + ".").c_str());
    ImGui::Spacing();
    ImGui::TextUnformatted(("The editor still has " + std::string(project ? "the disassembly in " : "") + open +
                            " open: Save (Ctrl+S) writes there.")
                               .c_str());
    ImGui::Spacing();
    ui::textWrappedDisabled("Opening the exported disassembly starts the undo history over; what is open now keeps its "
                            "own unsaved edits unsaved.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const bool sw = ImGui::Button("Open the exported disassembly");
    ImGui::SameLine();
    const bool keep = ImGui::Button(project ? "Keep this disassembly open" : "Keep this ROM open") ||
                      ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (sw || keep) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (sw) {
        const std::string dir = exportedDir_;
        if (openProject(dir)) {
            asmDir_ = dir;
            saveSettings();
        }
    }
}

void EditorApp::goBack() {
    if (back_.empty()) return;
    forward_.push_back(current_);
    const int id = back_.back();
    back_.pop_back();
    selectRoom(id, false);
}

void EditorApp::goForward() {
    if (forward_.empty()) return;
    back_.push_back(current_);
    const int id = forward_.back();
    forward_.pop_back();
    selectRoom(id, false);
}

void EditorApp::requestQuit() {
    if (loaded_ && doc_.dirty())
        confirmQuit_ = true;
    else
        quit_ = true;
}

// ---------------------------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------------------------

// The edit cannot be built into the ROM (usually: no space): back to the state before it, and say why.
bool EditorApp::refuseUnbuildable(const std::string& error) {
    std::string added;
    if (!doc_.revertToLastBuilt(&added)) return false;
    dragging_ = boxSelecting_ = false;
    refreshRender();
    work_ = doc_.bank().room(current_);
    workRoutes_ = doc_.bank().routes;
    workTriggers_ = doc_.bank().triggers;
    workTeleporters_ = doc_.bank().teleporters;
    validateSelection();
    // Last: rendering can set the status too.
    setStatus(added.empty() ? "The edit was not made, the ROM cannot be built with it: " + error
                            : "Adding the " + added + " will go over the space limit, please remove things in the room(s) to get more space",
              true);
    return true;
}

void EditorApp::refreshRender() {
    if (!loaded_) return;
    if (doc_.version() == renderedVersion_ && current_ == renderedRoom_) return;
    std::string err, notice;
    std::vector<LintIssue> extra;
    if (!doc_.rebuild(&err, &notice)) {
        if (refuseUnbuildable(err)) return;
        // Nothing to go back to (unsaved edits kept over a reassembled disassembly): the room as last built.
        buildError_ = err;
        if (current_ != renderedRoom_) {
            renderer_.setShowHiddenObjects(showHiddenObjects_);
            render_ = renderer_.render(current_, doc_.builtPrg());
            renderer_.setShowHiddenObjects(false);
            renderSpecialVariant();
            renderExitVariant();
            uploadTextures();
        }
    } else {
        buildError_.clear();
        if (!notice.empty()) setStatus(notice);
        const auto t0 = std::chrono::steady_clock::now();
        renderer_.setRevealHiddenExits(true);  // the state the game's tile numbers are generated in
        bool rendered = false;
        if (doc_.roomModified(current_)) {
            // Let the game generate the block tile numbers (written back without an undo step).
            renderer_.setShowHiddenObjects(showHiddenObjects_);
            TileSolveResult sr = solveRoomTiles(renderer_, doc_.buildBase(), doc_.bank(), current_);
            renderer_.setShowHiddenObjects(false);
            if (sr.ok) {
                if (sr.render.tilesOverflowed() && !optimizing_ && optimizeTiles()) return;  // re-rendered
                if (sr.changed > 0) doc_.rebuild(&err, &notice);
                render_ = std::move(sr.render);
                rendered = true;
            } else {
                setStatus("Tile solving failed: " + sr.error, true);
            }
        }
        checkKeyExitTiles(current_, &extra);
        if (!checkingManual_) {
            if (dragging_ || ImGui::IsAnyItemActive())
                manualCheckPending_ = true;  // check once the drag/edit is finished
            else if (fixManualTiles(current_, &extra))
                return;  // re-rendered with the corrected tiles
        }
        if (!showLockedExitsOpen_) {
            renderer_.setRevealHiddenExits(false);
            rendered = false;
        }
        if (!rendered) {
            renderer_.setShowHiddenObjects(showHiddenObjects_);
            render_ = renderer_.render(current_, doc_.builtPrg());
            renderer_.setShowHiddenObjects(false);
        }
        renderSpecialVariant();
        renderExitVariant();
        renderer_.setRevealHiddenExits(true);
        renderMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        uploadTextures();
    }
    {
        const Rom& rom = doc_.baseRom();
        issues_ = lintRoom(doc_.bank(), current_, &rom);
    }
    issues_.insert(issues_.begin(), extra.begin(), extra.end());
    if (render_.ok && render_.tilesOverflowed()) {
        char buf[300];
        std::snprintf(buf, sizeof buf,
                      "The blocks need %d CHR tiles but the game has %d ($81-$FF): the tile counter wraps and overwrites "
                      "wall/floor graphics. Converting blocks to shared tiles was not enough; remove or simplify blocks.",
                      render_.blockTilesUsed(), RoomRender::kMaxBlockTiles);
        issues_.insert(issues_.begin(), {LintIssue::Level::Error, buf});
    }
    updateWorldMap();
    renderedVersion_ = doc_.version();
    renderedRoom_ = current_;
}

bool EditorApp::optimizeTiles() {
    TileOptimizeResult opt = optimizeRoomTiles(renderer_, doc_.buildBase(), doc_.bank(), current_);
    if (!opt.improved) return false;
    doc_.beginChange();
    doc_.bank() = std::move(opt.bank);
    char buf[256];
    std::snprintf(buf, sizeof buf, "Too many block tiles (%d of %d): converted %d automatic block(s) to shared tiles, now %d%s.",
                  opt.tilesBefore, RoomRender::kMaxBlockTiles, opt.blocksConverted, opt.tilesAfter,
                  opt.fits ? "" : " - still too many");
    setStatus(buf, !opt.fits);
    optimizing_ = true;
    refreshRender();
    optimizing_ = false;
    return true;
}

bool EditorApp::fixManualTiles(int id, std::vector<LintIssue>* issues) {
    ManualTileCheck c = checkManualTiles(renderer_, doc_.buildBase(), doc_.bank(), id);
    if (!c.ok || c.pixelsChanged == 0) return false;  // only hidden cells affected: leave as is
    char buf[320];
    if (!c.fits) {
        if (issues) {
            std::snprintf(buf, sizeof buf,
                          "%d pixel(s) of block graphics are wrong (manual tile numbers reuse tiles that do not match), "
                          "but correcting them needs %d block tiles and the game has %d.",
                          c.pixelsChanged, c.tilesAfter, RoomRender::kMaxBlockTiles);
            issues->push_back({LintIssue::Level::Warning, buf});
        }
        return false;
    }
    doc_.beginChange();
    doc_.bank() = std::move(c.bank);
    std::snprintf(buf, sizeof buf,
                  "%s: %d pixel(s) of block graphics were wrong (manual tile numbers); corrected %d tile number(s), "
                  "block tiles %d -> %d. Undo with Ctrl+Z.",
                  roomName(id).c_str(), c.pixelsChanged, c.tilesFixed, c.tilesBefore, c.tilesAfter);
    setStatus(buf);
    checkingManual_ = true;
    refreshRender();
    checkingManual_ = false;
    return true;
}

void EditorApp::fixAllRooms() {
    // One undo step for the whole sweep.
    RoomBank result = doc_.bank();
    int roomsFixed = 0, roomsTooBig = 0;
    std::vector<bool> seen(result.rooms.size(), false);
    for (int id = 0; id < kRoomSlots; ++id) {
        const auto idx = static_cast<std::size_t>(result.idToRoom[static_cast<std::size_t>(id)]);
        if (seen[idx]) continue;
        seen[idx] = true;
        ManualTileCheck c = checkManualTiles(renderer_, doc_.buildBase(), result, id);
        if (!c.ok || c.pixelsChanged == 0) continue;
        if (!c.fits) {
            ++roomsTooBig;
            continue;
        }
        result.room(id) = c.bank.room(id);
        ++roomsFixed;
    }
    if (roomsFixed > 0) {
        doc_.beginChange();
        doc_.bank() = std::move(result);
    }
    std::string e, n;
    doc_.rebuild(&e, &n);
    int keyRooms = 0;
    const bool patchBefore = doc_.keyExitPatchEnabled();
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
        if (!checkKeyExitTiles(id, nullptr)) ++keyRooms;
    char buf[300];
    std::snprintf(buf, sizeof buf,
                  "Checked all rooms: %d room(s) with wrong manual block tiles corrected%s%s%s.", roomsFixed,
                  roomsTooBig ? ", some left as they are because the fix needs more than 127 block tiles" : "",
                  !patchBefore && doc_.keyExitPatchEnabled() ? "; key-exit fix applied" : "",
                  keyRooms ? "; some key-locked exits still garble special blocks" : "");
    setStatus(buf, keyRooms > 0);
    renderedVersion_ = ~0u;
}

bool EditorApp::checkKeyExitTiles(int id, std::vector<LintIssue>* issues) {
    if (doc_.bank().room(id).specials.empty() || !hasKeyLockedFrontExit(doc_.baseRom(), id)) return true;
    int errors = keyStateTileErrors(renderer_, doc_.builtPrg(), id);
    if (errors <= 0) return true;
    char room[8];
    std::snprintf(room, sizeof room, "$%02X", id);
    if (!doc_.keyExitPatchEnabled() && doc_.canEnableKeyExitPatch()) {
        Rom trial = doc_.builtRom();
        applyPatch(trial, keyExitTilePatch(), nullptr);
        const std::vector<u8> prg(trial.bytes().begin() + Rom::kHeaderSize, trial.bytes().end());
        const int withPatch = keyStateTileErrors(renderer_, prg, id);
        if (withPatch >= 0 && withPatch < errors) {
            doc_.enableKeyExitPatch();
            std::string e, n;
            doc_.rebuild(&e, &n);
            setStatus(std::string("Room ") + room + ": special blocks showed garbage while its key-locked exit was closed. "
                      "Applied the game fix \"" + keyExitTilePatch().title + "\" (saved with the ROM).");
            errors = withPatch;
        }
    }
    if (errors > 0 && issues) {
        char buf[300];
        std::snprintf(buf, sizeof buf,
                      "%d special-block tile(s) show garbage while this room's key-locked exit is closed%s. "
                      "Moving the special blocks or changing what is drawn before them may help.",
                      errors, doc_.keyExitPatchEnabled() ? " (even with the key-exit fix)" : "");
        issues->push_back({LintIssue::Level::Error, buf});
    }
    return errors == 0;
}

// The room as the editor shows it: `main` with the see-through parts blended in (objects the game hides, blocks that
// disappear or appear, exits keys/detonators hide). img: with sprites, bg: background only.
void EditorApp::composeRoomImage(const Room& r, const RoomRender& main, const RoomRender& special, const RoomRender& exitShown,
                                 const RoomRender& exitHidden, bool ghosts, bool hiddenSeeThrough, std::vector<std::uint32_t>& img,
                                 std::vector<std::uint32_t>& bg) const {
    img = main.image;
    if (hiddenSeeThrough && !main.allObjectsImage.empty()) {
        // Objects the game hides on entry: blend them in at half strength, only inside their boxes
        // (elsewhere the two runs can differ slightly, e.g. enemies that took another step).
        for (std::size_t k = 0; k < r.sprites.size(); ++k) {
            if (!(main.hiddenObjects & (1u << k))) continue;
            const Sprite& s = r.sprites[k];
            const Vec2 o = iso_.objectBoxOrigin(r.size, s.xy & 0x0F, s.xy >> 4, s.dirZ & 0x0F);
            for (int y = std::max(0, static_cast<int>(o.y) - 2); y < std::min(240, static_cast<int>(o.y) + 34); ++y)
                for (int x = std::max(0, static_cast<int>(o.x) - 2); x < std::min(256, static_cast<int>(o.x) + 18); ++x) {
                    const std::size_t i = static_cast<std::size_t>(y * 256 + x);
                    const std::uint32_t a = img[i], b = main.allObjectsImage[i];
                    if (a == b) continue;
                    img[i] = (((a & 0xFEFEFEFEu) >> 1) + ((b & 0xFEFEFEFEu) >> 1)) | 0xFF000000u;
                }
        }
    }
    bg = main.background;
    if (ghosts && special.ok) {
        // Disappearing/appearing special blocks at half strength: blend with the variant render
        // inside the outlines of those blocks.
        std::vector<std::array<Vec2, 6>> hexes;
        for (const auto& b : r.specials)
            if ((b.type & 7) == kSpecialDisappearing || (b.type & 7) == kSpecialAppearing)
                hexes.push_back(iso_.blockHexagon(r.size, b.xy & 0x0F, b.xy >> 4, b.z));
        auto blend = [](std::uint32_t a, std::uint32_t b) {
            return (((a & 0xFEFEFEFEu) >> 1) + ((b & 0xFEFEFEFEu) >> 1)) | 0xFF000000u;
        };
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 256; ++x) {
                const std::size_t i = static_cast<std::size_t>(y * 256 + x);
                if (img[i] == special.image[i] && bg[i] == special.background[i]) continue;
                const Vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                bool inside = false;
                for (const auto& h : hexes)
                    if (pointInPolygon(h.data(), 6, p)) {
                        inside = true;
                        break;
                    }
                if (!inside) continue;
                img[i] = blend(img[i], special.image[i]);
                bg[i] = blend(bg[i], special.background[i]);
            }
    }
    if (hiddenSeeThrough && exitShown.ok && exitHidden.ok) {
        // Exits keys/detonators/staff pieces hide: half open, half closed wherever they differ.
        auto blend = [](std::uint32_t a, std::uint32_t b) {
            return (((a & 0xFEFEFEFEu) >> 1) + ((b & 0xFEFEFEFEu) >> 1)) | 0xFF000000u;
        };
        for (std::size_t i = 0; i < img.size(); ++i) {
            if (exitShown.background[i] != exitHidden.background[i])
                bg[i] = blend(exitShown.background[i], exitHidden.background[i]);
            if (exitShown.image[i] != exitHidden.image[i]) img[i] = blend(exitShown.image[i], exitHidden.image[i]);
        }
    }
}

void EditorApp::uploadTextures() {
    auto make = [&](SDL_Texture*& t, int w, int h) {
        if (!t) {
            t = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
        }
    };
    make(roomTex_, 256, 240);
    make(bgTex_, 256, 240);
    if (render_.ok) {
        std::vector<std::uint32_t> img, bg;
        composeRoomImage(doc_.bank().room(current_), render_, specialVariant_, exitShown_, exitHidden_, showSpecialGhosts_,
                         showHiddenObjects_, img, bg);
        SDL_UpdateTexture(roomTex_, nullptr, img.data(), 256 * 4);
        SDL_UpdateTexture(bgTex_, nullptr, bg.data(), 256 * 4);
    }
    updateChrTexture();
}

void EditorApp::updateChrTexture() {
    if (!chrTex_) {
        chrTex_ = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 128);
        SDL_SetTextureScaleMode(chrTex_, SDL_ScaleModeNearest);
    }
    std::vector<std::uint32_t> px(256 * 128, 0xFF000000u);
    if (render_.ok) {
        const auto& p = render_.ppu;
        for (int table = 0; table < 2; ++table)
            for (int tile = 0; tile < 256; ++tile)
                for (int row = 0; row < 8; ++row) {
                    const std::size_t a = static_cast<std::size_t>(table * 0x1000 + tile * 16 + row);
                    const u8 lo = p.chr[a], hi = p.chr[a + 8];
                    for (int col = 0; col < 8; ++col) {
                        const int bit = 7 - col;
                        const int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                        const u8 c = v ? p.palette[static_cast<std::size_t>(chrPalette_ * 4 + v)] : p.palette[0];
                        const int x = table * 128 + (tile % 16) * 8 + col, y = (tile / 16) * 8 + row;
                        px[static_cast<std::size_t>(y * 256 + x)] = emu::Nes::colorRgba(c);
                    }
                }
    }
    SDL_UpdateTexture(chrTex_, nullptr, px.data(), 256 * 4);
}

// ---------------------------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------------------------

void EditorApp::frame() {
    const ImGuiIO& io = ImGui::GetIO();
    pollProject();
    stepSpecialTests();
    // Undo/redo first, so this frame's working copy starts from the restored state.
    if (loaded_ && !io.WantTextInput && io.KeyCtrl) {
        const bool redo = ImGui::IsKeyPressed(ImGuiKey_Y) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z));
        if (redo && doc_.redo()) setStatus("Redo");
        else if (!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z) && doc_.undo()) setStatus("Undo");
    }
    if (loaded_ && pendingHistory_ != 0) {
        if (pendingHistory_ < 0 ? doc_.undo() : doc_.redo()) setStatus(pendingHistory_ < 0 ? "Undo" : "Redo");
        pendingHistory_ = 0;
    }
    if (loaded_ && manualCheckPending_ && !dragging_ && !ImGui::IsAnyItemActive()) {
        manualCheckPending_ = false;
        renderedVersion_ = ~0u;
    }
    if (loaded_) {
        refreshRender();
        work_ = doc_.bank().room(current_);
        workRoutes_ = doc_.bank().routes;
        workTriggers_ = doc_.bank().triggers;
        workTeleporters_ = doc_.bank().teleporters;
        if (pendingRouteMode_ && selectedIsClimber()) enterRouteMode();
        pendingRouteMode_ = false;
        if (tool_ == Tool::EditRoute && !selectedIsClimber()) setTool(Tool::SelectObjects);
        validateSelection();
        if (hovered_.kind == Kind::Block && hovered_.index >= static_cast<int>(work_.blocks.size())) hovered_ = {};
        if (hovered_.kind == Kind::Special && hovered_.index >= static_cast<int>(work_.specials.size())) hovered_ = {};
    }
    handleShortcuts();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_MenuBar |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    drawMenuBar();

    if (!loaded_) {
        ImGui::TextWrapped("No ROM loaded. Use File > Open ROM (Ctrl+O) and pick the _solstice.nes built from the disassembly.");
        if (statusError_) ui::textWrappedColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", status_.c_str());
    } else {
        const float statusH = ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(statusBarRows(ImGui::GetContentRegionAvail().x)) +
                              ImGui::GetStyle().ItemSpacing.y;
        const float h = ImGui::GetContentRegionAvail().y - statusH;
        ImGui::BeginChild("rooms", ImVec2(250, h), ImGuiChildFlags_Borders);
        drawRoomList();
        ImGui::EndChild();
        ImGui::SameLine();
        // While the world map is edited the room panel is hidden and the room editor is greyed out: the map
        // gets the room.
        const bool mapEdit = mapEdit_;
        const float propsW = mapEdit ? 0.f : 500.f;
        ImGui::BeginChild("canvasPane", ImVec2(ImGui::GetContentRegionAvail().x - (mapEdit ? 0.f : propsW + 8), h), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::BeginDisabled(mapEdit);
        drawToolbar();
        ImGui::EndDisabled();
        drawCanvasView();
        ImGui::EndChild();
        if (!mapEdit) {
            ImGui::SameLine();
            ImGui::BeginChild("props", ImVec2(0, h), ImGuiChildFlags_Borders);
            drawProperties();
            ImGui::EndChild();
        }
        drawStatusBar();
        drawConfirmPopup();     // these edit work_/workTriggers_: before commitWork
        drawResizePopup();
        drawRuleListWindows();
        drawTeleporterWindow();
        drawTeleporterRemovePopup();
        drawDemosWindow();
        drawTextWindow();
        drawExtrasWindow();
        drawObjectEditWindow();
        drawMapImageWindow();
        if (!pendingMapImage_.empty()) {
            exportMapImageNow(pendingMapImage_, pendingMapImageZoom_);
            pendingMapImage_.clear();
        }
        drawDemoImportPopup();
        commitWork();
        drawWorldMap();    // may open another room
        drawClearPopup();  // after commitWork: replaces the document
        drawExpandPopup();
    }
    drawPathPopup();
    if (loaded_) drawExportSwitchPopup();
    drawQuitPopup();
    drawProjectPopup();
    drawDuplicatePopup();
    ImGui::End();
}

void EditorApp::setTool(Tool t) {
    if (inCutscene() && (t == Tool::SelectObjects || t == Tool::AddObject || t == Tool::EditRoute)) {
        setStatus("The intro and ending rooms have no objects of their own: the game would not show them.", true);
        return;
    }
    tool_ = t;
    // Blocks and objects are never selected at the same time.
    const bool objects = t == Tool::SelectObjects || t == Tool::AddObject || t == Tool::EditRoute;
    if (t != Tool::EditRoute) {
        routeDrag_ = routeHover_ = -1;
        routeMoving_ = false;
        setRouteAdding(false);
    }
    if (objectLike(selected_.kind) != objects) selected_ = {};
    if (objectLike(hovered_.kind) != objects) hovered_ = {};
}

void EditorApp::commitWork() {
    Room& stored = doc_.bank().room(current_);
    const bool continuous = dragging_ || ImGui::IsAnyItemActive();
    syncTeleportersWithBlocks();  // may hold the edits back until it is asked what to do with a pair
    syncTriggersWithObjects();
    if (editsHitShadax() || editsPutObjectsInBlocks()) return;
    const bool routesChanged = !(workRoutes_ == doc_.bank().routes) || !(workTriggers_ == doc_.bank().triggers) ||
                               !(workTeleporters_ == doc_.bank().teleporters);
    if (work_ != stored || routesChanged) {
        doc_.beginChange(continuous);
        doc_.bank().room(current_) = work_;
        doc_.bank().routes = workRoutes_;
        doc_.bank().triggers = workTriggers_;
        doc_.bank().teleporters = workTeleporters_;
    } else if (!continuous) {
        doc_.endCoalescing();
    }
}

void EditorApp::handleShortcuts() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) {
        pathAction_ = PathAction::OpenRom;
        openPathPopup_ = true;
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Q)) requestQuit();
    if (!loaded_ || io.WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) runInEmulator();
    // The room under the full-screen map is not edited by keys while the map is.
    if (selected_.kind != Kind::None && tool_ != Tool::EditRoute && !mapEdit_) {
        // Draw order by the typed character, so layouts where [ and ] need AltGr (Ctrl+Alt on
        // Windows, e.g. Nordic AltGr+8/9) work too; the key itself is the fallback.
        bool earlier = false, later = false;
        for (const ImWchar c : io.InputQueueCharacters) {
            earlier |= c == '[';
            later |= c == ']';
        }
        if (io.InputQueueCharacters.empty() && !io.KeyCtrl && !io.KeyAlt) {
            earlier = ImGui::IsKeyPressed(ImGuiKey_LeftBracket);
            later = ImGui::IsKeyPressed(ImGuiKey_RightBracket);
        }
        if (earlier) reorderSelection(-1);
        if (later) reorderSelection(1);
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
        if (!projectDir_.empty() && !io.KeyShift) {
            saveProject();
        } else if (savePath_.empty() || io.KeyShift) {
            pathAction_ = PathAction::SaveRom;
            openPathPopup_ = true;
        } else {
            saveRomTo(savePath_);
        }
    }
    if (io.KeyCtrl) {
        if (mapEdit_) return;
        if (ImGui::IsKeyPressed(ImGuiKey_D)) duplicateSelection();
        if (ImGui::IsKeyPressed(ImGuiKey_C) && selected_.kind == Kind::None) copyRoomToClipboard();
        if (ImGui::IsKeyPressed(ImGuiKey_V) && selected_.kind == Kind::None) pasteRoomFromClipboard();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) selectRoom((current_ + 1) % kRoomSlots);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) selectRoom((current_ + kRoomSlots - 1) % kRoomSlots);
    if (io.KeyAlt) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) goBack();
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) goForward();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) goBack();
    if (ImGui::IsKeyPressed(ImGuiKey_G)) showGrid_ = !showGrid_;
    if (ImGui::IsKeyPressed(ImGuiKey_H)) showSprites_ = !showSprites_;
    if (ImGui::IsKeyPressed(ImGuiKey_O)) showAllOutlines_ = !showAllOutlines_;
    if (ImGui::IsKeyPressed(ImGuiKey_V)) setTool(Tool::SelectBlocks);
    if (ImGui::IsKeyPressed(ImGuiKey_C)) setTool(Tool::SelectObjects);
    if (ImGui::IsKeyPressed(ImGuiKey_B)) setTool(Tool::AddBlock);
    if (ImGui::IsKeyPressed(ImGuiKey_N)) setTool(Tool::AddSpecial);
    if (ImGui::IsKeyPressed(ImGuiKey_J)) setTool(Tool::AddObject);
    if (ImGui::IsKeyPressed(ImGuiKey_I)) {  // all off, or back to the ones chosen under View > Object indicators
        showIndicators_ = !showIndicators_;
        saveSettings();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_R) && selectedIsClimber()) {
        if (tool_ == Tool::EditRoute) setTool(Tool::SelectObjects);
        else enterRouteMode();
    }
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);  // Esc closes that
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !mapEdit_ && !(popup && tool_ == Tool::EditRoute)) {
        if (tool_ == Tool::AddBlock || tool_ == Tool::AddSpecial) setTool(Tool::SelectBlocks);
        else if (routeAdding()) setRouteAdding(false);
        else if (tool_ == Tool::AddObject || tool_ == Tool::EditRoute) setTool(Tool::SelectObjects);
        else setSelection({}, {});
    }
    if (!io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_M, false) && !inCutscene()) {
        showWorldMap_ = !showWorldMap_;
        if (showWorldMap_) mapMinimized_ = false;
        saveSettings();
    }
    for (int z = 1; z <= 4; ++z)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_0 + z))) setZoom(z);

    if (selected_.kind != Kind::None && tool_ != Tool::EditRoute && !mapEdit_) {
        if (io.KeyShift) {
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) moveSelection(0, 0, 1);
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) moveSelection(0, 0, -1);
        } else {
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) moveSelection(1, 0, 0);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) moveSelection(-1, 0, 0);
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) moveSelection(0, 1, 0);
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) moveSelection(0, -1, 0);
        }
        if (objectLike(selected_.kind) && ImGui::IsKeyPressed(ImGuiKey_T)) rotateSelection();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete)) deleteSelection();
    }
}

void EditorApp::drawMenuBar() {
    if (!ImGui::BeginMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open ROM...", "Ctrl+O")) {
            pathAction_ = PathAction::OpenRom;
            openPathPopup_ = true;
        }
        if (ImGui::MenuItem("Open disassembly folder...")) {
            pathAction_ = PathAction::OpenAsm;
            openPathPopup_ = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("Assembles the disassembly (bank_*.asm) and edits that ROM. Save then writes your edits\n"
                              "back into the .asm files, and changes you make to them in a text editor are picked up\n"
                              "(assembled again) automatically.");
        if (!projectDir_.empty()) {
            if (ImGui::MenuItem("Save to disassembly", "Ctrl+S", false, loaded_)) saveProject();
            if (ImGui::MenuItem("Assemble disassembly again", nullptr, false, projectLoad_ == ProjectLoad::None)) {
                if (doc_.dirty()) {
                    projectChanged_.clear();
                    openProjectPopup_ = true;
                } else {
                    startProjectReload(ProjectLoad::Reload);
                }
            }
        }
        ImGui::Separator();
        if (projectDir_.empty() && ImGui::MenuItem("Save ROM", "Ctrl+S", false, loaded_)) {
            if (savePath_.empty()) {
                pathAction_ = PathAction::SaveRom;
                openPathPopup_ = true;
            } else {
                saveRomTo(savePath_);
            }
        }
        if (ImGui::MenuItem("Save ROM As...", "Ctrl+Shift+S", false, loaded_)) {
            pathAction_ = PathAction::SaveRom;
            openPathPopup_ = true;
        }
        if (ImGui::MenuItem("Export to disassembly...", nullptr, false, loaded_)) {
            pathAction_ = PathAction::ExportAsm;
            openPathPopup_ = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("Writes everything this ROM has into the disassembly's bank_*.asm files, so that\n"
                              "assemble.bat builds exactly this ROM. Needs ca65, ld65 and lua53 (next to the\n"
                              "disassembly on Windows). The result is checked by assembling it before any file\n"
                              "is written.");
        ImGui::Separator();
        if (ImGui::MenuItem("Export rooms (JSON)...", nullptr, false, loaded_)) {
            pathAction_ = PathAction::ExportJson;
            openPathPopup_ = true;
        }
        if (ImGui::MenuItem("Import rooms (JSON)...", nullptr, false, loaded_)) {
            pathAction_ = PathAction::ImportJson;
            openPathPopup_ = true;
        }
        if (ImGui::MenuItem("Export rooms as an image...", nullptr, false, loaded_)) openMapImageWindow();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("A PNG of every room, laid out the way the exits link them (an \"exploded\" map of the game).");
        ImGui::Separator();
        if (ImGui::MenuItem("Clear all room data...", nullptr, false, loaded_)) openClearPopup_ = true;
        // A disassembly folder must be able to build the 256 KB ROM, or Save to disassembly would fail after the
        // edits. Checked when the menu opens (the files can change while the editor runs).
        if (ImGui::IsWindowAppearing()) {
            expandBlockedWhy_.clear();
            if (!projectDir_.empty() && !doc_.expanded()) asmSupportsExpandedRom(projectDir_, &expandBlockedWhy_);
        }
        const bool expandBlocked = !expandBlockedWhy_.empty();
        if (ImGui::MenuItem("Expand ROM to 256 KB...", nullptr, false, loaded_ && !doc_.expanded() && !expandBlocked))
            openExpandPopup_ = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (doc_.expanded()) {
                ImGui::SetTooltip("This ROM is already 256 KB.");
            } else if (expandBlocked) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
                ImGui::TextUnformatted(("Cannot expand here: " + expandBlockedWhy_ +
                                        ". Use a disassembly as new as this editor, or open the ROM file instead.")
                                           .c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            } else {
                ImGui::SetTooltip("Adds 4 more 32 KB banks of free space (mapper 7 stays). One-way.");
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q")) requestQuit();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit", loaded_)) {
        // Applied at the start of the next frame, before the working copy is taken.
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, doc_.canUndo())) pendingHistory_ = -1;
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, doc_.canRedo())) pendingHistory_ = 1;
        ImGui::Separator();
        const bool sel = selected_.kind != Kind::None;
        if (ImGui::MenuItem("Duplicate on top", "Ctrl+D", false, sel)) duplicateSelection();
        if (ImGui::MenuItem("Rotate object", "T", false, canRotateSelection())) rotateSelection();
        if (ImGui::MenuItem("Delete", "Del", false, sel)) deleteSelection();
        if (ImGui::MenuItem("Draw earlier", "[", false, sel)) reorderSelection(-1);
        if (ImGui::MenuItem("Draw later", "]", false, sel)) reorderSelection(1);
        ImGui::Separator();
        if (ImGui::MenuItem("Copy room", "Ctrl+C")) copyRoomToClipboard();
        if (ImGui::MenuItem("Paste room over this one", "Ctrl+V")) pasteRoomFromClipboard();
        if (ImGui::MenuItem("Revert room to original")) work_ = doc_.original().room(current_);
        ImGui::Separator();
        if (ImGui::BeginMenu("Game fixes")) {
            const CodePatch& p = keyExitTilePatch();
            bool on = doc_.keyExitPatchEnabled();
            if (ImGui::MenuItem(p.title, nullptr, &on, !on && doc_.canEnableKeyExitPatch())) doc_.enableKeyExitPatch();
            ImGui::TextDisabled(doc_.baseKeyExitPatch() == PatchState::Conflict ? "Cannot be applied: the game code differs from the original."
                                : on ? "On: written into bank 0 when the ROM is saved."
                                     : "Applied automatically when a room needs it.");
            ImGui::PushTextWrapPos(380);
            ImGui::TextDisabled("%s", p.description);
            ImGui::PopTextWrapPos();
            ImGui::Separator();
            const CodePatch& t = specialTimingPatch();
            bool timing = doc_.specialTimingPatchEnabled();
            if (ImGui::MenuItem(t.title, nullptr, &timing, doc_.canToggleSpecialTimingPatch())) {
                doc_.setSpecialTimingPatch(timing);
                setStatus(timing ? "Game fix on: the special block check runs after the screen is back on (bank 0 $8931-$8969, saved with the ROM)."
                                 : "Game fix off: the original code is written back when the ROM is saved.");
            }
            ImGui::TextDisabled(doc_.baseSpecialTimingPatch() == PatchState::Conflict ? "Cannot be applied: the game code differs from the original."
                                : timing ? "On: written into bank 0 when the ROM is saved (click to turn off)."
                                         : "Off: the original game code.");
            ImGui::PushTextWrapPos(380);
            ImGui::TextDisabled("%s", t.description);
            ImGui::PopTextWrapPos();
            ImGui::Separator();
            const CodePatch& pic = itemPictureTilesPatch();
            const ObjectEdits& oe = doc_.bank().objectEdits;
            ImGui::MenuItem(pic.title, nullptr, oe.itemsOk && oe.mixesItems(), false);
            ImGui::TextDisabled(oe.mixOk ? "Applied automatically when Tools > Edit objects needs it." : "Cannot be applied: the game code differs from the original.");
            ImGui::PushTextWrapPos(380);
            ImGui::TextDisabled("%s", pic.description);
            ImGui::PopTextWrapPos();
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tools", loaded_)) {
        if (ImGui::MenuItem("Gameplay demos...")) showDemos_ = true;
        if (ImGui::MenuItem("Edit text...")) showTexts_ = true;
        if (ImGui::MenuItem("Edit objects...")) showObjectEdits_ = true;
        if (ImGui::MenuItem("Extras...")) showExtras_ = true;
        if (ImGui::MenuItem("Fix block tile glitches in all rooms")) fixAllRooms();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Checks every room's manual block tiles and key-locked exits against what the game builds,\n"
                              "and corrects the ones that show wrong graphics (one undo step). Rooms are also checked\n"
                              "automatically when you open or edit them.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View", loaded_)) {
        ImGui::MenuItem("Show sprites", "H", &showSprites_);
        ImGui::MenuItem("Floor grid", "G", &showGrid_);
        ImGui::MenuItem("Outline all blocks", "O", &showAllOutlines_);
        if (ImGui::BeginMenu("Object indicators")) {
            if (ImGui::MenuItem("Show indicators", "I", &showIndicators_)) saveSettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: none of the ones below (I turns them back on as they were).");
            ImGui::Separator();
            ImGui::BeginDisabled(!showIndicators_);
            indicatorMenuItems(indicators_, true);
            ImGui::EndDisabled();
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Object shadows", nullptr, &showShadows_)) saveSettings();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Editor only: a shadow under objects that are above the floor or a block.");
        if (ImGui::MenuItem("Disappearing/appearing blocks (see-through)", nullptr, &showSpecialGhosts_)) {
            renderedVersion_ = ~0u;
            saveSettings();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Draw special blocks that disappear or appear when touched half transparent.\n"
                              "Off: the room as the game first shows it (appearing blocks invisible).");
        if (ImGui::MenuItem("Hidden objects and exits (see-through)", nullptr, &showHiddenObjects_)) {
            renderedVersion_ = ~0u;
            saveSettings();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Draw objects and exits that keys, detonators or the staff pieces hide or reveal\n"
                              "half transparent. Off: the room as the game first shows it.");
        if (ImGui::MenuItem("Warn about duplicate items", nullptr, &warnDuplicateItems_)) saveSettings();
        if (ImGui::MenuItem("Key-locked exits open", nullptr, &showLockedExitsOpen_)) renderedVersion_ = ~0u;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Draw exits that keys/detonators reveal as open (the state block tiles are generated in).");
        ImGui::Separator();
        for (int z = 1; z <= 4; ++z) {
            char label[16], key[4];
            std::snprintf(label, sizeof label, "Zoom %dx", z);
            std::snprintf(key, sizeof key, "%d", z);
            if (ImGui::MenuItem(label, key, zoom_ == z)) zoom_ = z;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("World map", "M", &showWorldMap_, !inCutscene())) {
            if (showWorldMap_) mapMinimized_ = false;
            saveSettings();
        }
        if (inCutscene() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The intro and ending rooms are not on the world map. It is back when another room is opened.");
        if (ImGui::BeginMenu("World map zoom", showWorldMap_ && !inCutscene())) {
            if (ImGui::MenuItem("Zoom in", nullptr, false, mapZoom_ + 1 < mapZoomCount())) setMapZoom(mapZoom_ + 1);
            if (ImGui::MenuItem("Zoom out", nullptr, false, mapZoom_ > 0)) setMapZoom(mapZoom_ - 1);
            ImGui::Separator();
            for (int i = 0; i < mapZoomCount(); ++i) {
                char label[24];
                std::snprintf(label, sizeof label, "%d%%", static_cast<int>(mapZoomScale(i) * 100 + 0.5f));
                if (ImGui::MenuItem(label, nullptr, mapZoom_ == i)) setMapZoom(i);
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Go", loaded_)) {
        if (ImGui::MenuItem("Back", "Alt+Left", false, !back_.empty())) goBack();
        if (ImGui::MenuItem("Forward", "Alt+Right", false, !forward_.empty())) goForward();
        ImGui::Separator();
        if (ImGui::MenuItem("Next room", "PgDn")) selectRoom((current_ + 1) % kRoomSlots);
        if (ImGui::MenuItem("Previous room", "PgUp")) selectRoom((current_ + kRoomSlots - 1) % kRoomSlots);
        ImGui::EndMenu();
    }
    drawEmulatorMenu();
    ImGui::EndMenuBar();
}

void EditorApp::drawPathPopup() {
    static const char* const kTitles[] = {"", "Open ROM", "Save ROM As", "Export rooms (JSON)", "Import rooms (JSON)",
                                          "Import gameplay demo (FCEUX .fm2 movie)", "Choose emulator (program to run the ROM with)",
                                          "Export to disassembly (folder with bank_*.asm)",
                                          "Open disassembly folder (with bank_*.asm)"};
    if (openPathPopup_) {
        std::string def;
        switch (pathAction_) {
            case PathAction::OpenRom: def = loaded_ ? doc_.path() : lastRom_; break;
            case PathAction::SaveRom: def = savePath_.empty() ? suggestedSavePath(doc_.path()) : savePath_; break;
            case PathAction::ExportJson:
            case PathAction::ImportJson: def = suggestedSavePath(doc_.path()).substr(0, suggestedSavePath(doc_.path()).size() - 4) + ".json"; break;
            case PathAction::ImportDemo: def = demoMoviePath_; break;
            case PathAction::EmulatorPath: def = emulatorPath_; break;
            case PathAction::OpenAsm:
                def = !projectDir_.empty() ? projectDir_ : !asmDir_.empty() ? asmDir_ : std::string();
                if (def.empty() && loaded_)
                    def = std::filesystem::absolute(std::filesystem::u8path(doc_.path())).parent_path().u8string();
                break;
            case PathAction::ExportAsm:
                def = !asmDir_.empty() ? asmDir_
                                       : std::filesystem::absolute(std::filesystem::u8path(doc_.path())).parent_path().u8string();
                break;
            default: break;
        }
        foundFiles_.clear();
        if (pathAction_ == PathAction::OpenRom) scanFiles({".nes"});
        if (pathAction_ == PathAction::ImportDemo) scanFiles({".fm2"});
        if (pathAction_ == PathAction::EmulatorPath)
            scanFiles({".exe", ""}, {"fceux", "mesen", "nestopia", "punes", "nintendulator", "emuhawk", "virtuanes", "nestx", "retroarch"});
        std::snprintf(pathBuf_, sizeof pathBuf_, "%s", def.c_str());
        ImGui::OpenPopup("##path");
        openPathPopup_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(640, 0));
    if (!ImGui::BeginPopupModal("##path", nullptr, ImGuiWindowFlags_NoTitleBar)) return;
    ImGui::SeparatorText(kTitles[static_cast<int>(pathAction_)]);
    if ((pathAction_ == PathAction::OpenRom || pathAction_ == PathAction::OpenAsm) && loaded_ && doc_.dirty())
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Unsaved changes in the current ROM will be lost.");
    if (pathAction_ == PathAction::SaveRom)
        ui::textWrappedDisabled("Tip: keep the disassembly's _solstice.nes untouched; it is rebuilt by assemble.bat.");
    if (pathAction_ == PathAction::OpenAsm) {
        ImGui::TextWrapped("The disassembly is assembled (as assemble.bat does, in a temporary copy) and that ROM is "
                           "edited. Save (Ctrl+S) writes your edits into its .asm files; File > Save ROM As still "
                           "saves a .nes file. Changes made to the files in a text editor are assembled again "
                           "automatically.");
        ui::textWrappedDisabled("Takes a few seconds. Needs ca65, ld65 and lua53 (next to the disassembly on Windows).");
    }
    if (pathAction_ == PathAction::ExportAsm) {
        ImGui::TextWrapped("Room data, pointers and climber routes are written as generated text between "
                           "\"; @soledit\" markers; other changed bytes are edited in place in their original "
                           "lines; game fixes become \".if FIX_...\" blocks (switches in bank_val.inc).");
        ui::textWrappedDisabled("Takes a few seconds: the disassembly is assembled before and after.");
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputText("##p", pathBuf_, sizeof pathBuf_, ImGuiInputTextFlags_EnterReturnsTrue);
    if (pathAction_ == PathAction::OpenRom || pathAction_ == PathAction::ImportDemo || pathAction_ == PathAction::EmulatorPath)
        enter |= drawFoundFiles();
    if (ImGui::Button("OK", ImVec2(100, 0)) || enter) {
        std::string err;
        bool ok = false;
        const std::string path = pathBuf_;
        switch (pathAction_) {
            case PathAction::OpenRom: ok = openRom(path); break;
            case PathAction::SaveRom:
                ok = saveRomTo(path);
                break;
            case PathAction::ExportJson:
                ok = doc_.exportJson(path, &err);
                if (ok) setStatus("Exported rooms to " + path);
                break;
            case PathAction::ImportJson:
                ok = doc_.importJson(path, &err);
                if (ok) {
                    work_ = doc_.bank().room(current_);
                    selected_ = hovered_ = {};
                    setStatus("Imported rooms from " + path);
                }
                break;
            case PathAction::ExportAsm: ok = exportAsmTo(path); break;
            case PathAction::OpenAsm:
                ok = openProject(path);
                if (ok) {
                    asmDir_ = path;
                    saveSettings();
                }
                break;
            case PathAction::ImportDemo: {
                Fm2Movie m;
                ok = readFm2(path, m, &err);
                if (ok) openDemoMovie(path);
                break;
            }
            case PathAction::EmulatorPath: {
                std::error_code ec;
                ok = std::filesystem::is_regular_file(std::filesystem::u8path(path), ec);
                if (!ok) err = "No such program: " + path;
                if (ok) {
                    emulatorPath_ = path;
                    saveSettings();
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                    runInEmulator();
                    return;
                }
                break;
            }
            default: break;
        }
        if (!err.empty()) setStatus(err, true);
        if (ok) ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (statusError_) ui::textWrappedColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", status_.c_str());
    ImGui::EndPopup();
}

void EditorApp::drawQuitPopup() {
    if (confirmQuit_) {
        ImGui::OpenPopup("Unsaved changes");
        confirmQuit_ = false;
    }
    if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("The rooms have unsaved changes.");
    if (!projectDir_.empty() && ImGui::Button("Save to disassembly")) {
        ImGui::CloseCurrentPopup();
        if (saveProject()) quit_ = true;
    }
    if (!projectDir_.empty()) ImGui::SameLine();
    if (ImGui::Button("Save ROM...")) {
        ImGui::CloseCurrentPopup();
        pathAction_ = PathAction::SaveRom;
        openPathPopup_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Quit without saving")) quit_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void EditorApp::clearAllData() {
    doc_.clearAll();
    const bool mapEdit = mapEdit_;
    mapEdit_ = mapEditResume_ = false;
    cancelMapDrag();
    setTool(Tool::SelectBlocks);
    pendingHistory_ = 0;
    pendingSize_ = -1;
    back_.clear();
    forward_.clear();
    savePath_.clear();  // the next save asks for a name instead of overwriting the last saved ROM
    lastSyncMessage_.clear();
    selectRoom(0, false);
    if (mapEdit) enterMapEdit();
    workRoutes_ = doc_.bank().routes;
    workTriggers_ = doc_.bank().triggers;
    workTeleporters_ = doc_.bank().teleporters;
    const bool partial = !doc_.bank().triggers.loaded || !doc_.bank().demos.loaded ||
                         !doc_.bank().teleporters.loaded;
    setStatus(partial ? "Rooms cleared, but this ROM's changed code kept its key/detonator rules, gameplay demos or teleporters from being cleared."
                      : "All room data cleared.",
              partial);
}

void EditorApp::drawClearPopup() {
    constexpr double kWait = 3.0;
    const char* const title = "Clear all room data?";
    if (openClearPopup_) {
        ImGui::OpenPopup(title);
        clearPopupTime_ = ImGui::GetTime();
        openClearPopup_ = false;
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::PushTextWrapPos(500);
    ImGui::TextColored(ImVec4(1, 0.4f, 0.35f, 1), "This is permanent: undo (Ctrl+Z) cannot bring the room data back.");
    ImGui::Spacing();
    ImGui::TextUnformatted("This clears:");
    for (const char* line : {"All rooms: every block, special block, object and exit. Each becomes an empty 3x3 placeholder.",
                             "Exit rules, object rules and the 5 and 6 staff pieces checks.",
                             "The routes of the climbing enemies.",
                             "The teleporter table: no teleporter leads anywhere.",
                             "The title screen's gameplay demos: Shadax stands still in room $00."}) {
        ImGui::Bullet();
        ImGui::TextUnformatted(line);
    }
    ImGui::Spacing();
    ImGui::TextUnformatted("Room $A2 gets its own data. The intro and ending rooms are kept. "
                           "The ROM file itself does not change until you save.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const double left = kWait - (ImGui::GetTime() - clearPopupTime_);
    char yes[32];
    if (left > 0) std::snprintf(yes, sizeof yes, "Yes (%d)###yes", static_cast<int>(std::ceil(left)));
    else std::snprintf(yes, sizeof yes, "Yes###yes");
    ImGui::BeginDisabled(left > 0);
    const bool go = ImGui::Button(yes, ImVec2(120, 0));
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (go) clearAllData();
    if (go || cancel) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void EditorApp::expandRom() {
    commitWork();
    std::string err;
    if (!projectDir_.empty() && !doc_.expanded() && !asmSupportsExpandedRom(projectDir_, &err)) {
        setStatus("Cannot expand the ROM: " + err + ", so Save to disassembly could not keep it.", true);
        return;
    }
    if (!doc_.expandRom(&err)) {
        setStatus("Cannot expand the ROM: " + err, true);
        return;
    }
    // The emulators run a booted copy of the opened ROM, which has a different size now: boot them again.
    RoomRenderer renderer;
    if (!renderer.init(doc_.baseRom().bytes(), &err)) {
        setStatus("ROM expanded, but the emulator does not start it: " + err, true);
        return;
    }
    renderer_ = std::move(renderer);
    screenKind_ = -1;
    renderer_.setHidePlayer(true);
    demoRunner_ = DemoRunner{};
    demoRunnerTried_ = false;
    demoViewOn_ = false;
    workRoutes_ = doc_.bank().routes;  // the tables are in bank 4 now, with more room
    workTriggers_ = doc_.bank().triggers;
    workTeleporters_ = doc_.bank().teleporters;
    renderedVersion_ = ~0u;
    refreshRender();
    if (projectDir_.empty()) {
        savePath_.clear();  // Save asks where: the 128 KB file is not overwritten by accident
        setStatus("ROM expanded to 256 KB: the key/detonator rules, teleporters, demos and climber routes are in bank 4 now. Save it to keep the change.");
    } else {
        setStatus("ROM expanded to 256 KB: the tables are in bank 4 now. Save to disassembly turns EXPANDED_ROM on in bank_val.inc.");
    }
}

void EditorApp::drawExpandPopup() {
    const char* const title = "Expand the ROM to 256 KB?";
    if (openExpandPopup_) {
        ImGui::OpenPopup(title);
        openExpandPopup_ = false;
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::PushTextWrapPos(500);
    ImGui::TextUnformatted("The ROM gets 4 more 32 KB banks (banks 4-7; still mapper 7). The key/detonator rules, teleporters, "
                           "gameplay demos and climber routes move to bank 4 and get much more room, and room data gets about "
                           "6 KB more (25%). The game plays as before, "
                           "but room changes take slightly longer (most noticeable with teleporters).");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(1, 0.4f, 0.35f, 1), "This is one-way: the editor never makes the ROM 128 KB again, and undo "
                                                  "(Ctrl+Z) does not reverse it.");
    ImGui::Spacing();
    const char* lines[] = {
        projectDir_.empty() ? "Saving writes a 256 KB ROM. Save asks for a file name, so the 128 KB file can be kept."
                            : "Save to disassembly sets EXPANDED_ROM = 1 in bank_val.inc; assemble.bat then builds "
                              "_solstice_256k.nes.",
        "It needs an emulator or cartridge that runs 256 KB mapper 7 games (AOROM): FCEUX, Mesen, puNES and the "
        "EverDrive N8 PRO do."};
    for (const char* line : lines) {
        ImGui::Bullet();
        ImGui::TextUnformatted(line);
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const bool go = ImGui::Button("Expand", ImVec2(120, 0));
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (go || cancel) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (go) expandRom();
}

void EditorApp::drawRoomList() {
    static char filter[16] = "";
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Filter: room ID (hex) or name", filter, sizeof filter);
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("roomtable", 5, flags)) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    for (const char* h : {"ID", "Size", "Obj", "Blk", "Spc"}) ImGui::TableSetupColumn(h);
    ImGui::TableHeadersRow();
    for (int id = 0; id < kRoomSlots; ++id) {  // the intro and ending rooms are last
        const bool cutscene = isCutsceneRoom(id);
        char idText[16];
        if (cutscene) std::snprintf(idText, sizeof idText, "%s", roomName(id).c_str());
        else std::snprintf(idText, sizeof idText, "%02X", id);
        if (filter[0]) {
            bool match = true;
            for (std::size_t i = 0; filter[i] && match; ++i)
                match = idText[i] && std::toupper(static_cast<unsigned char>(filter[i])) == std::toupper(static_cast<unsigned char>(idText[i]));
            if (!match) continue;
        }
        const Room& r = id == current_ ? work_ : doc_.bank().room(id);
        const RoomDims d = iso_.dims(r.size);
        const auto aliases = doc_.bank().aliasesOf(id);
        const bool modified = id == current_ ? work_ != doc_.original().room(id) : doc_.roomModified(id);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const bool isCurrent = id == current_;
        char label[32];
        std::snprintf(label, sizeof label, "%s%s%s%s", cutscene ? "" : "$", idText, aliases.size() > 1 ? "~" : "", modified ? " *" : "");
        if (modified) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.85f, 0.4f, 1.f));
        if (ImGui::Selectable(label, isCurrent, ImGuiSelectableFlags_SpanAllColumns)) selectRoom(id);
        if (modified) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            if (cutscene) ImGui::SetTooltip("The room of the %s cut-scene%s", id == kIntroRoom ? "intro" : "ending", modified ? "\nModified (*)" : "");
            else if (aliases.size() > 1) ImGui::SetTooltip("Shares its data with another room ID (~)");
            else if (modified) ImGui::SetTooltip("Modified (*)");
        }
        if (isCurrent && scrollListToCurrent_) {
            ImGui::SetScrollHereY(0.5f);
            scrollListToCurrent_ = false;
        }
        ImGui::TableNextColumn();
        ImGui::Text("%dx%d", d.x, d.y);
        ImGui::TableNextColumn();
        ImGui::Text("%zu", r.sprites.size());
        ImGui::TableNextColumn();
        ImGui::Text("%zu", r.blocks.size());
        ImGui::TableNextColumn();
        ImGui::Text("%zu", r.specials.size());
    }
    ImGui::EndTable();
}

void EditorApp::drawToolbar() {
    auto toolButton = [&](const char* label, Tool t, const char* tip) {
        const bool active = tool_ == t;
        const float w = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (w > ImGui::GetContentRegionAvail().x) ImGui::NewLine();  // narrow window
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label)) setTool(t);
        if (active) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        ImGui::SameLine();
    };
    toolButton("Select blocks (V)", Tool::SelectBlocks,
               "Select and move blocks. Click to select, drag to move.\nArrows move, Shift+Up/Down changes height, Del deletes.");
    ImGui::BeginDisabled(inCutscene());
    toolButton("Select objects (C)", Tool::SelectObjects,
               "Select and move objects (enemies, items, platforms). Click to select, drag to move.\n"
               "Arrows move half a block, Shift+Up/Down changes height, T rotates, Del deletes.");
    ImGui::EndDisabled();
    toolButton("Add block (B)", Tool::AddBlock, "Click a floor cell or a block to add a normal block there.");
    toolButton("Add special (N)", Tool::AddSpecial, "Click a floor cell or a block to add a special block there.");
    ImGui::BeginDisabled(inCutscene());
    toolButton("Add object (J)", Tool::AddObject, "Click the floor or a block to place an object there (3 per room).");
    ImGui::EndDisabled();
    if (selectedIsClimber()) {
        // Route editing is a separate mode so moving objects never changes a route by accident.
        if (tool_ == Tool::EditRoute) {
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 60, 150, 255));
            if (ImGui::Button("Done editing route (Esc)")) setTool(Tool::SelectObjects);
            ImGui::PopStyleColor();
        } else if (ImGui::Button("Edit route (R)")) {
            enterRouteMode();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Drag the numbered turning points of the selected wall climber's route;\n"
                              "the right button drags the climber itself.\n"
                              "Routes are shared by every climber with the same route number.");
        ImGui::SameLine();  // stay on the toolbar row, or the canvas jumps down when a climber is selected
    }
    if (const auto n = selection().size(); n > 1) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%zu selected", n);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Arrows, dragging and the mouse wheel move all of them; Del deletes them,\n"
                              "Ctrl+D or the middle button duplicates them. Ctrl/Shift+click adds or removes one.");
        ImGui::SameLine();
    }
    ImGui::NewLine();
    if (tool_ == Tool::AddBlock) {
        ui::namedCombo("##newgfx", newBlockGraphics_, 0x12, blockGraphicsName, 190);
        ImGui::SameLine();
        ImGui::Checkbox("Auto tiles", &newBlockAuto_);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Automatic: the game builds new tiles for every block cell (simple, but uses many tiles).\n"
                              "Unchecked: manual tile numbers, filled in by the editor so identical tiles are shared.");
    } else if (tool_ == Tool::AddSpecial) {
        const int next = static_cast<int>(work_.specials.size());
        if (ui::namedComboWhy("##newtype", newSpecialType_, 8, specialTypeName, 190,
                              [&](int t) { return specialTypeBlocked(next, static_cast<u8>(t)); }))
            newSpecialGraphics_ = defaultSpecialGraphics(newSpecialType_);
        ImGui::SameLine();
        ui::namedCombo("##newsgfx", newSpecialGraphics_, 0x12, blockGraphicsName, 190);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Graphics for the new special block. Picking a type selects the graphics the original\n"
                              "game uses most for it; tile numbers are always generated automatically.");
    } else if (tool_ == Tool::AddObject) {
        objectIdCombo("##newobj", newObjectId_, -1, 330);
        ImGui::SameLine();
        ImGui::TextDisabled("%zu / 3 objects", work_.sprites.size());
    }
}

EditorApp::Pick EditorApp::hitTest(Vec2 p) const {
    for (int i = static_cast<int>(work_.specials.size()) - 1; i >= 0; --i) {
        const auto& b = work_.specials[static_cast<std::size_t>(i)];
        const auto hex = iso_.blockHexagon(work_.size, b.xy & 0x0F, b.xy >> 4, b.z);
        if (pointInPolygon(hex.data(), 6, p)) return {Kind::Special, i};
    }
    for (int i = static_cast<int>(work_.blocks.size()) - 1; i >= 0; --i) {
        const auto& b = work_.blocks[static_cast<std::size_t>(i)];
        const auto hex = iso_.blockHexagon(work_.size, b.xy & 0x0F, b.xy >> 4, b.z);
        if (pointInPolygon(hex.data(), 6, p)) return {Kind::Block, i};
    }
    return {};
}

std::array<Vec2, 6> EditorApp::outlineOf(Pick p) const {
    const u8 xy = p.kind == Kind::Block ? work_.blocks[static_cast<std::size_t>(p.index)].xy
                                        : work_.specials[static_cast<std::size_t>(p.index)].xy;
    const u8 z = p.kind == Kind::Block ? work_.blocks[static_cast<std::size_t>(p.index)].z
                                       : work_.specials[static_cast<std::size_t>(p.index)].z;
    return iso_.blockHexagon(work_.size, xy & 0x0F, xy >> 4, z);
}

void EditorApp::drawCanvasView() {
    if (!buildError_.empty())
        ui::textWrappedColored(ImVec4(1, 0.4f, 0.4f, 1), "Cannot build ROM: %s (showing last good render)", buildError_.c_str());
    if (!render_.ok) ui::textWrappedColored(ImVec4(1, 0.4f, 0.4f, 1), "Render failed: %s", render_.error.c_str());
    const ImVec2 outer = ImGui::GetContentRegionAvail();
    mapAreaPos_ = ImGui::GetCursorScreenPos();
    mapAreaSize_ = outer;
    if (!render_.ok || outer.x < 32 || outer.y < 32) return;

    const float z = static_cast<float>(zoom_), sb = ImGui::GetStyle().ScrollbarSize;
    const ImVec2 img(256 * z, 240 * z);
    // Scrollbars only when the whole image does not fit.
    bool scrollX = img.x > outer.x, scrollY = img.y > outer.y - (scrollX ? sb : 0);
    scrollX = img.x > outer.x - (scrollY ? sb : 0);
    const ImVec2 view(outer.x - (scrollY ? sb : 0), outer.y - (scrollX ? sb : 0));
    mapAreaSize_ = view;

    // Middle of the room (walls included), not of the 256x240 image.
    const RoomDims d = iso_.dims(work_.size);
    const float lo = static_cast<float>(d.y - 1), hi = static_cast<float>(d.x - 1);
    const auto back = iso_.cellDiamond(work_.size, 0, 0, -1), front = iso_.cellDiamond(work_.size, lo, hi, -1);
    const auto left = iso_.cellDiamond(work_.size, 0, hi, -1), right = iso_.cellDiamond(work_.size, lo, 0, -1);
    constexpr float kWallHeight = 52;
    const ImVec2 mid(std::floor((left[3].x + right[1].x) / 2 * z),
                     std::floor((std::max(0.f, back[0].y - kWallHeight) + std::min(240.f, front[2].y + 8)) / 2 * z));

    ImVec2 content = view, scroll(0, 0);
    auto place = [](float viewLen, float imgLen, float m, bool scrolls, float& pos, float& len, float& sc) {
        if (!scrolls) {
            pos = std::floor(viewLen / 2) - m;
            return;
        }
        // Room for the middle to reach the centre of the view.
        pos = std::max(0.f, std::floor(viewLen / 2) - m);
        len = pos + imgLen + std::max(0.f, std::floor(viewLen / 2) - (imgLen - m));
        sc = std::max(0.f, m - std::floor(viewLen / 2));
    };
    place(view.x, img.x, mid.x, scrollX, canvasPos_.x, content.x, scroll.x);
    place(view.y, img.y, mid.y, scrollY, canvasPos_.y, content.y, scroll.y);

    const bool wheelEdits = canvasHovered_ && selected_.kind != Kind::None &&
                            (tool_ == Tool::SelectBlocks || tool_ == Tool::SelectObjects);
    ImGui::SetNextWindowContentSize(content);
    const CanvasView now{current_, zoom_, work_.size, outer.x, outer.y};
    if (!(now == canvasView_)) {
        canvasView_ = now;
        ImGui::SetNextWindowScroll(scroll);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 255));
    ImGui::BeginChild("canvasView", outer, 0,
                      ImGuiWindowFlags_HorizontalScrollbar | (wheelEdits ? ImGuiWindowFlags_NoScrollWithMouse : 0));
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    drawCanvas();
    if (mapEdit_) {  // the room is not edited while the world map is: darken it
        const ImVec2 a = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
        ImGui::GetWindowDrawList()->AddRectFilled(a, ImVec2(a.x + s.x, a.y + s.y), IM_COL32(0, 0, 0, 160));
    }
    ImGui::EndChild();
}

void EditorApp::drawCanvas() {
    ImGui::SetCursorPos(canvasPos_);
    const float z = static_cast<float>(zoom_);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image(texId(showSprites_ ? roomTex_ : bgTex_), ImVec2(256 * z, 240 * z));
    const bool canvasHovered = ImGui::IsItemHovered() && !mapEdit_;  // no room edits while the world map is edited
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto toScreen = [&](Vec2 v) { return ImVec2(origin.x + v.x * z, origin.y + v.y * z); };
    auto poly = [&](const Vec2* pts, int n, ImU32 col, float thick) {
        ImVec2 s[8];
        for (int i = 0; i < n; ++i) s[i] = toScreen(pts[i]);
        dl->AddPolyline(s, n, col, ImDrawFlags_Closed, thick);
    };
    const bool objectMode = !isBlockTool();

    if (showGrid_) {
        const RoomDims d = iso_.dims(work_.size);
        for (int lo = 0; lo < d.y; ++lo)
            for (int hi = 0; hi < d.x; ++hi) {
                auto dm = iso_.cellDiamond(work_.size, static_cast<float>(lo), static_cast<float>(hi), -1.f);
                poly(dm.data(), 4, kGridCol, 1.f);
            }
    }
    if (showAllOutlines_) {
        for (int i = 0; i < static_cast<int>(work_.blocks.size()); ++i) poly(outlineOf({Kind::Block, i}).data(), 6, kOutlineCol, 1.f);
        for (int i = 0; i < static_cast<int>(work_.specials.size()); ++i)
            poly(outlineOf({Kind::Special, i}).data(), 6, kSpecialCol, 1.f);
    }

    const ImVec2 m = ImGui::GetMousePos();
    const Vec2 p{(m.x - origin.x) / z, (m.y - origin.y) / z};
    hasGhost_ = false;

    const ImGuiIO& io = ImGui::GetIO();
    canvasHovered_ = canvasHovered;
    // Continue a drag even when the mouse leaves the image. The grabbed item follows the mouse and
    // the rest of the selection moves with it (moveSelection keeps everything inside the room).
    if (dragging_ && tool_ != Tool::EditRoute) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || selected_.kind == Kind::None) {
            dragging_ = false;
            if (clickedInMulti_ && !dragMoved_ && pickValid(clickedPick_)) setSelection({clickedPick_}, clickedPick_);
            clickedInMulti_ = false;
        } else {
            int lo, hi, zz;
            pickPos(selected_, lo, hi, zz);
            const Vec2 c = objectLike(selected_.kind) ? iso_.objectCellAt(work_.size, p, static_cast<float>(zz))
                                                          : iso_.cellAt(work_.size, p, dragZ_);
            const Vec2 off = dragOffset_;  // where the item was grabbed, so a click alone never moves it
            if (moveSelection(static_cast<int>(std::lround(c.x - off.x)) - lo, static_cast<int>(std::lround(c.y - off.y)) - hi, 0))
                dragMoved_ = true;
        }
    }
    if (boxSelecting_) {
        const Vec2 a{std::min(boxStart_.x, p.x), std::min(boxStart_.y, p.y)};
        const Vec2 b{std::max(boxStart_.x, p.x), std::max(boxStart_.y, p.y)};
        dl->AddRectFilled(toScreen(a), toScreen(b), IM_COL32(0, 255, 255, 40));
        dl->AddRect(toScreen(a), toScreen(b), kSelectCol);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            boxSelecting_ = false;
            const bool additive = io.KeyCtrl || io.KeyShift;
            std::vector<Pick> picks = additive ? selection() : std::vector<Pick>{};
            auto inside = [&](Vec2 c) { return c.x >= a.x && c.x <= b.x && c.y >= a.y && c.y <= b.y; };
            auto take = [&](Pick k) {
                if (std::find(picks.begin(), picks.end(), k) == picks.end()) picks.push_back(k);
            };
            if (b.x - a.x >= 2 || b.y - a.y >= 2) {
                if (tool_ == Tool::SelectObjects) {
                    for (int i = 0; i < static_cast<int>(work_.sprites.size()); ++i) {
                        if (objectHiddenInEditor(i)) continue;
                        const Vec2 o = objectBox(i);
                        if (inside({o.x + 8, o.y + 16})) take({Kind::Object, i});
                    }
                    if (roomIndicators().arrivals)
                        for (const auto& a : arrivals())
                            if (const Vec2 o = arrivalBox(a.entry); a.movable && inside({o.x + 8, o.y + 16})) take({Kind::Arrival, a.entry});
                } else {
                    auto centre = [&](u8 xy, u8 bz) {
                        const Vec2 o = iso_.blockOrigin(work_.size, static_cast<float>(xy & 0x0F), static_cast<float>(xy >> 4),
                                                        static_cast<float>(bz));
                        return Vec2{o.x + 16, o.y + 12};
                    };
                    for (int i = 0; i < static_cast<int>(work_.blocks.size()); ++i) {
                        const auto& bl = work_.blocks[static_cast<std::size_t>(i)];
                        if (inside(centre(bl.xy, bl.z))) take({Kind::Block, i});
                    }
                    for (int i = 0; i < static_cast<int>(work_.specials.size()); ++i) {
                        const auto& bl = work_.specials[static_cast<std::size_t>(i)];
                        if (inside(centre(bl.xy, bl.z))) take({Kind::Special, i});
                    }
                }
            }
            setSelection(picks, additive ? selected_ : Pick{});
        }
    }

    if (tool_ == Tool::EditRoute) {
        routeCanvasInput(p, canvasHovered);
    } else if (canvasHovered && !dragging_ && !boxSelecting_) {
        hovered_ = tool_ == Tool::SelectObjects ? hitTestObjects(p) : hitTest(p);
        if (tool_ == Tool::SelectBlocks || tool_ == Tool::SelectObjects) {
            const bool modifier = io.KeyCtrl || io.KeyShift;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (hovered_.kind == Kind::None) {
                    // Empty space: drag a box to select everything inside it.
                    boxSelecting_ = true;
                    boxStart_ = p;
                    if (!modifier) setSelection({}, {});
                } else if (modifier) {
                    // Ctrl/Shift+click adds or removes one item.
                    auto sel = selection();
                    const auto it = std::find(sel.begin(), sel.end(), hovered_);
                    const bool was = it != sel.end();
                    if (was) sel.erase(it);
                    else sel.push_back(hovered_);
                    setSelection(sel, was ? selected_ : hovered_);
                } else {
                    clickedInMulti_ = isSelected(hovered_) && selection().size() > 1;
                    clickedPick_ = hovered_;
                    if (clickedInMulti_) selected_ = hovered_;  // the grabbed item leads the drag
                    else setSelection({hovered_}, hovered_);
                    dragMoved_ = false;
                    dragging_ = true;
                    if (objectLike(selected_.kind)) {
                        int lo, hi, zz;
                        pickPos(selected_, lo, hi, zz);
                        const Vec2 c = iso_.objectCellAt(work_.size, p, static_cast<float>(zz));
                        dragOffset_ = {c.x - static_cast<float>(lo), c.y - static_cast<float>(hi)};
                    } else {
                        dragZ_ = *pickZ(selected_);
                        // Grabbed on a side face the mouse is over a neighbouring cell of the top face.
                        const u8 xy = *pickXY(selected_);
                        const Vec2 c = iso_.cellAt(work_.size, p, dragZ_);
                        dragOffset_ = {c.x - static_cast<float>(xy & 0x0F), c.y - static_cast<float>(xy >> 4)};
                    }
                }
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hovered_.kind != Kind::None) {
                if (isSelected(hovered_)) selected_ = hovered_;
                else setSelection({hovered_}, hovered_);
                ImGui::OpenPopup("blockctx");
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && hovered_.kind != Kind::None) {
                if (!isSelected(hovered_)) setSelection({hovered_}, hovered_);
                duplicateSelection();
            }
        } else if (tool_ == Tool::AddObject) {
            // On top of the block under the mouse (a block cell is 2 nibbles wide), or on the floor.
            int lo, hi, zz;
            if (hovered_.kind != Kind::None) {
                const u8 xy = *pickXY(hovered_);
                lo = (xy & 0x0F) * 2;
                hi = (xy >> 4) * 2;
                zz = *pickZ(hovered_) + 1;
            } else {
                const Vec2 c = iso_.objectCellAt(work_.size, p, 0.f);
                lo = static_cast<int>(std::lround(c.x));
                hi = static_cast<int>(std::lround(c.y));
                zz = (lo >= 0 && hi >= 0 && lo < 16 && hi < 16) ? stackTop(lo / 2, hi / 2) : 0;
            }
            if (inBounds(Kind::Object, lo, hi) && zz < 16) {
                hasGhost_ = true;
                ghostIsObject_ = true;
                ghostLo_ = lo;
                ghostHi_ = hi;
                ghostZ_ = zz;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) addObjectAt(lo, hi, zz);
            }
            hovered_ = {};
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) setTool(Tool::SelectObjects);
        } else {
            // Block placement: on top of the hovered block, or on the floor cell under the mouse.
            int lo, hi, zz;
            if (hovered_.kind != Kind::None) {
                const u8 xy = *pickXY(hovered_);
                lo = xy & 0x0F;
                hi = xy >> 4;
                zz = *pickZ(hovered_) + 1;
            } else {
                const Vec2 c = iso_.cellAt(work_.size, p, -1.f);
                lo = static_cast<int>(std::lround(c.x));
                hi = static_cast<int>(std::lround(c.y));
                zz = (lo >= 0 && hi >= 0 && lo < 16 && hi < 16) ? stackTop(lo, hi) : 0;
            }
            const Kind kind = tool_ == Tool::AddBlock ? Kind::Block : Kind::Special;
            if (inBounds(kind, lo, hi) && zz > zMax(kind, 0)) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    setStatus(kind == Kind::Block ? "Too high: blocks can be at Z 6 at most."
                                                  : "Too high: special blocks can be at Z 5 at most.", true);
            } else if (inBounds(kind, lo, hi)) {
                hasGhost_ = true;
                ghostIsObject_ = false;
                ghostLo_ = lo;
                ghostHi_ = hi;
                ghostZ_ = zz;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    if (tool_ == Tool::AddBlock) addBlockAt(lo, hi, zz);
                    else addSpecialAt(lo, hi, zz);
                }
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) setTool(Tool::SelectBlocks);
        }
        const bool selecting = tool_ == Tool::SelectBlocks || tool_ == Tool::SelectObjects;
        if (hovered_.kind != Kind::None && selecting && !boxSelecting_ && !ImGui::IsPopupOpen("blockctx")) {
            ImGui::BeginTooltip();
            if (hovered_.kind == Kind::Block) {
                const auto& b = work_.blocks[static_cast<std::size_t>(hovered_.index)];
                ImGui::Text("Block %d: %s", hovered_.index + 1, blockGraphicsName(b.graphics));
                ImGui::Text("X %d  Y %d  Z %d  (%s tiles)", b.xy & 0x0F, b.xy >> 4, b.z, b.isAuto() ? "auto" : "manual");
                if (b.z == kMaxBlockZ) ImGui::TextDisabled("Only its sides and bottom work; Shadax can't jump on top.");
            } else if (hovered_.kind == Kind::Special) {
                const auto& b = work_.specials[static_cast<std::size_t>(hovered_.index)];
                ImGui::Text("Special %d: %s", hovered_.index + 1, specialTypeName(b.type));
                ImGui::Text("X %d  Y %d  Z %d  graphics %s", b.xy & 0x0F, b.xy >> 4, b.z, blockGraphicsName(b.graphics));
            } else if (hovered_.kind == Kind::Arrival) {
                int lo, hi, zz;
                pickPos(hovered_, lo, hi, zz);
                ImGui::Text("Shadax arrives here by one-way teleporter from room $%02X",
                            workTeleporters_.entries[static_cast<std::size_t>(hovered_.index ^ 1)].room);
                ImGui::Text("X %d  Y %d  Z %d  (half-block steps)", lo, hi, zz);
                ImGui::TextDisabled("Deleting him removes the pair from the teleporter table.");
            } else {
                const auto& o = work_.sprites[static_cast<std::size_t>(hovered_.index)];
                ImGui::Text("Object %d: $%02X", hovered_.index + 1, o.id);
                ImGui::PushTextWrapPos(380);
                ImGui::TextUnformatted(objectName(o.id, doc_.bank().objectEdits).c_str());
                ImGui::PopTextWrapPos();
                static const char* const kDirs[] = {"SE", "SW", "NW", "NE"};
                ImGui::Text("X %d  Y %d  Z %d  (half-block steps), direction %s", o.xy & 0x0F, o.xy >> 4, o.dirZ & 0x0F,
                            kDirs[(o.dirZ >> 4) & 3]);
                drawObjectTriggerNote(hovered_.index);
                if (isDetonator(o.id))
                    ImGui::TextDisabled("Its triggered detonator ($%02X) follows it and is not drawn.", triggeredDetonatorFor(o.id));
            }
            ImGui::EndTooltip();
        }
    } else if (!canvasHovered && !dragging_ && !ImGui::IsAnyItemHovered()) {
        hovered_ = {};
    }
    if (canvasHovered && selected_.kind != Kind::None && (tool_ == Tool::SelectBlocks || tool_ == Tool::SelectObjects)) {
        wheelAccum_ += io.MouseWheel;
        while (wheelAccum_ >= 1.f || wheelAccum_ <= -1.f) {
            const int step = wheelAccum_ > 0 ? 1 : -1;
            wheelAccum_ -= static_cast<float>(step);
            if (!io.KeyCtrl) moveSelection(0, 0, step);  // wheel: height
            else if (!objectLike(selected_.kind)) reorderSelection(step);  // Ctrl+wheel: draw order
        }
    } else {
        wheelAccum_ = 0;
    }

    if (ImGui::BeginPopup("blockctx")) {
        const std::size_t n = selection().size();
        const bool objects = objectLike(selected_.kind);
        char del[48], dup[48];
        std::snprintf(del, sizeof del, n > 1 ? "Delete %zu selected" : "Delete", n);
        std::snprintf(dup, sizeof dup, objects ? (n > 1 ? "Duplicate %zu selected" : "Duplicate")
                                               : (n > 1 ? "Duplicate %zu selected on top" : "Duplicate on top"), n);
        if (ImGui::MenuItem(dup, "Ctrl+D", false, selected_.kind != Kind::Arrival)) duplicateSelection();
        if (objects) {
            char rot[48];
            std::snprintf(rot, sizeof rot, n > 1 ? "Rotate %zu selected" : "Rotate", n);
            const bool can = canRotateSelection();
            if (ImGui::MenuItem(rot, "T", false, can)) rotateSelection();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", can ? "Turns the starting direction: SE, SW, NW, NE." : "The game does not use this object's direction.");
        }
        if (!objects) {  // the order of objects does not change how they are drawn
            if (ImGui::MenuItem("Draw earlier", "[")) reorderSelection(-1);
            if (ImGui::MenuItem("Draw later", "]")) reorderSelection(1);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(del, "Del")) deleteSelection();
        ImGui::EndPopup();
    }

    if (hasGhost_ && !ghostIsObject_)
        poly(iso_.blockHexagon(work_.size, static_cast<float>(ghostLo_), static_cast<float>(ghostHi_),
                               static_cast<float>(ghostZ_)).data(), 6, kGhostCol, 2.f);
    if (!objectMode) {
        if ((hovered_.kind == Kind::Block || hovered_.kind == Kind::Special) && tool_ == Tool::SelectBlocks)
            poly(outlineOf(hovered_).data(), 6, kHoverCol, 2.f);
        for (const Pick& sp : selection())
            if (sp.kind == Kind::Block || sp.kind == Kind::Special) poly(outlineOf(sp).data(), 6, kSelectCol, 2.f);
    }
    drawing_ = roomIndicators();
    if (drawing_.specials) drawSpecialIndicators(dl, Vec2{origin.x, origin.y}, z);
    if (showSprites_ && drawing_.arrivals) {
        drawArrivals(dl, Vec2{origin.x, origin.y}, z, showShadows_);
        drawArrivalLabels(dl, Vec2{origin.x, origin.y}, z);
    }
    drawObjectOverlays(dl, Vec2{origin.x, origin.y}, z);
}

std::vector<EditorApp::StatusPiece> EditorApp::statusPieces() const {
    const ImVec4 grey(0.6f, 0.6f, 0.6f, 1), red(1, 0.35f, 0.35f, 1);
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    std::vector<StatusPiece> out;
    char buf[160];
    const std::size_t used = doc_.usedBytes(), cap = doc_.bank().capacity;
    const bool over = used > cap;
    std::snprintf(buf, sizeof buf, "Room data %zu / %zu bytes (%s%zd)", used, cap, over ? "over by " : "free ",
                  over ? static_cast<std::ptrdiff_t>(used - cap) : static_cast<std::ptrdiff_t>(cap - used));
    out.push_back({buf, over ? red : grey, false});
    if (render_.ok) {
        std::snprintf(buf, sizeof buf, "|  block tiles %d / %d", render_.blockTilesUsed(), RoomRender::kMaxBlockTiles);
        out.push_back({buf, render_.tilesOverflowed() ? red : grey, false});
    }
    if (doc_.keyExitPatchEnabled()) out.push_back({"|  key-exit fix on", dim, false});
    if (doc_.specialTimingPatchEnabled()) out.push_back({"|  special-timing fix on", dim, false});
    if (doc_.expanded()) out.push_back({"|  256 KB ROM", dim, false});
    std::snprintf(buf, sizeof buf, "|  render %.1f ms", renderMs_);
    out.push_back({buf, dim, false});
    out.push_back({std::string("|  ") + (doc_.dirty() ? "unsaved changes" : "saved") + (savePath_.empty() ? "" : " -> " + savePath_), dim, false});
    if (!status_.empty())
        out.push_back({"|  " + status_, statusError_ ? ImVec4(1, 0.4f, 0.4f, 1) : ImVec4(0.5f, 0.9f, 0.5f, 1), false});
    // Key help: always starts a new row, wraps between groups.
    static const char* const kHelp[] = {"V blocks  C objects  B add block  N add special  J add object",
                                        "|  arrows move, Shift+Up/Down or wheel height, T rotate, Del delete, Ctrl+D or middle-click duplicate, [ ] or Ctrl+wheel order",
                                        "|  drag empty space to select several, Ctrl/Shift+click add/remove",
                                        "|  Ctrl+Z/Y undo/redo", "|  PgUp/PgDn rooms",
                                        "|  H sprites, I indicators, G grid, O outlines, M world map, 1-4 zoom"};
    for (std::size_t i = 0; i < std::size(kHelp); ++i) out.push_back({kHelp[i], dim, i == 0});
    return out;
}

std::vector<EditorApp::StatusPiece> EditorApp::statusPieces(float width) const {
    std::vector<StatusPiece> out;
    for (auto& p : statusPieces()) {
        if (ImGui::CalcTextSize(p.text.c_str()).x <= width) {
            out.push_back(std::move(p));
            continue;
        }
        // Too long for one row (a long message): its own rows, broken between words.
        std::string text = p.text.rfind("|  ", 0) == 0 ? p.text.substr(3) : p.text;
        while (!text.empty()) {
            std::size_t cut = text.size();
            while (cut > 0 && ImGui::CalcTextSize(text.c_str(), text.c_str() + cut).x > width) {
                const std::size_t sp = text.rfind(' ', cut - 1);
                cut = sp == std::string::npos || sp == 0 ? cut - 1 : sp;
            }
            if (cut == 0) cut = 1;
            out.push_back({text.substr(0, cut), p.colour, true});
            text.erase(0, cut);
            while (!text.empty() && text[0] == ' ') text.erase(0, 1);
        }
    }
    return out;
}

int EditorApp::statusBarRows(float width) const {
    int rows = 0;
    float x = 0;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    for (const auto& p : statusPieces(width)) {
        const float w = ImGui::CalcTextSize(p.text.c_str()).x;
        if (rows == 0 || p.newRow || x + gap + w > width) {
            ++rows;
            x = w;
        } else {
            x += gap + w;
        }
    }
    return rows;
}

void EditorApp::drawStatusBar() {
    // Pieces flow onto as many rows as the window width needs (the height is reserved from
    // statusBarRows() before the panels are laid out).
    const float width = ImGui::GetContentRegionAvail().x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    float x = 0;
    bool first = true;
    for (const auto& p : statusPieces(width)) {
        const float w = ImGui::CalcTextSize(p.text.c_str()).x;
        const char* text = p.text.c_str();
        if (first || p.newRow || x + gap + w > width) {
            x = w;
            if (p.text.rfind("|  ", 0) == 0) text += 3;  // a row does not start with a separator
        } else {
            ImGui::SameLine();
            x += gap + w;
        }
        first = false;
        ImGui::TextColored(p.colour, "%s", text);
    }
}

// ---------------------------------------------------------------------------------------------
// Editing helpers (operate on work_; commitWork() records the undo step)
// ---------------------------------------------------------------------------------------------

u8* EditorApp::pickXY(Pick p) {
    if (p.kind == Kind::Block) return &work_.blocks[static_cast<std::size_t>(p.index)].xy;
    if (p.kind == Kind::Special) return &work_.specials[static_cast<std::size_t>(p.index)].xy;
    return nullptr;
}

u8* EditorApp::pickZ(Pick p) {
    if (p.kind == Kind::Block) return &work_.blocks[static_cast<std::size_t>(p.index)].z;
    if (p.kind == Kind::Special) return &work_.specials[static_cast<std::size_t>(p.index)].z;
    return nullptr;
}

int EditorApp::stackTop(int lo, int hi) const {
    int top = 0;
    const u8 xy = static_cast<u8>((hi << 4) | lo);
    for (const auto& b : work_.blocks)
        if (b.xy == xy && b.z < kVisualBlockZ) top = std::max(top, b.z + 1);
    for (const auto& b : work_.specials)
        if (b.xy == xy) top = std::max(top, b.z + 1);
    return top;
}

void EditorApp::addBlockAt(int lo, int hi, int z) {
    NormalBlock b;
    b.graphics = newBlockGraphics_;
    b.xy = static_cast<u8>((hi << 4) | lo);
    b.z = static_cast<u8>(z);
    b.tileMode = newBlockAuto_ ? 0x80 : 0x00;
    // Manual tiles start as 0 = "let the game pick": the editor fills in the numbers the game
    // generates (reusing identical tiles) on the next render.
    work_.blocks.push_back(b);
    selected_ = {Kind::Block, static_cast<int>(work_.blocks.size()) - 1};
}

u8 EditorApp::defaultSpecialGraphics(u8 type) const {
    return defaultSpecialBlockGraphics(type);  // most used in the original game
}

std::string EditorApp::specialTypeBlocked(int index, u8 type) const {
    std::string why;
    const bool isNew = index >= static_cast<int>(work_.specials.size());
    const bool wasTeleporter = !isNew && (work_.specials[static_cast<std::size_t>(index)].type & 7) == kSpecialTeleporter;
    if ((type & 7) == kSpecialTeleporter && !wasTeleporter && !canAddTeleporter(&why)) return why;
    if (!specialFits(work_, index, type, &why)) return why;
    return {};
}

void EditorApp::addSpecialAt(int lo, int hi, int z) {
    if (const std::string why = specialTypeBlocked(static_cast<int>(work_.specials.size()), newSpecialType_); !why.empty()) {
        setStatus(why, true);
        return;
    }
    SpecialBlock s;
    s.type = newSpecialType_;
    s.xy = static_cast<u8>((hi << 4) | lo);
    s.z = static_cast<u8>(z);
    s.graphics = newSpecialGraphics_;  // tile numbers are generated by the game on the next render
    work_.specials.push_back(s);
    selected_ = {Kind::Special, static_cast<int>(work_.specials.size()) - 1};
    setStatus("Special block added; its tiles are generated automatically.");
}

void EditorApp::copyRoomToClipboard() {
    ImGui::SetClipboardText(toJson(work_).dump().c_str());
    setStatus("Copied to the clipboard: " + roomName(current_));
}

void EditorApp::pasteRoomFromClipboard() {
    const char* text = ImGui::GetClipboardText();
    if (!text) return;
    try {
        work_ = roomFromJson(nlohmann::json::parse(text));
        selected_ = hovered_ = {};
        const bool objects = inCutscene() && !work_.sprites.empty();
        if (objects) work_.sprites.clear();
        setStatus(objects ? "Pasted room data without its objects: the game would not show them here." : "Pasted room data");
    } catch (const std::exception&) {
        setStatus("The clipboard does not contain room data", true);
    }
}

}  // namespace sol
