#include "app/document.hpp"

#include <algorithm>
#include <fstream>

#include "core/climber_routes.hpp"
#include "core/demos.hpp"
#include "core/expand.hpp"
#include "core/room_json.hpp"
#include "core/teleporters.hpp"
#include "core/triggers.hpp"

namespace sol {

bool Document::open(const std::string& path, std::string* error) {
    Rom rom;
    if (!rom.load(path, error)) return false;
    return open(std::move(rom), path, error);
}

bool Document::rebase(Rom rom, std::string* error) {
    // The unsaved edits, the history and the chosen game fixes survive; the rest comes from `rom`.
    RoomBank bank = bank_;
    std::vector<RoomBank> undo = undo_, redo = redo_;
    const unsigned version = version_, saved = savedVersion_;
    const bool keyExit = keyExitPatch_, timing = specialTimingPatch_, keepItems = keepItemsPatch_, visible = visibleBuildPatch_,
               rate = completionRatePatch_;
    const bool wasDirty = dirty();
    if (expanded() && !rom.expanded() && !sol::expandRom(rom, error)) return false;
    if (!open(std::move(rom), path_, error)) return false;
    if (!wasDirty) return true;
    bank_ = std::move(bank);
    undo_ = std::move(undo);
    redo_ = std::move(redo);
    version_ = version;
    savedVersion_ = saved;
    if (keyExit && canEnableKeyExitPatch()) keyExitPatch_ = true;
    if (canToggleSpecialTimingPatch()) specialTimingPatch_ = timing;
    if (canToggleKeepItemsPatch()) keepItemsPatch_ = keepItems;
    if (canToggleCompletionRatePatch()) completionRatePatch_ = rate;
    if (canToggleVisibleBuildPatch()) visibleBuildPatch_ = visible;
    return true;
}

namespace {
// How much the tables can hold follows the ROM they are written into (expanding makes them bigger).
void setTableCapacities(RoomBank& b, const Rom& rom) {
    b.triggers.exitCapacity = exitRuleCapacity(rom);
    b.triggers.objectCapacity = objectRuleCapacity(rom);
    b.teleporters.capacity = teleporterSite(rom).capacity;
    b.demos.poolSize = demoPoolSize(rom);
    b.routes.poolSize = routePoolSize(rom);
    b.capacity = roomDataCapacity(rom);
}

// What `after` has more of than `before`, for "Adding the ... will go over the space limit".
std::string describeAdded(const RoomBank& before, const RoomBank& after) {
    int blocks = 0, specials = 0, objects = 0, exits = 0, disappearing = 0, manual = 0;
    auto grown = [](auto was, auto is) { return is > was ? static_cast<int>(is - was) : 0; };
    auto count = [](const auto& list, auto pred) { return std::count_if(list.begin(), list.end(), pred); };
    for (int id = 0; id < kRoomSlots; ++id) {
        if (after.aliasesOf(id).front() != id) continue;  // shared data counts once
        const Room &a = before.room(id), &b = after.room(id);
        blocks += grown(a.blocks.size(), b.blocks.size());
        specials += grown(a.specials.size(), b.specials.size());
        objects += grown(a.sprites.size(), b.sprites.size());
        auto present = [](const Exit& e) { return e.present; };
        exits += grown(count(a.exits, present), count(b.exits, present));
        auto extra = [](const SpecialBlock& s) { return s.hasExtraTiles(); };
        disappearing += grown(count(a.specials, extra), count(b.specials, extra));
        auto own = [](const NormalBlock& n) { return !n.isAuto(); };
        manual += grown(count(a.blocks, own), count(b.blocks, own));
    }
    std::vector<std::string> parts;
    auto add = [&](int n, const std::string& one) {
        if (n > 0) parts.push_back(n == 1 ? one : std::to_string(n) + " " + one + "s");
    };
    add(blocks, "block");
    add(specials, "special block");
    add(objects, "object");
    add(exits, "exit");
    if (parts.empty()) add(disappearing, "disappearing block");  // a type change: 24 bytes more
    if (parts.empty() && manual > 0) parts.push_back("manual tile numbers");
    if (parts.empty() && after.rooms.size() > before.rooms.size()) parts.push_back("copy of the room");
    if (parts.empty()) parts.push_back("change");
    std::string out = parts[0];
    for (std::size_t i = 1; i < parts.size(); ++i) out += (i + 1 == parts.size() ? " and " : ", ") + parts[i];
    return out;
}
}  // namespace

bool Document::open(Rom rom, const std::string& path, std::string* error) {
    // A 256 KB ROM from an earlier editor (tables not in bank 4 yet, or the pictures not in bank 5): finish it now
    // (saved with the ROM).
    bool moved = false;
    if (rom.expanded() && !tablesInBank4(rom)) {
        std::string why;
        moved = upgradeExpandedRom(rom, &why);
    }
    RoomBank bank;
    if (!decodeRoomBank(rom, bank, error)) return false;
    droppedCutsceneObjects_ = bank.dropCutsceneObjects();
    base_ = rom;
    built_ = std::move(rom);
    original_ = bank;
    bank_ = std::move(bank);
    path_ = path;
    undo_.clear();
    redo_.clear();
    coalescing_ = false;
    good_.reset();
    goodRedo_.reset();
    undoSinceGood_ = 0;
    version_ = savedVersion_ = 0;
    baseKeyExitPatch_ = patchState(base_, keyExitTilePatch());
    keyExitPatch_ = baseKeyExitPatch_ == PatchState::Applied;
    // A ROM saved with the first version of the special-timing patch: back to the original bytes
    // in the base, the current version on (written when the ROM is saved).
    upgradedSpecialTimingPatch_ = patchState(base_, specialTimingPatchV1()) == PatchState::Applied;
    if (upgradedSpecialTimingPatch_) revertPatch(base_, specialTimingPatchV1());
    baseSpecialTimingPatch_ = patchState(base_, specialTimingPatch());
    specialTimingPatch_ = upgradedSpecialTimingPatch_ || baseSpecialTimingPatch_ == PatchState::Applied;
    if (upgradedSpecialTimingPatch_) version_ = 1;  // unsaved change
    baseKeepItemsPatch_ = patchState(base_, keepItemsPatch());
    keepItemsPatch_ = baseKeepItemsPatch_ == PatchState::Applied;
    baseCompletionRatePatch_ = patchState(base_, completionRatePatch());
    completionRatePatch_ = baseCompletionRatePatch_ == PatchState::Applied;
    readVisibleBuildPatch();
    movedTablesOnOpen_ = moved;
    if (moved) version_ = 1;
    open_ = true;
    return true;
}

void Document::beginChange(bool coalesce) {
    ++version_;
    if (coalesce && coalescing_) return;
    coalescing_ = coalesce;
    undo_.push_back(bank_);
    if (undo_.size() > kMaxUndo) undo_.erase(undo_.begin());
    if (undoSinceGood_++ == 0) goodRedo_ = std::move(redo_);
    redo_.clear();
}

void Document::markBuilt() {
    good_ = bank_;
    goodVersion_ = version_;
    undoSinceGood_ = 0;
    goodRedo_.reset();
}

bool Document::revertToLastBuilt(std::string* added) {
    if (!good_) return false;
    if (added) *added = roomDataFits(bank_, base_) ? "" : describeAdded(*good_, bank_);
    bank_ = std::move(*good_);
    good_.reset();  // until the next rebuild()
    for (; undoSinceGood_ > 0 && !undo_.empty(); --undoSinceGood_) {
        undo_.pop_back();
        coalescing_ = false;
    }
    undoSinceGood_ = 0;
    if (goodRedo_) redo_ = std::move(*goodRedo_);
    goodRedo_.reset();
    const bool wasSaved = goodVersion_ == savedVersion_;
    ++version_;  // never back to an old number: others remember what they saw by it
    if (wasSaved) savedVersion_ = version_;
    return true;
}

bool Document::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(std::move(bank_));
    bank_ = std::move(undo_.back());
    undo_.pop_back();
    if (undoSinceGood_ > 0) --undoSinceGood_;
    coalescing_ = false;
    ++version_;
    return true;
}

