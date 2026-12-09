// The disassembly folder opened as a project (PLAN.md phase 2): File > Open disassembly folder
// assembles it into the ROM that is edited, Save (Ctrl+S) writes the edits back into its .asm files
// (the same export as File > Export to disassembly), and changes made to its files outside the editor
// are noticed and assembled again.
#include <chrono>
#include <filesystem>
#include <thread>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/asm_export.hpp"
#include "imgui.h"

namespace sol {

namespace {
std::string fileList(const std::vector<std::string>& files) {
    std::string s;
    for (std::size_t i = 0; i < files.size() && i < 4; ++i) s += (i ? ", " : "") + files[i];
    if (files.size() > 4) s += " and " + std::to_string(files.size() - 4) + " more";
    return s;
}
}  // namespace

EditorApp::ProjectBuildResult EditorApp::buildProject(const std::string& dir) {
    ProjectBuildResult r;
    r.print = asmFingerprint(dir);
    r.ok = assembleProject(dir, r.build, &r.error);
    return r;
}

bool EditorApp::openProject(const std::string& dir) {
    if (!isAsmProject(dir)) {
        setStatus(dir + " is not the Solstice disassembly (no bank_FF.asm / preparations.lua)", true);
        return false;
    }
    ProjectBuildResult r = buildProject(dir);  // a few seconds; opening waits for it
    if (!r.ok) {
        setStatus("Cannot assemble " + dir + ": " + r.error, true);
        return false;
    }
    Document doc;
    std::string err;
    setLayout(r.build.labels);  // where its code put the tables (core/layout.hpp)
    if (!doc.open(r.build.rom, dir, &err)) {
        setLayout(projectLabels_);
        setStatus("The assembled disassembly: " + err, true);
        return false;
    }
    if (!adoptDocument(std::move(doc), dir)) {
        setLayout(projectLabels_);
        return false;
    }
    projectLabels_ = std::move(r.build.labels);
    projectDir_ = dir;
    projectPrint_ = r.print;
    projectMoved_ = std::move(r.build.moved);
    projectLoad_ = ProjectLoad::None;
    projectCheckTime_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
    setStatus("Opened the disassembly in " + dir + " (assembled). Save (Ctrl+S) writes your edits into its .asm files." +
              movedNote() + tablesNote());
    savingBlocked();
    return true;
}

std::string EditorApp::movedNote() const {
    if (projectMoved_.empty()) return {};
    std::string example = projectMoved_.front();  // a table if there is one: easier to recognise
    for (const auto& m : projectMoved_)
        if (m.find(" tbl_") != std::string::npos) {
            example = m;
            break;
        }
    return " Code changes moved " + std::to_string(projectMoved_.size()) + " labels (e.g. " + example +
           "): the editor finds its tables by label.";
}

std::string EditorApp::tablesNote() const {
    const std::vector<std::string> missing = doc_.bank().tablesNotFound();
    if (missing.empty()) return {};
    std::string list;
    for (std::size_t i = 0; i < missing.size(); ++i)
        list += (i == 0 ? "" : i + 1 == missing.size() ? " and " : ", ") + missing[i];
    const bool one = missing.size() == 1;
    std::string s = " The code that uses the " + list + " is not where the original game has it, so the editor leaves " +
                    (one ? "that table" : "those tables") + " alone: not shown correctly, not saved.";
    if (projectDir_.empty())
        s += " If this ROM was built from a changed disassembly, open that folder instead (File > Open disassembly "
             "folder): its labels tell the editor where everything moved.";
    return s;
}

bool EditorApp::savingBlocked() {
    const std::vector<std::string> unsure = uncertainAddresses();
    if (unsure.empty()) return false;
    std::string list;
    for (std::size_t i = 0; i < unsure.size() && i < 3; ++i) list += (i ? ", " : "") + unsure[i];
    if (unsure.size() > 3) list += " and " + std::to_string(unsure.size() - 3) + " more";
    const bool one = unsure.size() == 1;
    setStatus("Saving is off: code changed size around " + list + ", which " +
                  (one ? "has no label of its own" : "have no labels of their own") +
                  ", so the editor cannot tell where " + (one ? "it" : "they") +
                  " moved to (what it shows may be wrong too). Give " + (one ? "it a label" : "them labels") +
                  " named after the original address (like loc_" + unsure.front().substr(unsure.front().size() - 4) +
                  "_...), or undo the size change there.",
              true);
    return true;
}

void EditorApp::startProjectReload(ProjectLoad kind) {
    if (projectDir_.empty() || projectLoad_ != ProjectLoad::None) return;
    projectLoad_ = kind;
    projectFuture_ = std::async(std::launch::async, &EditorApp::buildProject, projectDir_);
    setStatus("Assembling the disassembly...");
}

void EditorApp::applyProjectBuild(const std::string& dir, ProjectBuildResult&& r) {
    const ProjectLoad kind = projectLoad_;
    projectLoad_ = ProjectLoad::None;
    projectPrint_ = r.print;  // also on failure: wait for the next change before trying again
    if (!r.ok) {
        setStatus("Cannot assemble the disassembly: " + r.error, true);
        return;
    }
    std::string err;
    Document doc;
    setLayout(r.build.labels);
    if (kind == ProjectLoad::ReloadDiscard) {
        if (!doc.open(r.build.rom, dir, &err)) doc = Document{};
    } else {
        doc = doc_;
        if (!doc.rebase(r.build.rom, &err)) doc = Document{};
    }
    if (!doc.isOpen()) {
        setLayout(projectLabels_);
        setStatus("The assembled disassembly: " + err, true);
        return;
    }
    // The same steps as opening it, then back to the room that was shown.
    const int room = current_ < 0 ? 0 : current_;
    if (!adoptDocument(std::move(doc), dir)) {
        setLayout(projectLabels_);
        return;
    }
    projectLabels_ = std::move(r.build.labels);
    selectRoom(room, false);
    projectMoved_ = std::move(r.build.moved);
    const bool kept = kind == ProjectLoad::Reload && doc_.dirty();
    setStatus("Assembled the disassembly again" + std::string(kept ? "; your unsaved edits are kept on top of it." : ".") +
              movedNote() + tablesNote());
    savingBlocked();
}

void EditorApp::pollProject() {
    if (projectDir_.empty() || !loaded_) return;
    if (projectLoad_ != ProjectLoad::None) {
        if (projectFuture_.valid() && projectFuture_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            applyProjectBuild(projectDir_, projectFuture_.get());
        return;
    }
    const double now = ImGui::GetTime();
    if (now - projectCheckTime_ < 1.0 || openProjectPopup_ || ImGui::IsPopupOpen("Disassembly changed")) return;
    projectCheckTime_ = now;
    const AsmFingerprint print = asmFingerprint(projectDir_);
    if (print == projectPrint_) return;
    projectChanged_ = changedFiles(projectPrint_, print);
    if (!doc_.dirty()) {
        startProjectReload(ProjectLoad::Reload);
        setStatus(fileList(projectChanged_) + " changed: assembling the disassembly again...");
    } else {
        openProjectPopup_ = true;
    }
}

bool EditorApp::saveProject() {
    if (projectDir_.empty() || savingBlocked()) return false;
    if (!exportAsmTo(projectDir_)) return false;
    if (status_.rfind("Exported to ", 0) == 0) status_ = "Saved to " + status_.substr(12);
    doc_.markSaved();
    projectPrint_ = asmFingerprint(projectDir_);  // our own change: no reload
    return true;
}

void EditorApp::drawProjectPopup() {
    if (openProjectPopup_) {
        ImGui::OpenPopup("Disassembly changed");
        openProjectPopup_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(560, 0));
    if (!ImGui::BeginPopupModal("Disassembly changed", nullptr)) return;
    if (!projectChanged_.empty())
        ui::textWrappedColored(ImVec4(1, 0.8f, 0.3f, 1), "%s changed outside the editor.", fileList(projectChanged_).c_str());
    ImGui::TextWrapped("Assemble the disassembly again to see changes made to its files. Your unsaved edits in the editor "
                       "can be kept: they are written over the newly assembled ROM (if the files changed the same "
                       "rooms, texts or tables, the editor's version wins when you save).");
    if (ImGui::Button("Assemble again, keep my edits")) {
        startProjectReload(ProjectLoad::Reload);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Assemble again, discard my edits")) {
        startProjectReload(ProjectLoad::ReloadDiscard);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Not now") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        projectPrint_ = asmFingerprint(projectDir_);  // asked again only after the next change
        setStatus("The disassembly changed on disk; File > Assemble disassembly again picks it up.");
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

}  // namespace sol
