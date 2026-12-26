// File lists in the path window (ROMs, FCEUX movies, emulators), running the ROM in an external
// emulator, and room palette presets.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "imgui.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace sol {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

fs::path u8path(const std::string& s) { return fs::u8path(s); }
std::string u8string(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

// The editor's own folder (where soledit is).
std::string editorFolder() {
    std::string out;
    if (char* base = SDL_GetBasePath()) {
        out = base;
        SDL_free(base);
    }
    return out;
}

struct BuiltInPreset {
    const char* name;
    u8 c[3];
};
constexpr BuiltInPreset kPresets[] = {
    {"Orange", {0x27, 0x17, 0x37}},         {"Yellow", {0x28, 0x18, 0x38}},       {"Darker yellow", {0x18, 0x08, 0x28}},
    {"Gray", {0x10, 0x00, 0x20}},           {"Light red", {0x26, 0x16, 0x36}},    {"Darker red", {0x15, 0x05, 0x25}},
    {"Light green", {0x2B, 0x1B, 0x3B}},    {"Green", {0x29, 0x19, 0x39}},        {"Darker green", {0x1A, 0x0A, 0x2A}},
    {"Darkest green", {0x19, 0x09, 0x29}},  {"Brown", {0x17, 0x07, 0x27}},        {"Purple", {0x23, 0x13, 0x33}},
    {"Lighter purple", {0x24, 0x14, 0x34}}, {"Deep purple", {0x14, 0x04, 0x24}},  {"Pink", {0x25, 0x15, 0x35}},
    {"Blue", {0x21, 0x11, 0x31}},           {"Darker blue", {0x22, 0x12, 0x32}},  {"Cyan", {0x2C, 0x1C, 0x3C}},
    {"Dark cyan", {0x1C, 0x0C, 0x2C}},
};

void swatches(const u8* c) {
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0, 2);
        ImGui::PushID(i);
        ImGui::ColorButton("##c", ui::nesColor(c[i]), ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
        ImGui::PopID();
    }
}

// One preset row: three swatches and its name. True when clicked.
bool presetRow(int id, const char* name, const u8* c) {
    ImGui::PushID(id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Selectable("##row", false, ImGuiSelectableFlags_AllowOverlap, ImVec2(290, 16));
    ImGui::SetCursorScreenPos(at);
    swatches(c);
    ImGui::SameLine();
    ImGui::Text("%s", name);
    ImGui::SameLine(at.x - ImGui::GetWindowPos().x + 190);
    ImGui::TextDisabled("$%02X $%02X $%02X", c[0], c[1], c[2]);
    ImGui::PopID();
    return clicked;
}

}  // namespace

std::string EditorApp::lastRom() const {
    std::error_code ec;
    if (lastRom_.empty() || !fs::exists(u8path(lastRom_), ec)) return {};  // a ROM file or the disassembly folder
    return lastRom_;
}

// ---------------------------------------------------------------------------------------------
// File lists
// ---------------------------------------------------------------------------------------------

void EditorApp::scanFiles(const std::vector<std::string>& extensions, const std::vector<std::string>& nameHints) {
    foundFiles_.clear();
    std::vector<std::string> roots = {editorFolder()};
    // Also where the open ROM is (the disassembly's folder, with FCEUX next to it).
    auto folderOf = [](const std::string& p) {
        const auto slash = p.find_last_of("/\\");
        return slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
    };
    if (loaded_) roots.push_back(folderOf(doc_.path()));
    else if (!lastRom_.empty()) roots.push_back(folderOf(lastRom_));
    std::vector<fs::path> seen;
    for (const std::string& r : roots) {
        std::error_code ec;
        if (r.empty()) continue;
        const fs::path root = fs::weakly_canonical(u8path(r), ec);
        if (ec || !fs::is_directory(root, ec)) continue;
        FoundFiles out;
        out.root = u8string(root);
        int visited = 0;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator() && ++visited < 50000; it.increment(ec)) {
            const std::string name = lower(u8string(it->path().filename()));
            if (it->is_directory(ec)) {
                // Build output and version control: large and never what is looked for.
                if (it.depth() >= 6 || name == ".git" || name == "cmakefiles" || name == "_deps" || name == "node_modules")
                    it.disable_recursion_pending();
                continue;
            }
            const std::string ext = lower(u8string(it->path().extension()));
            if (std::find(extensions.begin(), extensions.end(), ext) == extensions.end()) continue;
            if (!nameHints.empty() &&
                std::none_of(nameHints.begin(), nameHints.end(), [&](const std::string& h) { return name.find(h) != std::string::npos; }))
                continue;
            const fs::path full = fs::weakly_canonical(it->path(), ec);
            if (std::find(seen.begin(), seen.end(), full) != seen.end()) continue;
            seen.push_back(full);
            out.files.push_back(u8string(full.lexically_relative(root)));
        }
        std::sort(out.files.begin(), out.files.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
        foundFiles_.push_back(std::move(out));
    }
}

