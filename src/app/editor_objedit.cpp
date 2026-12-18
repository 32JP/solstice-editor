// Tools > Edit objects: spike ball heights, hats and potions, climber graphics (core/object_edits.hpp). Other objects
// cannot be edited.
#include <algorithm>
#include <cstdio>
#include <string>
#include <type_traits>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/object_edits.hpp"
#include "core/objects.hpp"
#include "core/original_defaults.hpp"
#include "imgui.h"

namespace sol {

namespace {

const ImVec4 kAmber(1, 0.8f, 0.3f, 1);
constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
constexpr float kPicScale = 2.f;
constexpr int kOriginalTopZ = 0x40;  // the highest Z an up/down mover reaches in the original game

// An object's picture in a table cell, on the black of the game's rooms.
void pictureCell(const Rom& rom, u8 id, const ObjectEdits& e, std::array<u8, 2> colours) {
    const int top = itemIndex(id) >= 0 ? 8 : 0;  // hats and potions leave the upper third empty
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(kObjectPicW * kPicScale, static_cast<float>(kObjectPicH - top) * kPicScale);
    ImGui::Dummy(size);
    if (!ImGui::IsItemVisible()) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), IM_COL32(0, 0, 0, 255));
    ui::objectPicture(dl, objectPicture(rom, objectFirstFrame(rom, id, e)), ImVec2(at.x, at.y - static_cast<float>(top) * kPicScale), kPicScale, colours, 1.f);
}

void idCell(u8 id) {
    ImGui::AlignTextToFramePadding();
    ImGui::Text("$%02X", id);
}

}  // namespace

// The colours a new placement of object `id` gets: the original game's, or those of what the ID was changed to.
std::array<u8, 2> EditorApp::newObjectColours(u8 id) const {
    const ObjectEdits& e = doc_.bank().objectEdits;
    if (const int i = itemIndex(id); i >= 0 && e.itemsOk) {
        const auto k = static_cast<std::size_t>(i);
        if (e.items[k] != originalObjectEdits().items[k]) return itemKindColours(e.items[k]);
    }
    return defaultObjectPalette(id);
}

void EditorApp::openObjectEditWindow(int tab) {
    showObjectEdits_ = true;
    objectEditTabRequest_ = tab;
}

