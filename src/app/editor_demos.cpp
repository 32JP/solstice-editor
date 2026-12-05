// Gameplay demos window: the title screen's demos, watching them, and making one from an FCEUX
// movie (game side: core/demos.hpp, render/demo_runner.hpp).
#include <algorithm>
#include <cstdio>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "imgui_internal.h"

namespace sol {

namespace {

const ImVec4 kWarnText(1, 0.8f, 0.3f, 1);
const ImVec4 kErrorText(1, 0.4f, 0.4f, 1);
const ImVec4 kOkText(0.5f, 0.9f, 0.5f, 1);
constexpr int kPlayOrder[kDemoCount] = {6, 1, 2, 3, 4, 5, 7};

const char* exitName(int e) {
    switch (e) {
        case 0x01: return "SW (bottom left)";
        case 0x02: return "SE (bottom right)";
        case 0x04: return "NE (top right)";
        case 0x08: return "NW (top left)";
        default: return "?";
    }
}

template <typename... A>
void wrappedColored(const ImVec4& c, const char* fmt, A... a) {
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextWrapped(fmt, a...);
    ImGui::PopStyleColor();
}

bool exitCombo(const char* id, int& exit, float width) {
    ImGui::SetNextItemWidth(width);
    bool changed = false;
    if (ImGui::BeginCombo(id, exitName(exit))) {
        for (int e : {0x01, 0x02, 0x04, 0x08})
            if (ImGui::Selectable(exitName(e), e == exit)) {
                exit = e;
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

bool hexByte(const char* id, int& v, float width) {
    u8 b = static_cast<u8>(v);
    ImGui::SetNextItemWidth(width);
    if (!ImGui::InputScalar(id, ImGuiDataType_U8, &b, nullptr, nullptr, "%02X", ImGuiInputTextFlags_CharsHexadecimal)) return false;
    v = b;
    return true;
}

}  // namespace

bool EditorApp::demoRunnerReady() {
    if (!demoRunnerTried_) {
        demoRunnerTried_ = true;
        demoRunnerError_.clear();
        if (!demoRunner_.init(doc_.baseRom().bytes(), &demoRunnerError_)) demoRunnerError_ = "emulator: " + demoRunnerError_;
    }
    return demoRunner_.ready();
}

void EditorApp::openDemoMovie(const std::string& path) {
    DemoImport& im = demoImport_;
    std::string err;
    im = {};
    if (!readFm2(path, im.movie, &err)) {
        setStatus(err, true);
        return;
    }
    demoMoviePath_ = im.path = path;
    const Demos& d = doc_.bank().demos;
    im.slot = demoSlot_;
    const auto k = static_cast<std::size_t>(im.slot - 1);
    im.room = im.movie.room() >= 0 ? im.movie.room() : d.room[k];
    const int e = im.movie.exit();
    im.exit = (e == 1 || e == 2 || e == 4 || e == 8) ? e : d.exit[k];
    im.framesInRoom = std::max(0, im.movie.framesInRoom());
    im.open = im.focus = true;
}

void EditorApp::stepDemoView() {
    if (!demoViewOn_ || demoViewPaused_ || demoViewEnded_) return;
    // NES frames at the chosen speed, in real time (60.1 a second at 1x).
    static constexpr float kSpeeds[] = {0.5f, 1.f, 2.f};
    demoViewFrames_ += std::min(ImGui::GetIO().DeltaTime, 0.1f) * 60.0988f * kSpeeds[demoViewSpeed_];
    bool ran = false;
    for (; demoViewFrames_ >= 1.f && !demoViewEnded_; demoViewFrames_ -= 1.f) {
        ran = true;
        while (!demoView_.runFrame()) {
            if (!demoView_.breakpointHit() || demoView_.breakpointAddr() == DemoRunner::kEndPc) {
                demoViewEnded_ = true;
                break;
            }
            demoView_.resume();
        }
    }
    if (!ran && demoTex_) return;
    if (!demoTex_) {
        demoTex_ = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, emu::Nes::kWidth, emu::Nes::kHeight);
        if (!demoTex_) return;
        SDL_SetTextureScaleMode(demoTex_, SDL_ScaleModeNearest);
    }
    std::vector<std::uint32_t> px;
    demoView_.frameToRgba(px);
    SDL_UpdateTexture(demoTex_, nullptr, px.data(), emu::Nes::kWidth * 4);
}

void EditorApp::drawDemosWindow() {
    if (!showDemos_) {
        demoViewOn_ = false;
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(640, 760), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(360, 120), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Gameplay demos", &showDemos_)) {
        ImGui::End();
        return;
    }
    const Demos& d = doc_.bank().demos;
    if (!d.loaded) {
        ui::textWrappedColored(kWarnText, "This ROM's demo code is not the known one: its demos cannot be edited.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("The title screen plays demos 6, 1, 2, 3, 4, 5 in turn (7 is never played). Each starts with Shadax entering "
                       "a room by an exit; then commands give the game its buttons (bank 0 tbl_BAB2, input at $BACE).");
    const int used = d.bytesUsed();
    ImGui::TextColored(used > kDemoPoolSize ? kErrorText : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "Input: %d / %d bytes for all demos.",
                       used, kDemoPoolSize);

    auto change = [&](auto edit) {
        doc_.beginChange();
        edit(doc_.bank().demos);
        demoViewOn_ = false;
    };
    if (ImGui::BeginTable("demos", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Demo");
        ImGui::TableSetupColumn("Room");
        ImGui::TableSetupColumn("Shadax enters by");
        ImGui::TableSetupColumn("Input");
        ImGui::TableHeadersRow();
        for (int slot : kPlayOrder) {
            const auto k = static_cast<std::size_t>(slot - 1);
            ImGui::PushID(slot);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char label[32];
            std::snprintf(label, sizeof label, "%d%s", slot, slot == 7 ? " (unused)" : "");
            if (ImGui::Selectable(label, demoSlot_ == slot, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                  ImVec2(0, ImGui::GetFrameHeight())))
                demoSlot_ = slot;
            ImGui::TableNextColumn();
            int room = d.room[k];
            if (hexByte("##room", room, 34)) change([&](Demos& x) { x.room[k] = static_cast<u8>(room); });
            ImGui::SameLine();
            if (room < RoomBankLayout::kRoomCount && ImGui::SmallButton("Go")) selectRoom(room);
            ImGui::TableNextColumn();
            int exit = d.exit[k];
            if (exitCombo("##exit", exit, 150)) change([&](Demos& x) { x.exit[k] = static_cast<u8>(exit); });
            if (room < RoomBankLayout::kRoomCount && !(doc_.bank().room(room).exitMask() & exit)) {
                ImGui::SameLine();
                ImGui::TextColored(kWarnText, "(!)");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Room $%02X has no %s exit.", room, exitName(exit));
            }
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            int sharedWith = 0;
            for (int j = 0; j < kDemoCount && !sharedWith; ++j)
                if (j != static_cast<int>(k) && j != 6 && d.inputOf[static_cast<std::size_t>(j)] == d.inputOf[k] && (j < static_cast<int>(k) || slot == 7))
                    sharedWith = j + 1;
            char preview[48];
            if (sharedWith) std::snprintf(preview, sizeof preview, "repeats demo %d", sharedWith);
            else std::snprintf(preview, sizeof preview, "%zu bytes", d.inputs[static_cast<std::size_t>(d.inputOf[k])].size());
            ImGui::SetNextItemWidth(150);
            if (ImGui::BeginCombo("##input", preview)) {
                if (ImGui::Selectable("own input", !sharedWith) && sharedWith)
                    change([&](Demos& x) {
                        x.inputOf[k] = static_cast<int>(x.inputs.size());
                        x.inputs.push_back(x.inputs[static_cast<std::size_t>(d.inputOf[k])]);
                    });
                for (int other : kPlayOrder) {
                    if (other == slot || other == 7) continue;
                    const auto o = static_cast<std::size_t>(other - 1);
                    char label[48];
                    std::snprintf(label, sizeof label, "repeat demo %d (room $%02X)", other, d.room[o]);
                    if (ImGui::Selectable(label, sharedWith == other)) change([&](Demos& x) { repeatDemo(x, slot, other); });
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen("##input"))
                ImGui::SetTooltip("A demo that repeats another needs no input bytes of its own (all demos share %d bytes).", kDemoPoolSize);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::SeparatorText(("Demo " + std::to_string(demoSlot_)).c_str());
    const auto k = static_cast<std::size_t>(demoSlot_ - 1);
    if (!demoViewOn_ || demoViewSlot_ != demoSlot_) {
        if (ImGui::Button("Play")) {
            if (demoRunnerReady()) {
                demoView_ = demoRunner_.machine(doc_.builtPrg(), demoSlot_);
                demoViewOn_ = true;
                demoViewPaused_ = demoViewEnded_ = false;
                demoViewSlot_ = demoSlot_;
            } else {
                setStatus(demoRunnerError_, true);
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Plays the demo in the editor's emulator, as the title screen does.");
    } else {
        if (ImGui::Button(demoViewEnded_ ? "Again" : "Stop")) {
            if (demoViewEnded_) {
                demoView_ = demoRunner_.machine(doc_.builtPrg(), demoSlot_);
                demoViewEnded_ = false;
            } else {
                demoViewOn_ = false;
            }
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(demoViewEnded_);
        if (ImGui::Button(demoViewPaused_ ? "Continue" : "Pause")) demoViewPaused_ = !demoViewPaused_;
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("Speed");
    for (int i = 0; i < 3; ++i) {
        static const char* const kSpeedNames[] = {"0.5x", "1x", "2x"};
        ImGui::SameLine();
        if (ImGui::RadioButton(kSpeedNames[i], demoViewSpeed_ == i)) {
            demoViewSpeed_ = i;
            saveSettings();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Import FCEUX movie (.fm2)...")) {
        if (demoMoviePath_.empty()) {
            const std::string& p = doc_.path();
            const auto slash = p.find_last_of("/\\");
            demoMoviePath_ = (slash == std::string::npos ? std::string() : p.substr(0, slash + 1)) + "FCEUX/movies/";
        }
        pathAction_ = PathAction::ImportDemo;
        openPathPopup_ = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Makes this demo's input from an FCEUX input movie. Record the movie from a savestate made as\n"
                          "Shadax enters the demo's room (boots or not: demos always jump as high as with the magic boots).");

    if (demoViewOn_ && demoViewSlot_ == demoSlot_) {
        stepDemoView();
        if (demoTex_) {
            const float w = std::min(512.f, ImGui::GetContentRegionAvail().x);
            ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(demoTex_)), ImVec2(w, w * 240.f / 256.f));
        }
        const auto& ram = demoView_.ram();
        ui::textWrappedDisabled("Room $%02X, Shadax at X $%02X Y $%02X Z $%02X%s", ram[0x15], ram[0x2D], ram[0x31], ram[0x35],
                            demoViewEnded_ ? " - the demo has ended" : "");
    }

    ui::textWrappedDisabled("Commands (two bytes each; directions hold until Shadax reaches the coordinate):");
    const std::vector<u8>& in = d.inputs[static_cast<std::size_t>(d.inputOf[k])];
    if (ImGui::BeginChild("commands", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        for (std::size_t i = 0; i < in.size(); i += 2) {
            if (in[i] == 0xFF) {
                ImGui::Text("%3zu  FF     end", i / 2);
                break;
            }
            const u8 a = i + 1 < in.size() ? in[i + 1] : 0;
            ImGui::Text("%3zu  %02X %02X  %s", i / 2, in[i], a, describeDemoCommand(in[i], a).c_str());
            if (i == 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("Read when the demo starts; only a wait has any effect here.");
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::drawDemoImportPopup() {
    DemoImport& im = demoImport_;
    if (!im.open) return;
    ImGui::SetNextWindowSizeConstraints(ImVec2(640, 0), ImVec2(640, 10000));
    ImGui::SetNextWindowPos(ImVec2(420, 300), ImGuiCond_Appearing);
    if (im.focus) ImGui::SetNextWindowFocus();
    im.focus = false;
    if (!ImGui::Begin("Import gameplay demo", &im.open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    // Stays above the demos window, which is used alongside (but not above its open combo lists).
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    const Fm2Movie& m = im.movie;
    ImGui::TextWrapped("%s", im.path.c_str());
    ImGui::Text("%zu frames (%.1f s).", m.frames.size(), static_cast<double>(m.frames.size()) / 60.0988);
    if (m.hasRam())
        ImGui::TextWrapped("Starts from a savestate: room $%02X, Shadax entered by %s %d frames before, at X $%02X Y $%02X Z $%02X.", m.room(),
                           exitName(m.exit()), m.framesInRoom(), m.x(), m.y(), m.z());
    else if (m.fromSavestate)
        ImGui::TextColored(kWarnText, "The savestate could not be read: set the room, exit and frames below yourself.");
    else
        ImGui::TextColored(kWarnText, "The movie starts at power-on: it has to start as Shadax enters the room (frames below).");
    if (m.resets) ImGui::TextColored(kWarnText, "The movie resets the console %d times: those frames are played as normal ones.", m.resets);
    int startSelect = 0;
    for (u8 f : m.frames) startSelect += (f & 0x30) != 0;
    if (startSelect) ImGui::TextColored(kWarnText, "Start/Select are pressed on %d frames: left out (Start ends a demo).", startSelect);

    bool changed = false;
    ImGui::SetNextItemWidth(150);
    if (ImGui::BeginCombo("Demo", std::to_string(im.slot).c_str())) {
        for (int s : kPlayOrder) {
            char label[32];
            std::snprintf(label, sizeof label, "%d%s", s, s == 7 ? " (unused)" : "");
            if (ImGui::Selectable(label, s == im.slot)) {
                im.slot = s;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    changed |= hexByte("Room", im.room, 34);
    ImGui::SameLine();
    changed |= exitCombo("Enters by", im.exit, 150);
    ImGui::SetNextItemWidth(100);
    if (ImGui::InputInt("Frames in the room before the movie starts", &im.framesInRoom)) {
        im.framesInRoom = std::clamp(im.framesInRoom, 0, 255);
        changed = true;
    }
    if (changed) im.converted = false;

    if (ImGui::Button("Convert")) {
        im.converted = false;
        im.error.clear();
        if (!demoRunnerReady()) {
            im.error = demoRunnerError_;
        } else {
            const std::vector<u8> prg = doc_.builtPrg();
            const DemoRunner::Run ref = demoRunner_.record(prg, im.slot, im.room, im.exit, m.frames, im.framesInRoom);
            if (!ref.ok) {
                im.error = "Could not play the movie: " + ref.error + ".";
            } else {
                const DemoRunner::Made made = demoRunner_.make(prg, im.slot, im.room, im.exit, ref);
                im.input = made.input;
                im.ticks = ref.ticks;
                im.start = ref.start;
                im.difference = made.difference;
                im.differenceText = made.differenceText;
                im.bytesSaved = made.bytesSaved;
                im.converted = true;
            }
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Plays the movie in the editor's emulator as the demo would start (game ticks, not frames, are\n"
                          "what counts), makes the commands, and plays them to check they do the same.");
    if (!im.error.empty()) ImGui::TextColored(kErrorText, "%s", im.error.c_str());

    Demos after = doc_.bank().demos;
    bool fits = false;
    if (im.converted) {
        setDemoInput(after, im.slot, im.input);
        after.room[static_cast<std::size_t>(im.slot - 1)] = static_cast<u8>(im.room);
        after.exit[static_cast<std::size_t>(im.slot - 1)] = static_cast<u8>(im.exit);
        fits = after.bytesUsed() <= kDemoPoolSize;
        ImGui::Text("%d game ticks, %zu commands: %zu bytes. All demos then: %d / %d bytes.", im.ticks, im.input.size() / 2, im.input.size(),
                    after.bytesUsed(), kDemoPoolSize);
        if (im.bytesSaved)
            wrappedColored(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "(%d bytes saved: held A/B cut down to the presses the game reacts to (a jump starting, B pressed), no walking into walls; "
                           "kept only where the demo still plays exactly the same.)", im.bytesSaved);
        if (!fits)
            wrappedColored(kErrorText,
                               "Too long by %d bytes. Make the movie shorter, or let other demos repeat one (Input column of the "
                               "Gameplay demos window): they then need no bytes.",
                               after.bytesUsed() - kDemoPoolSize);
        if (m.hasRam() && (im.start.x != m.x() || im.start.y != m.y() || im.start.z != m.z() || im.start.room != m.room()))
            wrappedColored(kWarnText,
                               "When the movie starts, the demo has Shadax in room $%02X at X $%02X Y $%02X Z $%02X; the savestate has him at "
                               "room $%02X X $%02X Y $%02X Z $%02X. Check the room, exit and frames.",
                               im.start.room, im.start.x, im.start.y, im.start.z, m.room(), m.x(), m.y(), m.z());
        if (im.difference < 0)
            ImGui::TextColored(kOkText, "Played as a demo, Shadax and the room's objects go exactly where they go in the movie.");
        else if (fits)
            wrappedColored(kWarnText, "Played as a demo, it differs from game tick %d on: %s.", im.difference, im.differenceText.c_str());
    }
    ImGui::BeginDisabled(!im.converted || !fits);
    if (ImGui::Button(("Use for demo " + std::to_string(im.slot)).c_str())) {
        doc_.beginChange();
        doc_.bank().demos = after;
        demoSlot_ = im.slot;
        demoViewOn_ = false;
        setStatus("Demo " + std::to_string(im.slot) + " now plays " + im.path);
        im.open = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) im.open = false;
    ImGui::End();
}

}  // namespace sol
