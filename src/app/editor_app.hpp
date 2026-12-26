#pragma once
// Room editor UI: room list, emulator-rendered canvas with editing tools, property panels.
//
// Editing model: each frame the panels and canvas edit `work_`, a copy of the current room.
// commitWork() compares it with the document and records an undo step when it changed;
// continuous edits (dragging a value or a block) are coalesced into one undo step.
#include <array>
#include <functional>
#include <future>
#include <string>
#include <vector>

#include <SDL.h>

#include "imgui.h"

#include "app/document.hpp"
#include "app/iso.hpp"
#include "core/asm_project.hpp"
#include "core/fm2.hpp"
#include "core/lint.hpp"
#include "core/worldmap_edit.hpp"
#include "render/demo_runner.hpp"
#include "render/room_renderer.hpp"

namespace sol {

class EditorApp {
public:
    explicit EditorApp(SDL_Renderer* renderer) : sdl_(renderer) { loadSettings(); }
    ~EditorApp();
    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    bool openRom(const std::string& path);  // a .nes file, or the disassembly folder (openProject)
    bool openProject(const std::string& dir);
    // The ROM opened last time (settings), if it still exists; empty the first time.
    std::string lastRom() const;
    void requestOpenRom() {
        pathAction_ = PathAction::OpenRom;
        openPathPopup_ = true;
    }
    void setSettingsReadOnly() { settingsReadOnly_ = true; }  // screenshots/tests leave the user's settings alone
    void selectRoom(int id, bool recordHistory = true);
    void frame();
    void requestQuit();  // asks about unsaved changes first
    bool quitRequested() const { return quit_; }
    void setZoom(int z) { zoom_ = z < 1 ? 1 : (z > 4 ? 4 : z); }
    void setOverlays(bool grid, bool outlines) {
        showGrid_ = grid;
        showAllOutlines_ = outlines;
    }
    std::string windowTitle() const;
    // For screenshots/tests: select normal block `index` (0-based) in the current room.
    void selectBlock(int index) { selected_ = {Kind::Block, index}; }
    void selectObject(int index) {
        tool_ = Tool::SelectObjects;
        selected_ = {Kind::Object, index};
    }
    void setIndicators(bool on) {  // all of them, whatever the settings say
        showIndicators_ = on;
        if (on) indicators_ = IndicatorOptions{};
    }
    void requestRouteMode() { pendingRouteMode_ = true; }
    void requestObjectsTab() { focusObjectsTab_ = true; }
    void requestTab(int tab) { if (tab == 1) focusObjectsTab_ = true; else focusTab_ = tab; }  // 2 blocks, 3 specials, 4 tiles
    // For screenshots: select every block and special block / ask to resize the room.
    void selectAllBlocks() {
        std::vector<Pick> all;
        for (int i = 0; i < static_cast<int>(work_.blocks.size()); ++i) all.push_back({Kind::Block, i});
        for (int i = 0; i < static_cast<int>(work_.specials.size()); ++i) all.push_back({Kind::Special, i});
        setSelection(all, all.empty() ? Pick{} : all.front());
    }
    void requestResizeTo(int size) { requestResize(static_cast<u8>(size)); }
    void openTeleporterWindow() { showTeleporters_ = true; }
    void openDemosWindow() { showDemos_ = true; }
    void openTextWindow(int tab) { showTexts_ = true; textTabRequest_ = tab; }
    void openExtrasWindow(int tab) { showExtras_ = true; extrasTabRequest_ = tab; }
    void openObjectEditWindow(int tab);  // 0 spike balls, 1 hats and potions, 2 climbers
    void importDemoMovie(const std::string& path) { showDemos_ = true; openDemoMovie(path); }
    void requestClearPopup() { openClearPopup_ = true; }
    void clearAllData();  // File > Clear all room data, without asking
    void requestExpandPopup() { openExpandPopup_ = true; }
    void expandRom();  // File > Expand ROM to 256 KB, without asking
    void setMapView(bool shown, bool maximized, bool minimized) {  // for screenshots
        showWorldMap_ = shown;
        mapMaximized_ = maximized;
        mapMinimized_ = minimized;
    }
    void setMapEdit(bool on);
    void setMapZoomLevel(int index) { mapZoom_ = index < 0 ? 0 : index >= mapZoomCount() ? mapZoomCount() - 1 : index; }
    void openRuleLists() { showExitRules_ = showObjectRules_ = true; }  // enters route editing once a climber is selected
    // For screenshots/tests: File > Export rooms as an image, run to the end in the next frame.
    void requestMapImage(const std::string& path, int zoom) {
        pendingMapImage_ = path;
        pendingMapImageZoom_ = zoom;
    }
    void openMapImageWindow();

private:
    enum class Kind { None, Block, Special, Object, Arrival };  // Arrival: Shadax (one-way teleporter), index = table entry
    static bool objectLike(Kind k) { return k == Kind::Object || k == Kind::Arrival; }
    struct Pick {
        Kind kind = Kind::None;
        int index = -1;
        bool operator==(const Pick& o) const { return kind == o.kind && index == o.index; }
        bool operator!=(const Pick& o) const { return !(*this == o); }
    };
    enum class Tool { SelectBlocks, SelectObjects, AddBlock, AddSpecial, AddObject, EditRoute };
    enum class PathAction { None, OpenRom, SaveRom, ExportJson, ImportJson, ImportDemo, EmulatorPath, ExportAsm, OpenAsm };