void EditorApp::drawObjectEditWindow() {
    if (!showObjectEdits_) return;
    ui::firstUseWindow(ImVec2(240, 70), ImVec2(700, 680));
    if (!ImGui::Begin("Edit objects", &showObjectEdits_)) {
        ImGui::End();
        return;
    }
    RoomBank& bank = doc_.bank();
    ObjectEdits e = bank.objectEdits;
    const ObjectEdits& original = originalObjectEdits();
    const Rom& rom = doc_.baseRom();
    bool changed = false;
    int go = -1;

    auto tabFlags = [&](int i) { return objectEditTabRequest_ == i ? ImGuiTabItemFlags_SetSelected : 0; };
    auto unknownCode = [] {
        ui::textWrappedColored(kAmber, "This ROM's code for these objects differs from the original game, so they cannot be edited.");
    };
    // The rooms the object is in, each opens it; they wrap inside the column.
    auto roomsCell = [&](u8 id) {
        const auto rooms = roomsWithObject(id, current_, -1);
        if (rooms.empty()) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("not used");
            return;
        }
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (std::size_t i = 0; i < rooms.size(); ++i) {
            char b[16];
            std::snprintf(b, sizeof b, "$%02X", rooms[i]);
            const float w = ImGui::CalcTextSize(b).x + ImGui::GetStyle().FramePadding.x * 2;
            if (i && ImGui::GetItemRectMax().x + 4 + w <= right) ImGui::SameLine(0, 4);
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(b)) go = rooms[i];
            ImGui::PopID();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open room $%02X", rooms[i]);
        }
    };
    auto resetCell = [&](bool same) {
        ImGui::BeginDisabled(same);
        const bool hit = ImGui::Button("Reset");
        ImGui::EndDisabled();
        if (hit) changed = true;
        return hit;
    };
    auto picRow = [](u8 id) {
        ImGui::PushID(id);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
    };
    // Combo over the names of an enum.
    auto choice = [&](auto& value, int count, auto nameOf, auto allowed) {
        bool hit = false;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##kind", nameOf(value))) {
            using E = std::decay_t<decltype(value)>;
            for (int k = 0; k < count; ++k) {
                const E v = static_cast<E>(k);
                if (ImGui::Selectable(nameOf(v), v == value, allowed(v) ? 0 : ImGuiSelectableFlags_Disabled) && v != value) value = v, hit = true;
            }
            ImGui::EndCombo();
        }
        changed |= hit;
        return hit;
    };

    if (ImGui::BeginTabBar("objedittabs")) {
        // --- Spike balls
        if (ImGui::BeginTabItem("Spike balls", nullptr, tabFlags(0))) {
            if (!e.rangesOk) {
                unknownCode();
            } else {
                ui::textWrappedDisabled("The lowest and highest Z each moving spike ball goes between, in every room it is in. The floor is 8 and "
                                        "a block level is 8 high. Placed outside its range, a ball first moves into it.");
                bool high = false;
                if (ImGui::BeginTable("balls", 7, kTableFlags, ImVec2(0, ImGui::GetContentRegionAvail().y - 3 * ImGui::GetTextLineHeightWithSpacing()))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, kObjectPicW * kPicScale);
                    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 34);
                    ImGui::TableSetupColumn("Lowest Z", ImGuiTableColumnFlags_WidthFixed, 104);
                    ImGui::TableSetupColumn("Highest Z", ImGuiTableColumnFlags_WidthFixed, 104);
                    ImGui::TableSetupColumn("Moves", ImGuiTableColumnFlags_WidthFixed, 96);
                    ImGui::TableSetupColumn("Rooms", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 50);
                    ImGui::TableHeadersRow();
                    for (std::size_t i = 0; i < kMoverIds.size(); ++i) {
                        const u8 id = kMoverIds[i];
                        if (!isSpikeBall(id)) continue;
                        ZRange& r = e.ranges[i];
                        picRow(id);
                        pictureCell(rom, id, e, defaultObjectPalette(id));
                        ImGui::TableNextColumn();
                        idCell(id);
                        ImGui::TableNextColumn();
                        changed |= ui::intField("##low", r.bottom, kMinMoverZ, r.top - 1, 100);
                        ImGui::TableNextColumn();
                        changed |= ui::intField("##high", r.top, r.bottom + 1, kMaxMoverZ, 100);
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        const double blocks = (r.top - r.bottom) / 8.0;
                        ImGui::Text("%g %s", blocks, blocks == 1 ? "block" : "blocks");
                        ImGui::TableNextColumn();
                        roomsCell(id);
                        ImGui::TableNextColumn();
                        if (resetCell(r == original.ranges[i])) r = original.ranges[i];
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("Original: %d-%d", original.ranges[i].bottom, original.ranges[i].top);
                        high = high || r.top > kOriginalTopZ;
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                if (high)
                    ui::textWrappedColored(kAmber, "Nothing in the original game moves above Z %d: check in the rooms that the ball stays on the screen.",
                                           kOriginalTopZ);
            }
            ImGui::EndTabItem();
        }
        // --- Hats and potions
        if (ImGui::BeginTabItem("Hats & potions", nullptr, tabFlags(1))) {
            if (!e.itemsOk) {
                unknownCode();
            } else {
                std::array<int, kItemKinds> n{};
                for (ItemKind k : e.items) ++n[static_cast<std::size_t>(k)];
                ui::textWrappedDisabled("What each collectible gives, with its picture, its colours in the room and the screen shown when it is picked up. "
                                        "Each ID can be collected once per game.");
                ImGui::TextWrapped("Now: %d hats, %d green, %d yellow, %d purple and %d blue potions.", n[4], n[0], n[1], n[2], n[3]);
                ImGui::Checkbox("Give placed ones the new item's colours", &objectEditRecolour_);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Colours are part of each room's data. Off: the rooms keep the colours they have now.");
                if (!e.mixOk)
                    ui::textWrappedColored(kAmber, "This ROM's picture code differs from the original game, so hats can only stay hats and potions potions.");
                else if (e.mixesItems())
                    ui::textWrappedDisabled("With hats made into potions or the reverse, the ROM gets a small game fix (bank 2 $A592-$A5A7) that loads the right "
                                            "picture. It is taken out again when no ID needs it.");
                if (ImGui::BeginTable("items", 6, kTableFlags, ImVec2(0, 0))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, kObjectPicW * kPicScale);
                    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 34);
                    ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthFixed, 160);
                    ImGui::TableSetupColumn("Map label", ImGuiTableColumnFlags_WidthFixed, 72);
                    ImGui::TableSetupColumn("Rooms", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 50);
                    ImGui::TableHeadersRow();
                    for (int i = 0; i < kItemCount; ++i) {
                        const u8 id = itemId(i);
                        ItemKind& k = e.items[static_cast<std::size_t>(i)];
                        const ItemKind was = original.items[static_cast<std::size_t>(i)];
                        picRow(id);
                        pictureCell(rom, id, e, itemKindColours(k));
                        ImGui::TableNextColumn();
                        idCell(id);
                        ImGui::TableNextColumn();
                        bool other = choice(k, kItemKinds, itemKindName, [&](ItemKind v) { return e.mixOk || (v == ItemKind::Hat) == (i < 16); });
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(objectMapLabel(id, e).c_str());
                        ImGui::TableNextColumn();
                        roomsCell(id);
                        ImGui::TableNextColumn();
                        if (resetCell(k == was)) k = was, other = true;
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Original: %s", itemKindName(was));
                        if (other) recoloured_.push_back(id);
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }
        // --- Climbers
        if (ImGui::BeginTabItem("Climbers", nullptr, tabFlags(2))) {
            if (!e.climbersOk) {
                unknownCode();
            } else {
                ui::textWrappedDisabled("Whose graphics each wall climber uses. Its route stays: edit that in the room, with the climber selected. "
                                        "The game's climbing code has these four enemies only.");
                if (ImGui::BeginTable("climbers", 6, kTableFlags, ImVec2(0, 0))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, kObjectPicW * kPicScale);
                    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 34);
                    ImGui::TableSetupColumn("Graphics", ImGuiTableColumnFlags_WidthFixed, 160);
                    ImGui::TableSetupColumn("Route", ImGuiTableColumnFlags_WidthFixed, 72);
                    ImGui::TableSetupColumn("Rooms", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 50);
                    ImGui::TableHeadersRow();
                    for (int i = 0; i < kClimberCount; ++i) {
                        const u8 id = climberId(i);
                        ClimberLook& l = e.climbers[static_cast<std::size_t>(i)];
                        const ClimberLook was = original.climbers[static_cast<std::size_t>(i)];
                        picRow(id);
                        pictureCell(rom, id, e, defaultObjectPalette(id));
                        ImGui::TableNextColumn();
                        idCell(id);
                        ImGui::TableNextColumn();
                        choice(l, kClimberLooks, climberLookName, [](ClimberLook) { return true; });
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::Text("$%02X", i);
                        ImGui::TableNextColumn();
                        roomsCell(id);
                        ImGui::TableNextColumn();
                        if (resetCell(l == was)) l = was;
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Original: %s", climberLookName(was));
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        objectEditTabRequest_ = -1;
    }
    if (changed && !(e == bank.objectEdits)) {
        doc_.beginChange(ImGui::IsAnyItemActive() && ImGui::GetIO().WantTextInput);
        bank.objectEdits = e;
        if (objectEditRecolour_)
            for (u8 id : recoloured_) {
                // The current room's copy too, so that commitWork() finds nothing more to store.
                auto recolour = [&](Room& r) {
                    for (Sprite& s : r.sprites)
                        if (s.id == id) s.palette = newObjectColours(id);
                };
                for (Room& r : bank.rooms) recolour(r);
                recolour(work_);
            }
    }
    recoloured_.clear();
    ImGui::End();
    if (go >= 0) selectRoom(go);
}

}  // namespace sol