bool Document::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(std::move(bank_));
    bank_ = std::move(redo_.back());
    redo_.pop_back();
    ++undoSinceGood_;
    coalescing_ = false;
    ++version_;
    return true;
}

void Document::enableKeyExitPatch() {
    if (keyExitPatch_ || !canEnableKeyExitPatch()) return;
    keyExitPatch_ = true;
    ++version_;  // not undoable: the patch only changes how hidden exits number their tiles
}

void Document::setSpecialTimingPatch(bool on) {
    if (on == specialTimingPatch_ || !canToggleSpecialTimingPatch()) return;
    specialTimingPatch_ = on;
    ++version_;  // not undoable, like the other game fixes; saved with the ROM
}

void Document::setKeepItemsPatch(bool on) {
    if (on == keepItemsPatch_ || !canToggleKeepItemsPatch()) return;
    keepItemsPatch_ = on;
    ++version_;  // not undoable, like the other game fixes; saved with the ROM
}

void Document::setCompletionRatePatch(bool on) {
    if (on == completionRatePatch_ || !canToggleCompletionRatePatch()) return;
    completionRatePatch_ = on;
    ++version_;  // not undoable, like the other game fixes; saved with the ROM
}

void Document::readVisibleBuildPatch() {
    baseVisibleBuildPatch_ = expanded() && !tablesInBank4(base_) ? PatchState::Conflict : patchState(base_, visibleBuildPatch());
    visibleBuildPatch_ = baseVisibleBuildPatch_ == PatchState::Applied;
}