    // frame parts (editor_app.cpp)
    void handleShortcuts();
    void drawMenuBar();
    void drawRoomList();
    void drawToolbar();
    void drawCanvasView();  // the scrolling area of the canvas, with the room centred in it
    void drawCanvas();
    ImVec2 canvasPos_{};    // where the room image goes inside it
    struct CanvasView {     // recentred when one of these changes
        int room = -1, zoom = 0, size = 0;
        float w = 0, h = 0;
        bool operator==(const CanvasView& o) const {
            return room == o.room && zoom == o.zoom && size == o.size && w == o.w && h == o.h;
        }
    } canvasView_;
    void drawStatusBar();
    void drawPathPopup();
    void drawQuitPopup();
    void drawClearPopup();
    bool openClearPopup_ = false;
    void drawExpandPopup();
    bool openExpandPopup_ = false;
    // After File > Export to disassembly into another folder: keep what is open, or open the exported one.
    void drawExportSwitchPopup();
    std::string exportedDir_;
    bool openExportSwitchPopup_ = false;

public:
    void requestExportSwitchPopup(const std::string& dir) {  // --export-switch-popup (screenshots)
        exportedDir_ = dir;
        openExportSwitchPopup_ = true;
    }

private:
    std::string expandBlockedWhy_;  // non-empty: the open disassembly cannot build a 256 KB ROM (File menu)
    double clearPopupTime_ = 0;  // when it opened: Yes unlocks 3 seconds later
    void commitWork();
    void setTool(Tool t);
    bool inCutscene() const { return isCutsceneRoom(current_); }  // the intro or ending room is open
    void drawCutsceneNote();     // what is different about them (editor_panels.cpp)
    void drawCutscenePalette();  // their shared palette
    void refreshRender();
    bool refuseUnbuildable(const std::string& error);
    bool prepareBuiltRom();                    // solves tiles of modified rooms, applies needed fixes
    bool saveRomTo(const std::string& path);  // prepareBuiltRom, then saves
    bool exportAsmTo(const std::string& dir); // prepareBuiltRom, then writes it into the disassembly
    bool adoptDocument(Document&& doc, const std::string& shownPath);  // the rest of opening a ROM

    // Disassembly folder opened as a project (editor_project.cpp, PLAN.md phase 2)
    struct ProjectBuildResult {
        bool ok = false;
        AsmProjectBuild build;
        std::string error;
        AsmFingerprint print;  // the files as they were when the build started
    };
    enum class ProjectLoad { None, Reload, ReloadDiscard };
    std::string projectDir_;                 // non-empty: Save writes to this disassembly
    AsmFingerprint projectPrint_;            // its files as last assembled, saved or ignored
    std::vector<std::string> projectMoved_;  // labels not at the address in their name (followed: core/layout.hpp)
    std::vector<AsmLabel> projectLabels_;    // the labels the layout is set from (empty: a plain ROM)
    std::vector<std::string> projectChanged_;
    double projectCheckTime_ = 0;
    ProjectLoad projectLoad_ = ProjectLoad::None;
    std::future<ProjectBuildResult> projectFuture_;
    bool openProjectPopup_ = false;
    static ProjectBuildResult buildProject(const std::string& dir);
    void applyProjectBuild(const std::string& dir, ProjectBuildResult&& r);
    void pollProject();         // each frame: a finished build, or files changed on disk
    void startProjectReload(ProjectLoad kind);
    bool saveProject();         // Ctrl+S with a project: export into it
    bool savingBlocked();          // an uncertain table address (core/layout.hpp): sets the status
    std::string movedNote() const;  // " Code changes moved N labels ..." or ""
    std::string tablesNote() const;  // " The code that uses the credit checkpoints ... is not where ..." or ""
    void drawProjectPopup();
    bool optimizeTiles();                     // current room ran out of CHR tiles: try shared tiles
    bool checkKeyExitTiles(int id, std::vector<LintIssue>* issues);  // applies the key-exit fix if needed
    bool fixManualTiles(int id, std::vector<LintIssue>* issues);     // corrects wrong manual tiles (undoable)
    void fixAllRooms();

