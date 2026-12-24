// Exits and objects that keys, detonators and staff pieces hide or reveal: the Room tab's
// "Hidden exits" options, the Objects tab's "Hidden objects" options, the confirmation pop-up for
// moving a staff-piece check, the see-through exit render and the detonator pairs.
// See core/triggers.hpp for how the game does it.
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/objects.hpp"
#include "imgui.h"

namespace sol {

namespace {

const ImVec4 kTriggerText(0.55f, 0.85f, 1.0f, 1.0f);
const ImVec4 kWarnText(1.0f, 0.75f, 0.3f, 1.0f);

// Tooltip addition when a rule table has no room left (see core/triggers.hpp: the game has no limit).
const char* const kRulesFullHint =
    "\n\nThe table is full. The game itself has no limit: in the disassembly, add 4 $FF bytes per rule\n"
    "after the table (the code after it moves), then open the folder with File > Open disassembly folder.";
const char* const kRulesFullHintExpanded = "\n\nThe table is full (bank 4 has room for 63 rules).";

const u8 kExitBits[4] = {kExitBitNW, kExitBitNE, kExitBitSE, kExitBitSW};

bool exitBitCombo(const char* id, u8& bit, float width) {
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, exitBitName(bit).c_str())) {
        for (u8 b : kExitBits)
            if (ImGui::Selectable(exitBitName(b).c_str(), b == bit)) bit = b, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

bool stateCombo(const char* id, u8& state, bool detonator, float width) {
    const char* until = detonator ? "until triggered" : "until collected";
    const char* after = detonator ? "after triggered" : "after collected";
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, state == 0 ? until : after)) {
        if (ImGui::Selectable(until, state == 0)) state = 0x00, changed = true;
        if (ImGui::Selectable(after, state != 0)) state = 0xFF, changed = true;
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Until: hidden when the room is entered, shown once the item is picked up/triggered.\n"
                          "After: shown at first, hidden once the item is picked up/triggered.");
    return changed;
}

bool isDetonatorItem(u8 item) { return item == 0xFD || item == 0xFE || item == 0xFF; }

}  // namespace

std::vector<int> EditorApp::currentRoomIds() const { return doc_.bank().aliasesOf(current_); }

bool EditorApp::objectHiddenInEditor(int index) const {
    return index >= 0 && index < static_cast<int>(work_.sprites.size()) &&
           isTriggeredDetonator(work_.sprites[static_cast<std::size_t>(index)].id);
}

