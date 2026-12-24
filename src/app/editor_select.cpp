// Selecting, moving, duplicating, deleting and reordering blocks and objects (one or many), room
// bounds, and resizing a room with things outside the new size.
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <string>

#include "app/editor_app.hpp"
#include "core/objects.hpp"
#include "core/triggers.hpp"
#include "imgui.h"

namespace sol {

// ---------------------------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------------------------

std::vector<EditorApp::Pick> EditorApp::selection() const {
    if (selected_.kind == Kind::None) return {};
    if (std::find(multi_.begin(), multi_.end(), selected_) != multi_.end()) return multi_;
    return {selected_};
}

bool EditorApp::isSelected(Pick p) const {
    if (p.kind == Kind::None) return false;
    const auto s = selection();
    return std::find(s.begin(), s.end(), p) != s.end();
}

void EditorApp::setSelection(std::vector<Pick> picks, Pick primary) {
    if (picks.empty()) {
        selected_ = {};
        multi_.clear();
        return;
    }
    if (std::find(picks.begin(), picks.end(), primary) == picks.end()) primary = picks.front();
    selected_ = primary;
    if (picks.size() > 1)
        multi_ = std::move(picks);
    else
        multi_.clear();
}

bool EditorApp::pickValid(Pick p) const {
    if (p.index < 0) return false;
    switch (p.kind) {
        case Kind::Block: return p.index < static_cast<int>(work_.blocks.size());
        case Kind::Special: return p.index < static_cast<int>(work_.specials.size());
        case Kind::Object: return p.index < static_cast<int>(work_.sprites.size());
        case Kind::Arrival:
            for (const auto& a : arrivals())
                if (a.entry == p.index && a.movable) return workTeleporters_.loaded;
            return false;
        default: return false;
    }
}

void EditorApp::validateSelection() {
    multi_.erase(std::remove_if(multi_.begin(), multi_.end(), [&](const Pick& p) { return !pickValid(p); }), multi_.end());
    if (!pickValid(selected_)) selected_ = {};
    if (multi_.size() < 2 || std::find(multi_.begin(), multi_.end(), selected_) == multi_.end()) multi_.clear();
}

void EditorApp::pickPos(Pick p, int& lo, int& hi, int& z) const {
    lo = hi = z = 0;
    if (!pickValid(p)) return;
    const auto i = static_cast<std::size_t>(p.index);
    if (p.kind == Kind::Arrival) {  // half blocks, like objects
        const TeleporterEntry& e = workTeleporters_.entries[i];
        lo = std::clamp((e.y - 8) / 8, 0, 15);
        hi = std::clamp((e.x - 8) / 8, 0, 15);
        z = std::max(0, (e.z - 8) / 8);
        return;
    }
    u8 xy = 0;
    if (p.kind == Kind::Object) {
        xy = work_.sprites[i].xy;
        z = work_.sprites[i].dirZ & 0x0F;
    } else if (p.kind == Kind::Block) {
        xy = work_.blocks[i].xy;
        z = work_.blocks[i].z;
    } else {
        xy = work_.specials[i].xy;
        z = work_.specials[i].z;
    }
    lo = xy & 0x0F;
    hi = xy >> 4;
}

void EditorApp::setPickPos(Pick p, int lo, int hi, int z) {
    if (!pickValid(p)) return;
    const auto i = static_cast<std::size_t>(p.index);
    if (p.kind == Kind::Arrival) {
        int lo0, hi0, z0;
        pickPos(p, lo0, hi0, z0);
        TeleporterEntry& e = workTeleporters_.entries[i];
        if (hi != hi0) e.x = static_cast<u8>(hi * 8 + 12);
        if (lo != lo0) e.y = static_cast<u8>(lo * 8 + 12);
        if (z != z0) e.z = static_cast<u8>(z * 8 + 8);
        return;
    }
    const u8 xy = static_cast<u8>((hi << 4) | lo);
    if (p.kind == Kind::Object) {
        work_.sprites[i].xy = xy;
        work_.sprites[i].dirZ = static_cast<u8>((work_.sprites[i].dirZ & 0xF0) | (z & 0x0F));
    } else if (p.kind == Kind::Block) {
        work_.blocks[i].xy = xy;
        work_.blocks[i].z = static_cast<u8>(z);
    } else {
        work_.specials[i].xy = xy;
        work_.specials[i].z = static_cast<u8>(z);
    }
}

// ---------------------------------------------------------------------------------------------
// Room bounds
// ---------------------------------------------------------------------------------------------

EditorApp::Bounds EditorApp::boundsFor(Kind k, u8 size) const {
    // Blocks: X (low nibble) < room depth d.y, Y (high nibble) < d.x. Objects use half-block steps,
    // and an object at 2n stands on block n (the original rooms never go further).
    const RoomDims d = iso_.dims(size);
    if (objectLike(k)) return {2 * (d.y - 1), 2 * (d.x - 1)};
    return {d.y - 1, d.x - 1};
}

bool EditorApp::inBounds(Kind k, int lo, int hi) const {
    if (lo < 0 || hi < 0 || lo > 15 || hi > 15) return false;
    if (allowOutOfBounds_) return true;
    const Bounds b = boundsFor(k, work_.size);
    return lo <= b.lo && hi <= b.hi;
}

int EditorApp::zMax(Kind k, int current) const {
    const int limit = k == Kind::Arrival ? kMaxArrivalZ : k == Kind::Object ? 15 : allowOutOfBounds_ ? 31 : k == Kind::Block ? kMaxBlockZ : kMaxSpecialZ;
    return std::max(limit, current);
}

int EditorApp::positionMax(Kind k, bool high, int current) const {
    if (allowOutOfBounds_) return 15;
    const Bounds b = boundsFor(k, work_.size);
    return std::max(high ? b.hi : b.lo, current);  // never forces a value that is already outside
}

EditorApp::OutOfBounds EditorApp::outOfBounds(const Room& r, u8 size) const {
    OutOfBounds o;
    const Bounds bb = boundsFor(Kind::Block, size), bo = boundsFor(Kind::Object, size);
    auto out = [](u8 xy, Bounds b) { return (xy & 0x0F) > b.lo || (xy >> 4) > b.hi; };
    for (std::size_t i = 0; i < r.blocks.size(); ++i)
        if (out(r.blocks[i].xy, bb)) o.blocks.push_back(static_cast<int>(i));
    for (std::size_t i = 0; i < r.specials.size(); ++i)
        if (out(r.specials[i].xy, bb)) o.specials.push_back(static_cast<int>(i));
    for (std::size_t i = 0; i < r.sprites.size(); ++i)
        if (!isTriggeredDetonator(r.sprites[i].id) && out(r.sprites[i].xy, bo)) o.sprites.push_back(static_cast<int>(i));
    for (const auto& a : arrivals()) {
        const TeleporterEntry& e = workTeleporters_.entries[static_cast<std::size_t>(a.entry)];
        if (a.movable && (e.x >= 16 * iso_.dims(size).x || e.y >= 16 * iso_.dims(size).y)) o.pairs.push_back(a.entry / 2);
    }
    // Side exits are 3 blocks wide: NE/SW run along the room's depth (d.y), NW/SE along d.x.
    for (ExitSide side : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
        const Exit& e = r.exits[static_cast<std::size_t>(side)];
        if (e.present && (e.position & 7) > exitAlongMax(size, side)) o.exits.push_back(side);
    }
    return o;
}

void EditorApp::applySize(u8 size) {
    work_.size = size;
    // Secondary floor bits that are now at the edge or outside would glitch.
    if (!showAllFloor() && work_.primaryFloor != work_.secondaryFloor) clearHiddenFloorBits(work_);
}

void EditorApp::requestResize(u8 size) {
    if (size == work_.size) return;
    if (outOfBounds(work_, size).empty()) {
        applySize(size);
        return;
    }
    pendingSize_ = size;
    openResizePopup_ = true;
}

void EditorApp::drawResizePopup() {
    if (openResizePopup_) {
        ImGui::OpenPopup("Resize room");
        openResizePopup_ = false;
    }
    if (!ImGui::BeginPopupModal("Resize room", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (pendingSize_ < 0) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const u8 size = static_cast<u8>(pendingSize_);
    const OutOfBounds o = outOfBounds(work_, size);
    const RoomDims d = iso_.dims(size);
    auto count = [](std::size_t n, const char* one, const char* many) {
        return std::to_string(n) + " " + (n == 1 ? one : many);
    };
    std::string what;
    auto add = [&](const std::string& s) { what += (what.empty() ? "" : ", ") + s; };
    if (!o.blocks.empty()) add(count(o.blocks.size(), "block", "blocks"));
    if (!o.specials.empty()) add(count(o.specials.size(), "special block", "special blocks"));
    if (!o.sprites.empty()) add(count(o.sprites.size(), "object", "objects"));
    if (!o.pairs.empty()) add(count(o.pairs.size(), "one-way teleporter arrival (Shadax)", "one-way teleporter arrivals (Shadax)"));
    if (!o.exits.empty()) {
        std::string sides;
        for (ExitSide s : o.exits) sides += std::string(sides.empty() ? "" : ", ") + exitSideName(s);
        add(count(o.exits.size(), "exit", "exits") + " (" + sides + ")");
    }
    ImGui::Text("At size $%02X (%d x %d) these would be outside the room:", size, d.x, d.y);
    ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "%s", what.c_str());
    ImGui::Spacing();
    ImGui::TextDisabled("Remove: deletes those blocks, special blocks, objects and teleporter pairs, and moves those exits\n"
                        "to \"along\" 0. Resize anyway: keeps everything where it is.");
    ImGui::Spacing();
    if (ImGui::Button("Remove and resize")) {
        auto erase = [](auto& list, std::vector<int> idx) {
            std::sort(idx.rbegin(), idx.rend());
            for (int i : idx) list.erase(list.begin() + i);
        };
        erase(work_.blocks, o.blocks);
        erase(work_.specials, o.specials);
        std::vector<int> pairs = o.pairs;
        std::sort(pairs.rbegin(), pairs.rend());
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
        for (int p : pairs) removeTeleporterPair(workTeleporters_, p);
        erase(work_.sprites, o.sprites);  // triggered detonators follow their detonator
        for (ExitSide s : o.exits) {
            u8& pos = work_.exits[static_cast<std::size_t>(s)].position;
            pos = static_cast<u8>(pos & ~7u);
        }
        applySize(size);
        setSelection({}, {});
        hovered_ = {};
        pendingSize_ = -1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Resize anyway")) {
        applySize(size);
        pendingSize_ = -1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        pendingSize_ = -1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------------------------
// Editing the selection (operates on work_; commitWork() records the undo step)
// ---------------------------------------------------------------------------------------------

bool EditorApp::moveSelection(int dlo, int dhi, int dz) {
    const auto sel = selection();
    if (sel.empty()) return false;
    // The whole selection moves by the same amount: limit it so nothing leaves the room
    // (things already outside may stay there).
    for (const Pick& p : sel) {
        int lo, hi, z;
        pickPos(p, lo, hi, z);
        const Bounds b = allowOutOfBounds_ ? Bounds{15, 15} : boundsFor(p.kind, work_.size);
        dlo = std::clamp(dlo, -lo, std::max(b.lo, lo) - lo);
        dhi = std::clamp(dhi, -hi, std::max(b.hi, hi) - hi);
        dz = std::clamp(dz, -z, zMax(p.kind, z) - z);
    }
    if (dlo == 0 && dhi == 0 && dz == 0) return false;
    for (const Pick& p : sel) {
        int lo, hi, z;
        pickPos(p, lo, hi, z);
        setPickPos(p, lo + dlo, hi + dhi, z + dz);
    }
    return true;
}

void EditorApp::deleteSelection() {
    auto sel = selection();
    std::vector<int> pairs;
    for (const Pick& p : sel)
        if (p.kind == Kind::Arrival) pairs.push_back(p.index / 2);
    std::sort(pairs.rbegin(), pairs.rend());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    for (int p : pairs) removeTeleporterPair(workTeleporters_, p);
    if (!pairs.empty()) setStatus("Shadax removed: so was his pair in the teleporter table.");
    std::sort(sel.begin(), sel.end(), [](const Pick& a, const Pick& b) { return a.index > b.index; });
    for (const Pick& p : sel) {
        if (p.kind == Kind::Block) work_.blocks.erase(work_.blocks.begin() + p.index);
        else if (p.kind == Kind::Special) work_.specials.erase(work_.specials.begin() + p.index);
        else if (p.kind == Kind::Object) work_.sprites.erase(work_.sprites.begin() + p.index);
    }
    setSelection({}, {});
    hovered_ = {};
}

void EditorApp::duplicateSelection() {
    auto sel = selection();
    sel.erase(std::remove_if(sel.begin(), sel.end(), [](const Pick& p) { return p.kind == Kind::Arrival; }), sel.end());
    if (sel.empty()) return;
    std::vector<Pick> copies;
    if (sel.front().kind == Kind::Object) {
        if (work_.sprites.size() + sel.size() > 3) {
            setStatus(sel.size() == 1 ? "A room can hold 3 objects." : "A room can hold 3 objects: no room for the copies.", true);
            return;
        }
        for (const Pick& p : sel) {
            std::string why;
            if (!objectIdAllowed(work_.sprites[static_cast<std::size_t>(p.index)].id, current_, -1, &why)) {
                setStatus(why, true);
                return;
            }
        }
        for (const Pick& p : sel) {
            Sprite copy = work_.sprites[static_cast<std::size_t>(p.index)];
            const int lo = copy.xy & 0x0F, hi = copy.xy >> 4;
            static const int kNextTo[4][2] = {{2, 0}, {-2, 0}, {0, 2}, {0, -2}};  // next to the original
            for (const auto& off : kNextTo)
                if (inBounds(Kind::Object, lo + off[0], hi + off[1])) {
                    copy.xy = static_cast<u8>(((hi + off[1]) << 4) | (lo + off[0]));
                    break;
                }
            work_.sprites.push_back(copy);
            copies.push_back({Kind::Object, static_cast<int>(work_.sprites.size()) - 1});
            noteObjectIdChange(copy.id, copies.back().index);
        }
    } else {
        // Blocks: the copies go right on top of the selection, keeping their layout: the lowest
        // free place above it where none of them lands in a block, a special block or an object
        // (a gap between the selection and a higher block is used if the copies fit in it).
        int minZ = 255, maxZ = 0;
        for (const Pick& p : sel) {
            int lo, hi, z;
            pickPos(p, lo, hi, z);
            minZ = std::min(minZ, z);
            maxZ = std::max(maxZ, z);
        }
        auto occupied = [&](u8 xy, int z) {
            for (const auto& b : work_.blocks)
                if (b.xy == xy && b.z == z && b.z < kVisualBlockZ) return true;
            for (const auto& b : work_.specials)
                if (b.xy == xy && b.z == z) return true;
            return false;
        };
        const int objectsBefore = objectBlockOverlaps(doc_.baseRom(), work_);
        int dz = maxZ - minZ + 1;
        for (;; ++dz) {
            bool tooHigh = false, fits = true;
            Room trial = work_;
            for (const Pick& p : sel) {
                int lo, hi, z;
                pickPos(p, lo, hi, z);
                const u8 xy = static_cast<u8>((hi << 4) | lo);
                if (z + dz > zMax(p.kind, 0)) tooHigh = true;
                else if (occupied(xy, z + dz)) fits = false;
                if (p.kind == Kind::Block) {
                    NormalBlock b = work_.blocks[static_cast<std::size_t>(p.index)];
                    b.z = static_cast<u8>(z + dz);
                    trial.blocks.push_back(b);
                } else {
                    SpecialBlock b = work_.specials[static_cast<std::size_t>(p.index)];
                    b.z = static_cast<u8>(z + dz);
                    trial.specials.push_back(b);
                }
            }
            if (tooHigh) {
                setStatus(sel.front().kind == Kind::Block ? "No room on top: that is too high for a block."
                                                          : "No room on top: that is too high for a special block.", true);
                return;
            }
            if (fits && objectBlockOverlaps(doc_.baseRom(), trial) <= objectsBefore) break;
        }
        for (const Pick& p : sel) {
            if (p.kind == Kind::Special && isTeleporter(work_.specials[static_cast<std::size_t>(p.index)])) {
                setStatus("Only one teleporter is allowed per room: it was not duplicated.", true);
                continue;
            }
            if (p.kind == Kind::Special) {
                const u8 type = work_.specials[static_cast<std::size_t>(p.index)].type;
                if (std::string why; !specialFits(work_, static_cast<int>(work_.specials.size()), type, &why)) {
                    setStatus("Special block not duplicated. " + why, true);
                    continue;
                }
            }
            if (p.kind == Kind::Block) {
                NormalBlock b = work_.blocks[static_cast<std::size_t>(p.index)];
                b.z = static_cast<u8>(std::min(31, b.z + dz));
                work_.blocks.push_back(b);
                copies.push_back({Kind::Block, static_cast<int>(work_.blocks.size()) - 1});
            } else {
                SpecialBlock b = work_.specials[static_cast<std::size_t>(p.index)];
                b.z = static_cast<u8>(std::min(31, b.z + dz));
                work_.specials.push_back(b);
                copies.push_back({Kind::Special, static_cast<int>(work_.specials.size()) - 1});
            }
        }
    }
    if (copies.empty()) return;
    const auto at = std::find(sel.begin(), sel.end(), selected_) - sel.begin();
    const Pick primary = copies[static_cast<std::size_t>(at < static_cast<std::ptrdiff_t>(copies.size()) ? at : 0)];
    setSelection(std::move(copies), primary);
}

bool EditorApp::canRotateSelection() const {
    const auto sel = selection();
    return std::any_of(sel.begin(), sel.end(), [&](const Pick& p) {
        return p.kind == Kind::Object && pickValid(p) &&
               objectInfo(doc_.baseRom(), work_.sprites[static_cast<std::size_t>(p.index)].id, doc_.bank().objectEdits).showDirection;
    });
}

void EditorApp::rotateSelection() {
    int turned = 0, dir = 0;
    for (const Pick& p : selection()) {
        if (p.kind != Kind::Object || !pickValid(p)) continue;
        Sprite& s = work_.sprites[static_cast<std::size_t>(p.index)];
        if (!objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits).showDirection) continue;
        dir = ((s.dirZ >> 4) + 1) & 3;
        s.dirZ = static_cast<u8>((s.dirZ & 0x0F) | (dir << 4));
        ++turned;
    }
    static const char* const kDirs[] = {"SE", "SW", "NW", "NE"};
    if (turned == 1) setStatus(std::string("Starting direction: ") + kDirs[dir]);
    else if (turned) setStatus("Rotated " + std::to_string(turned) + " objects.");
    else if (selected_.kind == Kind::Object) setStatus("Not rotated: the game does not use this object's direction.");
}

void EditorApp::reorderSelection(int delta) {
    const auto sel = selection();
    auto apply = [&](auto& list, Kind k) {
        const int n = static_cast<int>(list.size());
        std::vector<int> order(static_cast<std::size_t>(n));
        std::iota(order.begin(), order.end(), 0);
        std::vector<char> flag(static_cast<std::size_t>(n), 0);
        for (const Pick& p : sel)
            if (p.kind == k) flag[static_cast<std::size_t>(p.index)] = 1;
        auto swapAt = [&](int a, int b) {
            std::swap(list[static_cast<std::size_t>(a)], list[static_cast<std::size_t>(b)]);
            std::swap(flag[static_cast<std::size_t>(a)], flag[static_cast<std::size_t>(b)]);
            std::swap(order[static_cast<std::size_t>(a)], order[static_cast<std::size_t>(b)]);
        };
        // Each selected item moves one place unless the neighbour is selected too (or it is at the end).
        if (delta < 0) {
            for (int i = 1; i < n; ++i)
                if (flag[static_cast<std::size_t>(i)] && !flag[static_cast<std::size_t>(i - 1)]) swapAt(i, i - 1);
        } else {
            for (int i = n - 2; i >= 0; --i)
                if (flag[static_cast<std::size_t>(i)] && !flag[static_cast<std::size_t>(i + 1)]) swapAt(i, i + 1);
        }
        std::vector<int> newIndex(static_cast<std::size_t>(n));
        for (int pos = 0; pos < n; ++pos) newIndex[static_cast<std::size_t>(order[static_cast<std::size_t>(pos)])] = pos;
        auto fix = [&](Pick& p) {
            if (p.kind == k && p.index >= 0 && p.index < n) p.index = newIndex[static_cast<std::size_t>(p.index)];
        };
        fix(selected_);
        for (Pick& p : multi_) fix(p);
    };
    apply(work_.blocks, Kind::Block);
    apply(work_.specials, Kind::Special);
    apply(work_.sprites, Kind::Object);
    hovered_ = {};
}

}  // namespace sol