    // property panels (editor_panels.cpp)
    void drawProperties();
    void drawRoomTab();
    void drawExitsSection();
    void drawObjectsTab();
    void drawBlocksTab();
    void drawSpecialsTab();
    void drawTilesTab();
    void drawProblems();

    // editing helpers
    Pick hitTest(Vec2 p) const;
    std::array<Vec2, 6> outlineOf(Pick p) const;
    u8* pickXY(Pick p);
    u8* pickZ(Pick p);
    // Selection (editor_select.cpp). selected_ is the primary item (shown in the panels); multi_
    // holds every selected item when several are, and only counts while it contains selected_.
    std::vector<Pick> selection() const;
    bool isSelected(Pick p) const;
    void setSelection(std::vector<Pick> picks, Pick primary);
    bool pickValid(Pick p) const;
    void validateSelection();
    void pickPos(Pick p, int& lo, int& hi, int& z) const;
    void setPickPos(Pick p, int lo, int hi, int z);
    bool moveSelection(int dlo, int dhi, int dz);  // false when nothing could move
    void deleteSelection();
    void duplicateSelection();
    bool canRotateSelection() const;  // an object that uses its starting direction is selected
    void rotateSelection();           // starting direction SE -> SW -> NW -> NE -> SE
    void reorderSelection(int delta);  // -1 = earlier (drawn below), +1 = later (drawn on top)
    struct Bounds {
        int lo, hi;  // largest X (low nibble) and Y (high nibble) inside the room
    };
    Bounds boundsFor(Kind k, u8 size) const;
    bool inBounds(Kind k, int lo, int hi) const;  // allowOutOfBounds_: anywhere in 0-15
    int zMax(Kind k, int current) const;  // highest Z; a value already above it may stay
    int positionMax(Kind k, bool high, int current) const;
    struct OutOfBounds {
        std::vector<int> blocks, specials, sprites, pairs;  // pairs: of the teleporter table
        std::vector<ExitSide> exits;
        bool empty() const { return blocks.empty() && specials.empty() && sprites.empty() && pairs.empty() && exits.empty(); }
    };
    OutOfBounds outOfBounds(const Room& r, u8 size) const;
    void requestResize(u8 size);
    void applySize(u8 size);
    // Show and edit every secondary floor row/bit: the user's setting, or room $E5's original floor.
    bool showAllFloor() const { return showAllFloorBits_ || floorOverride_; }
    bool showAllFloorBits_ = false;  // persisted
    bool floorOverride_ = false;     // set when room $E5 is opened with its original floor
    void drawResizePopup();
    std::vector<Pick> multi_;
    bool allowOutOfBounds_ = false;  // persisted in the user's settings
    bool boxSelecting_ = false;
    Vec2 boxStart_{};
    bool dragMoved_ = false;
    bool clickedInMulti_ = false;  // pressed on one of several selected items: select only it if not dragged
    Pick clickedPick_;
    bool canvasHovered_ = false;
    float wheelAccum_ = 0;
    int pendingSize_ = -1;
    bool openResizePopup_ = false;
    void addBlockAt(int lo, int hi, int z);
    void addSpecialAt(int lo, int hi, int z);
    u8 defaultSpecialGraphics(u8 type) const;
    int stackTop(int lo, int hi) const;  // first free Z on a cell
    void copyRoomToClipboard();
    void pasteRoomFromClipboard();