void Document::setVisibleBuildPatch(bool on) {
    if (on == visibleBuildPatch_ || !canToggleVisibleBuildPatch()) return;
    visibleBuildPatch_ = on;
    ++version_;  // not undoable, like the other game fixes; saved with the ROM
}

bool Document::expandRom(std::string* error) {
    if (!open_ || !sol::expandRom(base_, error)) return false;
    readVisibleBuildPatch();
    ++version_;  // unsaved; not undoable (the room edits' history stays)
    setTableCapacities(original_, base_);
    return rebuild(error, nullptr);
}

Rom Document::buildBase() const {
    Rom r = base_;
    if (keyExitPatch_) applyPatch(r, keyExitTilePatch(), nullptr);
    if (specialTimingPatch_) applyPatch(r, specialTimingPatch(), nullptr);
    else revertPatch(r, specialTimingPatch());
    if (keepItemsPatch_) applyPatch(r, keepItemsPatch(), nullptr);
    else revertPatch(r, keepItemsPatch());
    if (completionRatePatch_) applyPatch(r, completionRatePatch(), nullptr);
    else revertPatch(r, completionRatePatch());
    if (visibleBuildPatch_) applyPatch(r, visibleBuildPatch(), nullptr);
    else revertPatch(r, visibleBuildPatch());
    return r;
}

bool Document::rebuild(std::string* error, std::string* notice) {
    setTableCapacities(bank_, base_);  // an undo step can come from before the ROM was expanded
    syncTeleporterTable(bank_, bank_.teleporters);  // likewise
    if (bank_.creditsLoaded) syncCreditTable(bank_);  // checkpoints follow the placed credits (derived data, no undo step)
    syncItemTexts(bank_.texts, bank_.objectEdits);  // an item's big picture text follows what it is, likewise
    const Rom base = buildBase();
    Rom out = base;
    if (!encodeRoomBank(bank_, out, error)) {
        {  // too full (or split badly between the regions): unreferenced data can go
            RoomBank trimmed = bank_;
            const std::size_t freed = trimmed.dropRawChunks();
            if (freed > 0 && trimmed.usedBytes() <= bank_.capacity) {
                bank_ = std::move(trimmed);
                if (notice) *notice = "Reclaimed " + std::to_string(freed) + " bytes of unused data in the room bank.";
                out = base;
                if (!encodeRoomBank(bank_, out, error)) return false;
                built_ = std::move(out);
                markBuilt();
                return true;
            }
        }
        return false;
    }
    built_ = std::move(out);
    markBuilt();
    return true;
}

std::vector<u8> Document::builtPrg() const {
    return {built_.bytes().begin() + Rom::kHeaderSize, built_.bytes().end()};
}

bool Document::saveRom(const std::string& path, std::string* error) {
    std::string notice;
    if (!rebuild(error, &notice)) return false;
    if (!built_.save(path, error)) return false;
    savedVersion_ = version_;
    return true;
}

bool Document::exportJson(const std::string& path, std::string* error) const {
    std::ofstream f(path);
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    f << toJson(bank_).dump(1) << "\n";
    return static_cast<bool>(f);
}

