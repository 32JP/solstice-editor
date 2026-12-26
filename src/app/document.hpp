#pragma once
// Editable state: the ROM the user opened, the room bank being edited, undo/redo history and
// the ROM image rebuilt from the current edits (used for rendering and saving).
#include <optional>
#include <string>
#include <vector>

#include "core/patches.hpp"
#include "core/roombank.hpp"

namespace sol {

class Document {
public:
    bool open(const std::string& path, std::string* error);
    // Opens a ROM that is already in memory (e.g. assembled from the disassembly); `path` is what
    // path() reports.
    bool open(Rom rom, const std::string& path, std::string* error);
    // Replaces the opened ROM with `rom` (the disassembly assembled again after its files changed).
    // Unsaved edits, undo history and the chosen game fixes are kept and are written over the new
    // ROM; without unsaved edits this is the same as opening it. A 128 KB `rom` is expanded again when
    // this document was expanded and not saved yet (the disassembly is still 128 KB until it is).
    bool rebase(Rom rom, std::string* error);
    // The edits were written somewhere else (the disassembly): no longer unsaved.
    void markSaved() { savedVersion_ = version_; }
    bool isOpen() const { return open_; }
    const std::string& path() const { return path_; }

    RoomBank& bank() { return bank_; }
    const RoomBank& bank() const { return bank_; }
    const Rom& baseRom() const { return base_; }
    const RoomBank& original() const { return original_; }  // as loaded, for "modified" markers
    bool roomModified(int id) const { return bank_.room(id) != original_.room(id); }

    // Call before changing bank(); records an undo step (unless coalescing a continuous edit).
    void beginChange(bool coalesce = false);
    void endCoalescing() { coalescing_ = false; }
    bool undo();
    bool redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }

    bool dirty() const { return version_ != savedVersion_; }
    unsigned version() const { return version_; }

    // Re-encodes the bank into a fresh copy of the base ROM. When the rooms do not fit and
    // unreferenced data can be dropped, it is dropped automatically (reported via `notice`).
    bool rebuild(std::string* error, std::string* notice);
    // After rebuild() failed: takes back every change since the last rebuild() that worked, with its undo steps (and
    // gives back the redo steps it dropped). `added` gets what did not fit in the room data space, e.g. "block" or
    // "2 blocks and exit"; empty when something else was wrong. False, and nothing changes, when no rebuild() has
    // worked since the ROM was opened or reassembled: those edits are not taken away.
    bool revertToLastBuilt(std::string* added);
    const Rom& builtRom() const { return built_; }
    std::vector<u8> builtPrg() const;
    std::size_t usedBytes() const { return bank_.usedBytes(); }

    bool saveRom(const std::string& path, std::string* error);
    bool exportJson(const std::string& path, std::string* error) const;
    bool importJson(const std::string& path, std::string* error);

    // Clears all room data (RoomBank::clearAll). Permanent: the undo history goes too, and the cleared
    // rooms become the "original" ones. The ROM file only changes when it is saved.
    void clearAll();

    // Gives room `id` its own copy of shared room data (e.g. $A2, which shares $00).
    void unshareRoom(int id);