    void uploadTextures();
    void composeRoomImage(const Room& r, const RoomRender& main, const RoomRender& special, const RoomRender& exitShown,
                          const RoomRender& exitHidden, bool ghosts, bool hiddenSeeThrough, std::vector<std::uint32_t>& img,
                          std::vector<std::uint32_t>& bg) const;
    void updateChrTexture();
    void goBack();
    void goForward();
    void setStatus(const std::string& s, bool error = false);

    SDL_Renderer* sdl_;
    SDL_Texture* roomTex_ = nullptr;
    SDL_Texture* bgTex_ = nullptr;
    SDL_Texture* chrTex_ = nullptr;

    Document doc_;
    RoomRenderer renderer_;
    IsoProjection iso_;
    bool loaded_ = false;

    int current_ = -1;
    Room work_;
    unsigned renderedVersion_ = ~0u;
    int renderedRoom_ = -1;
    RoomRender render_;
    // The same room with disappearing blocks removed and appearing blocks shown (empty when the
    // room has neither); blended into the display inside those blocks' outlines.
    RoomRender specialVariant_;
    // Exits that keys/detonators/staff pieces hide: the room with them all open and all closed
    // (empty when there are none); blended where the two differ.
    RoomRender exitShown_, exitHidden_;
    double renderMs_ = 0;
    std::string buildError_;
    std::vector<LintIssue> issues_;
    std::vector<int> back_, forward_;

    // view
    int zoom_ = 3;
    bool showSprites_ = true, showGrid_ = false, showAllOutlines_ = false;
    bool showLockedExitsOpen_ = true;  // exits opened by keys/detonators drawn open
    int chrPalette_ = 0;
    bool scrollListToCurrent_ = false;

    // editing
    Tool tool_ = Tool::SelectBlocks;
    u8 newBlockGraphics_ = 0;
    bool newBlockAuto_ = true;
    u8 newSpecialType_ = kSpecialSpikes;
    // Special tab "Test in the emulator" (RoomRenderer::testSpecialBlock): one block per frame.
    // Results stay valid while the room is unchanged.
    std::vector<RoomRenderer::SpecialTest> specialTests_;
    std::vector<bool> specialTested_;
    Room specialTestRoom_;
    int specialTestRoomId_ = -1, specialTestNext_ = -1;
    std::vector<u8> specialTestPrg_;
    bool specialTestsValid() const { return specialTestRoomId_ == current_ && specialTestRoom_ == work_; }
    void stepSpecialTests();
    Pick hovered_, selected_;
    bool dragging_ = false;
    float dragZ_ = 0;
    bool hasGhost_ = false;
    int ghostLo_ = 0, ghostHi_ = 0, ghostZ_ = 0;
    int pendingHistory_ = 0;
    bool optimizing_ = false;
    bool checkingManual_ = false;
    bool manualCheckPending_ = false;
    u8 newSpecialGraphics_ = 0;
    u8 newObjectId_ = 0x0E;
    Vec2 dragOffset_{};           // objects: grab point relative to the object's position (nibbles)
    bool ghostIsObject_ = false;

    // objects (editor_objects.cpp)
    bool isBlockTool() const { return tool_ == Tool::SelectBlocks || tool_ == Tool::AddBlock || tool_ == Tool::AddSpecial; }
    Pick hitTestObjects(Vec2 p) const;
    Vec2 objectBox(int index) const;  // top-left of the 16x32 box
    void drawObjectOverlays(ImDrawList* dl, Vec2 origin, float zoom);
    void drawObjectIndicator(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s, bool emphasise, float lift = 0);
    void drawObjectShadow(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s);
    void drawSpecialIndicators(ImDrawList* dl, Vec2 origin, float zoom);
    void renderSpecialVariant();
    RoomRender specialVariantOf(int id);  // the room with disappearing/appearing blocks swapped (empty: none)

