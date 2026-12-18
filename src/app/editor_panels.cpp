// Property panels. Everything here edits work_ (the current room's working copy).
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/editor_app.hpp"
#include "core/teleporters.hpp"
#include "app/widgets.hpp"
#include "core/names.hpp"
#include "core/objects.hpp"
#include "imgui.h"

namespace sol {

namespace {

constexpr float kLabelX = 130;

void label(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
    ImGui::SameLine(kLabelX);
}

const char* sizeName(u8 s) {
    static char buf[25][24];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < kRoomSizeCount; ++i) {
            const RoomDims d = roomDims(static_cast<u8>(i));
            std::snprintf(buf[i], sizeof buf[i], "%d x %d", d.x, d.y);
        }
        init = true;
    }
    return s < kRoomSizeCount ? buf[s] : "?";
}

bool flagBit(const char* text, u8& byte, u8 bit) {
    bool on = (byte & bit) != 0;
    if (!ImGui::Checkbox(text, &on)) return false;
    byte = static_cast<u8>(on ? (byte | bit) : (byte & ~bit));
    return true;
}

}  // namespace

void EditorApp::drawProperties() {
    ImGui::TextUnformatted(roomName(current_).c_str());
    if (inCutscene()) drawCutsceneNote();
    const auto aliases = doc_.bank().aliasesOf(current_);
    if (aliases.size() > 1) {
        ImGui::SameLine();
        std::string others;
        for (int a : aliases)
            if (a != current_) {
                char b[8];
                std::snprintf(b, sizeof b, " $%02X", a);
                others += b;
            }
        ui::textWrappedColored(ImVec4(1, 0.8f, 0.3f, 1), "shared with%s", others.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Edits here also change%s.", others.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Make independent")) {
            doc_.unshareRoom(current_);
            work_ = doc_.bank().room(current_);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Give this room ID its own copy of the data (uses extra bytes).");
    }
    drawProblems();

    if (!ImGui::BeginTabBar("propTabs")) return;
    const bool focusObjects = focusObjectsTab_;
    if (ImGui::BeginTabItem("Room")) {
        ImGui::BeginChild("roomtab");
        drawRoomTab();
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    char tab[40];
    std::snprintf(tab, sizeof tab, "Objects (%zu)###objs", work_.sprites.size());
    if (ImGui::BeginTabItem(tab, nullptr, focusObjectsTab_ ? ImGuiTabItemFlags_SetSelected : 0)) {
        ImGui::BeginChild("objtab");
        drawObjectsTab();
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (focusObjects) focusObjectsTab_ = false;
    std::snprintf(tab, sizeof tab, "Blocks (%zu)###blocks", work_.blocks.size());
    if (ImGui::BeginTabItem(tab, nullptr, focusTab_ == 2 ? ImGuiTabItemFlags_SetSelected : 0)) {
        drawBlocksTab();
        ImGui::EndTabItem();
    }
    std::snprintf(tab, sizeof tab, "Special (%zu)###specials", work_.specials.size());
    if (ImGui::BeginTabItem(tab, nullptr, focusTab_ == 3 ? ImGuiTabItemFlags_SetSelected : 0)) {
        drawSpecialsTab();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Tiles", nullptr, focusTab_ == 4 ? ImGuiTabItemFlags_SetSelected : 0)) {
        drawTilesTab();
        ImGui::EndTabItem();
    }
    focusTab_ = -1;
    ImGui::EndTabBar();
}

void EditorApp::drawCutsceneNote() {
    const bool intro = current_ == kIntroRoom;
    ui::textWrappedDisabled("The room of the %s cut-scene. The walls, floor, exits, blocks and special blocks can be edited; "
                            "nothing in it moves or reacts, and the characters are added by the cut-scene itself, which the "
                            "editor does not change.", intro ? "intro" : "ending");
    ui::textWrappedColored(ImVec4(1, 0.8f, 0.3f, 1), "The palette is shared: the intro and the ending use the same one.");
}

// The palette bytes of the two rooms' own data are never used: the cut-scenes load tbl_86D5_intro_ending_room_palette.
void EditorApp::drawCutscenePalette() {
    const GameExtras& e = doc_.bank().extras;
    if (!e.palettesOk) {
        ui::textWrappedColored(ImVec4(1, 0.6f, 0.3f, 1), "This ROM's code for the cut-scene palette is not the known one: it cannot be edited.");
        return;
    }
    Room p = work_;  // the palette tools edit a room's palette
    std::copy(e.introPal.begin() + 1, e.introPal.begin() + 4, p.palette.begin());
    const std::array<u8, 3> before = p.palette;
    ImGui::ColorButton("Backdrop (Tools > Extras)##bg", ui::nesColor(e.introPal[16]), ImGuiColorEditFlags_NoAlpha, ImVec2(20, 20));
    for (int i = 0; i < 3; ++i) {
        ImGui::SameLine();
        ImGui::PushID(i);
        ui::nesColorPicker("pal", p.palette[static_cast<std::size_t>(i)]);
        ImGui::PopID();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("$%02X $%02X $%02X", p.palette[0], p.palette[1], p.palette[2]);
    label("");
    drawPaletteTools(p);
    if (p.palette != before) {
        doc_.beginChange(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0));
        std::copy(p.palette.begin(), p.palette.end(), doc_.bank().extras.introPal.begin() + 1);
    }
    ui::textWrappedDisabled("Shared by the Intro and Ending rooms: a change here shows in both. It is in bank 0 "
                            "(tbl_86D5_intro_ending_room_palette); the palette in the room's own data is not used by the game. "
                            "The characters' colours are in the same table.");
    if (ImGui::SmallButton("Characters' colours...")) openExtrasWindow(1);
}

void EditorApp::drawProblems() {
    if (issues_.empty()) return;
    int errors = 0, warnings = 0;
    for (const auto& i : issues_) {
        if (i.level == LintIssue::Level::Error) ++errors;
        else if (i.level == LintIssue::Level::Warning) ++warnings;
    }
    char head[64];
    std::snprintf(head, sizeof head, "Checks: %d error(s), %d warning(s), %d note(s)###checks", errors, warnings,
                  static_cast<int>(issues_.size()) - errors - warnings);
    ImGui::PushStyleColor(ImGuiCol_Text, errors ? ImVec4(1, 0.4f, 0.4f, 1) : warnings ? ImVec4(1, 0.8f, 0.3f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1));
    const bool open = ImGui::CollapsingHeader(head, errors ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    ImGui::PopStyleColor();
    if (!open) return;
    for (const auto& i : issues_) {
        const ImVec4 col = i.level == LintIssue::Level::Error     ? ImVec4(1, 0.4f, 0.4f, 1)
                           : i.level == LintIssue::Level::Warning ? ImVec4(1, 0.8f, 0.3f, 1)
                                                                  : ImVec4(0.7f, 0.7f, 0.7f, 1);
        ImGui::PushStyleColor(ImGuiCol_Text, col);
        ImGui::Bullet();
        ImGui::TextWrapped("%s", i.text.c_str());
        ImGui::PopStyleColor();
    }
}

void EditorApp::drawRoomTab() {
    Room& r = work_;
    ImGui::SeparatorText("Base");
    label("Palette");
    if (inCutscene()) {
        drawCutscenePalette();
    } else {
        ImGui::ColorButton("Backdrop (fixed)##bg", ui::nesColor(render_.ok ? render_.ppu.palette[0] : 0x0F),
                           ImGuiColorEditFlags_NoAlpha, ImVec2(20, 20));
        for (int i = 0; i < 3; ++i) {
            ImGui::SameLine();
            ImGui::PushID(i);
            ui::nesColorPicker("pal", r.palette[static_cast<std::size_t>(i)]);
            ImGui::PopID();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("$%02X $%02X $%02X", r.palette[0], r.palette[1], r.palette[2]);
        label("");
        drawPaletteTools(r);
    }
    label("Size");
    u8 size = r.size;
    if (ui::namedCombo("##size", size, kRoomSizeCount, sizeName, 160)) requestResize(size);
    label("");
    if (ImGui::Checkbox("Allow blocks and objects outside the room", &allowOutOfBounds_)) saveSettings();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Off: blocks and objects can only be placed and moved inside the room's floor,\n"
                          "blocks up to Z 6 and special blocks up to Z 5.\n"
                          "Editor setting (all rooms); things already outside can still be moved back in.");

    const u8 oldPrimary = r.primaryFloor, oldSecondary = r.secondaryFloor;
    ImGui::SeparatorText("Walls");
    label("NW pattern");
    ui::bitRow("nwp", r.nwWallPattern, wallBitCount(r.size, false));
    label("NE pattern");
    ui::bitRow("nep", r.neWallPattern, wallBitCount(r.size, true));
    auto wallGfx = [&](const char* id, u8& v) {
        u8 base = static_cast<u8>(v & 0x7F);
        if (ui::namedCombo(id, base, 0x17, wallGraphicsName, 200)) v = static_cast<u8>((v & 0x80) | base);
        ImGui::SameLine();
        ImGui::PushID(id);
        bool plain = (v & 0x80) != 0;
        if (ImGui::Checkbox("plain", &plain)) v = static_cast<u8>(plain ? (v | 0x80) : (v & 0x7F));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bit 7: leave out the decoration overlay (windows, torches...)");
        ImGui::PopID();
    };
    label("NW graphics");
    wallGfx("##nwg", r.nwWallGraphics);
    label("NE graphics");
    wallGfx("##neg", r.neWallGraphics);
    {
        // The rooms this one's exits lead to: take their wall and floor graphics.
        bool any = false;
        for (int i = 0; i < kExitSideCount; ++i) {
            const Exit& e = r.exits[static_cast<std::size_t>(i)];
            if (!e.present || inCutscene() || e.destination >= RoomBankLayout::kRoomCount || e.destination == current_) continue;
            if (!any) {
                label("Copy from");
                any = true;
            } else {
                ImGui::SameLine();
            }
            const Room& from = doc_.bank().room(e.destination);
            ImGui::PushID("copygfx");  // the Exits section below uses PushID(i) + the same side names
            ImGui::PushID(i);
            if (ImGui::SmallButton(exitSideName(static_cast<ExitSide>(i)))) {
                r.nwWallGraphics = from.nwWallGraphics;
                r.neWallGraphics = from.neWallGraphics;
                // Only the graphics: this room keeps its own "active" floor bits (spikes, holes).
                r.primaryFloor = static_cast<u8>((r.primaryFloor & 0x80) | (from.primaryFloor & 0x7F));
                r.secondaryFloor = static_cast<u8>((r.secondaryFloor & 0x80) | (from.secondaryFloor & 0x7F));
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Copy the wall and floor graphics of room $%02X (through the %s exit):\n"
                                  "NW wall:  %s%s\nNE wall:  %s%s\nPrimary floor:  %s\nSecondary floor:  %s\n"
                                  "This room keeps its own floor \"active\" bits.",
                                  e.destination, exitSideName(static_cast<ExitSide>(i)), wallGraphicsName(from.nwWallGraphics),
                                  (from.nwWallGraphics & 0x80) ? " (plain)" : "", wallGraphicsName(from.neWallGraphics),
                                  (from.neWallGraphics & 0x80) ? " (plain)" : "", floorGraphicsName(from.primaryFloor),
                                  floorGraphicsName(from.secondaryFloor));
            ImGui::PopID();
            ImGui::PopID();
        }
    }

    ImGui::SeparatorText("Floor");
    auto floorGfx = [&](const char* id, u8& v) {
        u8 base = static_cast<u8>(v & 0x7F);
        if (ui::namedCombo(id, base, 0x0C, floorGraphicsName, 200)) v = static_cast<u8>((v & 0x80) | base);
        ImGui::SameLine();
        ImGui::PushID(id);
        bool live = (v & 0x80) != 0;
        if (ImGui::Checkbox("active", &live)) v = static_cast<u8>(live ? (v | 0x80) : (v & 0x7F));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bit 7: the floor interacts with the player (spikes kill, holes drop through an exit)");
        ImGui::PopID();
    };
    label("Primary");
    floorGfx("##pf", r.primaryFloor);
    label("Secondary");
    floorGfx("##sf", r.secondaryFloor);
    ImGui::TextDisabled("Secondary floor rows (checked = secondary):");
    bool showAll = showAllFloor();
    const RoomDims dims = roomDims(r.size);
    bool rowsChanged = false;
    for (int i = 0; i < (showAll ? 7 : dims.y); ++i) {
        char l[16], id[8];
        std::snprintf(l, sizeof l, "Row %d", i + 1);
        std::snprintf(id, sizeof id, "row%d", i);
        label(l);
        rowsChanged |= ui::bitRow(id, r.secondaryRows[static_cast<std::size_t>(i)], showAll ? 8 : dims.x,
                                  showAll ? u8{0xFF} : floorRowMask(r.size, i));
    }
    // With two different floors, edits also clear bits the game cannot draw (edges, outside the room).
    if (!showAll && r.primaryFloor != r.secondaryFloor &&
        (rowsChanged || r.primaryFloor != oldPrimary || r.secondaryFloor != oldSecondary))
        clearHiddenFloorBits(r);
    if (ImGui::Checkbox("Show all rows and bits", &showAll)) {
        showAllFloorBits_ = showAll;
        floorOverride_ = false;
        saveSettings();
    }
    ImGui::PushTextWrapPos(0);
    if (showAll) {
        ImGui::TextDisabled("Bits outside the room are never drawn. The game cannot draw secondary tiles at the edges of the "
                            "room without visual glitches: there the floor can look like the primary tile but behave like "
                            "the secondary one (e.g. it looks like spikes but is safe).");
        if (floorOverride_)
            ImGui::TextDisabled("On by default here: the original room $E5 has bits set outside its floor. They are "
                                "harmless and are left as they are.");
    } else if (r.primaryFloor != r.secondaryFloor && hasHiddenFloorBits(r)) {
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Secondary bits are set at the edges or outside the room.");
        if (ImGui::SmallButton("Clear them")) clearHiddenFloorBits(r);
    }
    ImGui::PopTextWrapPos();

    drawExitsSection();

    ImGui::SeparatorText("Clipboard");
    if (ImGui::Button("Copy room")) copyRoomToClipboard();
    ImGui::SameLine();
    if (ImGui::Button("Paste over this room")) pasteRoomFromClipboard();
    ImGui::SameLine();
    if (ImGui::Button("Revert to original")) work_ = doc_.original().room(current_);
}

void EditorApp::drawExitsSection() {
    Room& r = work_;
    ImGui::SeparatorText("Exits");
    for (int i = 0; i < kExitSideCount; ++i) {
        Exit& e = r.exits[static_cast<std::size_t>(i)];
        const auto side = static_cast<ExitSide>(i);
        const bool vertical = side == ExitSide::Hole || side == ExitSide::Ceiling;
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        const bool switched = ImGui::Checkbox(exitSideName(side), &e.present);
        if (switched && e.present && inCutscene()) e.destination = kEndingRoom;  // as the original ones; not used
        if (switched && e.present && !vertical)  // bring an old position inside
            e.position = static_cast<u8>((std::min(e.position >> 3, kMaxExitZ) << 3) |
                                         std::min(e.position & 7, exitAlongMax(r.size, side)));
        const u8 exitBit = side == ExitSide::NW ? kExitBitNW : side == ExitSide::NE ? kExitBitNE
                         : side == ExitSide::SE ? kExitBitSE : side == ExitSide::SW ? kExitBitSW : 0;
        if (e.present) {
            if (!inCutscene()) {
                ImGui::SameLine(90);
                ImGui::TextDisabled("to $");
                ImGui::SameLine(0, 0);
                ui::hexByte("##dest", e.destination, 30);
                ImGui::SameLine();
                if (e.destination < RoomBankLayout::kRoomCount) {
                    if (ImGui::SmallButton("Go")) selectRoom(e.destination);
                } else if (e.destination == kEndingRoom) {
                    if (ImGui::SmallButton("Ending")) selectRoom(kEndingRoom);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Entering $FE starts the ending. Opens its room.");
                }
            }
            if (!vertical) {  // hole/ceiling: the position byte is always $00 and has no effect
                ImGui::SameLine(220);
                u8 z = static_cast<u8>(e.position >> 3), off = static_cast<u8>(e.position & 7);
                ImGui::TextDisabled("Z");
                ImGui::SameLine();
                bool ch = ui::intField("##ez", z, 0, std::max<int>(kMaxExitZ, z), 70);
                ImGui::SameLine();
                ImGui::TextDisabled("along");
                ImGui::SameLine();
                ch |= ui::intField("##eo", off, 0, std::max<int>(exitAlongMax(r.size, side), off), 70);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Offset along the wall (0-%d at this room size)", exitAlongMax(r.size, side));
                if (ch) e.position = static_cast<u8>((z << 3) | off);
            }
            if (exitBit && !inCutscene()) drawExitTriggerNote(exitBit);
        }
        ImGui::PopID();
    }
    if (inCutscene()) {
        ui::textWrappedDisabled("Only how the openings look: nobody leaves through them, so they have no destinations and no "
                                "key/detonator rules.");
        return;
    }
    // Teleporter (bank 0 tbl_9564_teleporter_pairs): only shown when the room has a teleporter block.
    if (hasTeleporter()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("teleporter");
        ImGui::SameLine(90);
        if (const auto t = teleporterDestination(doc_.bank().teleporters.entries, current_)) {
            ImGui::TextDisabled("to $");
            ImGui::SameLine(0, 0);
            ImGui::Text("%02X", t->room);
            ImGui::SameLine();
            if (teleporterOneWay(doc_.bank(), doc_.bank().teleporters, current_)) {
                ImGui::TextDisabled("(one-way)");
                ImGui::SameLine();
            }
            if (t->room < RoomBankLayout::kRoomCount && ImGui::SmallButton("Go##tele")) selectRoom(t->room);
            ImGui::SameLine(250);
            ImGui::TextDisabled("arrive X %d Y %d Z %d", t->x, t->y, t->z);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("From the teleporter table (bank 0 tbl_9564_teleporter_pairs): pairs of rooms that teleport to each other.\n"
                                  "Game coordinates of where Shadax appears in room $%02X.", t->room);
        } else {
            ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "not in the teleporter table: does nothing");
        }
        if (ImGui::Button("Teleporter table...")) showTeleporters_ = true;
    }
    if (r.exits[static_cast<std::size_t>(ExitSide::Hole)].present &&
        (r.primaryFloor & 0x7F) != 0x0A && (r.secondaryFloor & 0x7F) != 0x0A)
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "A hole exit needs hole floor tiles ($8A).");
    drawExitTriggersSection();
}

void EditorApp::drawObjectsTab() {
    Room& r = work_;
    if (inCutscene()) {
        ui::textWrappedDisabled("No objects here: the game hides a cut-scene room's own objects and adds the characters itself, "
                                "so objects, object rules and exit rules are not available.");
        if (const int n = doc_.droppedCutsceneObjects(); n > 0 && current_ == kEndingRoom)
            ui::textWrappedDisabled("The opened ROM's ending room has %d objects left over from room $E2. The game never shows "
                                    "them; they are left out (%d bytes less) when you save.", n, n * 5);
        return;
    }
    static const char* const kDirNames[] = {"SE (down-right)", "SW (down-left)", "NW (up-left)", "NE (up-right)"};
    int remove = -1;
    for (std::size_t i = 0; i < r.sprites.size(); ++i) {
        Sprite& s = r.sprites[i];
        const int idx = static_cast<int>(i);
        ImGui::PushID(idx);
        if (objectHiddenInEditor(idx)) {
            // Triggered detonator: kept in step with its detonator, nothing to edit.
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Object %d: $%02X triggered detonator. Follows its detonator, not drawn.", idx + 1, s.id);
            ImGui::PopTextWrapPos();
            drawObjectTriggerNote(idx);
            ImGui::Spacing();
            ImGui::PopID();
            continue;
        }
        const bool sel = selected_ == Pick{Kind::Object, idx};
        char head[48];
        std::snprintf(head, sizeof head, "Object %d", idx + 1);
        if (ImGui::Selectable(head, sel)) {
            setTool(Tool::SelectObjects);
            selected_ = {Kind::Object, idx};
        }
        if (ImGui::IsItemHovered()) hovered_ = {Kind::Object, idx};
        ImGui::Separator();

        label("Object");
        const u8 before = s.id;
        if (objectIdCombo("##id", s.id, idx, 270) && s.id != before) noteObjectIdChange(s.id, idx);
        if (!objectPlaceable(s.id))
            ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "This ID is not usable (crashes or glitches the game).");
        const ObjectInfo info = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits);
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", objectName(s.id, doc_.bank().objectEdits).c_str());
        ImGui::PopTextWrapPos();
        drawObjectTriggerNote(idx);

        label("Position");
        ui::nibble("X##x", s.xy, false, positionMax(Kind::Object, false, s.xy & 0x0F), 64);
        ImGui::SameLine();
        ui::nibble("Y##y", s.xy, true, positionMax(Kind::Object, true, s.xy >> 4), 64);
        ImGui::SameLine();
        ui::nibble("Z##z", s.dirZ, false, 15, 64);
        ImGui::TextDisabled("    X/Y in half blocks, Z in block levels");
        label("Direction");
        u8 dir = static_cast<u8>((s.dirZ >> 4) & 3);
        ImGui::SetNextItemWidth(170);
        if (ImGui::BeginCombo("##dir", kDirNames[dir])) {
            for (u8 k = 0; k < 4; ++k)
                if (ImGui::Selectable(kDirNames[k], k == dir)) s.dirZ = static_cast<u8>((s.dirZ & 0x0F) | (k << 4));
            ImGui::EndCombo();
        }
        if ((s.dirZ >> 4) > 3) {
            ImGui::SameLine();
            ImGui::TextDisabled("(raw $%X)", s.dirZ >> 4);
        }
        label("Palette");
        ui::nesColorPicker("p1", s.palette[0]);
        ImGui::SameLine();
        ui::nesColorPicker("p2", s.palette[1]);
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) remove = idx;

        if (info.unique == ObjUnique::Credit) {
            const CreditCheckpoint& c = doc_.bank().credits[static_cast<std::size_t>(info.creditIndex)];
            ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "Checkpoint: room $%02X, X $%02X, Y $%02X, Z $%02X", c.room, c.x, c.y, c.z);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Where Shadax restarts after using this credit (bank 0 tbl_9674_credit_checkpoints).\n"
                                  "Kept in step with the credit's position automatically.");
        } else if (info.move == ObjMove::Climber) {
            drawRoutePanel(s, idx);
        } else if (info.move == ObjMove::UpDown) {
            ui::textWrappedDisabled("Moves between Z %d and %d (floor = 8, 8 per block level).", info.zBottom, info.zTop);
        }
        {
            const int editTab = isSpikeBall(s.id) ? 0 : itemIndex(s.id) >= 0 ? 1 : climberIndex(s.id) >= 0 ? 2 : -1;
            if (editTab >= 0) {
                if (ImGui::SmallButton(editTab == 0 ? "Change its heights..." : editTab == 1 ? "Change the item..." : "Change its graphics...")) openObjectEditWindow(editTab);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tools > Edit objects: changes this ID in every room.");
            }
        }
        ImGui::Spacing();
        ImGui::PopID();
    }
    if (remove >= 0) {
        r.sprites.erase(r.sprites.begin() + remove);
        selected_ = hovered_ = {};
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(r.sprites.size() >= 3);
    if (ImGui::Button("Add object...")) setTool(Tool::AddObject);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Switches to the Add object tool (J): pick the object, then click in the room.");
    if (r.sprites.size() >= 3) {
        ImGui::SameLine();
        ImGui::TextDisabled("(3 objects is the maximum)");
    }
    drawArrivalsSection();
    drawObjectTriggersSection();
}