    // Game-code patch "Stable tiles for key-locked exits" (core/patches.hpp).
    PatchState baseKeyExitPatch() const { return baseKeyExitPatch_; }
    bool keyExitPatchEnabled() const { return keyExitPatch_; }
    bool canEnableKeyExitPatch() const { return baseKeyExitPatch_ != PatchState::Conflict; }
    void enableKeyExitPatch();
    // Game-code patch "Special block check after the screen is back on" (core/patches.hpp). Optional
    // both ways: turning it off restores the original bytes when the ROM is saved.
    PatchState baseSpecialTimingPatch() const { return baseSpecialTimingPatch_; }
    bool specialTimingPatchEnabled() const { return specialTimingPatch_; }
    bool canToggleSpecialTimingPatch() const { return baseSpecialTimingPatch_ != PatchState::Conflict; }
    void setSpecialTimingPatch(bool on);
    // The opened ROM had the first version of that patch (it broke detonators); it is replaced
    // with the current one when the ROM is saved.
    bool upgradedSpecialTimingPatch() const { return upgradedSpecialTimingPatch_; }
    // Game-code patch "Keep items after a continue" (core/patches.hpp), Tools > Extras. Optional both ways, too.
    PatchState baseKeepItemsPatch() const { return baseKeepItemsPatch_; }
    bool keepItemsPatchEnabled() const { return keepItemsPatch_; }
    bool canToggleKeepItemsPatch() const { return baseKeepItemsPatch_ != PatchState::Conflict; }
    void setKeepItemsPatch(bool on);
    // Game-code patch "Show a completion rate of 100% and more" (core/patches.hpp), Tools > Extras. Optional both ways.
    PatchState baseCompletionRatePatch() const { return baseCompletionRatePatch_; }
    bool completionRatePatchEnabled() const { return completionRatePatch_; }
    bool canToggleCompletionRatePatch() const { return baseCompletionRatePatch_ != PatchState::Conflict; }
    void setCompletionRatePatch(bool on);
    // Game-code patch "Show rooms while they are built" (core/patches.hpp), Tools > Extras. Optional both ways, and only
    // for the expanded ROM: its code is in bank 5 and in the space the tables in bank 4 left.
    PatchState baseVisibleBuildPatch() const { return baseVisibleBuildPatch_; }
    bool visibleBuildPatchEnabled() const { return visibleBuildPatch_; }
    bool canToggleVisibleBuildPatch() const { return expanded() && baseVisibleBuildPatch_ != PatchState::Conflict; }
    void setVisibleBuildPatch(bool on);
    // The ROM rooms are built into: the opened ROM plus the enabled code patches.
    Rom buildBase() const;

    // The expanded 256 KB ROM (core/expand.hpp). Expanding is one-way and not undoable: the opened ROM gets banks
    // 4-7 and its tables move to bank 4; the room edits and their history are kept. Written when the ROM is saved
    // (or exported).
    bool expanded() const { return base_.expanded(); }
    bool expandRom(std::string* error);
    // The opened ROM was 256 KB from an earlier editor (tables still in banks 0 and 3, or the pictures still in bank
    // 3): upgradeExpandedRom() finished it on opening (an unsaved change).
    bool movedTablesOnOpen() const { return movedTablesOnOpen_; }

    // Objects left out of the cut-scene rooms on opening (RoomBank::dropCutsceneObjects). Not an unsaved change by
    // itself; the next save writes the rooms without them.
    int droppedCutsceneObjects() const { return droppedCutsceneObjects_; }

private:
    static constexpr std::size_t kMaxUndo = 300;
    bool open_ = false;
    std::string path_;
    Rom base_, built_;
    RoomBank bank_, original_;
    std::vector<RoomBank> undo_, redo_;
    bool coalescing_ = false;
    // The last state that could be built (revertToLastBuilt).
    std::optional<RoomBank> good_;
    unsigned goodVersion_ = 0;
    std::size_t undoSinceGood_ = 0;                  // undo steps recorded after it
    std::optional<std::vector<RoomBank>> goodRedo_;  // its redo steps, when a change dropped them
    void markBuilt();
    unsigned version_ = 0, savedVersion_ = 0;
    PatchState baseKeyExitPatch_ = PatchState::NotApplied;
    bool keyExitPatch_ = false;
    PatchState baseSpecialTimingPatch_ = PatchState::NotApplied;
    bool specialTimingPatch_ = false;
    bool upgradedSpecialTimingPatch_ = false;
    PatchState baseKeepItemsPatch_ = PatchState::NotApplied;
    bool keepItemsPatch_ = false;
    PatchState baseCompletionRatePatch_ = PatchState::NotApplied;
    bool completionRatePatch_ = false;
    PatchState baseVisibleBuildPatch_ = PatchState::NotApplied;  // Conflict also when the tables are not in bank 4
    bool visibleBuildPatch_ = false;
    void readVisibleBuildPatch();
    bool movedTablesOnOpen_ = false;
    int droppedCutsceneObjects_ = 0;
};

}  // namespace sol
