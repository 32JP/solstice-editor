// soledit — Solstice level editor (SDL2 + Dear ImGui).
//
// usage: soledit [rom.nes] [--select-all] [--resize XX] [--room XX] [--zoom N] [--grid] [--outlines] [--select N] [--select-object N] [--edit-route] [--indicators] [--map-image out.png [--map-image-zoom 2]] [--map-image-window] [--screenshot out.png]
//   --screenshot renders a few frames, saves the window to a PNG and exits (used for testing).
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "app/editor_app.hpp"
#include "core/png.hpp"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

namespace {

bool fileExists(const std::string& p) {
    if (FILE* f = std::fopen(p.c_str(), "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

std::string findDefaultRom() {
    std::vector<std::string> candidates = {"_solstice.nes", "../_solstice.nes", "../../_solstice.nes"};
    if (char* base = SDL_GetBasePath()) {
        const std::string b = base;
        SDL_free(base);
        for (const char* rel : {"_solstice.nes", "../_solstice.nes", "../../_solstice.nes"}) candidates.push_back(b + rel);
    }
    for (const auto& c : candidates)
        if (fileExists(c)) return c;
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    std::string romPath, screenshotPath;
    int room = 0, zoom = 3;
    bool grid = false, outlines = false;
    int selectIndex = -1, selectObject = -1;
    bool editRoute = false, indicators = false, objectsTab = false, rules = false, teleporters = false, demos = false;
    std::string demoMovie;
    int textTab = -1, extrasTab = -1, objEditTab = -1;
    std::string map, events;
    bool mapEdit = false;
    std::string mapImage;  // File > Export rooms as an image, to this file
    bool mapImageWindow = false;
    int mapImageZoom = 1;
    struct Event { int frame; char op; int a, b; };
    std::vector<Event> script;
    int mouseX = -1, mouseY = -1, press = -1, mapZoom = -1;
    int width = 1500, height = 900, tab = -1, resize = -1;
    std::string exportSwitchDir;
    bool selectAll = false, clearPopup = false, clear = false, expandPopup = false, expand = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--room" && i + 1 < argc) room = static_cast<int>(std::strtol(argv[++i], nullptr, 16));
        else if (a == "--zoom" && i + 1 < argc) zoom = std::atoi(argv[++i]);
        else if (a == "--screenshot" && i + 1 < argc) screenshotPath = argv[++i];
        else if (a == "--grid") grid = true;
        else if (a == "--outlines") outlines = true;
        else if (a == "--select" && i + 1 < argc) selectIndex = std::atoi(argv[++i]);
        else if (a == "--select-object" && i + 1 < argc) selectObject = std::atoi(argv[++i]);
        else if (a == "--edit-route") editRoute = true;
        else if (a == "--objects-tab") objectsTab = true;
        else if (a == "--tab" && i + 1 < argc) tab = std::atoi(argv[++i]);  // 1 objects, 2 blocks, 3 specials, 4 tiles
        else if (a == "--teleporters") teleporters = true;
        else if (a == "--demos") demos = true;
        else if (a == "--text" && i + 1 < argc) textTab = std::atoi(argv[++i]);  // Edit text window, tab 0-6
        else if (a == "--edit-objects" && i + 1 < argc) objEditTab = std::atoi(argv[++i]);  // Edit objects window, tab 0-2
        else if (a == "--extras" && i + 1 < argc) extrasTab = std::atoi(argv[++i]);  // Extras window, tab 0-3
        else if (a == "--demo-movie" && i + 1 < argc) demoMovie = argv[++i];
        else if (a == "--rules") rules = true;
        else if (a == "--map" && i + 1 < argc) map = argv[++i];  // small, max, min, hide
        else if (a == "--map-edit") mapEdit = true;
        else if (a == "--map-image" && i + 1 < argc) mapImage = argv[++i];
        else if (a == "--map-image-zoom" && i + 1 < argc) mapImageZoom = std::atoi(argv[++i]);
        else if (a == "--map-image-window") mapImageWindow = true;
        // Scripted input, "frame op a b;...": m x y (mouse), d/u button (down, up), k/K key (ImGuiKey down, up).
        else if (a == "--events" && i + 1 < argc) events = argv[++i];
        else if (a == "--map-zoom" && i + 1 < argc) mapZoom = std::atoi(argv[++i]);
        else if (a == "--mouse" && i + 2 < argc) mouseX = std::atoi(argv[i + 1]), mouseY = std::atoi(argv[i + 2]), i += 2;
        else if (a == "--press" && i + 1 < argc) press = std::atoi(argv[++i]);  // with --mouse: 0 left, 1 right, 2 middle (drags)
        else if (a == "--clear-popup") clearPopup = true;
        else if (a == "--export-switch-popup" && i + 1 < argc) exportSwitchDir = argv[++i];  // after Export to disassembly
        else if (a == "--expand-popup") expandPopup = true;  // File > Expand ROM to 256 KB's question
        else if (a == "--expand") expand = true;             // expand the ROM without asking
        else if (a == "--clear") clear = true;
        else if (a == "--select-all") selectAll = true;
        else if (a == "--resize" && i + 1 < argc) resize = static_cast<int>(std::strtol(argv[++i], nullptr, 16));
        else if (a == "--size" && i + 2 < argc) width = std::atoi(argv[++i]), height = std::atoi(argv[++i]);
        else if (a == "--indicators") indicators = true;
        else romPath = a;
    }
    for (std::size_t p = 0; p < events.size();) {
        Event e{0, ' ', 0, 0};
        if (std::sscanf(events.c_str() + p, "%d %c %d %d", &e.frame, &e.op, &e.a, &e.b) >= 3) script.push_back(e);
        p = events.find(';', p);
        if (p == std::string::npos) break;
        ++p;
    }
    const int lastFrame = script.empty() ? 0 : script.back().frame + 8;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    SDL_Window* window = SDL_CreateWindow("Solstice Editor", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                              (screenshotPath.empty() ? 0 : SDL_WINDOW_HIDDEN));
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!window || !renderer) {
        std::fprintf(stderr, "SDL window/renderer: %s\n", SDL_GetError());
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // Keyboard navigation stays off: arrow keys move the selected block instead.
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);

    int exitCode = 0;
    {
        sol::EditorApp app(renderer);
        app.setZoom(zoom);
        app.setOverlays(grid, outlines);
        if (!screenshotPath.empty()) app.setSettingsReadOnly();
        // No ROM given: the one opened last time; the first time (or when it is gone), the Open ROM window.
        if (romPath.empty()) romPath = app.lastRom();
        if (romPath.empty() && screenshotPath.empty()) app.requestOpenRom();
        if (romPath.empty() && !screenshotPath.empty()) romPath = findDefaultRom();
        if (!romPath.empty() && app.openRom(romPath)) {
            app.selectRoom(room, false);
            if (selectIndex >= 0) app.selectBlock(selectIndex);
            if (selectObject >= 0) app.selectObject(selectObject);
            if (editRoute) app.requestRouteMode();
            if (objectsTab) app.requestObjectsTab();
            if (tab >= 0) app.requestTab(tab);
            if (teleporters) app.openTeleporterWindow();
            if (demos) app.openDemosWindow();
            if (textTab >= 0) app.openTextWindow(textTab);
            if (extrasTab >= 0) app.openExtrasWindow(extrasTab);
            if (objEditTab >= 0) app.openObjectEditWindow(objEditTab);
            if (!demoMovie.empty()) app.importDemoMovie(demoMovie);
            if (rules) app.openRuleLists();
            if (mapZoom >= 0) app.setMapZoomLevel(mapZoom);
            if (!map.empty()) app.setMapView(map != "hide", map == "max", map == "min");
            if (mapEdit) app.setMapEdit(true);
            if (selectAll) app.selectAllBlocks();
            if (clear) app.clearAllData();
            if (clearPopup) app.requestClearPopup();
            if (expand) app.expandRom();
            if (expandPopup) app.requestExpandPopup();
            if (!exportSwitchDir.empty()) app.requestExportSwitchPopup(exportSwitchDir);
            if (resize >= 0) app.requestResizeTo(resize);
            if (indicators) app.setIndicators(true);
            if (mapImageWindow) app.openMapImageWindow();
            if (!mapImage.empty()) app.requestMapImage(mapImage, mapImageZoom);
        } else if (screenshotPath.empty()) {
            app.requestOpenRom();
        }
        std::string lastTitle;
        int frames = 0;
        bool running = true;
        while (running && !app.quitRequested()) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                ImGui_ImplSDL2_ProcessEvent(&e);
                if (e.type == SDL_QUIT) app.requestQuit();
                if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE &&
                    e.window.windowID == SDL_GetWindowID(window))
                    app.requestQuit();
            }
            ImGui_ImplSDLRenderer2_NewFrame();
            ImGui_ImplSDL2_NewFrame();
            if (!screenshotPath.empty() && mouseX >= 0) {  // scripted mouse
                io.AddMousePosEvent(static_cast<float>(press == 2 && frames > 8 ? mouseX + 60 : mouseX), static_cast<float>(mouseY));
                if (press >= 0 && frames == 6) io.AddMouseButtonEvent(press, true);
                if (press >= 0 && frames == 10) io.AddMouseButtonEvent(press, false);
            }
            for (const auto& ev : script) {
                if (ev.frame != frames) continue;
                if (ev.op == 'm') mouseX = ev.a, mouseY = ev.b;
                else if (ev.op == 'd' || ev.op == 'u') io.AddMouseButtonEvent(ev.a, ev.op == 'd');
                else if (ev.op == 'k' || ev.op == 'K') io.AddKeyEvent(static_cast<ImGuiKey>(ev.a), ev.op == 'k');
                else if (ev.op == 't') io.AddInputCharacter(static_cast<unsigned>(ev.a));  // type a character
            }
            if (!script.empty() && mouseX >= 0) io.AddMousePosEvent(static_cast<float>(mouseX), static_cast<float>(mouseY));
            ImGui::NewFrame();
            app.frame();
            const std::string title = app.windowTitle();
            if (title != lastTitle) {
                SDL_SetWindowTitle(window, title.c_str());
                lastTitle = title;
            }
            ImGui::Render();
            SDL_RenderSetScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            SDL_SetRenderDrawColor(renderer, 30, 30, 30, 255);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);

            if (!screenshotPath.empty() && ++frames >= (lastFrame ? lastFrame : mouseX >= 0 ? 70 : 6)) {
                int w = 0, h = 0;
                SDL_GetRendererOutputSize(renderer, &w, &h);
                std::vector<std::uint32_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
                SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, px.data(), w * 4);
                for (auto& p : px) p |= 0xFF000000u;
                exitCode = sol::writePng(screenshotPath, w, h, px) ? 0 : 1;
                running = false;
            }
            SDL_RenderPresent(renderer);
            if (screenshotPath.empty()) ++frames;
        }
    }

    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return exitCode;
}