void EditorApp::drawBlocksTab() {
    Room& r = work_;
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Draw order: first = bottom layer. Click a row or a block on the canvas.");
    ImGui::PopTextWrapPos();
    const float tableH = ImGui::GetContentRegionAvail().y * 0.5f;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                                  ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("blocks", 6, flags, ImVec2(0, tableH))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* h : {"#", "Graphics", "X", "Y", "Z", "Tiles"}) ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        for (int i = 0; i < static_cast<int>(r.blocks.size()); ++i) {
            const auto& b = r.blocks[static_cast<std::size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char l[16];
            std::snprintf(l, sizeof l, "%d", i + 1);
            const Pick me{Kind::Block, i};
            if (ImGui::Selectable(l, selected_ == me, ImGuiSelectableFlags_SpanAllColumns)) selected_ = me;
            if (ImGui::IsItemHovered()) hovered_ = me;
            ImGui::TableNextColumn();
            ImGui::Text("$%02X %s", b.graphics, blockGraphicsName(b.graphics));
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.xy & 0x0F);
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.xy >> 4);
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.z);
            ImGui::TableNextColumn();
            ImGui::Text("%s", b.isAuto() ? "auto" : "manual");
        }
        ImGui::EndTable();
    }

    if (selected_.kind != Kind::Block) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Select a block to edit it. Use the Add block tool (B) to place new ones.");
        ImGui::PopTextWrapPos();
        return;
    }
    NormalBlock& b = r.blocks[static_cast<std::size_t>(selected_.index)];
    ImGui::SeparatorText(("Block " + std::to_string(selected_.index + 1)).c_str());
    label("Graphics");
    ui::namedCombo("##g", b.graphics, 0x12, blockGraphicsName, 220);
    label("Position");
    ui::nibble("X##x", b.xy, false, positionMax(Kind::Block, false, b.xy & 0x0F));
    ImGui::SameLine();
    ui::nibble("Y##y", b.xy, true, positionMax(Kind::Block, true, b.xy >> 4));
    ImGui::SameLine();
    ui::intField("Z##z", b.z, 0, zMax(Kind::Block, b.z));
    if (b.z >= kMaxBlockZ) {
        ImGui::PushTextWrapPos(0);
        if (b.z == kMaxBlockZ)
            ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "At Z 6 this block can only be interacted with from the sides and "
                                                         "the bottom; jumping on top of it is impossible.");
        else if (b.z >= kVisualBlockZ)
            ImGui::TextDisabled("Z 64 and above: the block is drawn 64 lower, and its collision is not the normal one (the game reads past its height table). Original room $C0 uses this.");
        else
            ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Above Z 6 a block has no collision.");
        ImGui::PopTextWrapPos();
    }
    label("Tiles");
    bool autoTiles = b.isAuto();
    if (ImGui::Checkbox("automatic", &autoTiles)) {
        b.tileMode = static_cast<u8>(autoTiles ? (b.tileMode | 0x80) : (b.tileMode & 0x7F));
        if (!autoTiles) b.tiles.fill(0);  // 0 = let the game pick; filled in on the next render
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Automatic: the game builds new tiles for every cell of this block (uses up CHR tiles quickly).\n"
                          "Manual: fixed tile numbers that let identical tiles be shared between blocks.");
    if (!b.isAuto()) {
        ImGui::TextDisabled("Manual tile numbers (0 = let the game pick):");
        ui::tileGrid("tiles", b.tiles);
        if (ImGui::Button("Pick tiles automatically")) b.tiles.fill(0);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Let the game build this block's tiles, reusing identical tiles that already exist.\n"
                              "Use this after moving the block or changing what is behind it.");
        ImGui::SameLine();
        ImGui::TextDisabled("(%d tiles in use for blocks)", render_.blockTilesUsed());
    }
    if (ImGui::Button("Duplicate on top")) duplicateSelection();
    ImGui::SameLine();
    if (ImGui::Button("Earlier")) reorderSelection(-1);
    ImGui::SameLine();
    if (ImGui::Button("Later")) reorderSelection(1);
    ImGui::SameLine();
    if (ImGui::Button("Delete")) deleteSelection();
}