bool EditorApp::drawFoundFiles() {
    bool open = false;
    std::size_t total = 0;
    for (const auto& f : foundFiles_) total += f.files.size();
    ImGui::TextDisabled(total ? "Found in the editor's folder and next to the ROM (double-click to open):" : "No matching files found in the editor's folder or next to the ROM.");
    if (!total) return false;
    if (!ImGui::BeginChild("found", ImVec2(0, 260), ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return false;
    }
    std::error_code ec;
    const std::string current = u8string(fs::weakly_canonical(u8path(pathBuf_), ec));
    for (const auto& group : foundFiles_) {
        if (group.files.empty()) continue;
        ImGui::SeparatorText(group.root.c_str());
        for (const auto& rel : group.files) {
            const std::string full = u8string(u8path(group.root) / u8path(rel));
            if (ImGui::Selectable(rel.c_str(), full == current, ImGuiSelectableFlags_AllowDoubleClick)) {
                std::snprintf(pathBuf_, sizeof pathBuf_, "%s", full.c_str());
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open = true;
            }
        }
    }
    ImGui::EndChild();
    return open;
}

// ---------------------------------------------------------------------------------------------
// External emulator
// ---------------------------------------------------------------------------------------------

void EditorApp::drawEmulatorMenu() {
    if (!ImGui::BeginMenu("Emulator", loaded_)) return;
    if (ImGui::MenuItem("Run in emulator", "F5")) runInEmulator();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Runs the ROM with the current edits (saved or not) in your emulator.\n"
                          "It is written to the editor's settings folder under the ROM's file name,\n"
                          "so the emulator's savestates for that name still apply.");
    if (ImGui::MenuItem("Choose emulator...")) {
        pathAction_ = PathAction::EmulatorPath;
        openPathPopup_ = true;
    }
    ImGui::TextDisabled("%s", emulatorPath_.empty() ? "No emulator chosen yet" : emulatorPath_.c_str());
    ImGui::EndMenu();
}

void EditorApp::runInEmulator() {
    if (!loaded_) return;
    std::error_code ec;
    if (emulatorPath_.empty() || !fs::is_regular_file(u8path(emulatorPath_), ec)) {
        pathAction_ = PathAction::EmulatorPath;
        openPathPopup_ = true;
        return;
    }
    // The current edits, under the ROM's own name.
    std::string folder;
    if (char* p = SDL_GetPrefPath("Solstice", "Solstice Editor")) {
        folder = std::string(p) + "run";
        SDL_free(p);
    }
    fs::create_directories(u8path(folder), ec);
    // A disassembly's document path is its folder: use the name assemble.bat builds instead.
    fs::path name;
    if (!savePath_.empty()) name = u8path(savePath_).filename();
    else if (projectDir_.empty() && !fs::is_directory(u8path(doc_.path()), ec)) name = u8path(doc_.path()).filename();
    if (name.empty()) name = doc_.expanded() ? "_solstice_256k.nes" : "_solstice.nes";
    const std::string rom = u8string(u8path(folder) / name);
    std::string err, notice;
    applyAutoCompletion();
    if (!doc_.rebuild(&err, &notice) || !doc_.builtRom().save(rom, &err)) {
        setStatus("Cannot write the ROM for the emulator: " + err, true);
        return;
    }
#ifdef _WIN32
    auto wide = [](const std::string& s) {
        std::wstring w(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), static_cast<int>(w.size()));
        if (!w.empty()) w.pop_back();
        return w;
    };
    const std::wstring exe = wide(emulatorPath_);
    std::wstring cmd = L"\"" + exe + L"\" \"" + wide(rom) + L"\"";
    const std::wstring dir = u8path(emulatorPath_).parent_path().wstring();  // emulators look for their settings there
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        setStatus("Cannot start " + emulatorPath_ + " (error " + std::to_string(GetLastError()) + ")", true);
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    const pid_t pid = fork();
    if (pid == 0) {
        execl(emulatorPath_.c_str(), emulatorPath_.c_str(), rom.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid < 0) {
        setStatus("Cannot start " + emulatorPath_, true);
        return;
    }
#endif
    setStatus("Running " + rom + " in " + u8string(u8path(emulatorPath_).filename()));
}