bool EditorApp::triggerItemCombo(const char* id, u8& item, float width) {
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, triggerItemName(doc_.baseRom(), item).c_str())) {
        for (u8 it : triggerItems())
            if (ImGui::Selectable(triggerItemName(doc_.baseRom(), it).c_str(), it == item)) item = it, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

void EditorApp::askConfirm(std::string text, std::function<void()> action, std::string yes) {
    confirmYes_ = std::move(yes);
    confirmText_ = std::move(text);
    confirmAction_ = std::move(action);
    openConfirmPopup_ = true;
}

void EditorApp::drawConfirmPopup() {
    if (openConfirmPopup_) {
        ImGui::OpenPopup("Confirm change");
        openConfirmPopup_ = false;
    }
    if (!ImGui::BeginPopupModal("Confirm change", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::PushTextWrapPos(460);
    ImGui::TextUnformatted(confirmText_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button(confirmYes_.c_str(), ImVec2(120, 0))) {
        if (confirmAction_) confirmAction_();
        confirmAction_ = nullptr;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        confirmAction_ = nullptr;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------------------------
// Room tab: exits
// ---------------------------------------------------------------------------------------------

void EditorApp::drawExitTriggerNote(u8 exitBit) {
    for (const auto& line : describeExitTriggers(doc_.baseRom(), workTriggers_, current_, exitBit)) {
        ImGui::Indent(28);
        ui::textWrappedColored(kTriggerText, "%s", line.c_str());
        ImGui::Unindent(28);
    }
}

void EditorApp::drawExitTriggersSection() {
    TriggerTables& t = workTriggers_;
    if (!t.loaded) return;
    char buf[200];
    ImGui::SeparatorText("Hidden exits (keys, detonators, staff pieces)");

    // 6 staff pieces: one room, one exit (sub_9CE4_check_hidden_exit).
    const bool staff6Here = t.staff6Room == current_;
    int exitRulesHere = 0;
    for (const auto& r : t.exits) exitRulesHere += r.room == current_;
    bool on = staff6Here;
    ImGui::BeginDisabled(!staff6Here && exitRulesHere > 0);
    const bool staff6Clicked = ImGui::Checkbox("Exit hidden until all 6 staff pieces are collected", &on);
    ImGui::EndDisabled();
    if (staff6Clicked) {
        const int room = current_;
        if (on && t.staff6Room != kNoRoom) {
            std::snprintf(buf, sizeof buf,
                          "Only one room can have the 6 staff pieces check. Room $%02X has it now: move it to room $%02X?\n"
                          "Room $%02X's exit will then always be open.",
                          t.staff6Room, room, t.staff6Room);
            askConfirm(buf, [this, room] { workTriggers_.staff6Room = static_cast<u8>(room); });
        } else if (on) {
            std::snprintf(buf, sizeof buf, "Give room $%02X the 6 staff pieces check (no room has it now)?", room);
            askConfirm(buf, [this, room] { workTriggers_.staff6Room = static_cast<u8>(room); });
        } else {
            std::snprintf(buf, sizeof buf,
                          "Remove the 6 staff pieces check from room $%02X? No room will have it: the exit is always open.", room);
            askConfirm(buf, [this] { workTriggers_.staff6Room = kNoRoom; });
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s Only one room can have it.\n"
                          "Not available while the room has key/detonator exit rules: the game would ignore them.\n"
                          "Currently: %s.",
                          doc_.expanded() ? "Bank 4 tbl_8400_staff_checks (bytes 1-2, read by sub_8015_check_hidden_exit)."
                                          : "Bank 0 sub_9CE4_check_hidden_exit (CMP #room at $9CEA, CMP #exit at $9CEF).",
                          t.staff6Room == kNoRoom ? "no room" : ("room $" + [&] {
                              char h[4];
                              std::snprintf(h, sizeof h, "%02X", t.staff6Room);
                              return std::string(h);
                          }()).c_str());
    if (staff6Here) {
        ImGui::SameLine();
        exitBitCombo("##staff6exit", t.staff6Exit, 60);
        if (!work_.exits[static_cast<std::size_t>(ExitSide::NW)].present && t.staff6Exit == kExitBitNW)
            ImGui::TextColored(kWarnText, "The room has no NW exit.");
        ImGui::PushTextWrapPos(0);
        if (exitRulesHere > 0)
            ImGui::TextColored(kWarnText, "The game ignores this room's key/detonator exit rules while it has the 6 staff "
                                          "pieces check: remove them or turn the check off.");
        else
            ImGui::TextDisabled("The key/detonator exit table is not used in this room.");
        ImGui::PopTextWrapPos();
    } else if (exitRulesHere > 0) {
        ui::textWrappedDisabled("    Remove this room's exit rules to use the check here.");
    } else if (t.staff6Room != kNoRoom) {
        ImGui::TextDisabled("    Room $%02X has this check.", t.staff6Room);
    }

    // Key/detonator exit rules (tbl_9D42_exit_rules).
    int inRoom = 0, removeAt = -1;
    for (std::size_t i = 0; i < t.exits.size(); ++i) {
        TriggerRule& r = t.exits[i];
        if (r.room != current_) continue;
        ++inRoom;
        ImGui::PushID(static_cast<int>(i));
        triggerItemCombo("##item", r.item, 165);
        ImGui::SameLine();
        exitBitCombo("##exit", r.mask, 48);
        ImGui::SameLine();
        stateCombo("##state", r.state, isDetonatorItem(r.item), 130);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeAt >= 0) t.exits.erase(t.exits.begin() + removeAt);
    const bool full = static_cast<int>(t.exits.size()) >= t.exitCapacity;
    ImGui::BeginDisabled(full || staff6Here);
    if (ImGui::Button("Add exit rule")) {
        TriggerRule r;
        r.room = static_cast<u8>(current_);
        r.item = 0xD2;
        r.mask = kExitBitNW;
        for (u8 b : kExitBits)  // first exit the room has
            if (work_.exits[static_cast<std::size_t>(b == kExitBitNW ? ExitSide::NW : b == kExitBitNE ? ExitSide::NE
                                                       : b == kExitBitSE ? ExitSide::SE : ExitSide::SW)].present) {
                r.mask = b;
                break;
            }
        t.exits.push_back(r);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Hide one of this room's exits until a key is collected or a detonator triggered (%s).%s",
                          doc_.expanded() ? "bank 4 tbl_8200_exit_rules" : "bank 0 tbl_9D42_exit_rules",
                          full ? (doc_.expanded() ? kRulesFullHintExpanded : kRulesFullHint) : "");
    ImGui::SameLine();
    ImGui::TextDisabled("table %zu / %d entries (all rooms)", t.exits.size(), t.exitCapacity);
    if (ImGui::Button("All exit rules...")) showExitRules_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("List, edit and remove the exit rules of every room.");
    if (inRoom > 1)
        ui::textWrappedColored(kWarnText,
                               "The game only uses the first rule of a room whose state matches: e.g. with two \"until\" "
                               "rules, the second exit is not hidden while the first rule's item is missing.");
}

// ---------------------------------------------------------------------------------------------
// Objects tab
// ---------------------------------------------------------------------------------------------

void EditorApp::drawObjectTriggerNote(int index) {
    ImGui::PushTextWrapPos(0);
    for (const auto& line : describeObjectTriggers(doc_.baseRom(), workTriggers_, current_, index))
        ui::textWrappedColored(kTriggerText, "%s", line.c_str());
    ImGui::PopTextWrapPos();
}

void EditorApp::drawObjectTriggersSection() {
    TriggerTables& t = workTriggers_;
    if (!t.loaded) return;
    char buf[200];
    ImGui::SeparatorText("Hidden objects (keys, detonators, staff pieces)");

    const bool staff5Here = t.staff5Room == current_;
    int objRulesHere = 0;
    for (const auto& r : t.objects) objRulesHere += r.room == current_;
    bool on = staff5Here;
    ImGui::BeginDisabled(!staff5Here && objRulesHere > 0);
    const bool staff5Clicked = ImGui::Checkbox("All objects hidden until 5 staff pieces are collected", &on);
    ImGui::EndDisabled();
    if (staff5Clicked) {
        const int room = current_;
        if (on && t.staff5Room != kNoRoom) {
            std::snprintf(buf, sizeof buf,
                          "Only one room can have the 5 staff pieces check. Room $%02X has it now: move it to room $%02X?\n"
                          "Room $%02X's objects will then always be there.",
                          t.staff5Room, room, t.staff5Room);
            askConfirm(buf, [this, room] { workTriggers_.staff5Room = static_cast<u8>(room); });
        } else if (on) {
            std::snprintf(buf, sizeof buf, "Give room $%02X the 5 staff pieces check (no room has it now)?", room);
            askConfirm(buf, [this, room] { workTriggers_.staff5Room = static_cast<u8>(room); });
        } else {
            std::snprintf(buf, sizeof buf, "Remove the 5 staff pieces check from room $%02X? No room will have it.", room);
            askConfirm(buf, [this] { workTriggers_.staff5Room = kNoRoom; });
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s Only one room can have it.\n"
                          "Not available while the room has key/detonator object rules: the game would ignore them.",
                          doc_.expanded() ? "Bank 4 tbl_8400_staff_checks (byte 3, read by sub_8073_hide_objects)."
                                          : "Bank 0 sub_9D6F_hide_objects (CMP #room at $9D81).");
    if (staff5Here) {
        ImGui::PushTextWrapPos(0);
        if (objRulesHere > 0)
            ImGui::TextColored(kWarnText, "The game ignores this room's key/detonator object rules while it has the 5 staff "
                                          "pieces check: remove them (or the detonator) or turn the check off.");
        else
            ImGui::TextDisabled("Key/detonator object rules can't be added to this room while it has the check.");
        ImGui::PopTextWrapPos();
    } else if (objRulesHere > 0) {
        ui::textWrappedDisabled("    Remove this room's object rules to use the check here.");
    } else if (t.staff5Room != kNoRoom) {
        ImGui::TextDisabled("    Room $%02X has this check.", t.staff5Room);
    }

    // Key/detonator object rules (tbl_9DD3_object_rules).
    int removeAt = -1;
    for (std::size_t i = 0; i < t.objects.size(); ++i) {
        TriggerRule& r = t.objects[i];
        if (r.room != current_) continue;
        ImGui::PushID(static_cast<int>(i));
        triggerItemCombo("##item", r.item, 165);
        ImGui::SameLine();
        stateCombo("##state", r.state, isDetonatorItem(r.item), 130);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("    objects");
        for (int k = 0; k < 3; ++k) {
            ImGui::SameLine();
            bool bit = (r.mask >> k) & 1;
            std::snprintf(buf, sizeof buf, "%d##slot%d", k + 1, k);
            if (ImGui::Checkbox(buf, &bit)) r.mask = static_cast<u8>(bit ? (r.mask | (1u << k)) : (r.mask & ~(1u << k)));
            if (ImGui::IsItemHovered()) {
                if (k < static_cast<int>(work_.sprites.size()))
                    ImGui::SetTooltip("Object %d: $%02X %s", k + 1, work_.sprites[static_cast<std::size_t>(k)].id,
                                      objectName(work_.sprites[static_cast<std::size_t>(k)].id, doc_.bank().objectEdits).c_str());
                else
                    ImGui::SetTooltip("Object %d (the room has no object %d)", k + 1, k + 1);
            }
        }
        ImGui::PopID();
    }
    if (removeAt >= 0) t.objects.erase(t.objects.begin() + removeAt);
    const bool full = static_cast<int>(t.objects.size()) >= t.objectCapacity;
    ImGui::BeginDisabled(full || staff5Here);
    if (ImGui::Button("Add object rule")) {
        TriggerRule r;
        r.room = static_cast<u8>(current_);
        r.item = 0xD1;
        r.mask = 1;
        t.objects.push_back(r);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Hide objects (ticked numbers) until a key is collected or a detonator triggered, or once it is\n"
                          "(%s). Detonators get their two rules automatically.%s",
                          doc_.expanded() ? "bank 4 tbl_8300_object_rules" : "bank 0 tbl_9DD3_object_rules",
                          full ? (doc_.expanded() ? kRulesFullHintExpanded : kRulesFullHint) : "");
    ImGui::SameLine();
    ImGui::TextDisabled("table %zu / %d entries (all rooms)", t.objects.size(), t.objectCapacity);
    if (ImGui::Button("All object rules...")) showObjectRules_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("List, edit and remove the object rules of every room.");
}

// ---------------------------------------------------------------------------------------------
// Lists of every rule (all rooms)
// ---------------------------------------------------------------------------------------------

void EditorApp::drawRuleListWindows() {
    TriggerTables& t = workTriggers_;
    if (!t.loaded) return;
    auto roomCell = [&](TriggerRule& r) {
        ImGui::TextDisabled("$");
        ImGui::SameLine(0, 0);
        ui::hexByte("##room", r.room, 30);
        ImGui::SameLine();
        ImGui::BeginDisabled(r.room >= RoomBankLayout::kRoomCount || r.room == current_);
        if (ImGui::SmallButton("Go")) selectRoom(r.room);
        ImGui::EndDisabled();
    };
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;

    if (showExitRules_) {
        ui::firstUseWindow(ImVec2(290, 90), ImVec2(600, 340));
        if (ImGui::Begin("Exit rules (all rooms)", &showExitRules_)) {
            ImGui::PushTextWrapPos(0);
            ui::textWrappedDisabled("%s: %zu / %d entries. Per room, the first rule whose state matches is used.",
                                doc_.expanded() ? "Bank 4 tbl_8200_exit_rules" : "Bank 0 tbl_9D42_exit_rules", t.exits.size(), t.exitCapacity);
            ImGui::PopTextWrapPos();
            int removeAt = -1;
            if (ImGui::BeginTable("exitrules", 5, flags)) {
                ImGui::TableSetupColumn("Room");
                ImGui::TableSetupColumn("Item");
                ImGui::TableSetupColumn("Exit");
                ImGui::TableSetupColumn("Hidden");
                ImGui::TableSetupColumn("");
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < t.exits.size(); ++i) {
                    TriggerRule& r = t.exits[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    roomCell(r);
                    ImGui::TableNextColumn();
                    triggerItemCombo("##item", r.item, 165);
                    ImGui::TableNextColumn();
                    exitBitCombo("##exit", r.mask, 48);
                    ImGui::TableNextColumn();
                    stateCombo("##state", r.state, isDetonatorItem(r.item), 130);
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this rule");
                    if (r.room == t.staff6Room) {
                        ImGui::SameLine();
                        ImGui::TextColored(kWarnText, "ignored");
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Room $%02X has the 6 staff pieces check, so the game ignores its exit rules.", r.room);
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (removeAt >= 0) t.exits.erase(t.exits.begin() + removeAt);
            if (t.staff6Room != kNoRoom)
                ui::textWrappedDisabled("Room $%02X: %s exit hidden until all 6 staff pieces are collected (Room tab).",
                                    t.staff6Room, exitBitName(t.staff6Exit).c_str());
        }
        ImGui::End();
    }

    if (showObjectRules_) {
        ui::firstUseWindow(ImVec2(320, 450), ImVec2(600, 340));
        if (ImGui::Begin("Object rules (all rooms)", &showObjectRules_)) {
            ImGui::PushTextWrapPos(0);
            ui::textWrappedDisabled("%s: %zu / %d entries. Every matching rule hides its objects.",
                                doc_.expanded() ? "Bank 4 tbl_8300_object_rules" : "Bank 0 tbl_9DD3_object_rules", t.objects.size(), t.objectCapacity);
            ImGui::PopTextWrapPos();
            int removeAt = -1;
            if (ImGui::BeginTable("objrules", 5, flags)) {
                ImGui::TableSetupColumn("Room");
                ImGui::TableSetupColumn("Item");
                ImGui::TableSetupColumn("Hidden");
                ImGui::TableSetupColumn("Objects");
                ImGui::TableSetupColumn("");
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < t.objects.size(); ++i) {
                    TriggerRule& r = t.objects[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    roomCell(r);
                    ImGui::TableNextColumn();
                    triggerItemCombo("##item", r.item, 165);
                    ImGui::TableNextColumn();
                    stateCombo("##state", r.state, isDetonatorItem(r.item), 130);
                    ImGui::TableNextColumn();
                    static const Room kNoObjects;
                    const Room& room = r.room < RoomBankLayout::kRoomCount ? doc_.bank().room(r.room) : kNoObjects;
                    for (int k = 0; k < 3; ++k) {
                        if (k) ImGui::SameLine();
                        bool bit = (r.mask >> k) & 1;
                        char lbl[16];
                        std::snprintf(lbl, sizeof lbl, "%d##s%d", k + 1, k);
                        if (ImGui::Checkbox(lbl, &bit))
                            r.mask = static_cast<u8>(bit ? (r.mask | (1u << k)) : (r.mask & ~(1u << k)));
                        if (ImGui::IsItemHovered()) {
                            if (k < static_cast<int>(room.sprites.size()))
                                ImGui::SetTooltip("Object %d of room $%02X: $%02X %s", k + 1, r.room,
                                                  room.sprites[static_cast<std::size_t>(k)].id,
                                                  objectName(room.sprites[static_cast<std::size_t>(k)].id, doc_.bank().objectEdits).c_str());
                            else
                                ImGui::SetTooltip("Room $%02X has no object %d", r.room, k + 1);
                        }
                    }
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this rule");
                    if (r.room == t.staff5Room) {
                        ImGui::SameLine();
                        ImGui::TextColored(kWarnText, "ignored");
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Room $%02X has the 5 staff pieces check, so the game ignores its object rules.", r.room);
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (removeAt >= 0) t.objects.erase(t.objects.begin() + removeAt);
            if (t.staff5Room != kNoRoom)
                ui::textWrappedDisabled("Room $%02X: all objects hidden until 5 staff pieces are collected (Objects tab).",
                                    t.staff5Room);
        }
        ImGui::End();
    }
}

// ---------------------------------------------------------------------------------------------
// Rendering, detonator pairs
// ---------------------------------------------------------------------------------------------

void EditorApp::renderExitVariant() {
    exitShown_ = {};
    exitHidden_ = {};
    if (showHiddenObjects_) exitVariantsOf(current_, exitShown_, exitHidden_);
}

void EditorApp::exitVariantsOf(int id, RoomRender& shown, RoomRender& hidden) {
    shown = hidden = {};
    const unsigned mask = conditionalExits(doc_.bank().triggers, id);
    if (!mask) return;
    renderer_.setShowHiddenObjects(false);
    renderer_.setExitMask(0);
    shown = renderer_.render(id, doc_.builtPrg());
    renderer_.setExitMask(static_cast<int>(mask));
    hidden = renderer_.render(id, doc_.builtPrg());
    renderer_.setExitMask(-1);
    if (!shown.ok || !hidden.ok) shown = hidden = {};
}

void EditorApp::syncTriggersWithObjects() {
    if (!workTriggers_.loaded) return;
    const Room& stored = doc_.bank().room(current_);
    const std::vector<int> ids = currentRoomIds();
    if (!(stored.sprites == work_.sprites))
        remapObjectRules(workTriggers_, ids, objectIndexMapping(stored.sprites, work_.sprites));
    // Detonator pairs; keep the selection on the same object when a triggered detonator is added.
    const bool objSel = selected_.kind == Kind::Object && selected_.index < static_cast<int>(work_.sprites.size());
    const Sprite selectedSprite = objSel ? work_.sprites[static_cast<std::size_t>(selected_.index)] : Sprite{};
    const std::size_t before = work_.sprites.size();
    std::vector<Sprite> multiSprites;
    for (const Pick& p : multi_)
        if (p.kind == Kind::Object && p.index < static_cast<int>(work_.sprites.size()))
            multiSprites.push_back(work_.sprites[static_cast<std::size_t>(p.index)]);
    const std::string msg = syncDetonatorPairs(work_, workTriggers_, ids);
    if (!multiSprites.empty() && work_.sprites.size() != before) {
        multi_.clear();
        for (const Sprite& ms : multiSprites)
            for (std::size_t i = 0; i < work_.sprites.size(); ++i)
                if (work_.sprites[i] == ms &&
                    std::find(multi_.begin(), multi_.end(), Pick{Kind::Object, static_cast<int>(i)}) == multi_.end()) {
                    multi_.push_back({Kind::Object, static_cast<int>(i)});
                    break;
                }
    }
    if (objSel && work_.sprites.size() != before) {
        selected_ = {};
        for (std::size_t i = 0; i < work_.sprites.size(); ++i)
            if (work_.sprites[i] == selectedSprite) {
                selected_ = {Kind::Object, static_cast<int>(i)};
                break;
            }
        hovered_ = {};
    }
    if (msg != lastSyncMessage_) {
        if (!msg.empty()) setStatus(msg, true);
        lastSyncMessage_ = msg;
    }
}

}  // namespace sol