bool Document::importJson(const std::string& path, std::string* error) {
    std::ifstream f(path);
    if (!f) {
        if (error) *error = "cannot read " + path;
        return false;
    }
    try {
        RoomBank b = roomBankFromJson(nlohmann::json::parse(f));
        for (int id : {kIntroRoom, kEndingRoom}) {  // not in older exports: keep the current ones
            int& index = b.idToRoom[static_cast<std::size_t>(id)];
            if (index >= 0) continue;
            index = static_cast<int>(b.rooms.size());
            b.rooms.push_back(bank_.room(id));
            b.layout.emplace_back(RoomChunk{index});
        }
        b.dropCutsceneObjects();
        // Older exports: keep the current tables. Also when this ROM's own table was not found (its code
        // moved): it must not be written.
        if (!b.routes.loaded || !bank_.routes.loaded) b.routes = bank_.routes;
        if (!b.triggers.loaded || !bank_.triggers.loaded) b.triggers = bank_.triggers;
        if (!b.demos.loaded || !bank_.demos.loaded) b.demos = bank_.demos;
        if (!b.creditsLoaded || !bank_.creditsLoaded) {
            b.credits = bank_.credits;
            b.creditsLoaded = bank_.creditsLoaded;
        }
        {
            // Text: the contents from the file, where (and what shares what) from this ROM.
            const GameTexts& in = b.texts;
            GameTexts t = bank_.texts;
            if (in.loaded && t.loaded && in.bigText.size() == t.bigText.size() && in.cutscenePals.size() == t.cutscenePals.size() &&
                in.bigPals.size() == t.bigPals.size()) {
                t.cutscene = in.cutscene;
                t.cutscenePals = in.cutscenePals;
                if (t.cutsceneScenesOk) {
                    if (in.cutsceneScenesOk && in.cutscenePalAddr == t.cutscenePalAddr) {
                        t.cutscenePalOf = in.cutscenePalOf;
                        t.cutsceneOrder = in.cutsceneOrder;
                        t.cutscenePortrait = in.cutscenePortrait;
                        t.cutsceneTime = in.cutsceneTime;
                        t.openingCutscenes = in.openingCutscenes;
                        t.endingCutscenes = in.endingCutscenes;
                    } else if (!in.cutsceneScenesOk) {
                        setOriginalCutscenes(t);  // an older export: the editor could not change them
                        t.cutsceneOrder = in.cutsceneOrder;
                    }
                }
                if (in.titlePicturePalOk && t.titlePicturePalOk) t.titlePicturePal = in.titlePicturePal;
                if (in.staffPalOk && t.staffPalOk) t.staffPal = in.staffPal;
                t.title = in.title;
                t.titlePal = in.titlePal;
                t.gameOver = in.gameOver;
                t.continues = in.continues;
                t.staffMessage = in.staffMessage;
                t.endScreen = in.endScreen;
                t.credits = in.credits;
                t.endPal = in.endPal;
                t.bigText = in.bigText;
                t.bigPals = in.bigPals;
                t.hidden = in.hidden;
            }
            b.texts = std::move(t);
        }
        {
            // Extras: each group from the file when this ROM has it too (and the sizes match).
            const GameExtras& in = b.extras;
            GameExtras e = bank_.extras;
            if (in.valuesOk && e.valuesOk) {
                e.startPotions = in.startPotions;
                e.continuePotions = in.continuePotions;
                e.startLives = in.startLives;
                e.continueLives = in.continueLives;
            }
            if (in.palettesOk && e.palettesOk) {
                e.playerPal = in.playerPal;
                e.pausePal = in.pausePal;
                e.introPal = in.introPal;
            }
            if (in.presentsOk && e.presentsOk && in.logo.tiles.size() == e.logo.tiles.size() &&
                in.presents.tiles.size() == e.presents.tiles.size()) {
                e.logo.tiles = in.logo.tiles;
                e.presents.tiles = in.presents.tiles;
                e.presentsPal = in.presentsPal;
                e.presentsPalAfter = in.presentsPalAfter;
                e.spriteX = in.spriteX;
                e.spriteY = in.spriteY;
                e.spriteTile = in.spriteTile;
            }
            if (in.completionOk && e.completionOk) {
                e.itemPoints = in.itemPoints;
                e.fullPoints = in.fullPoints;
            }
            if (in.cheatOk && e.cheatOk && !in.cheatSequence.empty() &&
                in.cheatSequence.size() <= static_cast<std::size_t>(e.cheatCapacity)) {
                e.cheatLives = in.cheatLives;
                e.cheatPotions = in.cheatPotions;
                e.cheatSequence = in.cheatSequence;
            }
            b.extras = std::move(e);
        }
        {
            // Objects (Tools > Edit objects): each group from the file when this ROM has it too.
            const ObjectEdits& in = b.objectEdits;
            ObjectEdits e = bank_.objectEdits;
            if (in.rangesOk && e.rangesOk)
                for (std::size_t i = 0; i < kMoverIds.size(); ++i)
                    if (isSpikeBall(kMoverIds[i])) e.ranges[i] = in.ranges[i];
            if (in.itemsOk && e.itemsOk && (e.mixOk || !in.mixesItems())) e.items = in.items;
            if (in.climbersOk && e.climbersOk) e.climbers = in.climbers;
            b.objectEdits = e;
        }
        // Also when this ROM's own table cannot be written.
        if (!b.teleporters.loaded || !bank_.teleporters.loaded) b.teleporters = bank_.teleporters;
        beginChange();
        bank_ = std::move(b);
    } catch (const std::exception& e) {
        if (error) *error = std::string("invalid rooms JSON: ") + e.what();
        return false;
    }
    return true;
}

void Document::clearAll() {
    bank_.clearAll();
    original_ = bank_;
    undo_.clear();
    redo_.clear();
    undoSinceGood_ = 0;
    goodRedo_.reset();
    coalescing_ = false;
    ++version_;
}

void Document::unshareRoom(int id) {
    if (bank_.aliasesOf(id).size() < 2) return;
    beginChange();
    const Room copy = bank_.room(id);
    bank_.rooms.push_back(copy);
    const int index = static_cast<int>(bank_.rooms.size()) - 1;
    bank_.idToRoom[static_cast<std::size_t>(id)] = index;
    bank_.layout.emplace_back(RoomChunk{index});
}

}  // namespace sol