// ---------------------------------------------------------------------------------------------
// Room palette tools (Room tab, under the palette)
// ---------------------------------------------------------------------------------------------

void EditorApp::drawPaletteTools(Room& r) {
    if (ImGui::SmallButton("Copy from a room...")) {
        copyPaletteRoom_ = inCutscene() ? u8{0} : static_cast<u8>(current_);
        openCopyPalette_ = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Presets")) ImGui::OpenPopup("presets");
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SameLine(ImGui::GetCursorPosX() + 130);  // under the other buttons (kLabelX in editor_panels.cpp)
    if (ImGui::SmallButton("Save current room's palette as...")) {
        presetName_[0] = 0;
        openSavePreset_ = true;
    }

    if (ImGui::BeginPopup("presets")) {
        int id = 0;
        for (const auto& p : kPresets)
            if (presetRow(id++, p.name, p.c)) std::copy(p.c, p.c + 3, r.palette.begin());
        if (!palettePresets_.empty()) {
            ImGui::SeparatorText("Your presets (right-click to delete)");
            for (std::size_t i = 0; i < palettePresets_.size(); ++i) {
                const PalettePreset& p = palettePresets_[i];
                ImGui::PushID(static_cast<int>(i));
                if (presetRow(1000, p.name.c_str(), p.colors.data())) std::copy(p.colors.begin(), p.colors.end(), r.palette.begin());
                if (ImGui::BeginPopupContextItem("del")) {
                    if (ImGui::MenuItem(("Delete \"" + p.name + "\"").c_str())) {
                        palettePresets_.erase(palettePresets_.begin() + static_cast<std::ptrdiff_t>(i));
                        saveSettings();
                        ImGui::EndPopup();
                        ImGui::PopID();
                        break;
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndPopup();
    }

    if (openCopyPalette_) {
        ImGui::OpenPopup("Copy palette from a room");
        openCopyPalette_ = false;
    }
    if (ImGui::BeginPopupModal("Copy palette from a room", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Room $");
        ImGui::SameLine(0, 2);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ui::hexByte("##room", copyPaletteRoom_);
        const bool valid = copyPaletteRoom_ < RoomBankLayout::kRoomCount;
        bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (valid) {
            ImGui::SameLine();
            const auto& src = doc_.bank().room(copyPaletteRoom_).palette;
            swatches(src.data());
            ImGui::SameLine();
            ImGui::TextDisabled("$%02X $%02X $%02X", src[0], src[1], src[2]);
        } else {
            ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "Rooms are $00-$%02X.", RoomBankLayout::kRoomCount - 1);
            enter = false;
        }
        ImGui::BeginDisabled(!valid);
        if (ImGui::Button("Copy", ImVec2(100, 0)) || enter) {
            const auto& src = doc_.bank().room(copyPaletteRoom_).palette;
            std::copy(src.begin(), src.begin() + 3, r.palette.begin());
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (openSavePreset_) {
        ImGui::OpenPopup("Save palette preset");
        openSavePreset_ = false;
    }
    if (ImGui::BeginPopupModal("Save palette preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        swatches(r.palette.data());
        ImGui::SameLine();
        ImGui::TextDisabled("$%02X $%02X $%02X", r.palette[0], r.palette[1], r.palette[2]);
        ImGui::TextUnformatted("Name:");
        ImGui::SetNextItemWidth(260);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##name", presetName_, sizeof presetName_, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool named = presetName_[0] != 0;
        ImGui::BeginDisabled(!named);
        if (ImGui::Button("Save", ImVec2(100, 0)) || (enter && named)) {
            PalettePreset p;
            p.name = presetName_;
            std::copy(r.palette.begin(), r.palette.begin() + 3, p.colors.begin());
            // The same name replaces the old one.
            auto same = std::find_if(palettePresets_.begin(), palettePresets_.end(), [&](const PalettePreset& o) { return o.name == p.name; });
            if (same != palettePresets_.end()) *same = p;
            else palettePresets_.push_back(p);
            saveSettings();
            setStatus("Saved palette preset \"" + p.name + "\"");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

}  // namespace sol