void EditorApp::stepSpecialTests() {
    if (specialTestNext_ < 0) return;
    // Stop when the room changed or another room was opened.
    if (!specialTestsValid() || specialTestNext_ >= static_cast<int>(specialTestRoom_.specials.size())) {
        if (specialTestNext_ < static_cast<int>(specialTestRoom_.specials.size())) setStatus("Emulator test stopped: the room changed.");
        specialTestNext_ = -1;
        return;
    }
    const std::size_t i = static_cast<std::size_t>(specialTestNext_++);
    const SpecialBlock& b = specialTestRoom_.specials[i];
    const int t = b.type & 7;
    // Escalators and spikes: Shadax stays on them. Other types change when touched (or send him away).
    if (!b.hasExtraTiles() && (t <= kSpecialEscalatorNE || t == kSpecialSpikes))
        specialTests_[i] = renderer_.testSpecialBlock(specialTestRoomId_, specialTestPrg_, b.xy >> 4, b.xy & 0x0F, b.z);
    specialTested_[i] = true;
    if (specialTestNext_ >= static_cast<int>(specialTestRoom_.specials.size())) {
        specialTestNext_ = -1;
        int bad = 0;
        for (const auto& r : specialTests_) bad += r.late > 0;
        setStatus(bad ? std::to_string(bad) + " special block(s) make the room shake when Shadax stands on them (Special tab)."
                      : "Emulator test: no special block makes the room shake.",
                  bad > 0);
    }
}