    // wall-climber routes (editor_routes.cpp). Routes are global (bank 3), edited in workRoutes_
    // like work_ and committed with it.
    bool selectedIsClimber() const;
    void enterRouteMode();
    RouteSimulation routeSimFor(const Sprite& s) const;
    Vec2 routePoint(int x, int y, int z) const;  // screen point (NES px) of game X/Y/Z on the surface below
    std::vector<ImU32> climberColours() const;             // per object index; distinct, away from the room palette
    void drawClimberRoute(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s, int index, bool emphasise, Vec2 labelAt);
    void routeCanvasInput(Vec2 p, bool canvasHovered);
    void drawRoutePanel(const Sprite& s, int index);
    ClimberRoutes workRoutes_;
    int routeDrag_ = -1, routeHover_ = -1;  // route entry being dragged / under the mouse
    int routeDragLevel_ = 0;                // height (block level) of the dragged point when grabbed
    bool routeAdding() const { return tool_ == Tool::EditRoute && selected_ == routeAddFor_ && selected_.kind == Kind::Object; }
    void setRouteAdding(bool on);
    void routeAddInput(Vec2 p, bool canvasHovered);
    void routeFloorPoint(Vec2 p, int& x, int& y) const;  // game X/Y (half-block steps) of the surface under the mouse
    Pick routeAddFor_;                       // "Add entries via room editor" is on for this climber
    std::vector<RouteSegment> routeGhost_;   // what a click would add, and the number of its first entry
    int routeGhostEntry_ = 0;
    bool routeMoving_ = false;               // the climber is dragged with the right button
    bool pendingRouteMode_ = false;
    bool focusObjectsTab_ = false;  // show the Objects tab (route list) on the next frame
    void addObjectAt(int lo, int hi, int z);
    // Rooms (other than `room`/`sprite`) where object `id` is placed.
    std::vector<int> roomsWithObject(u8 id, int room, int sprite) const;
    bool objectIdAllowed(u8 id, int room, int sprite, std::string* why) const;  // credits must stay unique
    void noteObjectIdChange(u8 id, int sprite);  // warns once about duplicate unique items
    void drawDuplicatePopup();

    // Exits/objects hidden by keys, detonators and staff pieces (editor_triggers.cpp). The bank 0
    // tables are edited in workTriggers_ like work_ and committed with it.
    TriggerTables workTriggers_;
    Teleporters workTeleporters_;  // likewise (editor_teleporters.cpp)
    bool canAddTeleporter(std::string* why = nullptr) const;  // one per room, 6 rooms
    // Why special block `index` (== count: a new one) cannot have type byte `type`; empty = it can.
    std::string specialTypeBlocked(int index, u8 type) const;
    void syncTeleportersWithBlocks();  // the one-per-room limit; pairs go with their block
    void drawTeleporterWindow();
    // Shadax where teleporters of other rooms put him.
    std::vector<TeleporterArrival> arrivals() const;
    Vec2 arrivalBox(int entry) const;
    Vec2 pickBox(Pick p) const { return p.kind == Kind::Arrival ? arrivalBox(p.index) : objectBox(p.index); }
    void drawArrivals(ImDrawList* dl, Vec2 origin, float zoom, bool shadows);  // Shadax himself
    void drawArrivalLabels(ImDrawList* dl, Vec2 origin, float zoom);            // "from $xx"
    void drawArrivalsSection();
    void makePlayerTexture();
    bool editsHitShadax();  // the frame's edits would put something inside him: undoes them
    bool editsPutObjectsInBlocks();  // the frame's edits would put an object inside a block (or the reverse): undoes them
    // The room's teleporter is being removed: asks whether its pair stays (one-way).
    void drawTeleporterRemovePopup();
    struct PendingRemoval {
        bool asking = false, open = false, decided = false;
        int room = -1;
        unsigned version = 0;
        Room work;
        ClimberRoutes routes;
        TriggerTables triggers;
        Teleporters teleporters;
        std::string partner;
    } teleRemoval_;
    SDL_Texture* playerTex_ = nullptr;
    std::vector<std::uint32_t> playerPx_;  // its pixels (0xAARRGGBB), for the image export
    static constexpr int kPlayerTexW = 32, kPlayerTexH = 48, kPlayerTexX = 8, kPlayerTexY = 8;  // X/Y: the object box in it
    bool hasTeleporter() const;
    bool showTeleporters_ = false;

