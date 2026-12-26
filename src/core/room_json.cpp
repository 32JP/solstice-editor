#include "core/room_json.hpp"

#include <algorithm>

namespace sol {

using nlohmann::json;

namespace {

template <std::size_t N>
std::array<u8, N> arr(const json& j) {
    std::array<u8, N> a{};
    if (j.size() != N) throw json::other_error::create(501, "array size mismatch", &j);
    for (std::size_t i = 0; i < N; ++i) a[i] = j.at(i).get<u8>();
    return a;
}

}  // namespace

json toJson(const Room& r) {
    json j;
    j["palette"] = r.palette;
    j["size"] = r.size;
    j["sprites"] = json::array();
    for (const auto& s : r.sprites)
        j["sprites"].push_back({{"id", s.id}, {"xy", s.xy}, {"dirZ", s.dirZ}, {"palette", s.palette}});
    j["walls"] = {{"nwPattern", r.nwWallPattern},
                  {"nePattern", r.neWallPattern},
                  {"nwGraphics", r.nwWallGraphics},
                  {"neGraphics", r.neWallGraphics}};
    j["floor"] = {{"secondary", r.secondaryFloor}, {"primary", r.primaryFloor}, {"secondaryRows", r.secondaryRows}};
    j["exitMaskExtra"] = r.exitMaskExtra;
    j["exits"] = json::object();
    for (int i = 0; i < kExitSideCount; ++i) {
        const auto& e = r.exits[static_cast<std::size_t>(i)];
        if (e.present)
            j["exits"][exitSideName(static_cast<ExitSide>(i))] = {{"position", e.position},
                                                                  {"destination", e.destination}};
    }
    j["blocks"] = json::array();
    for (const auto& b : r.blocks) {
        json jb = {{"graphics", b.graphics}, {"xy", b.xy}, {"z", b.z}, {"tileMode", b.tileMode}};
        if (!b.isAuto()) jb["tiles"] = b.tiles;
        j["blocks"].push_back(jb);
    }
    j["specials"] = json::array();
    for (const auto& s : r.specials) {
        json js = {{"graphics", s.graphics}, {"xy", s.xy}, {"z", s.z}, {"type", s.type}, {"tiles", s.tiles}};
        if (s.hasExtraTiles()) {
            js["priority"] = s.priority;
            js["before"] = s.before;
            if (s.objectsOverAfter) js["objectsOverAfter"] = true;
        }
        if (s.lockTiles) js["lockTiles"] = true;
        j["specials"].push_back(js);
    }
    return j;
}

Room roomFromJson(const json& j) {
    Room r;
    r.palette = arr<3>(j.at("palette"));
    r.size = j.at("size").get<u8>();
    for (const auto& js : j.at("sprites")) {
        Sprite s;
        s.id = js.at("id").get<u8>();
        s.xy = js.at("xy").get<u8>();
        s.dirZ = js.at("dirZ").get<u8>();
        s.palette = arr<2>(js.at("palette"));
        r.sprites.push_back(s);
    }
    const auto& w = j.at("walls");
    r.nwWallPattern = w.at("nwPattern").get<u8>();
    r.neWallPattern = w.at("nePattern").get<u8>();
    r.nwWallGraphics = w.at("nwGraphics").get<u8>();
    r.neWallGraphics = w.at("neGraphics").get<u8>();
    const auto& f = j.at("floor");
    r.secondaryFloor = f.at("secondary").get<u8>();
    r.primaryFloor = f.at("primary").get<u8>();
    r.secondaryRows = arr<7>(f.at("secondaryRows"));
    r.exitMaskExtra = j.value("exitMaskExtra", u8{0});
    const auto& ex = j.at("exits");
    for (int i = 0; i < kExitSideCount; ++i) {
        const char* name = exitSideName(static_cast<ExitSide>(i));
        if (!ex.contains(name)) continue;
        auto& e = r.exits[static_cast<std::size_t>(i)];
        e.present = true;
        e.position = ex.at(name).at("position").get<u8>();
        e.destination = ex.at(name).at("destination").get<u8>();
    }
    for (const auto& jb : j.at("blocks")) {
        NormalBlock b;
        b.graphics = jb.at("graphics").get<u8>();
        b.xy = jb.at("xy").get<u8>();
        b.z = jb.at("z").get<u8>();
        b.tileMode = jb.at("tileMode").get<u8>();
        if (!b.isAuto()) b.tiles = arr<12>(jb.at("tiles"));
        r.blocks.push_back(b);
    }
    for (const auto& js : j.at("specials")) {
        SpecialBlock s;
        s.graphics = js.at("graphics").get<u8>();
        s.xy = js.at("xy").get<u8>();
        s.z = js.at("z").get<u8>();
        s.type = js.at("type").get<u8>();
        s.tiles = arr<12>(js.at("tiles"));
        if (s.hasExtraTiles()) {
            s.priority = arr<12>(js.at("priority"));
            s.before = arr<12>(js.at("before"));
            s.objectsOverAfter = js.value("objectsOverAfter", std::all_of(s.priority.begin(), s.priority.end(), [](u8 v) { return v == 0; }));
        }
        s.lockTiles = js.value("lockTiles", false);
        r.specials.push_back(s);
    }
    return r;
}

json toJson(const RoomBank& bank) {
    json j;
    j["format"] = "solstice-rooms";
    j["version"] = 1;
    j["rooms"] = json::array();
    for (const auto& r : bank.rooms) j["rooms"].push_back(toJson(r));
    j["idToRoom"] = std::vector<int>(bank.idToRoom.begin(), bank.idToRoom.begin() + RoomBankLayout::kRoomCount);
    j["cutsceneRooms"] = {bank.idToRoom[static_cast<std::size_t>(kIntroRoom)], bank.idToRoom[static_cast<std::size_t>(kEndingRoom)]};
    if (bank.creditsLoaded) {
        j["credits"] = json::array();
        for (const auto& c : bank.credits) j["credits"].push_back({c.room, c.x, c.y, c.z});
    }
    if (bank.routes.loaded) {
        json jr;
        jr["routeToBody"] = bank.routes.routeToBody;
        jr["bodies"] = json::array();
        for (const auto& body : bank.routes.bodies) {
            json jb = json::array();
            for (const auto& e : body) jb.push_back(encodeRouteEntry(e));
            jr["bodies"].push_back(jb);
        }
        j["climberRoutes"] = jr;
    }
    if (bank.triggers.loaded) {
        auto rules = [](const std::vector<TriggerRule>& v) {
            json a = json::array();
            for (const auto& r : v) a.push_back({r.room, r.item, r.state, r.mask});
            return a;
        };
        j["triggers"] = {{"exits", rules(bank.triggers.exits)},
                         {"objects", rules(bank.triggers.objects)},
                         {"staff5Room", bank.triggers.staff5Room},
                         {"staff6Room", bank.triggers.staff6Room},
                         {"staff6Exit", bank.triggers.staff6Exit}};
    }
    if (bank.teleporters.loaded) {
        auto jt = json::array();
        for (const auto& e : bank.teleporters.entries) jt.push_back(std::array<u8, 4>{e.room, e.x, e.y, e.z});
        j["teleporters"] = jt;
    }
    if (bank.demos.loaded)
        j["demos"] = {{"rooms", bank.demos.room}, {"exits", bank.demos.exit},
                      {"inputOf", bank.demos.inputOf}, {"inputs", bank.demos.inputs}};
    if (bank.texts.loaded) {
        const GameTexts& t = bank.texts;
        auto block = [](const TextBlock& b) {
            auto lines = json::array();
            for (const auto& l : b.lines) lines.push_back({{"ppu", l.ppu}, {"chars", l.chars}});
            return json{{"lines", lines}, {"tail", b.tail}};
        };
        auto blocks = [&](auto begin, auto end) {
            auto a = json::array();
            for (auto it = begin; it != end; ++it) a.push_back(block(*it));
            return a;
        };
        j["texts"] = {{"cutscene", blocks(t.cutscene.begin(), t.cutscene.end())},
                      {"cutscenePals", t.cutscenePals},
                      {"cutscenePalAddr", t.cutscenePalAddr},
                      {"cutscenePalOf", t.cutscenePalOf},
                      {"cutsceneOrder", t.cutsceneOrder},
                      {"title", blocks(t.title.begin(), t.title.end())},
                      {"titlePal", t.titlePal},
                      {"gameOver", block(t.gameOver)},
                      {"continue", block(t.continues)},
                      {"staffMessage", block(t.staffMessage)},
                      {"endScreen", block(t.endScreen)},
                      {"credits", t.credits},
                      {"endPal", t.endPal},
                      {"bigText", blocks(t.bigText.begin(), t.bigText.end())},
                      {"bigTextOf", t.bigTextOf},
                      {"bigPals", t.bigPals},
                      {"bigPalAddr", t.bigPalAddr},
                      {"bigPalOf", t.bigPalOf},
                      {"hidden", t.hidden}};
        if (t.cutsceneScenesOk) {
            j["texts"]["cutscenePortrait"] = t.cutscenePortrait;
            j["texts"]["cutsceneTime"] = t.cutsceneTime;
            j["texts"]["openingCutscenes"] = t.openingCutscenes;
            j["texts"]["endingCutscenes"] = t.endingCutscenes;
        }
        if (t.titlePicturePalOk) j["texts"]["titlePicturePal"] = t.titlePicturePal;
        if (t.staffPalOk) j["texts"]["staffPal"] = t.staffPal;
    }
    {
        const GameExtras& e = bank.extras;
        json je = json::object();
        if (e.valuesOk)
            je["values"] = {{"startPotions", e.startPotions}, {"continuePotions", e.continuePotions},
                            {"startLives", e.startLives}, {"continueLives", e.continueLives}};
        if (e.palettesOk) je["palettes"] = {{"player", e.playerPal}, {"pause", e.pausePal}, {"intro", e.introPal}};
        if (e.presentsOk)
            je["presents"] = {{"logo", e.logo.tiles}, {"presents", e.presents.tiles}, {"palette", e.presentsPal}, {"paletteAfter", e.presentsPalAfter},
                              {"sprite", {{"x", e.spriteX}, {"y", e.spriteY}, {"tile", e.spriteTile}}}};
        if (e.completionOk) je["completion"] = {{"itemPoints", e.itemPoints}, {"fullPoints", e.fullPoints}};
        if (e.cheatOk) je["cheat"] = {{"lives", e.cheatLives}, {"potions", e.cheatPotions}, {"sequence", e.cheatSequence}};
        if (!je.empty()) j["extras"] = je;
    }
    {
        const ObjectEdits& e = bank.objectEdits;
        json jo = json::object();
        if (e.rangesOk) {
            jo["spikeBalls"] = json::array();
            for (std::size_t i = 0; i < kMoverIds.size(); ++i)
                if (isSpikeBall(kMoverIds[i]))
                    jo["spikeBalls"].push_back({{"id", kMoverIds[i]}, {"bottom", e.ranges[i].bottom}, {"top", e.ranges[i].top}});
        }
        if (e.itemsOk) {  // $C0-$CF, $DB-$EA: 0-3 green, yellow, purple, blue potion, 4 hat
            jo["items"] = json::array();
            for (ItemKind k : e.items) jo["items"].push_back(static_cast<int>(k));
        }
        if (e.climbersOk) {  // $1C-$23, $38-$41: 0 troll, 1 ghost, 2 skeleton, 3 spider
            jo["climbers"] = json::array();
            for (ClimberLook l : e.climbers) jo["climbers"].push_back(static_cast<int>(l));
        }
        if (!jo.empty()) j["objects"] = jo;
    }
    j["layout"] = json::array();
    for (const auto& c : bank.layout) {
        if (auto* rc = std::get_if<RoomChunk>(&c))
            j["layout"].push_back({{"room", rc->roomIndex}});
        else {
            const auto& raw = std::get<RawChunk>(c);
            j["layout"].push_back({{"raw", raw.bytes}, {"originalAddr", raw.originalAddr}});
        }
    }
    return j;
}

RoomBank roomBankFromJson(const json& j) {
    RoomBank b;
    for (const auto& jr : j.at("rooms")) b.rooms.push_back(roomFromJson(jr));
    const auto& ids = j.at("idToRoom");
    if (ids.size() != static_cast<std::size_t>(RoomBankLayout::kRoomCount)) throw json::other_error::create(501, "idToRoom size mismatch", &ids);
    // The cut-scene rooms are missing (-1) in exports from before the editor had them.
    const bool cutscenes = j.contains("cutsceneRooms");
    for (std::size_t i = 0; i < b.idToRoom.size(); ++i) {
        const bool cut = isCutsceneRoom(static_cast<int>(i));
        if (cut && !cutscenes) {
            b.idToRoom[i] = -1;
            continue;
        }
        b.idToRoom[i] = cut ? j.at("cutsceneRooms").at(i - static_cast<std::size_t>(kIntroRoom)).get<int>() : ids.at(i).get<int>();
        if (b.idToRoom[i] < 0 || static_cast<std::size_t>(b.idToRoom[i]) >= b.rooms.size())
            throw json::other_error::create(501, "idToRoom index out of range", &ids);
    }
    if (j.contains("credits")) {
        const auto& jc = j.at("credits");
        for (std::size_t i = 0; i < b.credits.size() && i < jc.size(); ++i)
            b.credits[i] = {jc[i].at(0).get<u8>(), jc[i].at(1).get<u8>(), jc[i].at(2).get<u8>(), jc[i].at(3).get<u8>()};
        b.creditsLoaded = true;
    }
    if (j.contains("climberRoutes")) {
        const auto& jr = j.at("climberRoutes");
        for (const auto& jb : jr.at("bodies")) {
            std::vector<RouteEntry> body;
            for (const auto& v : jb) body.push_back(decodeRouteEntry(v.get<u8>()));
            b.routes.bodies.push_back(std::move(body));
        }
        const auto& map = jr.at("routeToBody");
        if (map.size() != b.routes.routeToBody.size()) throw json::other_error::create(501, "routeToBody size mismatch", &map);
        for (std::size_t i = 0; i < map.size(); ++i) {
            b.routes.routeToBody[i] = map.at(i).get<int>();
            if (b.routes.routeToBody[i] < 0 || static_cast<std::size_t>(b.routes.routeToBody[i]) >= b.routes.bodies.size())
                throw json::other_error::create(501, "routeToBody index out of range", &map);
        }
        b.routes.loaded = true;
    }
    if (j.contains("triggers")) {
        const auto& jt = j.at("triggers");
        auto rules = [](const json& a) {
            std::vector<TriggerRule> v;
            for (const auto& r : a) v.push_back({r.at(0).get<u8>(), r.at(1).get<u8>(), r.at(2).get<u8>(), r.at(3).get<u8>()});
            return v;
        };
        b.triggers.exits = rules(jt.at("exits"));
        b.triggers.objects = rules(jt.at("objects"));
        b.triggers.staff5Room = jt.at("staff5Room").get<u8>();
        b.triggers.staff6Room = jt.at("staff6Room").get<u8>();
        b.triggers.staff6Exit = jt.at("staff6Exit").get<u8>();
        b.triggers.loaded = true;
    }
    if (j.contains("teleporters")) {
        for (const auto& je : j.at("teleporters")) {
            const auto e = je.get<std::array<u8, 4>>();
            b.teleporters.entries.push_back({e[0], e[1], e[2], e[3]});
        }
        b.teleporters.loaded = true;
    }
    if (j.contains("demos")) {
        const auto& jd = j.at("demos");
        b.demos.room = jd.at("rooms").get<std::array<u8, kDemoCount>>();
        b.demos.exit = jd.at("exits").get<std::array<u8, kDemoCount>>();
        b.demos.inputOf = jd.at("inputOf").get<std::array<int, kDemoCount>>();
        b.demos.inputs = jd.at("inputs").get<std::vector<std::vector<u8>>>();
        for (int i : b.demos.inputOf)
            if (i < 0 || static_cast<std::size_t>(i) >= b.demos.inputs.size())
                throw json::other_error::create(501, "demo inputOf index out of range", &jd);
        for (const auto& in : b.demos.inputs)
            if (in.empty() || in.back() != 0xFF) throw json::other_error::create(501, "demo input without end", &jd);
        b.demos.loaded = true;
    }
    if (j.contains("texts")) {
        // Applied over the ROM's own text structure (Document::importJson takes the addresses and
        // sharing from the open ROM): only the contents come from here.
        const auto& jt = j.at("texts");
        auto block = [](const json& jb) {
            TextBlock b;
            for (const auto& jl : jb.at("lines")) b.lines.push_back({jl.at("ppu").get<u16>(), jl.at("chars").get<std::vector<u8>>()});
            b.tail = jb.at("tail").get<std::vector<u8>>();
            for (const auto& l : b.lines)
                for (u8 c : l.chars)
                    if (c >= 0xFD) throw json::other_error::create(501, "text character $FD-$FF", &jb);
            return b;
        };
        GameTexts& t = b.texts;
        for (std::size_t i = 0; i < t.cutscene.size(); ++i) t.cutscene[i] = block(jt.at("cutscene").at(i));
        t.cutscenePals = jt.at("cutscenePals").get<std::vector<std::array<u8, 32>>>();
        t.cutscenePalAddr = jt.at("cutscenePalAddr").get<std::vector<u16>>();
        t.cutscenePalOf = jt.at("cutscenePalOf").get<std::array<int, kCutsceneTexts>>();
        t.cutsceneOrder = jt.at("cutsceneOrder").get<std::array<int, kCutsceneTexts>>();
        for (std::size_t i = 0; i < t.title.size(); ++i) t.title[i] = block(jt.at("title").at(i));
        t.titlePal = jt.at("titlePal").get<std::array<u8, 16>>();
        t.gameOver = block(jt.at("gameOver"));
        t.continues = block(jt.at("continue"));
        t.staffMessage = block(jt.at("staffMessage"));
        t.endScreen = block(jt.at("endScreen"));
        t.credits = jt.at("credits").get<std::vector<std::vector<u8>>>();
        t.endPal = jt.at("endPal").get<std::array<u8, 16>>();
        for (const auto& jb : jt.at("bigText")) t.bigText.push_back(block(jb));
        t.bigTextOf = jt.at("bigTextOf").get<std::array<int, kBigPictureItems>>();
        t.bigPals = jt.at("bigPals").get<std::vector<std::array<u8, 41>>>();
        t.bigPalAddr = jt.at("bigPalAddr").get<std::vector<u16>>();
        t.bigPalOf = jt.at("bigPalOf").get<std::array<int, kBigPictureItems>>();
        if (jt.contains("cutscenePortrait")) {  // not in older exports
            t.cutscenePortrait = jt.at("cutscenePortrait").get<std::array<int, kCutsceneTexts>>();
            t.cutsceneTime = jt.at("cutsceneTime").get<std::array<u8, kCutsceneTexts>>();
            t.endingCutscenes = jt.at("endingCutscenes").get<std::array<int, kEndingCutscenes>>();
            if (jt.contains("openingCutscenes")) t.openingCutscenes = jt.at("openingCutscenes").get<std::array<int, 2>>();
            t.cutsceneScenesOk = true;
        }
        if (jt.contains("titlePicturePal")) {
            t.titlePicturePal = jt.at("titlePicturePal").get<std::array<u8, 32>>();
            t.titlePicturePalOk = true;
        }
        if (jt.contains("staffPal")) {
            t.staffPal = jt.at("staffPal").get<std::array<u8, 3>>();
            t.staffPalOk = true;
        }
        if (!textsConsistent(t)) throw json::other_error::create(501, "texts: inconsistent tables", &jt);
        t.hidden = jt.at("hidden").get<std::array<u8, kHiddenMessageSize>>();
        t.loaded = true;
    }
    if (j.contains("extras")) {
        // Only the contents: Document::importJson applies them over the open ROM's own (sizes, where).
        const auto& je = j.at("extras");
        GameExtras& e = b.extras;
        if (je.contains("values")) {
            const auto& v = je.at("values");
            e.startPotions = v.at("startPotions").get<u8>();
            e.continuePotions = v.at("continuePotions").get<u8>();
            e.startLives = v.at("startLives").get<u8>();
            e.continueLives = v.at("continueLives").get<u8>();
            e.valuesOk = true;
        }
        if (je.contains("palettes")) {
            const auto& v = je.at("palettes");
            e.playerPal = v.at("player").get<std::array<u8, 32>>();
            e.pausePal = v.at("pause").get<std::array<u8, 32>>();
            e.introPal = v.at("intro").get<std::array<u8, 32>>();
            e.palettesOk = true;
        }
        if (je.contains("presents")) {
            const auto& v = je.at("presents");
            e.logo.tiles = v.at("logo").get<std::vector<u8>>();
            e.presents.tiles = v.at("presents").get<std::vector<u8>>();
            e.presentsPal = v.at("palette").get<std::array<u8, 32>>();
            e.presentsPalAfter = v.at("paletteAfter").get<std::array<u8, 32>>();
            if (v.contains("sprite")) {  // older exports: the original sprite
                const auto& s = v.at("sprite");
                e.spriteX = s.at("x").get<u8>();
                e.spriteY = s.at("y").get<u8>();
                e.spriteTile = s.at("tile").get<u8>();
            }
            e.presentsOk = true;
        }
        if (je.contains("completion")) {
            const auto& v = je.at("completion");
            e.itemPoints = v.at("itemPoints").get<u8>();
            e.fullPoints = v.at("fullPoints").get<u16>();
            if (e.fullPoints < 1) throw json::other_error::create(501, "extras: bad completion rate", &v);
            e.completionOk = true;
        }
        if (je.contains("cheat")) {
            const auto& v = je.at("cheat");
            e.cheatLives = v.at("lives").get<u8>();
            e.cheatPotions = v.at("potions").get<u8>();
            e.cheatSequence = v.at("sequence").get<std::vector<u8>>();
            e.cheatOk = true;
        }
    }
    if (j.contains("objects")) {
        const auto& jo = j.at("objects");
        ObjectEdits& e = b.objectEdits;
        auto bad = [&](const char* what) { throw json::other_error::create(501, std::string("objects: bad ") + what, &jo); };
        if (jo.contains("spikeBalls")) {
            for (const auto& s : jo.at("spikeBalls")) {
                const u8 id = s.at("id").get<u8>();
                const ZRange r{s.at("bottom").get<u8>(), s.at("top").get<u8>()};
                if (!isSpikeBall(id) || r.bottom < kMinMoverZ || r.top > kMaxMoverZ || r.bottom >= r.top) bad("spike ball");
                e.ranges[static_cast<std::size_t>(moverIndex(id))] = r;
            }
            e.rangesOk = true;
        }
        if (jo.contains("items")) {
            const auto v = jo.at("items").get<std::array<int, kItemCount>>();
            for (std::size_t i = 0; i < v.size(); ++i) {
                if (v[i] < 0 || v[i] >= kItemKinds) bad("item");
                e.items[i] = static_cast<ItemKind>(v[i]);
            }
            e.itemsOk = e.mixOk = true;
        }
        if (jo.contains("climbers")) {
            const auto v = jo.at("climbers").get<std::array<int, kClimberCount>>();
            for (std::size_t i = 0; i < v.size(); ++i) {
                if (v[i] < 0 || v[i] >= kClimberLooks) bad("climber");
                e.climbers[i] = static_cast<ClimberLook>(v[i]);
            }
            e.climbersOk = true;
        }
    }
    for (const auto& jc : j.at("layout")) {
        if (jc.contains("room"))
            b.layout.emplace_back(RoomChunk{jc.at("room").get<int>()});
        else
            b.layout.emplace_back(RawChunk{jc.at("raw").get<std::vector<u8>>(), jc.value("originalAddr", u16{0})});
    }
    return b;
}

}  // namespace sol