void EditorApp::drawSpecialsTab() {
    Room& r = work_;
    {
        // What the game's per-frame special block check can keep track of (core/room.hpp).
        const SpecialUsage u = specialUsage(r);
        const ImVec4 bad(1, 0.4f, 0.4f, 1), ok = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        ImGui::TextColored(u.firstUnchecked >= 0 ? bad : ok, "Data %d / %d", r.specials.empty() ? 0 : u.bytes + 1, kSpecialScanLastByte + 1);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Bytes of special block data up to the last block's type byte. The game's check reads at most %d:\n"
                              "16 bytes per block, 40 per disappearing block (so at most 16 blocks, fewer with\n"
                              "disappearing ones). Blocks past that are never found and act as plain solid blocks.\n"
                              "Only the last block's own size does not count: put disappearing blocks last.",
                              kSpecialScanLastByte + 1);
        ImGui::SameLine(0, 16);
        ImGui::TextColored(u.disappearing > kMaxDisappearing ? bad : ok, "Disappearing %d / %d", u.disappearing, kMaxDisappearing);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game keeps one bit per disappearing block ($079B): an 8th never disappears.");
        ImGui::SameLine(0, 16);
        ImGui::TextColored(u.appearing > kMaxAppearing ? bad : ok, "Appearing %d / %d", u.appearing, kMaxAppearing);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The game keeps one bit per appearing block ($0780) for 7 of them; an 8th still appears (again on\n"
                              "every touch), but the green potion's reveal stops there, so a 9th never appears.");
    }
    {
        // Speed: the check for Shadax runs with rendering off below the room and stops at his block.
        const bool testing = specialTestNext_ >= 0;
        ImGui::BeginDisabled(testing || r.specials.empty() || !renderer_.ready() || inCutscene());
        if (ImGui::SmallButton(testing ? "Testing..." : "Test in the emulator")) {
            specialTestRoom_ = work_;
            specialTestRoomId_ = current_;
            specialTestPrg_ = doc_.builtPrg();
            specialTests_.assign(r.specials.size(), {});
            specialTested_.assign(r.specials.size(), false);
            specialTestNext_ = 0;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Plays the room with Shadax standing on each escalator and spike block (objects cannot kill\n"
                              "him) and checks whether the game finishes its work below the room in time. When it does\n"
                              "not, the room shakes, the game slows down and sprites break up.\n"
                              "Each block before his one in the list costs time there: escalators and spikes late in the\n"
                              "list are the usual cause. Dying on such a block (touching an enemy) costs even more.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Escalators and spikes first")) {
            Room sorted = work_;
            const std::vector<int> moved = sortSpecialsForSpeed(sorted);
            if (moved.empty()) {
                setStatus("The special blocks are already in that order.");
            } else {
                work_ = sorted;
                if (selected_.kind == Kind::Special && selected_.index >= 0 && selected_.index < static_cast<int>(moved.size()))
                    selected_.index = moved[static_cast<std::size_t>(selected_.index)];
                hovered_ = {};
                setStatus("Special blocks reordered: escalators, spikes, teleporter, appearing, other, disappearing. "
                          "Check the room: where blocks overlap, the later one is drawn over the earlier one.");
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Moves escalators and spikes to the start of the list and disappearing blocks to the end.\n"
                              "The game's check stops at the block Shadax stands on, so blocks early in the list cost\n"
                              "the least time (each block before his one costs about 115 CPU cycles while the screen\n"
                              "waits). Disappearing blocks last also leave the most room in the 256 bytes.\n"
                              "Blocks are drawn in list order: check overlapping blocks afterwards (Ctrl+Z undoes).");
        if (specialTestsValid() && specialTestNext_ < 0 && !specialTests_.empty()) {
            int bad = 0, tested = 0;
            for (std::size_t i = 0; i < specialTests_.size(); ++i)
                if (specialTested_[i]) ++tested, bad += specialTests_[i].late > 0;
            ImGui::SameLine();
            if (bad) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%d of %d shake", bad, tested);
            else ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "%d tested: OK", tested);
            if (bad && !doc_.specialTimingPatchEnabled() && doc_.canToggleSpecialTimingPatch()) {
                if (ImGui::SmallButton("Turn on the game fix")) {
                    doc_.setSpecialTimingPatch(true);
                    specialTestRoomId_ = -1;  // test again with it
                    setStatus("Game fix on (Edit > Game fixes): the special block check runs after the screen is back on.");
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Edit > Game fixes > \"%s\": changes the order of the game's work below the room so this\n"
                                      "cannot happen (bank 0 $8931-$8969, saved with the ROM; can be turned off again).",
                                      specialTimingPatch().title);
            }
        } else if (const int late = firstLateSpecial(r, 10); late >= 0 && !testing && !doc_.specialTimingPatchEnabled()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "(!)");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Special block %d is an escalator or spike with 10 or more blocks before it in the list.\n"
                                  "Standing on it may make the room shake: test it, or put escalators and spikes first.",
                                  late + 1);
        }
    }
    const bool showTests = specialTestsValid() && !specialTests_.empty();
    const float tableH = ImGui::GetContentRegionAvail().y * 0.35f;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                                  ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("specials", showTests ? 6 : 5, flags, ImVec2(0, tableH))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* h : {"#", "Type", "X", "Y", "Z"}) ImGui::TableSetupColumn(h);
        if (showTests) ImGui::TableSetupColumn("Emulator");
        ImGui::TableHeadersRow();
        for (int i = 0; i < static_cast<int>(r.specials.size()); ++i) {
            const auto& b = r.specials[static_cast<std::size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char l[16];
            std::snprintf(l, sizeof l, "%d", i + 1);
            const Pick me{Kind::Special, i};
            if (ImGui::Selectable(l, selected_ == me, ImGuiSelectableFlags_SpanAllColumns)) selected_ = me;
            if (ImGui::IsItemHovered()) hovered_ = me;
            ImGui::TableNextColumn();
            if (const int unchecked = specialUsage(r).firstUnchecked; unchecked >= 0 && i >= unchecked)
                ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s (acts solid)", specialTypeName(b.type));
            else
                ImGui::Text("%s%s", specialTypeName(b.type), (b.type & 0x40) ? " [+$40]" : "");
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.xy & 0x0F);
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.xy >> 4);
            ImGui::TableNextColumn();
            ImGui::Text("%d", b.z);
            if (showTests) {
                ImGui::TableNextColumn();
                const std::size_t k = static_cast<std::size_t>(i);
                if (k < specialTested_.size() && specialTested_[k]) {
                    const auto& t = specialTests_[k];
                    if (!t.ok) ImGui::TextDisabled("-");
                    else if (t.late) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "shakes %d%%", std::min(100, 100 * t.late / t.passes));
                    else ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "OK");
                    if (ImGui::IsItemHovered() && t.ok)
                        ImGui::SetTooltip("Rendering off below the room for up to %d CPU cycles (from line %d);\n"
                                          "it came back on too late in %d of %d main-loop passes.%s",
                                          t.worstCycles, t.splitLine, t.late, t.passes, t.stayed ? "" : "\nShadax left the room during the test.");
                } else if (k < specialTested_.size() && specialTestNext_ >= 0) {
                    ImGui::TextDisabled("...");
                } else {
                    ImGui::TextDisabled("-");
                }
            }
        }
        ImGui::EndTable();
    }

    if (selected_.kind != Kind::Special) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Select a special block to edit it. Use the Add special tool (N) to place new ones.");
        ImGui::PopTextWrapPos();
        return;
    }
    SpecialBlock& b = r.specials[static_cast<std::size_t>(selected_.index)];
    ImGui::BeginChild("specialedit");
    ImGui::SeparatorText(("Special block " + std::to_string(selected_.index + 1)).c_str());
    label("Type");
    u8 type = static_cast<u8>(b.type & 0x07);
    const int index = selected_.index;
    const u8 typeFlags = static_cast<u8>(b.type & 0xF8);
    // Object priority ($40) only for escalators, spikes and teleporters: dropped when the type changes to another.
    auto withFlags = [&](int t) {
        const u8 v = static_cast<u8>(typeFlags | t);
        return specialAllowsObjectPriority(v) ? v : static_cast<u8>(v & ~kSpecialObjectPriority);
    };
    if (ui::namedComboWhy("##t", type, 8, specialTypeName, 220, [&](int t) { return specialTypeBlocked(index, withFlags(t)); }))
        b.type = withFlags(type);
    label("");
    {
        const bool allowed = specialAllowsObjectPriority(b.type);
        ImGui::BeginDisabled(!allowed && !(b.type & kSpecialObjectPriority));  // can still be cleared
        flagBit("object priority", b.type, kSpecialObjectPriority);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(allowed ? "Type bit 6 ($40): the block's tiles never cover objects, so objects are drawn over it.\n"
                                        "The original rooms $50, $B1 and $C8 use it on escalators and spikes."
                                      : "Only for escalators, large spikes and teleporters: the game does not recognise a\n"
                                        "disappearing or appearing block with type bit 6 ($40) set, and it breaks.");
        label("");
        ImGui::TextDisabled("Draws objects over the special block");
    }
    if (b.hasExtraTiles()) {
        label("");
        if (ImGui::Checkbox("object priority after touching", &b.objectsOverAfter) && b.objectsOverAfter) b.priority.fill(0);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The 12 sprite priority bytes of the tiles shown after the block disappears.\n"
                              "On: all $00, objects are always drawn over them.\n"
                              "Off: the depth of what is behind the block, as the game's own tool works it out\n"
                              "(how the original rooms have it; with locked tile numbers, edit them below).");
        label("");
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Draws objects over its tiles after it disappears");
        ImGui::PopTextWrapPos();
    }
    label("Graphics");
    ui::namedCombo("##g", b.graphics, 0x12, blockGraphicsName, 220);
    label("Position");
    ui::nibble("X##x", b.xy, false, positionMax(Kind::Block, false, b.xy & 0x0F));
    ImGui::SameLine();
    ui::nibble("Y##y", b.xy, true, positionMax(Kind::Block, true, b.xy >> 4));
    ImGui::SameLine();
    ui::intField("Z##z", b.z, 0, zMax(Kind::Special, b.z));
    if (b.z > kMaxSpecialZ) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Above Z 5 a special block acts as a plain solid block.");
        ImGui::PopTextWrapPos();
    }
    if (isTeleporter(b) && ImGui::Button("Teleporter table...")) showTeleporters_ = true;

    ImGui::SeparatorText("Tiles");
    ImGui::Checkbox("Lock tile numbers", &b.lockTiles);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Off (recommended): the editor uses the tile numbers the game itself generates for this\n"
                          "block, so it always looks right. On: keep the numbers below exactly as entered.");
    const bool editable = b.lockTiles;
    if (!editable) {
        ui::textWrappedColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "Automatic: generated by the game when the room is built.");
        if (!doc_.roomModified(current_))
            ui::textWrappedDisabled("(The original numbers are kept until this room is edited.)");
    }
    if (editable || ImGui::TreeNode("Show tile numbers")) {
        ImGui::BeginDisabled(!editable);
        ImGui::TextDisabled(b.hasExtraTiles() ? "Tiles after touching:" : "Tile numbers:");
        ui::tileGrid("tiles", b.tiles);
        if (b.hasExtraTiles()) {
            ImGui::TextDisabled("Sprite priority ($FF = sprites behind, $00 = in front):");
            ImGui::BeginDisabled(b.objectsOverAfter);  // "object priority after touching": all $00
            ui::tileGrid("prio", b.priority);
            ImGui::EndDisabled();
            ImGui::TextDisabled("Tiles before touching:");
            ui::tileGrid("before", b.before);
        }
        ImGui::EndDisabled();
        if (!editable) ImGui::TreePop();
    }
    if (ImGui::Button("Duplicate on top")) duplicateSelection();
    ImGui::SameLine();
    if (ImGui::Button("Earlier")) reorderSelection(-1);
    ImGui::SameLine();
    if (ImGui::Button("Later")) reorderSelection(1);
    ImGui::SameLine();
    if (ImGui::Button("Delete")) deleteSelection();
    ImGui::EndChild();
}