    // Title-screen gameplay demos (editor_demos.cpp)
    void drawDemosWindow();
    void drawDemoImportPopup();
    bool demoRunnerReady();
    void openDemoMovie(const std::string& path);  // from the path popup
    void stepDemoView();
    bool showDemos_ = false;
    // Tools > Edit text (editor_text.cpp)
    void drawTextWindow();
    bool showTexts_ = false;
    int textTabRequest_ = -1;  // for screenshots: open this tab
    int textCut_ = 0, textGameOverPage_ = 0, textBig_ = 0, textTitlePage_ = 0, textEndPage_ = 0, textCreditLine_ = -1;
    int textBigObject_ = 0;  // which of the objects with that text is shown (staff pieces look different)
    std::string textMessage_;
    // Tools > Edit text: the screen as the game draws it, redrawn when the ROM or what is shown changes.
    SDL_Texture* screenTex_ = nullptr;
    ScreenRender screen_;
    int screenKind_ = -1, screenIndex_ = 0;
    unsigned screenVersion_ = 0;
    const ScreenRender& textScreen(GameScreen screen, int index);
    // Tools > Extras (editor_extras.cpp)
    void drawExtrasWindow();
    bool showExtras_ = false;
    int extrasTabRequest_ = -1;
    int extrasPresentsPal_ = 1, extrasTile_ = 1;
    std::string extrasMessage_;
    bool drawCompletionRate(GameExtras& e);  // true: `e` was changed
    // "Set to 100% on every save", remembered in the settings for each ROM or disassembly folder it is on for.
    bool autoCompletion_ = false;
    std::vector<std::string> autoCompletionFiles_;
    void loadAutoCompletion(const std::string& path);
    void rememberAutoCompletion(const std::string& path);
    void applyAutoCompletion();  // before the ROM is written anywhere
    // Tools > Edit objects (editor_objedit.cpp)
    void drawObjectEditWindow();
    std::array<u8, 2> newObjectColours(u8 id) const;
    bool showObjectEdits_ = false;
    int objectEditTabRequest_ = -1;
    bool objectEditRecolour_ = true;
    std::vector<u8> recoloured_;  // item IDs that became another item this frame
    int demoSlot_ = 6;
    DemoRunner demoRunner_;
    bool demoRunnerTried_ = false;
    std::string demoRunnerError_;
    std::string demoMoviePath_;
    struct DemoImport {
        bool open = false, focus = false;
        std::string path;
        Fm2Movie movie;
        int slot = 6, room = 0, exit = 1, framesInRoom = 0;
        bool converted = false;
        std::string error;
        std::vector<u8> input;
        int ticks = 0;
        int difference = -1;  // first tick where the demo differs from the movie, -1 = none
        std::string differenceText;
        int bytesSaved = 0;
        DemoEvent start;
    } demoImport_;
    emu::Nes demoView_;
    bool demoViewOn_ = false, demoViewPaused_ = false, demoViewEnded_ = false;
    int demoViewSlot_ = 0;
    int demoViewSpeed_ = 1;       // 0.5x, 1x, 2x (persisted)
    float demoViewFrames_ = 0;    // NES frames owed to the preview
    SDL_Texture* demoTex_ = nullptr;
    int teleporterPick_ = -1;
    std::string lastSyncMessage_;
    std::vector<int> currentRoomIds() const;     // the current room ID and IDs sharing its data
    bool objectHiddenInEditor(int index) const;  // triggered detonators: follow their detonator, not drawn
    bool triggerItemCombo(const char* id, u8& item, float width);
    void drawExitTriggersSection();
    void drawExitTriggerNote(u8 exitBit);
    void drawObjectTriggersSection();
    void drawObjectTriggerNote(int index);
    void renderExitVariant();
    void exitVariantsOf(int id, RoomRender& shown, RoomRender& hidden);  // conditional exits all open / all closed
    void syncTriggersWithObjects();  // rules follow moved/removed objects; detonator pairs
    void askConfirm(std::string text, std::function<void()> action, std::string yes = "Yes");
    void drawConfirmPopup();
    struct StatusPiece {
        std::string text;
        ImVec4 colour;
        bool newRow;
    };
    std::vector<StatusPiece> statusPieces() const;
    // statusPieces() with any piece wider than `width` broken at spaces into rows that fit.
    std::vector<StatusPiece> statusPieces(float width) const;
    int statusBarRows(float width) const;
    void drawRuleListWindows();
    bool showExitRules_ = false, showObjectRules_ = false;
    int focusTab_ = -1;
    std::string confirmText_, confirmYes_;
    std::function<void()> confirmAction_;
    bool openConfirmPopup_ = false;
    // Object ID picker: placeable IDs only; credits used elsewhere are disabled. sprite = -1 for new objects.
    bool objectIdCombo(const char* label, u8& id, int sprite, float width);
    void loadSettings();
    void saveSettings();
    // View > Object indicators: what is drawn over the room. showIndicators_ (I) hides them all at once and keeps
    // which ones are on for when it is turned on again.
    struct IndicatorOptions {
        bool routes = true;      // climber routes (with their "climbs, route $xx" label)
        bool directions = true;  // objects' starting direction
        bool movement = true;    // how objects move (back and forth, turning, up and down, falling)
        bool specials = true;    // special block marks (teleporter, conveyor, ...)
        bool labels = true;      // object names (Pick-up, Staff 1, ...)
        bool arrivals = true;    // Shadax where a teleporter brings him (and "from $xx")
    };
    bool showIndicators_ = true;
    IndicatorOptions indicators_;
    IndicatorOptions drawing_;               // what the drawing functions show right now
    IndicatorOptions roomIndicators() const;  // what the room view shows
    void indicatorMenuItems(IndicatorOptions& o, bool menu);  // menu items, or checkboxes
    bool showShadows_ = true;
    bool showSpecialGhosts_ = true;   // disappearing/appearing special blocks drawn see-through
    bool showHiddenObjects_ = true;   // draw objects the game hides until a key/detonator/staff event, see-through
    bool warnDuplicateItems_ = true;   // persisted in the user's settings

