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
    if (!doc.open(r.build.rom, dir, &err)) {
        setStatus("The assembled disassembly: " + err, true);
        return false;
    }
    if (!adoptDocument(std::move(doc), dir)) return false;
    projectDir_ = dir;
    projectPrint_ = r.print;
    projectMoved_ = std::move(r.build.moved);
    projectLoad_ = ProjectLoad::None;
    projectCheckTime_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
    setStatus("Opened the disassembly in " + dir + " (assembled). Save (Ctrl+S) writes your edits into its .asm files.");
    savingBlocked();
    return true;
}

bool EditorApp::savingBlocked() {
    if (projectMoved_.empty()) return false;
    setStatus("Saving is off: code in the disassembly moved " + std::to_string(projectMoved_.size()) +
                  " labels away from the address in their name (e.g. " + projectMoved_.front() +
                  "). The editor reads and writes its tables at fixed addresses, so what it shows may be wrong "
                  "and saving would write to the wrong place. Undo the move in the .asm files (keep the code size).",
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
    if (kind == ProjectLoad::ReloadDiscard) {
        if (!doc.open(r.build.rom, dir, &err)) doc = Document{};
    } else {
        doc = doc_;
        if (!doc.rebase(r.build.rom, &err)) doc = Document{};
    }
    if (!doc.isOpen()) {
        setStatus("The assembled disassembly: " + err, true);
        return;
    }
    // The same steps as opening it, then back to the room that was shown.
    const int room = current_ < 0 ? 0 : current_;
    if (!adoptDocument(std::move(doc), dir)) return;
    selectRoom(room, false);
    projectMoved_ = std::move(r.build.moved);
    const bool kept = kind == ProjectLoad::Reload && doc_.dirty();
    setStatus("Assembled the disassembly again" + std::string(kept ? "; your unsaved edits are kept on top of it." : "."));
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