void EditorApp::drawTilesTab() {
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("CHR-RAM after the room was built. Hover a tile for its number.");
    ImGui::PopTextWrapPos();
    const char* pals[] = {"BG 0", "BG 1", "BG 2", "BG 3", "Sprite 0", "Sprite 1", "Sprite 2", "Sprite 3"};
    ImGui::SetNextItemWidth(120);
    if (ImGui::Combo("Palette", &chrPalette_, pals, 8)) updateChrTexture();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float scale = 1.6f;
    ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(chrTex_)), ImVec2(256 * scale, 128 * scale));
    if (ImGui::IsItemHovered()) {
        const ImVec2 m = ImGui::GetMousePos();
        const int px = static_cast<int>((m.x - origin.x) / scale), py = static_cast<int>((m.y - origin.y) / scale);
        const int table = px / 128, tile = ((py / 8) * 16) + (px % 128) / 8;
        ImGui::SetTooltip("Table $%d000, tile $%02X", table, tile);
    }
    if (render_.ok) {
        ImGui::SeparatorText("PPU palette");
        for (int i = 0; i < 32; ++i) {
            if (i % 16) ImGui::SameLine(0, 2);
            u8 c = render_.ppu.palette[static_cast<std::size_t>(i)];
            ImGui::PushID(i);
            ImGui::ColorButton("##c", ui::nesColor(c), ImGuiColorEditFlags_NoAlpha, ImVec2(18, 18));
            ImGui::PopID();
        }
    }
}

}  // namespace sol