    // File > Export rooms as an image (editor_mapimage.cpp)
    struct MapImageOptions {
        bool sprites = true, indicators = true, shadows = true, specialGhosts = true, hiddenSeeThrough = true, lockedOpen = true;
        IndicatorOptions which;
        bool roomIds = true, links = true;
        bool hideShortSteps = true;  // no line between rooms right next to each other with exits at different heights
        int zoom = 1, spacing = 1;  // spacing: extra blocks between linked rooms at least (more where needed)
    };
    struct MapImageRoom {
        std::vector<std::uint32_t> pixels;  // 256x240 as the room view shows it (empty: not rendered)
        std::uint32_t backdrop = 0;
        std::vector<std::uint8_t> inside;   // 0: backdrop reached from the edge (left out of the picture)
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0; // what is not backdrop (inclusive)
    };
    bool showMapImage_ = false;
    MapImageOptions mapImg_;
    char mapImgPath_[1024] = "";
    bool mapImgRunning_ = false, mapImgWriting_ = false, mapImgError_ = false;
    int mapImgNext_ = 0;
    unsigned mapImgVersion_ = 0;
    std::vector<MapImageRoom> mapImgRooms_;  // by room ID
    std::string mapImgResult_;
    std::string pendingMapImage_;
    int pendingMapImageZoom_ = 1;
    void drawMapImageWindow();
    void startMapImage();
    bool stepMapImage(double budgetMs);
    bool writeMapImage(std::string* message);
    void exportMapImageNow(const std::string& path, int zoom);
    std::string duplicateMessage_;
    bool openDuplicatePopup_ = false;
    std::string settingsPath_;
    bool settingsReadOnly_ = false;
    std::string lastRom_;       // persisted: opened again on start
    std::string emulatorPath_;  // persisted: Emulator > Run
    std::string asmDir_;        // persisted: File > Export to disassembly
    struct PalettePreset {
        std::string name;
        std::array<u8, 3> colors{};
    };
    std::vector<PalettePreset> palettePresets_;  // the user's own (persisted); built-in ones in editor_files.cpp

    // editor_files.cpp: file lists in the path window, the external emulator, palette presets
    struct FoundFiles {
        std::string root;                 // folder searched (shown as a heading)
        std::vector<std::string> files;   // paths relative to root
    };
    std::vector<FoundFiles> foundFiles_;
    void scanFiles(const std::vector<std::string>& extensions, const std::vector<std::string>& nameHints = {});
    bool drawFoundFiles();  // the list under the path field; true on double click
    void runInEmulator();
    void drawEmulatorMenu();
    void drawPaletteTools(Room& r);
    bool openCopyPalette_ = false, openSavePreset_ = false;
    u8 copyPaletteRoom_ = 0;
    char presetName_[64] = {};

