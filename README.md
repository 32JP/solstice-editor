# Solstice level editor

WYSIWYG room editor for *Solstice – The Quest for the Staff of Demnos* (NES). It edits the ROM directly and draws
every room by running the game's own code in a built-in emulator, so the canvas shows exactly what the game shows.
It can also write its edits into the Solstice disassembly
([solstice-disassembly](https://github.com/32JP/solstice-disassembly)) and open that folder as a project. Paths
starting with `../` in this README are in that repository, with the editor checked out inside it as `editor/`
(the layout the defaults expect).

**No ROM is included.** You need your own copy of the game (iNES, 131,088 bytes, SHA-1
`992DA7FAC9248204CDDCDF2E37412007359603BA`), or the ROM assembled from the disassembly.

Licensed under the MIT license (`LICENSE`). Dear ImGui (MIT) is downloaded at configure time; SDL2 (zlib) and
nlohmann-json (MIT) come from your package manager. Solstice itself belongs to its rights holders.

## Download

Builds for Windows, Linux and macOS are attached to each GitHub release. The Windows build needs nothing else; the
Linux and macOS builds need SDL2 (`apt install libsdl2-2.0-0`, `brew install sdl2`). The macOS build is not
signed: right-click > Open the first time. Exporting to the disassembly also needs ca65, ld65 and Lua 5.3 (the
disassembly has them for Windows; elsewhere `apt install cc65 lua5.3` or `brew install cc65 lua`).

## Guide to the editor

Read ([**this**](https://docs.google.com/document/d/1lrKff6Cgghnme_sd0-4HXyLsk5YnShhp3siQd3Q9CEY/)) before using the editor, it explains it functions and how to use it


## Build

Windows (MSYS2 UCRT64):

```bash
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-sdl2-compat mingw-w64-ucrt-x86_64-nlohmann-json
export PATH=/c/msys64/ucrt64/bin:$PATH
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Linux: `apt install g++ cmake ninja-build libsdl2-dev nlohmann-json3-dev`; macOS: `brew install cmake ninja sdl2
nlohmann-json`. Then the same cmake commands.

An existing MINGW64 setup still works, but MSYS2 has deprecated it; use a new build folder when changing over.

On MinGW the executables are linked statically (runtime + SDL2), so they run from Explorer without MSYS2 on PATH;
set `-DSOLSTICE_STATIC_RUNTIME=OFF` to link dynamically instead. The first configure downloads Dear ImGui 1.91.8 from GitHub, and nlohmann-json 3.12.0 when it is not installed. Configure with `-DSOLSTICE_BUILD_EDITOR=OFF` to build only the command-line tools.

The tests need the ROM and the disassembly: by default `../_solstice.nes` and `..` (the editor checked out inside
the disassembly folder); set `-DSOLSTICE_ROM=<rom>` and `-DSOLSTICE_DISASM=<folder>` otherwise. The disassembly's
`python _misc/tools/assemble.py` builds the ROM on any OS. GitHub Actions (`.github/workflows/ci.yml`) does exactly
that: it checks out the disassembly, assembles the ROM and runs every test on Windows, Linux and macOS; a pushed
`v*` tag also builds the release archives.

## soledit (editor)

```
soledit [rom.nes] [--room XX] [--zoom N] [--grid] [--outlines] [--select N] [--select-all] [--resize XX] [--screenshot out.png]
```

Without a path it looks for `_solstice.nes` next to the executable and up to two folders above it. It opens the original
128 KB ROM and the expanded 256 KB one (see File > Expand ROM to 256 KB below).
Every change is re-rendered through the game's own code, so the canvas shows exactly what the game will show.

| Keys | Action |
|---|---|
| V / C | Select blocks / Select objects (only one kind can be selected at a time) |
| B / N / J | Add block / Add special block / Add object (Esc or right-click returns to selecting) |
| R (climber selected) | Edit route mode: drag the numbered turning points, right-drag the climber itself; R or Esc when done |
| Click, drag | Select, then drag across the floor at the same height |
| Drag on empty space | Select everything inside the box; Ctrl/Shift+click adds or removes one item |
| Arrows | Move selection (Right/Left = X, Down/Up = Y; objects move half a block); Shift+Up/Down or mouse wheel = Z |
| T (object selected) | Rotate: turn the starting direction SE, SW, NW, NE (also in the right-click menu; not for objects that do not use it) |
| Del, Ctrl+D or middle-click, `[` `]` or Ctrl+wheel | Delete, duplicate, draw order (blocks) / object slot order (`[` `]` are read as typed characters, so AltGr layouts work) |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+S / Ctrl+Shift+S | Save ROM / Save ROM as (default name `<rom>_edited.nes`) |
| Ctrl+C / Ctrl+V (nothing selected) | Copy room / paste room over the current one |
| PgUp/PgDn, Alt+Left/Right | Previous/next room, history |
| H, I, G, O, M, 1-4 | Sprites on/off, object indicators, floor grid, outline all blocks, world map, zoom |

Several blocks or objects can be selected at once: they move, duplicate and delete together. Blocks and objects
can only be placed and moved inside the room's floor unless "Allow blocks and objects outside the room" (Room tab,
under Size) is ticked. Objects cannot be moved or added inside a block or special block, nor blocks inside an object:
the edit is refused and the status bar names both (an object halfway between two blocks touches both; blocks above
Z 6 have no collision and do not count; overlaps already in a room, like one in the original room $0E, are left alone).
"Duplicate on top" puts the copy directly on the duplicated block when there is room there, even if a higher block
stands on the same place (a block at Z 0 with another at Z 4 is copied to Z 1); otherwise the next free place above,
and never into an object. Making a room smaller asks what to do when blocks, objects or exits would end up outside:
remove them (exits move to "along" 0), resize anyway, or cancel. Shadax is only drawn in the starting room $00, at
X 8, Y 8 where a new game starts him (with no entry side, so exits added there do not move him).
Heights are limited to what works in the game: blocks Z 6 (at 6 only their sides and bottom), special blocks Z 5, exits
Z 6; exits also stay inside the wall. Wall pattern and secondary floor bits are shown for the room's size, with the
floor's edge bits greyed out (the game cannot draw them); "Show all rows and bits" shows everything (on by itself for
the original room $E5, whose stray bits are left alone). Click a bit box and drag over others to give them the same
value. "Copy from" (under NE graphics) has a button for each exit: it copies the NW and NE wall graphics and the
primary and secondary floor graphics of the room that exit leads to (the floors' "active" bits stay as they are).
In the object lists, hats, potions, staff pieces, keys, detonators and the magic boots that are already placed in a
room are grey; hovering one shows the room(s). The selected colour in the NES colour picker has a white outline.

Block tile numbers are generated automatically: whenever a room is edited (and before saving), the editor lets the
game build the room and records the tile numbers it produces, exactly as the original developers did. Special blocks
are always handled this way unless "Lock tile numbers" is ticked; manual normal blocks use it for tiles set to 0
("Pick tiles automatically"). If a room needs more than the 127 block tiles the game has, the Checks panel says so.
View > Key-locked exits open (default on) draws exits that keys/detonators reveal as open.

The status bar shows how many of the game's 127 block tiles the room uses. If a room needs more, the editor converts
automatic blocks to shared tiles (one at a time, as long as the room data has space) and reports what it did.
If special blocks would be garbled while a key-locked SE/SW exit is still closed (as in the original room $B2), the
editor applies the game fix "Stable tiles for key-locked exits" (Edit > Game fixes); it is written to bank 0 on save.
Every change to the game's code is listed in `../_misc/GAME_CODE_CHANGES.md`.

The space for room data is limited, and all rooms share it. An edit that would go over it (a block, special block, object,
exit, pasted room, imported JSON...) is refused: the rooms go back to how they were before it, and the status bar says
"Adding the ... will go over the space limit, please remove things in the room(s) to get more space". Edits that overfill
another table (climber routes, rules, demos) are taken back the same way.

Manual block tile numbers are checked against what the game builds whenever a room is opened or edited: numbers that
show wrong graphics (e.g. the cut-off spike tips in the original room $0E, or numbering shifted by an edit) are
corrected as one undoable step, unless the correction would need more than 127 block tiles (then it is reported).
Tools > Fix block tile glitches in all rooms runs the same checks over the whole game.

Objects: the ID list only offers objects that work (see `tools/gen_object_names.py`: defined in `bank_val.inc`, or
commented out but marked "unused"). Indicators (View > Object indicators) show the room-data direction of objects that
use it (not items, blocks, crystal balls or spike balls) and their behaviour: `?` random, `!` chases, arrows for back-and-forth movers and platforms, turning direction for $01/$02, the
waypoint route of wall climbers, spike balls and moving blocks see-through at the lowest and the highest point they reach, a down arrow for blocks that sink, and
labels for staff pieces, keys, detonators, credits, hats and potions. Arrows have a dark outline, so they show on any floor. The submenu switches each kind on or off (climber routes, starting direction,
movement, special block marks, labels (object names, `climbs, route $xx`), and Shadax at teleporter arrivals with his `from $xx` label); I hides them all and
turns the chosen ones back on. The choices are kept in the settings. Credit checkpoints (bank 0 `tbl_9674_credit_checkpoints`) follow
the credits automatically and each credit can be placed only once; placing a second copy of a hat, potion, staff
piece or the magic boots shows a warning that can be switched off (settings are stored in the user's SDL preferences folder).
Objects above the floor or a block get a shadow on the surface below them (View > Object shadows). Objects the game
hides when the room is entered (until key $D1, a detonator or the five staff pieces) are drawn half transparent
(View > Hidden objects). How the objects work is documented in `../_misc/editor_research/OBJECTS.md`.

Wall climbers ($1C-$23, $38-$41) follow a fixed route; each climber's route is drawn in its own colour,
at the height the climber really walks: it climbs straight up blocks in its way and falls off block edges
(the same rules as the game; checked against the game by the `climbers_match_game` test).
Select a climber and press Edit route (R) to drag its numbered turning points (only in that mode, so moving
objects never changes a route); the Objects tab lists the entries (direction, X/Y to turn at, then "End, back to
entry 1": the $FF byte) and which other rooms use the same route. All routes share 120 bytes, which the original fills, so
remove entries (marked "not reached" where unused) before adding new ones.
In that mode the Objects tab also has Clear, which empties the route (it asks first when other climbers use the same one),
"Add entry to the list", and "Add entries via room editor": while that is on (the button is purple and says "Done adding
entries"), every click in the room adds the next point of the route, with the direction set so that the climber walks
there. Points snap to half blocks. A point off to the side takes two entries, because climbers only walk along X or Y; a white line shows what a
click adds. The first point also sets the climber's own direction. After the last entry the route starts again at
entry 1, so click where the climber starts to close it. Esc or the button ends adding.
A climber whose route has no entry for its direction (such as a cleared route) is reported under Checks: the game then
reads past the end of the route.

Keys, detonators and staff pieces: the Room tab's "Hidden exits" and the Objects tab's "Hidden objects"
set which exits/objects they hide or reveal (6 and 5 staff pieces checks, one room each, confirmed with a
pop-up when moved; key $D1-$D4 and detonator rules, 11 exit and 9 object entries for the whole game in the
original). The game itself has no limit on the number of rules: the editor uses all the space up to the code
after each table, so with a disassembly folder open (File > Open disassembly folder), adding 4 `$FF` bytes
after a table in `bank_00.asm` makes room for one more rule (the `rule_tables_longer` test checks this).
"All exit rules..." / "All object rules..." open a list of every room's rules to edit or remove.
The game ignores a room's exit rules while it has the 6 staff pieces check, and its object rules while it
has the 5 staff pieces check, so a check can't be given to a room that has such rules (and vice versa).
Those exits and objects are drawn half transparent and their tooltips say what changes them. Triggered
detonators ($2A/$2C/$2E) are not drawn: they are added, moved and removed together with their detonator.

Special blocks: blocks that disappear or appear when touched are drawn half transparent (View > Disappearing/appearing
blocks), marked with a red X (disappearing) or a green ! (appearing) on the top block of each stack. Escalators show
an arrow for the direction they push Shadax, and teleporters (Shadax is drawn on them) are labelled only when they
have no destination or are one-way. Their destination is also listed in
the Room tab's Exits (from the teleporter table, bank 0 `tbl_9564_teleporter_pairs`: pairs of rooms that send you to each other).
"Teleporter table..." (Room tab, below the teleporter) lists the 3 pairs, removes them and links the room's teleporter
with that of another room. The arrival points follow the teleporter blocks. Removing a room's teleporter asks whether its
pair stays: the other room's teleporter is then one-way (labelled "one-way"). Shadax is drawn where he arrives; in the
room a one-way teleporter leads to he can be moved and deleted (removes the pair) like an object (C, or Objects tab).
Blocks and objects cannot be put inside him: he is 3 levels tall and the edit is refused. One teleporter per room and 6 in all: the game sends every teleporter of a room to the same place
(`tests/teleporter_test.cpp` plays this in the emulator; results in `../_misc/documentation/teleporters.txt`).

Special block limits (the Special tab shows them above the list): at most 7 disappearing and 8 appearing blocks, and
at most 256 bytes of special block data up to the last block's type byte (16 bytes per block, 40 per disappearing
block: at most 16 blocks, fewer with disappearing ones, and more fit when the disappearing blocks are last). The
game's per-frame check never finds blocks past that, so they act as plain solid blocks. Adding, duplicating or
changing the type of a special block that would break this is refused (greyed-out types show why), and rooms that
already break it get an error in the room checks. Details in `../_misc/documentation/special block limits.txt`
(`tests/special_limits_test.cpp` checks them in the emulator).
"Object priority" (type bit 6, `$40`; `[+$40]` in the list) draws objects over the special block, as the original rooms
$50, $B1 and $C8 use it to avoid objects glitching behind escalators and spikes. It is only allowed on escalators, large
spikes and teleporters: the game does not recognise disappearing or appearing blocks with it (changing such a block's
type clears the bit, and the room checks report it). Disappearing blocks have their own "object priority after touching":
on, the 12 sprite priority bytes of the tiles left after the block disappears are kept at `$00` (objects always drawn
over them); off, the editor lets the game fill in the depth of what is behind the block, as in the original rooms.
Escalators and spikes late in the list can make the room shake and the game slow down while Shadax stands on them:
the game checks the blocks in list order with the screen switched off below the room, and runs out of time when the
block he stands on is far down the list. "Escalators and spikes first" (Special tab) reorders the list, "Test in the
emulator" plays the room with Shadax on each escalator and spike and shows the ones that shake, and a (!) marks an
escalator or spike with 10 or more blocks before it. The optional game fix Edit > Game fixes > "Special block check after
the screen is back on" removes the problem (the game turns the screen back on before the check; it can be turned off
again, and is listed in `../_misc/GAME_CODE_CHANGES.md` #2). A ROM saved with its first version (2026-11-30, which
broke detonators on real hardware) gets the fixed version when it is opened; save to write it.
The markers follow View > Object indicators > Special block marks (and I).

Tools > Gameplay demos... lists the title screen's demos (played in the order 6, 1, 2, 3, 4, 5; 7 is never played):
the room and the exit Shadax enters by, the input commands in words, and Play to watch one in the editor's emulator
(at 0.5x, 1x or 2x speed).
All demos share 210 bytes of input; a demo set to "repeat demo N" (Input column) needs none of its own.
"Import FCEUX movie (.fm2)..." makes a demo from an input movie recorded from a savestate made as Shadax enters the
room (room, exit and timing are read from the savestate; they can be changed). The editor plays the movie in its
emulator the way the demo would start, turns what the game got each game tick into commands, and plays those to check
that Shadax (and the room's objects) take exactly the same path. Held A/B are cut down to the ticks the game reacts to
(a jump starting, B being pressed) and walking into walls is left out, wherever the demo still plays the same; this
often halves the input (`core/fm2.*`, `core/demos.*`, `render/demo_runner.*`, `tests/demo_test.cpp`;
the demo player's rules are in `../_misc/documentation/gameplay demos.txt`).

Starting the editor without a ROM argument reopens the ROM used last time; the first time it shows File > Open ROM.
Open ROM and the .fm2 import list the matching files found in the editor's folder and next to the open ROM (with
subfolders; double-click opens one). The Room tab's palette has "Copy from a room...", "Presets" (built-in ones and your
own; right-click one of yours to delete it) and "Save current room's palette as...". Emulator > Run in emulator (F5)
writes the ROM with the current edits, saved or not, to the settings folder (`run/`, under the ROM's own file name; `_solstice.nes` or `_solstice_256k.nes` for a disassembly folder) and
starts the emulator chosen with Emulator > Choose emulator... on it. Settings, presets and the last ROM are kept in the
user's SDL preferences folder (`%APPDATA%/Solstice/Solstice Editor/settings.json` on Windows).

Tools > Edit text... edits the game's text and its palettes in tabs: cut-scenes (in the order the game shows them),
game over and continue, the "all staff pieces collected" message, the big picture item texts, the title screen
credits, the ending credits and "The end" screen, and the developers' hidden message. Each text is a list of lines
(row, column, text). The preview is the whole screen, drawn by the game's own code: the cut-scene portraits, the staff of
Demnos, the item pictures (for the staff, pieces 1-5), the title picture with Shadax (palettes only) and the Solstice logo over the title credits (`render/screen_renderer.cpp`,
`tests/screens_test.cpp`). Every palette the shown screen uses can be edited next to it, with a note of what else uses the same
palette. If the ROM's code differs from the original there, the preview falls back to the text alone.

The Cut-scenes tab can also change the order and the pictures, in the 128 KB ROM too: the arrows move a screen earlier or
later within the opening or within the ending, `x` takes it out, and Portrait picks any of the five pictures for a screen (Princess in the
opening or the ending, Shadax, Morbius, Morbius defeated). A portrait takes no text space. The scenes played in a room stay where they
are. In the opening any number of screens can come before and after the second room scene (the arrows move a screen past it, "Add screen..."
adds one at the end), each screen once. The ending has five places (three, one and one between its room scenes), and each can show any screen or
none. Time sets how long a screen stays
between its fades (up to 8.5 seconds). Screens nothing shows are listed under "Not shown" and keep their text space until their lines are removed. "Princess Eleanor!" is one screen that both the opening and the ending show, so changes to it are in both.

Letters, digits, space, `. ! ? ,`,
`"` (opening or closing quote by position) and `©` can be typed; other tile numbers as `[XX]`. Each part has a fixed
space that the original text fills completely, so a longer text needs a shorter one in the same part; edits that
would not fit are refused (`core/texts.*`, `app/editor_text.cpp`, `tests/text_test.cpp`; formats in
`../_misc/documentation/in-game text.txt`).

Tools > Extras... has five tabs: starting and after-continue potions and lives; misc. palettes (Shadax, the pause
menu, the intro & ending rooms); the "CSG Imagesoft Inc. presents" screen's tilemap (click to place tiles from the
screen's own tile set, right click to pick one), the sprite drawn over it (X, Y and tile; Shift + drag moves it)
and the two palettes; the pause menu cheat (lives and potions it
gives, and the B/Start sequence, up to 64 presses); and Extra, with the completion rate (below) and optional changes to the game's code that can be
turned off again like Edit > Game fixes: "Keep items after a continue" keeps the hats, boots, keys, staff pieces, potions,
credits and triggered detonators collected before a game over when the player continues with a credit (the credit is still
used up, and going back to the title screen still loses everything; `../_misc/GAME_CODE_CHANGES.md` #5,
`tests/continue_items_test.cpp`); "Show rooms while they are built" keeps the picture on while the next room is drawn instead
of a black screen, and makes rooms load a little slower (256 KB ROM only; `../_misc/GAME_CODE_CHANGES.md` #6,
`tests/visible_build_test.cpp`; the editor's own emulator always runs the ROM without it: the same rooms, faster).
`core/extras.*`, `app/editor_extras.cpp`, `tests/extras_test.cpp`;
addresses in `../_misc/documentation/extras.txt`.

The **completion rate** (Extras > Extra) is what the game shows on the pause menu, the game over screen and at the end. A
visited room is 1 point, a picked up item or triggered detonator 5, and 512 points are 100%: 252 rooms and 52 items. The
tab shows the highest rate the current rooms allow. Rooms count when exits or linked teleporters lead to them from the
starting room, items and detonators when they are placed in such a room (each once); "Not counted" lists the rest
(placeholders, $A2, stray rooms, unplaced items). "Set maximum to 100%" sets the points for 100% to what is there now,
"Original values" goes back to 5 and 512, and both numbers can be typed for a maximum above or below 100%. A room is always
1 point, so fewer points for 100% make rooms worth more. "Set the maximum to 100% on every save" does it whenever the ROM or
disassembly is saved, exported or run in an emulator; it is remembered for each ROM or disassembly folder. The original
game's game over screen leaves out the hundreds (100% is "00.00 percent" there) and no screen can show 110% and up; "Show a
completion rate of 100% and more" changes the game's code so that all three show up to 137.99%
(`../_misc/GAME_CODE_CHANGES.md` #7). Continuing with a credit loses the items picked up since that credit, which lowers the
rate, unless "Keep items after a continue" is on.
`core/completion.*`, `tests/completion_test.cpp`.

Tools > Edit objects... changes what some object IDs are, in every room they are in. The object lists, labels, world map
and room pictures follow. It has three tabs, each row with the object's picture, the rooms it is in (click to open one)
and Reset:
- **Spike balls:** the lowest and highest Z of the moving ones ($14, $15, $17-$19), from 8 to 128.
- **Hats & potions:** whether $C0-$CF and $DB-$EA are a hat or a green, yellow, purple or blue potion: what they give,
  their picture and the screen shown when they are picked up. "Give placed ones the new item's colours" also changes the
  colours in the rooms. Hats made into potions, or the reverse, need a small game fix that is added and removed
  automatically (`../_misc/GAME_CODE_CHANGES.md` #4).
- **Climbers:** which of the four climbing enemies' graphics (troll, ghost, skeleton, spider) $1C-$23 and $38-$41 use.
  Their routes stay.

The Objects tab has a button that opens the right tab for the object. Other objects cannot be changed.
`core/object_edits.*`, `app/editor_objedit.cpp`, `tests/object_edits_test.cpp`; tables in
`../_misc/documentation/object edits.txt`. For screenshots: `--edit-objects 0|1|2`.

Rooms marked `*` in the list are modified; `~` means the room ID shares its data with another ID ("Make independent" splits it).
File > Export/Import rooms (JSON) keeps your edits independent of the ROM, e.g. across rebuilds of the disassembly.

File > Export to disassembly writes the ROM as it would be saved into the disassembly folder (default: the ROM's
folder), so that `assemble.bat` builds exactly that ROM. It needs ca65, ld65 and lua53 (shipped next to the disassembly
on Windows; on PATH elsewhere) and takes a few seconds. It is also `soltool exportasm` (`core/asm_export.*`):
1. The disassembly is assembled as it is, in a temporary copy, to see what it holds now.
2. Room data and its pointers (`bank_FF.asm`) and the climber routes are written as generated, commented text between
   `; @soledit begin <name>` / `; @soledit end <name>` markers (later exports replace what is between them). Room labels
   are `room_data_XX`; notes about rooms of the original game come from `../_misc/documentation/room data notes.txt`.
3. Every other changed byte (exit/object rules, teleporters, demos, texts, extras, instruction operands such as the
   starting lives) is changed in place in its original line: comments and labels stay, `symbol + $0A` keeps its symbol,
   other symbols become numbers. A line's address is found by sizing the lines in order (some listing prefixes in the
   disassembly are wrong), so the hex columns of edited lines are updated too.
4. Game fixes become `.if FIX_<NAME>` blocks with the fixed code and the original lines in `.else`; the switches are in
   `bank_val.inc` (1 = fixed, 0 = original; a fix turned off is written as 0 and its blocks stay).
5. The result is assembled and must equal the ROM; only then are files written (only those whose text changed).
Changed instructions other than the known fixes, bytes inside `.incbin` data and an iNES header that differs are
refused with the address. A 256 KB ROM turns the disassembly's `EXPANDED_ROM` switch (`bank_val.inc`) on; a 128 KB ROM
is refused by a disassembly that is already 256 KB. After exporting into a folder other than the one open, the editor
asks whether to open the exported disassembly or keep what is open (Save would still write there).

File > Open disassembly folder works on the disassembly directly (`soledit <folder>` and the last opened folder work
too). The folder is assembled as `assemble.bat` does, in a temporary copy (a few seconds; the folder is not touched),
and that ROM is what you edit; the title says "(disassembly)". In this mode:
- **Save (Ctrl+S)** is "Save to disassembly": the export above, into the folder. Save ROM As still writes a `.nes` file.
- **Changes made to the folder's files outside the editor** (`.asm`, `.inc`, `.cfg`, `.lua`, `incbin/`; checked every
  second) are assembled again automatically. With unsaved edits it asks first: assemble again and keep your edits on
  top of the new ROM, assemble again and discard them, or not now (File > Assemble disassembly again does it later).
- **Code may move:** you can add or remove code and data in the `.asm` files. The labels are read from ld65's debug
  file; labels are named after their address in the original game (`tbl_9D42_exit_rules`, `loc_880A_start_room`,
  `_off001_BACE_01_demo_room_0A`), so the editor knows where each part of the game went. Every table, patch site and emulator
  breakpoint it uses is moved by as much as the nearest such label before it (`core/layout.*`), and the code checks
  it already made (does this code still read the table there?) are made at the new places. The status bar says how
  many labels moved.
- **Unless it cannot tell:** an address the editor uses that has no label of its own, between two labels whose
  distance changed (you added code in that routine before it), could be anywhere in between. Saving is then turned
  off and the status bar names it (`bank 0 $8E3F`); a label named after that original address (`loc_8E3F_...`) on
  the moved instruction fixes it. Addresses whose bytes the editor compares with the original game before using
  them (game-fix sites, the code checks) never block saving: if they do not match, that feature is just left alone.
`core/asm_project.*`, `core/layout.*`, `app/editor_project.cpp`, `tests/asm_project_test.cpp`, `tests/layout_test.cpp`
(code moved in banks 0-2: same data, same renders, same demo, fixes applied, an edit saved back).

A plain `.nes` file has no labels, so the editor looks for its tables at the original game's addresses. For a ROM
whose code moved (built from a changed disassembly, or another hack) it first checks that the game's code really
uses each table there (the credit checkpoints, climber routes, key/detonator rules, demos, teleporters, texts and
the Extras groups); a table whose code differs is neither shown correctly nor written, and on opening the status
bar lists those tables and suggests File > Open disassembly folder instead. A ROM whose room data does not end
where the original's does (the climber route code at bank 3 `$E5F2`), whose intro and ending rooms are not found through
the code that loads them, or whose room pointer code at `$FECC` differs is not opened at all, with the same advice,
because saving rooms into it would overwrite other data. An unchanged ROM of this kind is saved byte for byte (except
for the ending room's leftover objects, see "Intro and Ending"). `tests/moved_code_test.cpp`.

File > Export rooms as an image writes PNG "exploded views": one image per floor (rooms linked by side exits), every
room as the room view draws it, laid out like the world map with space at every linked wall ("Space between rooms" is
the least, 0-12 blocks; walls get wider wherever rooms or labels would otherwise come within 3 pixels of each other, and
linked exits keep facing each other where the links allow it). Then rooms, alone or with the rooms hanging from them, move
next to the rooms they are linked to wherever there is space: long walls cost more the longer they are, a room on the
wrong side of a room it is linked to costs most, and bent lines a little. Facing exits at different heights get one
straight line, rooms right next to each other with exits at different heights none (an option in the window), and exits above Z 6 are drawn at
Z 6. A room's floor always stays in the picture, even when it has the backdrop colour (a black palette). Object labels
that would be under a room ID or `to #xx` label move sideways. Towers and shafts get images of their own: three or more rooms linked by holes
and ceilings, stacked over each other, each with its side rooms that lead only back to it (e.g. `#F3` up to `#FA`,
`#13` down to `#62`); their rooms are also on their floors, and floors whose rooms are all in towers or shafts get no
image of their own. Placeholder rooms (empty 3x3) are left out. Labels: the room ID right of each room (`#1A`, all IDs
of rooms that share data), and where its ceiling and hole lead above and below it (`to #59`). The window has the View
menu's options (sprites, object indicators with the same switches, shadows, see-through blocks, hidden objects and exits, key-locked exits
open), room IDs, grey lines between linked exits and zoom 1x or 2x. Files: `<name>_floor01_room00.png`, ... (numbered
from the starting room's floor, named after each floor's first room), then `<name>_tower_roomF3.png` /
`<name>_shaft_room13.png` (named after the stack's room on the biggest floor). Rooms are rendered a few per frame
(Cancel stops it); the original game takes about 10 seconds. `core/world_layout.*`, `app/editor_mapimage.cpp`; from the
command line: `soledit rom.nes --map-image out.png [--map-image-zoom 2] --screenshot shot.png`.

Intro and Ending, at the bottom of the room list, are the rooms of the two cut-scenes (bank 3
`tbl_0x01E57F_intro_cutscene_room_data` and `tbl_0x01E598_final_cutscene_room_data`). Walls, floor, exits (only how the
openings look), blocks and special blocks are edited as in other rooms. Their palette is one palette for both, bank 0
`tbl_86D5_intro_ending_room_palette` (also in Tools > Extras with the characters' colours); the palette in the rooms' own
data is not used by the game. Objects, object and exit rules and teleporters are not available there, and the world map
is hidden until another room is opened. The sequences themselves (who walks where) are not edited. The two rooms share
the room data space with the others, and the editor rewrites their addresses in the code that loads them (bank 0 `$A73E`
and `$A749`). The original ending room has three objects left over from room $E2, which the game never shows: they are
left out when a ROM is opened, which is not an unsaved change by itself, so the next save is 15 bytes shorter there.
`tests/cutscene_test.cpp` plays the game's own cut-scenes to check they show the rooms as the editor does. Command
line: `--room FD` (Intro), `--room FE` (Ending).

File > Clear all room data starts from a clean state: every room becomes an empty 3x3 placeholder with its own data, and
the exit/object rules, staff piece checks, climber routes, teleporter table and title-screen gameplay demos are cleared. It asks first
(Yes unlocks after 3 seconds) and cannot be undone; the ROM file changes only when saved. The Intro and Ending rooms and the
credit checkpoints are kept (those update when a credit is placed).

File > Expand ROM to 256 KB makes the ROM the expanded size: 8 PRG banks instead of 4, still mapper 7 (the 256 KB size
is AOROM). The key/detonator exit and object rules, the staff piece checks, the teleporter table, the gameplay demos and
the climber routes move to bank 4 with the code that reads them, and get much more room: 63 exit and 63 object rules
(11 and 9 before), 31 teleporter pairs (3), 2048 bytes of demo input (210) and 428 bytes of routes (120). The key and
credit pictures move to bank 5, so the end of bank 3 ($E5F2-$FDFF) holds rooms too: 31352 bytes of room data instead of
25194 (each room goes into the first of the two places with room for it). The rest of banks 5-7 is free space. The result is the same bytes the disassembly builds with `EXPANDED_ROM = 1` (`core/expand.*`,
`soltool expand`), and the game plays exactly as before, except that room changes take slightly longer (about 1900 CPU
cycles per room load, sometimes a frame; most noticeable with teleporters), so input movies recorded on the 128 KB ROM
can desync. It asks first and is one-way: undo does not reverse it and the
editor never makes a ROM 128 KB again. Save then asks for a file name, so the 128 KB file can be kept; with a disassembly
folder open, Save to disassembly turns `EXPANDED_ROM` on and writes the tables into `bank_04.asm` (region
`bank4_tables`). That needs a disassembly as new as the editor: with an older disassembly folder open (no
`EXPANDED_ROM` switch, or no `bank4_tables` / `room_data_2` regions), the menu item is greyed out and its tooltip says
why; open the ROM file instead, or use a newer disassembly. A 256 KB ROM saved by an editor from before the tables moved gets them moved when it is opened (save to
keep it); so does one from before the pictures moved. The status bar says "256 KB ROM". Details: `../_misc/documentation/expanded rom.txt`.

World map (View > World map, M): the rooms connected to the current one through side exits, laid out like the in-game
minimap and centred on the current room. The small map is resized by dragging its bottom-right corner. Click a room to open it, right-click for its hole/ceiling/teleporter destination (the T and arrow buttons do the same for the opened room), hold
the middle button to pan, wheel to zoom; hovering shows the room ID and objects. Floors use the room's first palette
colour, walls are lighter in rooms with a hole or ceiling exit, and exits hidden by keys, detonators or the 6 staff
pieces are darker. As in the game a wall is half a block thick, so linked rooms are one block apart. Rooms that overlap,
exits that do not meet and one-way exits are reported (red outlines and list on the map, Checks panel, status bar).
Zoomed to 300% or more, the map (small or maximized) shows working teleporters as T1, T2, T3 (white on red) at their X/Y
in the teleporter table, numbered by the table's pairs (both rooms of the first pair show T1), room IDs (plain text) and
collectibles and detonators (boxed): S staff piece, K key, H hat, C credit, D detonator,
MB magic boots, B/Y/P/G potions (numbered per colour in ID order).

Editing mode ("Edit mode" button on the map's title bar; maximizing the map also turns it on, and restoring the map
then turns it off again; every change to rooms is one undo step). While it is on, the room panel on the right is
hidden so the map gets more room, and the room editor is greyed out and darkened (it cannot be edited until
"View mode" is clicked). "Add room..." next to the button does the same as right-clicking empty space.
- Exits: hover highlights, drag moves both sides along the wall, right-click removes both sides.
- Walls: right-click to link with the room next to it (grayed out with the reason when not possible).
- Rooms: click selects (it does not open the room). Linked rooms slide along their exits, whose "along" follows; rooms
  without links move freely and go back when dropped on another room. Shift+drag moves a room with everything linked to it.
- Right-click a room: Resize (drag its walls; contents keep their place on the map, and it asks before removing what ends
  up outside; wall patterns and climber routes are not moved), Remove all exits (hole/ceiling and those leading to it
  too), Remove room (empty placeholder; its key/detonator/staff rules go too).
- Right-click empty space: Add room, from placeholders and rooms without side exits.
- Rooms not linked to the map are outlined orange and disappear from it when editing mode ends. Positions of such
  rooms are not part of the ROM, so moving them is not an undo step.

## soltool

```
soltool roundtrip <rom> [--compact]   decode + re-encode rooms and verify
soltool jsontest  <rom>               ROM -> JSON -> ROM must be byte-identical
soltool dump      <rom> <out.json>    write all rooms as JSON
soltool oam       <rom> <room>        sprites (OAM) of a rendered room, and how many pixels hiding Shadax changes
soltool stats     <rom>               space usage and data sanity checks
soltool render    <rom> <id|all> <dir>  render rooms via the built-in emulator (PNGs + contact sheets)
soltool edittest  <rom> <dir>         edit room 00 in memory and verify the render changes
soltool solvetiles <rom> [--normals]  re-derive block tile numbers with the game and compare with the ROM
soltool exportasm <rom> <dir> [--dry-run]  make the disassembly in <dir> build exactly <rom> (see File > Export to disassembly)
soltool expand    <rom> <out.nes>     make a 128 KB ROM 256 KB (see File > Expand ROM to 256 KB)
```

`expanded_rom` (ctest) checks the expansion against the disassembly's 256 KB build, runs both sizes side by side in the
emulator, and opens, saves, re-bases and exports an expanded document. `roundtrip_identical`, `document_edit_save`,
`objects`, `teleporters_match_game` and `demos_match_game` also run on the test ROM expanded to 256 KB (`*_256k`).
`expanded_rom` also plays the original and the expanded ROM side by side (the same game state on every main-loop tick)
and runs rules, teleporter pairs and demo input beyond the original tables' sizes in the game.

`asm_export_assembles` (ctest) exports into a copy of the disassembly (`SOLSTICE_DISASM`, default `..`) and assembles
it: the original ROM, an edited room bank with moved rooms, in-place edits, game fixes on/off, and refused edits. It is
skipped when the assembler cannot be run.

## Layout

- `src/core` — ROM access, room model/codec, JSON, PNG writer
- `src/emu` — headless NES (6502, PPU, mapper 7); copying `emu::Nes` is a save state
- `src/render` — `RoomRenderer`: runs the game's own room loader to get pixel-exact room images, and its still screens for Edit text (`screen_renderer.cpp`)
- `src/app` — `soledit`: UI (`editor_app.cpp`, `editor_panels.cpp`), `Document` (undo/redo, rebuild, save), projection (`iso.cpp`)
- `tests` — `document_test` (editing, saving, re-booting the saved ROM), `cutscene_test` (the Intro and Ending rooms), `tile_solver_test` (automatic tile numbers),
  `objects_test` (object catalog, sprite placement, credit checkpoints)
- `tools/gen_object_names.py` — regenerates `src/core/object_names.inc` from `bank_val.inc`