    // world map (editor_worldmap.cpp)
    void updateWorldMap();  // after an edit or room change; adds its problems to issues_
    void drawWorldMap();
    int teleportRoom(int id) const;
    // Teleporters, room IDs and items: for zooms where they fit a floor tile.
    void drawMapLabels(ImDrawList* dl, ImVec2 v0, ImVec2 v1, ImVec2 o, float cLo, float cHi, float u);
    void setMapZoom(int index, ImVec2 anchor = ImVec2(0, 0));
    static int mapZoomCount();
    static float mapZoomScale(int index);
    WorldMap map_;
    bool showWorldMap_ = true, mapMaximized_ = false, mapMinimized_ = false;  // persisted
    int mapZoom_ = 5;                                                         // persisted
    float mapW_ = 250, mapH_ = 250;  // the small map's size, dragged at its bottom-right corner (persisted)
    ImVec2 mapPan_{};  // pixels; 0,0 = the current room in the centre
    ImVec2 mapAreaPos_{}, mapAreaSize_{};  // the canvas pane below the toolbar
    float mapWheel_ = 0;
    int mapHover_ = -1, mapMenuRoom_ = 0;
    double mapHoverTime_ = 0;

    // editing mode of the full-screen map (editor_mapedit.cpp)
    struct MapView {
        ImVec2 o;
        float cLo, cHi, u;
        ImVec2 at(float lo, float hi) const { return ImVec2(o.x + ((lo - cLo) - (hi - cHi)) * u, o.y + ((lo - cLo) + (hi - cHi)) * u); }
    };
    struct MapHit {
        int room = -1;
        enum class Part { None, Floor, Wall, Exit } part = Part::None;
        ExitSide side = ExitSide::NW;  // walls and exits
        int start = 0;                 // position along the wall
    };
    enum class MapDrag { None, Exit, Room, Free, Group, Wall };
    void enterMapEdit();
    void leaveMapEdit();
    void cancelMapDrag();
    void refreshMapRooms();
    void syncMapLayout();
    void commitMapChanges(const RoomChanges& changes);
    void applyMapResize();
    ResizeLoss resizeOnMap(RoomBank& bank, const WorldMapRoom& to, const RoomChanges& exits) const;
    MapHit mapHitTest(float lo, float hi, float u) const;
    MapHit mapWallNear(float lo, float hi, float u) const;
    void mapEditInput(float lo, float hi, float u, bool hovered, bool activated, bool deactivated);
    void drawMapEditOverlay(ImDrawList* dl, const MapView& v, float lo, float hi);
    void drawMapEditMenu();
    const char* mapEditHint() const;
    const Room& mapRoom(int id) const;             // with the preview of a drag
    const WorldMapRoom* mapShown(int id) const;    // same
    bool mapEdit_ = false;
    bool mapEditResume_ = false, mapEditResumeAuto_ = false;  // edit mode ended by opening a cut-scene room: it comes back
    bool mapEditAuto_ = false;  // edit mode came from maximizing the map: restoring the map ends it
    int mapEditRoot_ = -1;
    float mapEditLo_ = 0, mapEditHi_ = 0;          // map position in the view's centre at pan 0,0
    MapLayout mapLayout_;
    std::vector<int> mapMain_;                     // rooms that are not stray
    std::vector<WorldMapRoom> mapShown_;           // map_.rooms with the preview of a drag
    MapHit mapHit_, mapSel_, mapGrab_, mapMenuHit_;
    MapDrag mapDrag_ = MapDrag::None;
    float mapDragLo_ = 0, mapDragHi_ = 0;
    unsigned mapDragVersion_ = 0;
    bool mapDragBad_ = false;
    RoomChanges mapPreview_;
    std::vector<WorldMapRoom> mapMoved_;
    int mapPlacing_ = -1, mapResizing_ = -1;
    WorldMapRoom mapPendingResize_{-1, 0, 0, 0, 0};  // waiting for the answer about what would be outside
    RoomChanges mapPendingChanges_;
    ResizeLoss mapPendingLoss_;
    bool mapApplyResize_ = false, openMapAdd_ = false;
    std::vector<MapCandidate> mapCandidates_;
    int mapPick_ = -1;

    // files
    std::string savePath_;
    PathAction pathAction_ = PathAction::None;
    bool openPathPopup_ = false;
    char pathBuf_[1024] = {};
    bool confirmQuit_ = false;
    bool quit_ = false;
    std::string status_;
    bool statusError_ = false;
};

}  // namespace sol
