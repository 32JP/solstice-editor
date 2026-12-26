#include "core/asm_export.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

#include "core/asm_build.hpp"
#include "core/climber_routes.hpp"
#include "core/expand.hpp"
#include "core/layout.hpp"
#include "core/names.hpp"
#include "core/objects.hpp"
#include "core/patches.hpp"
#include "core/room.hpp"
#include "core/roombank.hpp"

namespace sol {

namespace {

// ---------------------------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------------------------

std::string hx2(unsigned v) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", v & 0xFF);
    return b;
}
std::string hx4(unsigned v) {
    char b[8];
    std::snprintf(b, sizeof b, "$%04X", v & 0xFFFF);
    return b;
}
std::string id2(unsigned v) {
    char b[8];
    std::snprintf(b, sizeof b, "%02X", v & 0xFF);
    return b;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '@'; }
bool isIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '@'; }

// "    .byte $27, $17, $37" with the comment at a fixed column.
std::string byteLine(const std::vector<std::string>& operands, const std::string& comment = {}) {
    std::string s = "    .byte ";
    for (std::size_t i = 0; i < operands.size(); ++i) {
        if (i) s += ", ";
        s += operands[i];
    }
    if (!comment.empty()) {
        if (s.size() < 40) s.append(40 - s.size(), ' ');
        else s += ' ';
        s += "; " + comment;
    }
    return s;
}
template <typename It>
std::string bytesLine(It first, It last, const std::string& comment = {}) {
    std::vector<std::string> ops;
    for (; first != last; ++first) ops.push_back(hx2(*first));
    return byteLine(ops, comment);
}

// The bytes of a listing line around a game fix's code: a long run of one value (free space) as ".res".
std::string unchangedLine(const std::vector<u8>& pad) {
    if (pad.size() > 32 && std::all_of(pad.begin(), pad.end(), [&](u8 b) { return b == pad[0]; }))
        return "    .res " + hx4(static_cast<unsigned>(pad.size())) + ", " + hx2(pad[0]) + "    ; unchanged";
    return bytesLine(pad.begin(), pad.end(), "unchanged");
}

struct AsmFile {
    std::vector<std::string> lines;
    std::string eol = "\n";
    bool finalEol = true;
};

bool loadAsm(const std::string& path, AsmFile& f, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    f.eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    f.lines.clear();
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) {
            f.lines.push_back(text.substr(pos));
            f.finalEol = false;
            return true;
        }
        std::size_t e = nl;
        if (e > pos && text[e - 1] == '\r') --e;
        f.lines.push_back(text.substr(pos, e - pos));
        pos = nl + 1;
    }
    f.finalEol = true;
    return true;
}

std::string joinAsm(const AsmFile& f) {
    std::string out;
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        out += f.lines[i];
        if (i + 1 < f.lines.size() || f.finalEol) out += f.eol;
    }
    return out;
}

bool isHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

// Removes a ';' comment (outside quotes).
std::string stripComment(const std::string& s) {
    bool q = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') q = !q;
        else if (s[i] == ';' && !q) return s.substr(0, i);
    }
    return s;
}

bool parseNumber(const std::string& t, long* v) {
    const std::string s = trim(t);
    if (s.empty()) return false;
    char* endp = nullptr;
    if (s[0] == '$') *v = std::strtol(s.c_str() + 1, &endp, 16);
    else if (s[0] == '%') *v = std::strtol(s.c_str() + 1, &endp, 2);
    else *v = std::strtol(s.c_str(), &endp, 10);
    return endp && *endp == '\0';
}

std::vector<std::string> splitOperands(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    bool q = false;
    for (char c : s) {
        if (c == '"') q = !q;
        if (!q) {
            if (c == '(') ++depth;
            if (c == ')') --depth;
            if (c == ',' && depth == 0) {
                out.push_back(trim(cur));
                cur.clear();
                continue;
            }
        }
        cur += c;
    }
    if (!trim(cur).empty() || !out.empty()) out.push_back(trim(cur));
    return out;
}

// ---------------------------------------------------------------------------------------------
// Regions
// ---------------------------------------------------------------------------------------------

constexpr const char* kBeginMarker = "; @soledit begin ";
constexpr const char* kEndMarker = "; @soledit end ";

long fileOffsetOf(int bank, u16 addr) {
    return static_cast<long>(Rom::kHeaderSize) + static_cast<long>(bank) * static_cast<long>(Rom::kBankSize) +
           (static_cast<long>(addr) - 0x8000L);
}

struct Span {
    std::size_t begin = 0, end = 0;  // [begin, end) lines of the region's text (markers excluded)
    bool marked = false;
};

bool markerIs(const std::string& line, const char* marker, const std::string& name) {
    const std::string t = trim(line);
    const std::string m = std::string(marker) + name;
    return t.compare(0, m.size(), m) == 0 && (t.size() == m.size() || t[m.size()] == ' ');
}

bool findMarked(const AsmFile& f, const std::string& name, Span* span, bool* found, std::string* error) {
    *found = false;
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        if (!markerIs(f.lines[i], kBeginMarker, name)) continue;
        for (std::size_t j = i + 1; j < f.lines.size(); ++j) {
            if (markerIs(f.lines[j], kEndMarker, name)) {
                span->begin = i + 1;
                span->end = j;
                span->marked = true;
                *found = true;
                return true;
            }
        }
        if (error) *error = "\"" + std::string(kBeginMarker) + name + "\" has no matching end marker";
        return false;
    }
    return true;
}

bool isLabelOrComment(const std::string& line) {
    const std::string t = trim(line);
    if (t.empty()) return false;
    if (t[0] == ';') return true;
    if (!isIdentStart(t[0])) return false;
    std::size_t i = 1;
    while (i < t.size() && isIdentChar(t[i])) ++i;
    return i < t.size() && t[i] == ':' && trim(stripComment(t.substr(i + 1))).empty();
}

// Bytes on a listing line from its hex columns (for instructions that is all of them).
int listingColumnCount(const std::string& line) {
    int n = 0;
    for (std::size_t p : {30u, 33u, 36u})
        if (line.size() > p + 1 && isHex(line[p]) && isHex(line[p + 1])) ++n;
        else break;
    return n;
}

// 6502 instruction lengths by opcode (official opcodes; 0 = not an official opcode).
constexpr const char* kOpLen =
    "1200022012100330" "2200022013000330" "3200222012103330" "2200022013000330"
    "1200022012103330" "2200022013000330" "1200022012103330" "2200022013000330"
    "0200222010103330" "2200222013100300" "2220222012103330" "2200222013103330"
    "2200222012103330" "2200022013000330" "2200222012103330" "2200022013000330";

// Where each line's bytes are in the ROM (file offset, -1 = unknown) and how many there are.
struct LineLayout {
    long off = -1;
    int size = -1;
};

// Lays out a bank file by sizing its lines in order from ".org $8000", the way ca65 does. The
// listing prefixes are not trusted for this: some of the disassembly's merged lines carry wrong
// ones. A line that cannot be sized (an instruction without a listing prefix) makes the address
// unknown until the next listing line. Stops at the second .segment (the $FE00 block).
std::vector<LineLayout> layoutLines(const AsmFile& f, int bank, const std::string& base, const Rom& ref,
                                    long* endOut = nullptr) {
    std::vector<LineLayout> out(f.lines.size());
    // The expanded ROM's blocks ("fix_expanded_*": .if EXPANDED_ROM / call-stub / .else / original lines / .endif)
    // are laid out line by line, the branch `ref` was built with (its size says which); the other branch takes no
    // bytes. So their original lines (the staff piece CMP # operands) can still be edited in place.
    const std::string expandedBlock = std::string(kBeginMarker) + "fix_expanded_";
    std::vector<char> inactive(f.lines.size(), 0);
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        const std::string head = trim(f.lines[i]);
        if (head.rfind(expandedBlock, 0) != 0) continue;
        // Its end marker ("; @soledit end fix_expanded_6"): the block can hold other regions' markers.
        const std::string name = head.substr(std::strlen(kBeginMarker), head.find(' ', std::strlen(kBeginMarker)) - std::strlen(kBeginMarker));
        const std::string end = std::string(kEndMarker) + name;
        int part = 0;  // 1: the .if branch, 2: the .else branch
        for (std::size_t j = i + 1; j < f.lines.size() && trim(f.lines[j]) != end; ++j) {
            std::string d = trim(stripComment(f.lines[j]));
            std::transform(d.begin(), d.end(), d.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (d.rfind(".if", 0) == 0) part = 1;
            else if (d == ".else") part = 2;
            else if (d == ".endif") part = 0;
            else if (part == (ref.expanded() ? 2 : 1)) inactive[j] = 1;
        }
    }
    long cur = -1;
    int segments = 0;
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        const std::string& line = f.lines[i];
        const std::string tl = trim(line);
        if (inactive[i]) {  // size 0, no address
            out[i] = {-1, 0};
            continue;
        }
        // A game fix block: its size is in the begin marker, and both of its branches have that size. It starts
        // where the lines before it end; the marker's offsets are only used when that is unknown (code before it
        // may have moved since the marker was written).
        if (tl.rfind(std::string(kBeginMarker) + "fix_", 0) == 0 && tl.rfind(expandedBlock, 0) != 0) {
            const std::size_t at = tl.find(" at ");
            unsigned long a = 0, b = 0;
            if (at != std::string::npos && std::sscanf(tl.c_str() + at, " at %lx-%lx", &a, &b) == 2) {
                const long start = cur >= 0 ? cur : static_cast<long>(a);
                out[i] = {start, static_cast<int>(b - a)};
                std::size_t j = i + 1;
                while (j < f.lines.size() && trim(f.lines[j]).rfind(kEndMarker, 0) != 0) ++j;
                i = j;
                cur = start + static_cast<long>(b - a);
                continue;
            }
        }
        std::string body;
        const long prefixOff = asmListingOffset(line, &body);
        if (prefixOff < 0) body = line;
        std::string t = trim(stripComment(body));
        while (!t.empty() && isIdentStart(t[0])) {  // leading labels
            std::size_t k = 1;
            while (k < t.size() && isIdentChar(t[k])) ++k;
            if (k < t.size() && t[k] == ':' && (k + 1 >= t.size() || t[k + 1] != '=')) t = trim(t.substr(k + 1));
            else break;
        }
        std::string dir;
        if (!t.empty() && t[0] == '.') {
            std::size_t k = 1;
            while (k < t.size() && isIdentChar(t[k])) ++k;
            dir = t.substr(1, k - 1);
            std::transform(dir.begin(), dir.end(), dir.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        }
        if (dir == "segment") {
            if (++segments > 1) {
                if (endOut) *endOut = cur;
                return out;
            }
            continue;
        }
        if (dir == "org") {
            long v = 0;
            if (parseNumber(stripComment(t.substr(4)), &v)) cur = fileOffsetOf(bank, static_cast<u16>(v));
            continue;
        }
        if (segments == 0) continue;
        if (cur < 0 && prefixOff >= 0) cur = prefixOff;
        int size = -1;
        if (t.empty()) size = 0;
        else if (dir == "byte" || dir == "byt" || dir == "db" || dir == "word" || dir == "addr" || dir == "dw" ||
                 dir == "dbyt" || dir == "res")
            size = asmLineByteCount(body, nullptr, nullptr);
        else if (dir == "incbin") {
            const auto ops = splitOperands(trim(t.substr(7)));
            if (!ops.empty() && ops[0].size() >= 2 && ops[0].front() == '"') {
                std::ifstream bin(base + ops[0].substr(1, ops[0].size() - 2), std::ios::binary | std::ios::ate);
                long start = 0, n = bin ? static_cast<long>(bin.tellg()) : -1;
                if (ops.size() > 1) parseNumber(ops[1], &start);
                if (n >= 0) n -= start;
                if (ops.size() > 2) parseNumber(ops[2], &n);
                size = static_cast<int>(n);
            }
        } else if (!dir.empty()) {
            static const char* const kNothing[] = {"export", "import", "include", "out", "if", "else", "elseif",
                                                   "endif", "ifdef", "ifndef", "define", "macro", "endmacro"};
            for (const char* z : kNothing)
                if (dir == z) size = 0;
        } else if (t.find('=') != std::string::npos) {
            size = 0;  // "name = value"
        } else if (cur >= 0 && cur < static_cast<long>(ref.bytes().size())) {
            // An instruction: its length from the opcode it assembles to now.
            size = kOpLen[ref.bytes()[static_cast<std::size_t>(cur)]] - '0';
            if (size == 0) size = prefixOff >= 0 ? listingColumnCount(line) : -1;
        }
        out[i] = {size >= 0 ? cur : -1, size};
        if (cur >= 0 && size >= 0) cur += size;
        else if (size < 0) cur = -1;
    }
    if (endOut) *endOut = cur;
    return out;
}

// First export: the region is the lines whose bytes are inside [start, end), plus the labels and
// comments directly above its first line.
bool findByOffset(const AsmFile& f, const std::vector<LineLayout>& lay, long start, long end, Span* span,
                  std::string* error) {
    long firstLine = -1, lastLine = -1;
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        const long off = lay[i].off;
        if (off < 0 || lay[i].size <= 0) continue;
        if (off >= start && off < end) {
            if (firstLine < 0) {
                if (off != start) {
                    if (error) *error = "no listing line starts at file offset " + std::to_string(start);
                    return false;
                }
                firstLine = static_cast<long>(i);
            }
            lastLine = static_cast<long>(i);
        } else if (firstLine >= 0 && off >= end) {
            break;
        }
    }
    if (firstLine < 0) {
        if (error) *error = "no listing lines found for this region (was it changed by hand?)";
        return false;
    }
    std::size_t b = static_cast<std::size_t>(firstLine);
    while (b > 0 && isLabelOrComment(f.lines[b - 1])) --b;
    span->begin = b;
    span->end = static_cast<std::size_t>(lastLine) + 1;
    span->marked = false;
    return true;
}

struct OldLabel {
    std::string name;
    long offset;  // bytes from the region start
};

// Sizes the region's current text and lists its labels.
bool measure(const AsmFile& f, const Span& s, long* bytes, std::vector<OldLabel>* labels, std::string* error) {
    long total = 0;
    for (std::size_t i = s.begin; i < s.end; ++i) {
        std::vector<std::string> found;
        std::string why;
        const int n = asmLineByteCount(f.lines[i], &found, &why);
        if (n < 0) {
            if (error) *error = "line " + std::to_string(i + 1) + ": " + why;
            return false;
        }
        for (auto& l : found) labels->push_back({l, total});
        total += n;
    }
    *bytes = total;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Generators
// ---------------------------------------------------------------------------------------------

struct GenContext {
    const Rom& rom;
    std::map<u16, std::string> roomLabels;    // room start address -> label
    std::map<u16, std::vector<int>> roomIds;  // room start address -> IDs using it
    std::map<int, std::vector<std::string>> notes;  // room ID -> notes about the original game
};

using Generator = std::function<bool(const GenContext&, const AsmRegionInfo&, const std::vector<OldLabel>&,
                                     std::vector<std::string>&, std::string*)>;

void emitOldLabels(const std::vector<OldLabel>& labels, long offset, std::vector<std::string>& out) {
    for (const auto& l : labels)
        if (l.offset == offset) out.push_back(l.name + ":");
}

// Room pointer tables: lo bytes then hi bytes, one per room ID.
bool genRoomPointers(const GenContext& c, const AsmRegionInfo& r, const std::vector<OldLabel>& old,
                     std::vector<std::string>& out, std::string*) {
    using L = RoomBankLayout;
    out.push_back("; Room data pointers, one per room ID: low bytes, then high bytes.");
    out.push_back("; Generated by the Solstice editor; the next export replaces this text.");
    for (int half = 0; half < 2; ++half) {
        const u16 base = half == 0 ? L::kPtrLo : L::kPtrHi;
        for (int id = 0; id < L::kRoomCount; ++id) {
            const long off = static_cast<long>(base + id - r.start);
            emitOldLabels(old, off, out);
            const u16 a = static_cast<u16>(c.rom.read(3, static_cast<u16>(L::kPtrLo + id)) |
                                           (c.rom.read(3, static_cast<u16>(L::kPtrHi + id)) << 8));
            const auto it = c.roomLabels.find(a);
            const std::string op = it != c.roomLabels.end()
                                       ? std::string(half == 0 ? "< " : "> ") + it->second
                                       : hx2(half == 0 ? (a & 0xFF) : (a >> 8));
            out.push_back(byteLine({op}, "room " + hx2(static_cast<unsigned>(id))));
        }
    }
    return true;
}

std::string blockXYZ(u8 xy, u8 z) {
    return "X " + std::to_string(xy >> 4) + " Y " + std::to_string(xy & 15) + " Z " + std::to_string(z);
}

// One room, in the order encodeRoom() writes it. Returns the lines; the caller checks that they
// hold exactly the room's bytes.
void emitRoom(const Room& room, const ObjectEdits& edits, std::vector<std::string>& out, std::vector<u8>& bytes) {
    auto put = [&](std::initializer_list<u8> v, const std::string& comment) {
        bytes.insert(bytes.end(), v.begin(), v.end());
        out.push_back(bytesLine(v.begin(), v.end(), comment));
    };
    auto putArr = [&](const auto& a, const std::string& comment) {
        bytes.insert(bytes.end(), a.begin(), a.end());
        out.push_back(bytesLine(a.begin(), a.end(), comment));
    };

    const RoomDims d = roomDims(room.size);
    putArr(room.palette, "palette");
    put({room.size}, "size: " + std::to_string(d.x) + " x " + std::to_string(d.y));

    out.push_back("; objects");
    put({static_cast<u8>(room.sprites.size())}, "how many");
    for (std::size_t i = 0; i < room.sprites.size(); ++i) {
        const Sprite& s = room.sprites[i];
        put({s.id, s.xy, s.dirZ, s.palette[0], s.palette[1]},
            std::to_string(i + 1) + ": " + objectName(s.id, edits) + " (ID, X/Y, direction/Z, palette)");
    }

    out.push_back("; walls");
    put({room.nwWallPattern, room.neWallPattern}, "NW, NE pattern");
    put({room.nwWallGraphics, room.neWallGraphics},
        std::string("NW, NE graphics: ") + wallGraphicsName(room.nwWallGraphics) + " / " +
            wallGraphicsName(room.neWallGraphics));

    out.push_back("; floor");
    put({room.secondaryFloor, room.primaryFloor},
        std::string("secondary, primary tiles: ") + floorGraphicsName(room.secondaryFloor) + " / " +
            floorGraphicsName(room.primaryFloor));
    putArr(room.secondaryRows, "secondary tiles, X rows 1-7");

    out.push_back("; exits");
    std::string sides;
    static constexpr ExitSide kOrder[] = {ExitSide::Hole, ExitSide::Ceiling, ExitSide::NW,
                                          ExitSide::NE,   ExitSide::SE,      ExitSide::SW};
    for (ExitSide s : kOrder)
        if (room.exits[static_cast<int>(s)].present) sides += std::string(sides.empty() ? "" : " ") + exitSideName(s);
    put({room.exitMask()}, sides.empty() ? "none" : sides);
    for (ExitSide s : kOrder) {
        const Exit& e = room.exits[static_cast<int>(s)];
        if (!e.present) continue;
        const bool vertical = s == ExitSide::Hole || s == ExitSide::Ceiling;
        if (vertical)
            put({e.destination, e.position}, std::string(exitSideName(s)) + ": to room " + hx2(e.destination) + ", position");
        else
            put({e.position, e.destination},
                std::string(exitSideName(s)) + ": Z " + std::to_string(e.position >> 3) + " along " +
                    std::to_string(e.position & 7) + ", to room " + hx2(e.destination));
    }

    out.push_back("; normal blocks");
    put({static_cast<u8>(room.blocks.size())}, "how many");
    for (std::size_t i = 0; i < room.blocks.size(); ++i) {
        const NormalBlock& b = room.blocks[i];
        put({b.graphics, b.xy, b.z, b.tileMode}, std::to_string(i + 1) + ": " + blockGraphicsName(b.graphics) + ", " +
                                                    blockXYZ(b.xy, b.z) + (b.isAuto() ? "" : ", tiles:"));
        if (!b.isAuto()) putArr(b.tiles, "");
    }

    out.push_back("; special blocks");
    put({static_cast<u8>(room.specials.size())}, "how many");
    for (std::size_t i = 0; i < room.specials.size(); ++i) {
        const SpecialBlock& s = room.specials[i];
        std::string what = std::to_string(i + 1) + ": " + specialTypeName(s.type);
        if (s.type & kSpecialObjectPriority) what += " + object priority";
        what += ", " + std::string(blockGraphicsName(s.graphics)) + ", " + blockXYZ(s.xy, s.z);
        put({s.graphics, s.xy, s.z, s.type}, what);
        putArr(s.tiles, s.hasExtraTiles() ? "tiles after touching" : "tiles");
        if (s.hasExtraTiles()) {
            putArr(s.priority, "object depth of each tile after touching");
            putArr(s.before, "tiles before touching");
        }
    }
}

void emitRawBytes(const Rom& rom, int bank, u16 from, u16 to, std::vector<std::string>& out) {
    for (u16 a = from; a < to;) {
        const u16 n = static_cast<u16>(std::min<int>(16, to - a));
        std::vector<u8> v;
        for (u16 k = 0; k < n; ++k) v.push_back(rom.read(bank, static_cast<u16>(a + k)));
        out.push_back(bytesLine(v.begin(), v.end()));
        a = static_cast<u16>(a + n);
    }
}

bool genRoomData(const GenContext& c, const AsmRegionInfo& r, const std::vector<OldLabel>&,
                 std::vector<std::string>& out, std::string*) {
    const ObjectEdits edits = readObjectEdits(c.rom);  // for the objects' names in the comments
    out.push_back("; Room data, one block per room (format: _misc/documentation/room data.txt).");
    out.push_back("; Generated by the Solstice editor; the next export replaces this text.");
    u16 a = r.start;
    while (a < r.end) {
        auto it = c.roomLabels.lower_bound(a);
        if (it != c.roomLabels.end() && it->first == a) {
            auto nx = std::next(it);
            const u16 next = nx != c.roomLabels.end() ? std::min<u16>(nx->first, r.end) : r.end;
            out.push_back("");
            out.push_back(it->second + ":");
            const auto& ids = c.roomIds.at(a);
            std::string head = ids[0] == kIntroRoom    ? "; intro cut-scene room (its palette is not used: bank 0 $86D5 replaces it)"
                               : ids[0] == kEndingRoom ? "; ending cut-scene room (its palette is not used: bank 0 $86D5 replaces it)"
                                                       : "; room " + hx2(static_cast<unsigned>(ids[0]));
            if (ids.size() > 1) {
                head += " (also used by";
                for (std::size_t k = 1; k < ids.size(); ++k) head += " " + hx2(static_cast<unsigned>(ids[k]));
                head += ")";
            }
            out.push_back(head);
            for (int id : ids) {
                auto n = c.notes.find(id);
                if (n == c.notes.end()) continue;
                for (const auto& line : n->second) out.push_back("; note (original game): " + line);
            }
            u16 e = 0;
            std::string why;
            auto room = decodeRoom(c.rom, r.bank, a, &e, &why);
            std::vector<std::string> lines;
            std::vector<u8> bytes;
            bool ok = room && e <= next;
            if (ok) {
                emitRoom(*room, edits, lines, bytes);
                for (std::size_t k = 0; ok && k < bytes.size(); ++k)
                    ok = c.rom.read(r.bank, static_cast<u16>(a + k)) == bytes[k];
                ok = ok && bytes.size() == static_cast<std::size_t>(e - a);
            }
            if (ok) {
                out.insert(out.end(), lines.begin(), lines.end());
                a = e;
            } else {
                out.push_back("; (not a valid room; kept as bytes)");
                emitRawBytes(c.rom, r.bank, a, next, out);
                a = next;
            }
        } else {
            const u16 next = it != c.roomLabels.end() ? std::min<u16>(it->first, r.end) : r.end;
            bool allFF = true;
            for (u16 k = a; k < next; ++k) allFF = allFF && c.rom.read(r.bank, k) == 0xFF;
            out.push_back("");
            if (allFF && next == r.end) {
                out.push_back("; free space (" + std::to_string(next - a) + " bytes)");
                out.push_back("    .res " + std::to_string(next - a) + ", $FF");
            } else {
                out.push_back("; unused (" + std::to_string(next - a) + " bytes)");
                emitRawBytes(c.rom, r.bank, a, next, out);
            }
            a = next;
        }
    }
    out.push_back("");
    return true;
}

// Wall-climber routes: pointer tables (route number -> data), then the packed route data.
bool genClimberRoutes(const GenContext& c, const AsmRegionInfo& r, const std::vector<OldLabel>& old,
                      std::vector<std::string>& out, std::string*) {
    const int b = r.bank;
    std::map<u16, std::string> label;
    std::map<u16, std::vector<int>> users;
    for (int k = 0; k < kRouteCount; ++k) {
        const u16 a = static_cast<u16>(c.rom.read(b, static_cast<u16>(kRoutePtrLo + k)) |
                                       (c.rom.read(b, static_cast<u16>(kRoutePtrHi + k)) << 8));
        if (a < kRoutePoolStart || a >= kRoutePoolEnd) continue;
        if (!label.count(a)) label[a] = "climber_route_" + id2(static_cast<unsigned>(k));
        users[a].push_back(k);
    }
    out.push_back("; Wall-climber routes: data pointer per route number (low bytes, then high bytes).");
    out.push_back("; Entry: bits 6-5 = direction (0 SE, 1 SW, 2 NW, 3 NE), bits 4-0 = coordinate / 4;");
    out.push_back("; the climber turns to the next entry's direction there. $FF ends the route (back to entry 1).");
    out.push_back("; Generated by the Solstice editor; the next export replaces this text.");
    const long tables = 2L * kRouteCount;
    for (int half = 0; half < 2; ++half) {
        for (int k = 0; k < kRouteCount; ++k) {
            const long off = half * kRouteCount + k;
            for (const auto& l : old)
                if (l.offset == off && l.offset < tables) out.push_back(l.name + ":");
            const u16 a = static_cast<u16>(c.rom.read(b, static_cast<u16>(kRoutePtrLo + k)) |
                                           (c.rom.read(b, static_cast<u16>(kRoutePtrHi + k)) << 8));
            const auto it = label.find(a);
            const std::string op = it != label.end() ? std::string(half == 0 ? "< " : "> ") + it->second
                                                     : hx2(half == 0 ? (a & 0xFF) : (a >> 8));
            out.push_back(byteLine({op}, "route " + hx2(static_cast<unsigned>(k))));
        }
    }
    static const char* const kDir[] = {"SE", "SW", "NW", "NE"};
    static const char* const kAxis[] = {"Y", "X", "Y", "X"};
    // Labels named after the original addresses of the pool's start and end: the editor finds the pool by
    // them when code before it moved (core/layout.hpp).
    out.push_back("");
    out.push_back("tbl_" + hx4(kRoutePoolStart.original).substr(1) + "_climber_route_data:");
    u16 a = kRoutePoolStart;
    while (a < kRoutePoolEnd) {
        auto it = label.lower_bound(a);
        const u16 next = it == label.end() ? kRoutePoolEnd : (it->first == a ? kRoutePoolEnd : it->first);
        if (it != label.end() && it->first == a) {
            auto nx = std::next(it);
            const u16 stop = nx == label.end() ? kRoutePoolEnd : nx->first;
            out.push_back("");
            out.push_back(it->second + ":");
            std::string head = "; route " + hx2(static_cast<unsigned>(users[a][0]));
            if (users[a].size() > 1) {
                head += " (also used by";
                for (std::size_t k = 1; k < users[a].size(); ++k) head += " " + hx2(static_cast<unsigned>(users[a][k]));
                head += ")";
            }
            out.push_back(head);
            while (a < stop) {
                const u8 v = c.rom.read(b, a++);
                if (v == 0xFF) {
                    out.push_back(byteLine({hx2(v)}, "end"));
                    break;
                }
                const RouteEntry e = decodeRouteEntry(v);
                out.push_back(byteLine({hx2(v)}, std::string(kDir[e.dir]) + ", turn at " + kAxis[e.dir] + " " +
                                                      std::to_string(e.value) + (v & 0x80 ? " (bit 7 set)" : "")));
            }
            continue;
        }
        bool allFF = true;
        for (u16 k = a; k < next; ++k) allFF = allFF && c.rom.read(b, k) == 0xFF;
        out.push_back("");
        out.push_back(std::string(allFF ? "; free space (" : "; unused (") + std::to_string(next - a) + " bytes)");
        if (allFF) out.push_back("    .res " + std::to_string(next - a) + ", $FF");
        else emitRawBytes(c.rom, b, a, next, out);
        a = next;
    }
    out.push_back("");
    out.push_back("tbl_" + hx4(kRoutePoolEnd.original).substr(1) + "_climber_routes_end:");
    return true;
}

// The expanded ROM's tables in bank 4 (core/expand.hpp), one after another at fixed places: each table's bytes up
// to its last byte that is not $FF, then .res for the rest. The labels are the ones bank 4's code uses.
bool genBank4Tables(const GenContext& c, const AsmRegionInfo& r, const std::vector<OldLabel>&, std::vector<std::string>& out,
                    std::string* error) {
    struct Part {
        u16 start, end;
        const char* label;
        int perLine;
        const char* comment;
    };
    static const Part kParts[] = {
        {kBank4ExitRules, kBank4ExitRulesEnd, "tbl_8200_exit_rules", 4, "room, item, state, exit bit; $FF ends the table"},
        {kBank4ObjectRules, kBank4ObjectRulesEnd, "tbl_8300_object_rules", 4, "room, item, state, object slot bits; $FF ends the table"},
        {kBank4StaffChecks, kBank4StaffChecksEnd, "tbl_8400_staff_checks", 3, "6 staff pieces: room, exit bit; 5 staff pieces: room ($FF = off)"},
        {kBank4Teleporters, kBank4TeleportersEnd, "tbl_8410_teleporter_pairs", 4, "pairs of room, X, Y, Z; $FF ends the table"},
        {kBank4DemoRooms, kBank4DemoExits, "tbl_8510_demo_starting_room", 7, "demos 1-7 (demo 7 is never played)"},
        {kBank4DemoExits, kBank4DemoPtrLo, "tbl_8517_demo_entry_exit", 7, "1 SW, 2 SE, 4 NE, 8 NW"},
        {kBank4DemoPtrLo, kBank4DemoPtrHi, "tbl_851E_demo_input_lo", 7, nullptr},
        {kBank4DemoPtrHi, kBank4DemoPool, "tbl_8525_demo_input_hi", 7, nullptr},
        {kBank4DemoPool, kBank4DemoPoolEnd, "tbl_8530_demo_input", 16, "button or $FE wait, then distance/time; $FF ends a demo"},
        {kBank4RoutePtrLo, kBank4RoutePtrHi, "tbl_8D30_climber_route_lo", 9, "routes $00-$11"},
        {kBank4RoutePtrHi, kBank4RoutePool, "tbl_8D42_climber_route_hi", 9, nullptr},
        {kBank4RoutePool, kBank4RoutePoolEnd, "tbl_8D54_climber_route_data", 16, "bits 6-5 direction, 4-0 coordinate / 4; $FF ends a route"},
    };
    if (r.end - r.start != kBank4TablesEnd - kBank4TablesStart) {
        if (error) *error = "bank 4's table space is not where the editor expects it";
        return false;
    }
    out.push_back(";; Tables the editor writes (the next export replaces this text). Each has a fixed place and size: the code above");
    out.push_back(";; uses them where they are, and the space after each table's end mark is free for more entries.");
    for (const Part& p : kParts) {
        const u16 from = static_cast<u16>(r.start + (p.start - kBank4TablesStart));
        const int size = p.end - p.start;
        int n = size;
        while (n > 0 && c.rom.read(r.bank, static_cast<u16>(from + n - 1)) == 0xFF) --n;
        out.push_back(std::string(p.label) + ":" + (p.comment ? std::string("   ; ") + p.comment : std::string()));
        for (int i = 0; i < n; i += p.perLine) {
            std::vector<u8> v;
            for (int k = i; k < std::min(n, i + p.perLine); ++k) v.push_back(c.rom.read(r.bank, static_cast<u16>(from + k)));
            std::string line = "    .byte ";
            for (std::size_t k = 0; k < v.size(); ++k) line += (k ? ", " : "") + hx2(v[k]);
            out.push_back(line);
        }
        if (size - n > 0) {
            char buf[32];
            std::snprintf(buf, sizeof buf, size - n < 256 ? "    .res $%02X, $FF" : "    .res $%04X, $FF", size - n);
            out.push_back(buf);
        }
    }
    return true;
}

struct RegionDef {
    AsmRegionInfo info;
    Generator gen;
};

// `rom`'s regions. In the expanded ROM bank 3's climber routes are gone (that region is in the inactive half of
// fix_expanded_6): its second room data region and bank 4's tables instead.
std::vector<RegionDef> regionDefs(const Rom* rom = nullptr) {
    using L = RoomBankLayout;
    std::vector<RegionDef> out = {
        {{"room_pointers", "bank_FF.asm", 3, L::kPtrLo, static_cast<u16>(L::kPtrHi + L::kRoomCount)}, genRoomPointers},
        {{"room_data", "bank_FF.asm", 3, L::kRegionStart, L::kRegionEnd}, genRoomData},
    };
    if (rom && tablesInBank4(*rom)) {
        out.push_back({{"room_data_2", "bank_FF.asm", 3, kRoomRegion2Start, kRoomRegion2End}, genRoomData});
        out.push_back({{"bank4_tables", "bank_04.asm", kTablesBank, addrOf(kTablesBank, kBank4TablesStart), endOf(kTablesBank, kBank4TablesEnd)},
                       genBank4Tables});
    } else {
        out.push_back({{"climber_routes", "bank_FF.asm", 3, kRoutePtrLo, kRoutePoolEnd}, genClimberRoutes});
    }
    return out;
}

// "_misc/documentation/room data notes.txt": "XX: text" lines, ';' comments.
std::map<int, std::vector<std::string>> loadRoomNotes(const std::string& base) {
    std::map<int, std::vector<std::string>> notes;
    std::ifstream in(base + "_misc/documentation/room data notes.txt", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 4 || line[2] != ':' || !isHex(line[0]) || !isHex(line[1])) continue;
        notes[static_cast<int>(std::strtol(line.substr(0, 2).c_str(), nullptr, 16))].push_back(trim(line.substr(3)));
    }
    return notes;
}

// The labels of the intro and ending rooms in the original disassembly.
constexpr const char* kCutsceneLabels[2] = {"tbl_0x01E57F_intro_cutscene_room_data", "tbl_0x01E598_final_cutscene_room_data"};

GenContext makeContext(const Rom& rom, const std::array<std::string, 2>& cutsceneLabels) {
    GenContext c{rom, {}, {}, {}};
    for (int id = 0; id < kRoomSlots; ++id) {
        const u16 a = roomDataAddress(rom, id);
        bool inside = false;
        for (const auto& r : roomRegions(rom)) inside = inside || (a >= r.start && a < r.end);
        if (!inside) continue;
        if (!c.roomLabels.count(a))
            c.roomLabels[a] = isCutsceneRoom(id) ? cutsceneLabels[static_cast<std::size_t>(id - kIntroRoom)]
                                                 : "room_data_" + id2(static_cast<unsigned>(id));
        c.roomIds[a].push_back(id);
    }
    return c;
}

}  // namespace

// ---------------------------------------------------------------------------------------------

long asmListingOffset(const std::string& line, std::string* body) {
    // "- D 0 - I - 0x018398 06:8388: 27        .byte ..." ; preparations.lua removes 39 characters.
    if (line.size() < 39) return -1;
    for (int i = 1; i < 12; i += 2)
        if (line[static_cast<std::size_t>(i)] != ' ') return -1;
    if (line[12] != '0' || line[13] != 'x' || line[20] != ' ' || line[23] != ':' || line[28] != ':') return -1;
    for (int i = 14; i < 20; ++i)
        if (!isHex(line[static_cast<std::size_t>(i)])) return -1;
    if (body) *body = line.substr(39);
    return std::strtol(line.substr(14, 6).c_str(), nullptr, 16);
}

int asmLineByteCount(const std::string& rawLine, std::vector<std::string>* labels, std::string* error) {
    std::string body = rawLine;
    asmListingOffset(rawLine, &body);
    std::string t = trim(stripComment(body));
    // Leading labels ("name:").
    while (!t.empty() && isIdentStart(t[0])) {
        std::size_t i = 1;
        while (i < t.size() && isIdentChar(t[i])) ++i;
        if (i < t.size() && t[i] == ':') {
            if (labels) labels->push_back(t.substr(0, i));
            t = trim(t.substr(i + 1));
        } else {
            break;
        }
    }
    if (t.empty()) return 0;
    if (t[0] != '.') {
        if (error) *error = "only data (.byte/.word/.res) can be in an exported region: \"" + trim(body) + "\"";
        return -1;
    }
    std::size_t i = 1;
    while (i < t.size() && isIdentChar(t[i])) ++i;
    std::string dir = t.substr(1, i - 1);
    std::transform(dir.begin(), dir.end(), dir.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const std::string args = trim(t.substr(i));
    const auto ops = splitOperands(args);
    if (dir == "byte" || dir == "byt" || dir == "db") {
        int n = 0;
        for (const auto& o : ops) {
            if (o.size() >= 2 && o.front() == '"' && o.back() == '"') n += static_cast<int>(o.size()) - 2;
            else ++n;
        }
        return n;
    }
    if (dir == "word" || dir == "addr" || dir == "dw" || dir == "dbyt") return 2 * static_cast<int>(ops.size());
    if (dir == "res" && !ops.empty()) {
        long n = 0;
        if (parseNumber(ops[0], &n) && n >= 0) return static_cast<int>(n);
    }
    if (error) *error = "cannot size \"" + trim(body) + "\" in an exported region";
    return -1;
}

std::vector<AsmRegionInfo> asmExportRegions() {
    std::vector<AsmRegionInfo> out;
    for (const auto& d : regionDefs()) out.push_back(d.info);
    return out;
}

namespace {

// ---------------------------------------------------------------------------------------------
// In-place edits: listing lines whose bytes differ get new operand values
// ---------------------------------------------------------------------------------------------

bool isBranch(const std::string& m) {
    static const char* const k[] = {"BCC", "BCS", "BEQ", "BMI", "BNE", "BPL", "BVC", "BVS"};
    for (const char* b : k)
        if (m == b) return true;
    return false;
}

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    return s;
}

void setListingColumns(std::string& line, const Rom& rom, long off, int count) {
    static const std::size_t kPos[] = {30, 33, 36};
    for (int i = 0; i < 3 && i < count; ++i) {
        const std::string h = hx2(rom.bytes()[static_cast<std::size_t>(off + i)]).substr(1);
        line[kPos[i]] = h[0];
        line[kPos[i] + 1] = h[1];
    }
}

// Rewrites one line so that it assembles to `now` instead of `was` at its bytes (file offset
// `off`, `size` bytes, from layoutLines). Listing prefixes and comments are kept.
// `symbols`: .byte operands to write as given here (file offset -> text) instead of as a number.
bool patchListingLine(std::string& line, long off, const Rom& now, const Rom& was, int* size, std::string* error,
                      const std::map<long, std::string>& symbols = {}) {
    std::string body;
    const bool prefixed = asmListingOffset(line, &body) >= 0;
    if (!prefixed) body = line;
    const std::string prefix = prefixed ? line.substr(0, 39) : std::string();
    // Split the body into content and comment (keeping the spacing before the comment).
    std::size_t semi = body.size();
    {
        bool q = false;
        for (std::size_t i = 0; i < body.size(); ++i) {
            if (body[i] == '"') q = !q;
            else if (body[i] == ';' && !q) {
                semi = i;
                break;
            }
        }
    }
    std::size_t contentEnd = semi;
    while (contentEnd > 0 && std::isspace(static_cast<unsigned char>(body[contentEnd - 1]))) --contentEnd;
    std::size_t contentStart = 0;
    while (contentStart < contentEnd && std::isspace(static_cast<unsigned char>(body[contentStart]))) ++contentStart;
    const std::string lead = body.substr(0, contentStart);
    const std::string tail = body.substr(contentEnd);  // spacing + comment
    std::string content = body.substr(contentStart, contentEnd - contentStart);

    auto byteAt = [&](const Rom& r, long k) { return r.bytes()[static_cast<std::size_t>(off + k)]; };
    auto differs = [&](long k) { return byteAt(now, k) != byteAt(was, k); };

    if (!content.empty() && content[0] == '.') {
        std::size_t i = 1;
        while (i < content.size() && isIdentChar(content[i])) ++i;
        const std::string dir = upper(content.substr(1, i - 1));
        auto ops = splitOperands(trim(content.substr(i)));
        long pos = 0;
        if (dir == "BYTE" || dir == "BYT" || dir == "DB") {
            for (auto& o : ops) {
                if (o.size() >= 2 && o.front() == '"') {
                    const long n = static_cast<long>(o.size()) - 2;
                    bool changed = false, printable = true;
                    for (long k = 0; k < n; ++k) {
                        changed = changed || differs(pos + k);
                        const u8 v = byteAt(now, pos + k);
                        printable = printable && v >= 0x20 && v < 0x7F && v != '"';
                    }
                    if (changed) {
                        // Still text: keep it a string; otherwise the bytes as numbers.
                        std::string repl;
                        for (long k = 0; k < n; ++k) {
                            const u8 v = byteAt(now, pos + k);
                            if (printable) repl += static_cast<char>(v);
                            else repl += (k ? ", " : "") + hx2(v);
                        }
                        o = printable ? "\"" + repl + "\"" : repl;
                    }
                    pos += n;
                    continue;
                }
                if (const auto sym = symbols.find(off + pos); sym != symbols.end()) {
                    o = sym->second;
                } else if (differs(pos)) {
                    // "symbol + $0A" keeps its symbol when only the added number has to change.
                    const std::size_t plus = o.rfind('+');
                    long c = 0;
                    if (plus != std::string::npos && plus > 0 && parseNumber(o.substr(plus + 1), &c)) {
                        const long v = c + byteAt(now, pos) - byteAt(was, pos);
                        if (v >= 0 && v <= 0xFF) o = trim(o.substr(0, plus)) + " + " + hx2(static_cast<unsigned>(v));
                        else o = hx2(byteAt(now, pos));
                    } else {
                        o = hx2(byteAt(now, pos));
                    }
                }
                ++pos;
            }
        } else if (dir == "WORD" || dir == "ADDR" || dir == "DW" || dir == "DBYT") {
            const bool big = dir == "DBYT";
            for (auto& o : ops) {
                if (differs(pos) || differs(pos + 1)) {
                    const unsigned lo = byteAt(now, big ? pos + 1 : pos), hi = byteAt(now, big ? pos : pos + 1);
                    o = hx4(lo | (hi << 8));
                }
                pos += 2;
            }
        } else {
            if (error) *error = "cannot change \"" + content + "\"";
            return false;
        }
        std::string rebuilt = content.substr(0, i) + " ";
        for (std::size_t k = 0; k < ops.size(); ++k) rebuilt += (k ? ", " : "") + ops[k];
        content = rebuilt;
        *size = static_cast<int>(pos);
        line = prefix + lead + content + tail;
        if (prefixed) setListingColumns(line, now, off, 1);
        return true;
    }

    // An instruction: only its operand may change.
    const int n = *size;
    if (n <= 0 || n > 3) {
        if (error) *error = "cannot size \"" + content + "\"";
        return false;
    }
    if (differs(0)) {
        if (error) *error = "the instruction itself changed (\"" + content + "\"); only operands can be exported";
        return false;
    }
    std::size_t sp = 0;
    while (sp < content.size() && !std::isspace(static_cast<unsigned char>(content[sp]))) ++sp;
    const std::string mnem = upper(content.substr(0, sp));
    std::string operand = trim(content.substr(sp));
    if (n == 1 || isBranch(mnem) || operand.empty()) {
        if (error) *error = "cannot change the operand of \"" + content + "\"";
        return false;
    }
    const unsigned value = n == 3 ? (byteAt(now, 1) | (byteAt(now, 2) << 8)) : byteAt(now, 1);
    std::string pre, core = operand, post;
    if (core[0] == '#') {
        pre = "#";
        core = core.substr(1);
    } else if (core[0] == '(') {
        pre = "(";
        const std::string u = upper(core);
        if (u.size() > 3 && u.compare(u.size() - 3, 3, "),Y") == 0) post = "),Y";
        else if (u.size() > 3 && u.compare(u.size() - 3, 3, ",X)") == 0) post = ",X)";
        else post = ")";
        core = core.substr(1, core.size() - 1 - post.size());
    } else {
        const std::string u = upper(core);
        if (u.size() > 2 && (u.compare(u.size() - 2, 2, ",X") == 0 || u.compare(u.size() - 2, 2, ",Y") == 0)) {
            post = core.substr(core.size() - 2);
            core = core.substr(0, core.size() - 2);
        }
    }
    std::string v = n == 3 ? hx4(value) : hx2(value);
    if (n == 3 && value < 0x100 && pre != "(") v = "a:" + v;  // keep the absolute (3-byte) form
    if (const auto sym = symbols.find(off + 1); n == 3 && sym != symbols.end()) v = sym->second;
    content = content.substr(0, sp) + " " + pre + v + post;
    line = prefix + lead + content + tail;
    if (prefixed) setListingColumns(line, now, off, n);
    return true;
}

int bankOfFile(const std::string& name) {
    if (name == "bank_00.asm") return 0;
    if (name == "bank_01.asm") return 1;
    if (name == "bank_02.asm") return 2;
    if (name == "bank_FF.asm") return 3;
    if (name.size() == 11 && name.compare(0, 6, "bank_0") == 0 && name[6] >= '4' && name[6] <= '7' && name.compare(7, 4, ".asm") == 0)
        return name[6] - '0';  // banks 4-7 of the expanded ROM
    return -1;
}

bool isSymChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// The label defined by `line` ("name:" at the start), or "".
std::string labelOf(const std::string& line) {
    std::size_t i = 0;
    while (i < line.size() && isSymChar(line[i])) ++i;
    if (i == 0 || i >= line.size() || line[i] != ':' || std::isdigit(static_cast<unsigned char>(line[0]))) return {};
    return line.substr(0, i);
}

// Fills in "{name@XXXX}" references in a game fix's asm text, so phase-3 label renames in the
// disassembly never break it: the name is used if the disassembly still defines it, otherwise the
// name that is there now: for "ram_..." the bank_ram.inc symbol equal to $XXXX, for anything else
// the code label at CPU address $XXXX (found by the listing prefix of the line after the label).
// The labels references can name: read once per export, as a fix can have many references.
struct FixLabels {
    std::set<std::string> names;
    std::map<long, std::string> at;  // the first label at each CPU address
};
FixLabels fixLabels(const AsmFile& f) {
    FixLabels r;
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        const std::string sym = labelOf(f.lines[i]);
        if (sym.empty()) continue;
        r.names.insert(sym);
        for (std::size_t j = i + 1; j < f.lines.size() && j < i + 8; ++j) {
            const long off = asmListingOffset(f.lines[j], nullptr);
            if (off < 0) continue;
            const long rel = off - static_cast<long>(Rom::kHeaderSize);
            r.at.emplace(0x8000 + rel % static_cast<long>(Rom::kBankSize), sym);
            break;
        }
    }
    return r;
}

bool resolveFixRefs(const std::string& code, const std::vector<const FixLabels*>& codeLabels, const AsmFile& ram,
                    std::string* out, std::string* error) {
    out->clear();
    for (std::size_t p = 0;;) {
        const std::size_t open = code.find('{', p);
        if (open == std::string::npos) {
            out->append(code, p, std::string::npos);
            return true;
        }
        const std::size_t close = code.find('}', open);
        const std::size_t at = code.find('@', open);
        if (close == std::string::npos || at == std::string::npos || at > close) {
            if (error) *error = "bad reference in fix code near \"" + code.substr(open, 30) + "\"";
            return false;
        }
        out->append(code, p, open - p);
        const std::string name = code.substr(open + 1, at - open - 1);
        const unsigned long addr = std::strtoul(code.substr(at + 1, close - at - 1).c_str(), nullptr, 16);
        std::string found, byAddr;
        if (name.rfind("ram_", 0) == 0) {
            for (const auto& raw : ram.lines) {
                const std::string l = trim(raw);
                std::size_t i = 0;
                while (i < l.size() && isSymChar(l[i])) ++i;
                const std::string sym = l.substr(0, i);
                const std::size_t eq = l.find('=', i);
                if (sym.empty() || eq == std::string::npos || trim(l.substr(i, eq - i)) != "") continue;
                if (sym == name) found = sym;
                long v = -1;
                if (byAddr.empty() && parseNumber(trim(stripComment(l.substr(eq + 1))), &v) && v == static_cast<long>(addr))
                    byAddr = sym;
            }
        } else {
            for (const FixLabels* f : codeLabels) {
                if (f->names.count(name)) found = name;
                const auto it = f->at.find(static_cast<long>(addr));
                if (byAddr.empty() && it != f->at.end()) byAddr = it->second;
            }
        }
        const std::string use = !found.empty() ? found : byAddr;
        if (use.empty()) {
            if (error) *error = "fix code needs " + name + " ($" + hx4(static_cast<unsigned>(addr)) + "), which the disassembly does not define";
            return false;
        }
        out->append(use);
        p = close + 1;
    }
}

// Pointer tables whose entries Tools > Edit objects and Tools > Edit text (cut-scenes) change (split into low and high bytes): a changed entry is written
// with the label it points to now, not as a number, so that code or data moved by hand later keeps working.
struct PointerTable {
    int bank;
    u16 lo, hi;
    int count;
    int bias;     // the table holds address - bias (the game jumps there with RTS)
    int firstId;  // what the first entry is called in labels ("..._1C", "..._16_item_hat")
    int idStep = 1;
};
constexpr PointerTable kPointerTables[] = {
    {0, 0x93D8, 0x940B, 0x33, 1, 0xC0},  // what an item gives
    {0, 0x9EE5, 0x9EA3, 0x42, 1, 0x00},  // object handlers
    {2, 0x84E8, 0x8533, 0x4B, 0, 0x00},  // tilemaps
    {2, 0xA8DC, 0xA90F, 0x33, 0, 0x00},  // big picture colours
    {2, 0xAA8A, 0xAABD, 0x33, 0, 0x00},  // big picture texts
    {1, 0x8776, 0x8780, 10, 0, 0x00, 2},  // cut-scenes: portrait tiles
    {1, 0x878A, 0x8794, 10, 0, 0x00, 2},  // tilemaps
    {1, 0x879E, 0x87A8, 10, 0, 0x00, 2},  // palettes
    {1, 0x87B2, 0x87BC, 10, 0, 0x00, 2},  // texts
};
constexpr u16 kBigTextPool = 0xAAF0, kBigTextPoolEnd = 0xAB88, kCutTextPool = 0x87C6, kCutTextPoolEnd = 0x8A92;

// JSR operands Tools > Edit text changes to leave a cut-scene screen out (bank 0): written as labels too.
constexpr u16 kScreenCalls[] = {0x81D9, 0x81DE, 0x81E3, 0x821A, 0x82DD, 0x8517, 0x8532};

// The operands for the changed entries of a bank's pointer tables, by file offset. Both halves of an entry are there
// when one of them changed; a changed JSR operand is at its first byte. Entries that point at no label are left out (written as numbers).
std::map<long, std::string> pointerOperands(const AsmFile& f, const std::vector<LineLayout>& lay, int bank, const Rom& now, const Rom& was) {
    std::map<long, std::string> out;
    std::multimap<long, std::string> labels;  // by file offset
    auto readLabels = [&] {
        if (!labels.empty()) return;
        for (std::size_t k = 0; k < f.lines.size(); ++k)
            if (const std::string n = labelOf(f.lines[k]); !n.empty() && lay[k].off >= 0) labels.emplace(lay[k].off, n);
    };
    if (bank == 0)
        for (u16 call : kScreenCalls) {
            const u16 a = static_cast<u16>(addrOfVerified(bank, call) + 1), b = static_cast<u16>(a + 1);
            if (now.read(bank, a) == was.read(bank, a) && now.read(bank, b) == was.read(bank, b)) continue;
            readLabels();
            const auto it = labels.find(fileOffsetOf(bank, static_cast<u16>(now.read(bank, a) | now.read(bank, b) << 8)));
            if (it != labels.end()) out[fileOffsetOf(bank, a)] = it->second;
        }
    for (const PointerTable& t : kPointerTables) {
        if (t.bank != bank) continue;
        if (t.lo == 0xAA8A || t.lo == 0x87B2) {
            // The texts are repacked when one changes length, but their labels stay where they are.
            bool same = true;
            const bool big = t.lo == 0xAA8A;
            for (u16 a = addrOf(bank, big ? kBigTextPool : kCutTextPool), end = endOf(bank, big ? kBigTextPoolEnd : kCutTextPoolEnd); a < end; ++a) same = same && now.read(bank, a) == was.read(bank, a);
            if (!same) continue;
        }
        const u16 lo = addrOfVerified(bank, t.lo), hi = addrOfVerified(bank, t.hi);
        for (int i = 0; i < t.count; ++i) {
            const u16 l = static_cast<u16>(lo + i), h = static_cast<u16>(hi + i);
            if (now.read(bank, l) == was.read(bank, l) && now.read(bank, h) == was.read(bank, h)) continue;
            readLabels();
            const u16 target = static_cast<u16>((now.read(bank, l) | now.read(bank, h) << 8) + t.bias);
            const auto range = labels.equal_range(fileOffsetOf(bank, target));
            std::string best;
            const std::string id = "_" + id2(static_cast<unsigned>(t.firstId + i * t.idStep));
            for (auto it = range.first; it != range.second; ++it) {
                const std::string& n = it->second;
                const std::size_t at = n.rfind(id);
                const bool own = at != std::string::npos && (at + 3 == n.size() || n[at + 3] == '_');
                if (best.empty() || own) best = n;
                if (own) break;
            }
            if (best.empty()) continue;
            const std::string what = t.bias ? "( " + best + " - " + hx2(static_cast<unsigned>(t.bias)) + " )" : best;
            out[fileOffsetOf(bank, l)] = "< " + what;
            out[fileOffsetOf(bank, h)] = "> " + what;
        }
    }
    return out;
}

std::string where(long off) {
    const long rel = off - static_cast<long>(Rom::kHeaderSize);
    return "bank " + std::to_string(rel / static_cast<long>(Rom::kBankSize)) + " " +
           hx4(static_cast<unsigned>(0x8000 + rel % static_cast<long>(Rom::kBankSize)));
}

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

bool asmSupportsExpandedRom(const std::string& dir, std::string* why) {
    const std::string base = dir.empty() || dir.back() == '/' || dir.back() == '\\' ? dir : dir + "/";
    auto fail = [&](const char* text) {
        if (why) *why = text;
        return false;
    };
    if (asmExpandedSwitch(readText(base + "bank_val.inc")) < 0)
        return fail("this disassembly is older than the 256 KB support (bank_val.inc has no EXPANDED_ROM switch)");
    // Phase 2 put the tables in bank 4, phase 3 the second room data region in bank 3 (expanded rom.txt).
    if (readText(base + "bank_04.asm").find("; @soledit begin bank4_tables") == std::string::npos ||
        readText(base + "bank_FF.asm").find("; @soledit begin room_data_2") == std::string::npos)
        return fail("this disassembly's 256 KB support is from an earlier version than this editor's (bank_04.asm has "
                    "no bank4_tables region or bank_FF.asm no room_data_2 region)");
    return true;
}

bool exportToDisassembly(const Rom& rom, const std::string& dir, AsmExportResult* result, std::string* error,
                         bool dryRun, const AsmTools* toolsIn) {
    AsmExportResult local;
    AsmExportResult& res = result ? *result : local;
    res = {};
    const std::string base = dir.empty() || dir.back() == '/' || dir.back() == '\\' ? dir : dir + "/";
    if (rom.expanded()) {
        std::string why;
        if (!asmSupportsExpandedRom(dir, &why)) {
            if (error) *error = "the ROM is 256 KB, and " + why + ". Save ROM As still saves the ROM; to keep the "
                                "edits in a disassembly, use one as new as this editor";
            return false;
        }
    }
    // What the disassembly assembles to now.
    const AsmTools tools = toolsIn ? *toolsIn : findAsmTools(dir);
    AsmWorkDir work;
    if (!work.create(dir, error)) return false;
    Rom was;
    std::string why;
    if (!work.assemble(tools, was, &why)) {
        if (error) *error = "the disassembly does not assemble as it is: " + why;
        return false;
    }
    // The ROM size (_misc/documentation/expanded rom.txt). A 256 KB ROM turns a 128 KB disassembly's EXPANDED_ROM
    // switch on (bank_04.asm-bank_07.asm are already there); the other way is refused, the expansion is one-way.
    bool turnOnExpanded = false;
    if (rom.expanded() && !was.expanded()) {
        std::string val;
        {
            std::ifstream in(base + "bank_val.inc", std::ios::binary);
            val.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (!work.writeFile("bank_val.inc", setAsmExpandedSwitch(val, true), error)) return false;
        if (!work.assemble(tools, was, &why)) {
            if (error) *error = "the disassembly does not assemble as 256 KB (EXPANDED_ROM = 1): " + why;
            return false;
        }
        turnOnExpanded = true;
    } else if (!rom.expanded() && was.expanded()) {
        if (error) *error = "the disassembly is 256 KB (EXPANDED_ROM = 1) and the ROM is 128 KB: expand the ROM first "
                            "(File > Expand ROM to 256 KB); a disassembly is never made 128 KB again";
        return false;
    }
    if (rom.bytes().size() != was.bytes().size()) {
        if (error) *error = "the ROM and the disassembly have different sizes";
        return false;
    }

    std::map<std::string, AsmFile> files;
    std::map<std::string, std::string> originalText;
    std::vector<std::string> bankFiles = asmBankFiles();
    if (rom.expanded()) {
        bankFiles.push_back("bank_04.asm");  // the expanded ROM's tables
        bankFiles.push_back("bank_05.asm");  // the code of a game fix (visibleBuildPatch)
    }
    for (const auto& name : bankFiles) {
        AsmFile f;
        if (!loadAsm(base + name, f, error)) return false;
        originalText[name] = joinAsm(f);
        files[name] = std::move(f);
    }

    std::vector<std::pair<long, long>> covered;  // file offsets [from, to)

    // The intro and ending rooms are room data too, but bank 0's loaders have their addresses ("LDA #< label"). The
    // labels keep their names and move with the rooms, so those operands need no edit (only their listing bytes).
    std::array<std::string, 2> cutsceneLabels = {kCutsceneLabels[0], kCutsceneLabels[1]};
    if (const CutsceneLoaders now = cutsceneLoaders(rom), old = cutsceneLoaders(was); now.found && old.found && now.code == old.code) {
        AsmFile& f = files["bank_00.asm"];
        const auto lay = layoutLines(f, 0, base, was);
        for (std::size_t i = 0; i < f.lines.size(); ++i)
            for (std::size_t k = 0; k < 4; ++k) {
                const long off = fileOffsetOf(0, static_cast<u16>(now.code[k / 2] + (k % 2) * 4));
                if (lay[i].off != off || lay[i].size != 2) continue;
                std::string body;
                const bool prefixed = asmListingOffset(f.lines[i], &body) >= 0;
                const std::string t = trim(stripComment(prefixed ? body : f.lines[i]));
                const std::size_t at = t.find(k % 2 ? "#>" : "#<");
                if (at == std::string::npos) continue;  // a number: edited in place like other operands
                const std::string name = trim(t.substr(at + 2));
                if (name.empty() || !isIdentStart(name[0]) || !std::all_of(name.begin(), name.end(), isIdentChar)) continue;
                cutsceneLabels[k / 2] = name;
                if (prefixed) setListingColumns(f.lines[i], rom, off, 2);
                covered.push_back({off + 1, off + 2});
            }
    }
    GenContext ctx = makeContext(rom, cutsceneLabels);
    ctx.notes = loadRoomNotes(base);

    // 1. Regions the editor owns are generated from the ROM.
    for (const auto& def : regionDefs(&rom)) {
        const AsmRegionInfo& r = def.info;
        AsmFile& f = files[r.file];
        auto fail = [&](const std::string& w) {
            if (error) *error = r.file + ", region " + r.name + " (" + hx4(r.start) + "-" + hx4(r.end - 1) + "): " + w;
            return false;
        };
        Span span;
        bool marked = false;
        if (!findMarked(f, r.name, &span, &marked, &why)) return fail(why);
        if (!marked && !findByOffset(f, layoutLines(f, r.bank, base, was), fileOffsetOf(r.bank, r.start),
                                     fileOffsetOf(r.bank, r.end), &span, &why))
            return fail(why);
        long bytes = 0;
        std::vector<OldLabel> labels;
        if (!measure(f, span, &bytes, &labels, &why)) return fail(why);
        if (marked && r.name == "room_data" && bytes == RoomBankLayout::kOriginalIntro - r.start) {
            // Exported by an editor that left the intro and ending rooms after the region alone: they are part of it now.
            const auto lay = layoutLines(f, r.bank, base, was);
            const long from = fileOffsetOf(r.bank, RoomBankLayout::kOriginalIntro), to = fileOffsetOf(r.bank, r.end);
            std::size_t last = span.end;
            for (std::size_t i = span.end; i < f.lines.size() && (lay[i].off < 0 || lay[i].off < to); ++i)
                if (lay[i].off >= from && lay[i].size > 0) last = i;
            if (last == span.end) return fail("the intro and ending rooms do not follow it");
            const std::string marker = f.lines[span.end];
            f.lines.erase(f.lines.begin() + static_cast<long>(span.end));
            f.lines.insert(f.lines.begin() + static_cast<long>(last), marker);
            span.end = last;
            labels.clear();
            if (!measure(f, span, &bytes, &labels, &why)) return fail(why);
        }
        if (bytes != r.end - r.start)
            return fail("its text holds " + std::to_string(bytes) + " bytes instead of " +
                        std::to_string(r.end - r.start) + "; fix it by hand or restore the original lines");

        std::vector<std::string> gen;
        if (!def.gen(ctx, r, labels, gen, &why)) return fail(why);
        {
            AsmFile g;
            g.lines = gen;
            long n = 0;
            std::vector<OldLabel> dummy;
            if (!measure(g, Span{0, gen.size(), false}, &n, &dummy, &why)) return fail("generated text: " + why);
            if (n != r.end - r.start) return fail("generated text holds " + std::to_string(n) + " bytes");
        }
        std::vector<std::string> lines(f.lines.begin(), f.lines.begin() + static_cast<long>(span.begin));
        if (!span.marked) lines.push_back(kBeginMarker + r.name);
        lines.insert(lines.end(), gen.begin(), gen.end());
        if (!span.marked) lines.push_back(kEndMarker + r.name);
        lines.insert(lines.end(), f.lines.begin() + static_cast<long>(span.end), f.lines.end());
        f.lines = std::move(lines);
        covered.push_back({fileOffsetOf(r.bank, r.start), fileOffsetOf(r.bank, r.end)});
        res.log.push_back(r.name + ": " + (span.marked ? "regenerated" : "converted to generated text") + " (" + r.file + ")");
    }
    // 1b. Game fixes: each code block becomes ".if FIX_x / patched code / .else / original lines /
    // .endif"; the switches are in bank_val.inc.
    std::vector<std::pair<std::string, bool>> switches;
    std::map<std::string, FixLabels> labelCache;
    auto labelsOf = [&](const std::string& name, const AsmFile& f) -> const FixLabels& {
        const auto it = labelCache.find(name);
        return it != labelCache.end() ? it->second : labelCache.emplace(name, fixLabels(f)).first->second;
    };
    std::map<std::string, std::vector<LineLayout>> layouts;  // per file, kept in step with the lines below
    std::vector<std::pair<long, long>> loose;  // spare bytes (PatchEdit::spare) of fixes that are off: file offsets [from, to)
    AsmFile ramInc, fixedBank;  // for the fix code's label references
    if (!loadAsm(base + "bank_ram.inc", ramInc, error) || !loadAsm(base + "bank___FE00_FFF9.asm", fixedBank, error)) return false;
    for (const CodePatch* p : currentCodePatches()) {
        if (!p->asmSymbol || p->asmBlocks.empty()) continue;
        const PatchState state = patchState(rom, *p);
        bool anyMarked = false;
        for (std::size_t k = 0; k < p->asmBlocks.size(); ++k) {
            const std::string name = std::string("fix_") + p->id + "_" + std::to_string(k + 1);
            for (const auto& fileName : bankFiles) {
                Span sp;
                bool m = false;
                findMarked(files[fileName], name, &sp, &m, nullptr);
                anyMarked = anyMarked || m;
            }
        }
        if (state == PatchState::NotApplied && !anyMarked) continue;
        if (state == PatchState::Conflict) {
            if (error) *error = std::string("game fix \"") + p->title + "\": the ROM has neither the original nor the fixed bytes";
            return false;
        }
        for (std::size_t k = 0; k < p->asmBlocks.size(); ++k) {
            const PatchAsmBlock& blk = p->asmBlocks[k];
            // Where the block's code is now (moved code in the disassembly: core/layout.hpp).
            const u16 blkStart = addrOfVerified(blk.bank, blk.start), blkEnd = static_cast<u16>(addrOfVerified(blk.bank, static_cast<u16>(blk.end - 1)) + 1);
            const std::string name = std::string("fix_") + p->id + "_" + std::to_string(k + 1);
            const auto inBank = std::find_if(bankFiles.begin(), bankFiles.end(), [&](const std::string& n) { return bankOfFile(n) == blk.bank; });
            if (inBank == bankFiles.end()) {
                if (error) *error = std::string("game fix \"") + p->title + "\": it needs the expanded 256 KB ROM";
                return false;
            }
            const std::string fileName = *inBank;
            AsmFile& f = files[fileName];
            auto fail = [&](const std::string& w) {
                if (error) *error = fileName + ", " + name + " (" + hx4(blkStart) + "): " + w;
                return false;
            };
            Span span;
            bool marked = false;
            long from = 0, to = 0;
            std::vector<std::string> original;
            if (!findMarked(f, name, &span, &marked, &why)) return fail(why);
            if (marked) {
                // Keep the original lines (between .else and .endif); the range is in the begin marker.
                std::size_t e = span.begin, n = span.begin;
                for (std::size_t i = span.begin; i < span.end; ++i) {
                    const std::string t = upper(trim(f.lines[i]));
                    if (t == ".ELSE") e = i;
                    if (t == ".ENDIF") n = i;
                }
                if (e == span.begin || n <= e) return fail("the block has no .else / .endif");
                original.assign(f.lines.begin() + static_cast<long>(e + 1), f.lines.begin() + static_cast<long>(n));
                const std::string& begin = f.lines[span.begin - 1];
                const std::size_t at = begin.find(" at ");
                unsigned long a = 0, b = 0;
                if (at == std::string::npos || std::sscanf(begin.c_str() + at, " at %lx-%lx", &a, &b) != 2)
                    return fail("the begin marker lost its file offsets");
                from = static_cast<long>(a);
                to = static_cast<long>(b);
                // Code before the block may have moved since: the "unchanged" bytes around the fix code
                // say how far the listing lines reach past [start, end).
                auto padBytes = [&](std::size_t line) -> long {
                    if (line <= span.begin || line >= e) return 0;
                    const std::string& t = f.lines[line];
                    if (t.find("; unchanged") == std::string::npos) return 0;
                    if (upper(trim(t)).rfind(".RES", 0) == 0) return asmLineByteCount(t, nullptr, nullptr);
                    if (upper(trim(t)).rfind(".BYTE", 0) != 0) return 0;
                    return static_cast<long>(std::count(t.begin(), t.end(), '$'));
                };
                const long s0 = fileOffsetOf(blk.bank, blkStart), e0 = fileOffsetOf(blk.bank, blkEnd);
                from = s0 - padBytes(span.begin + 1);
                to = e0 + (e > span.begin + 2 ? padBytes(e - 1) : 0);
            } else {
                // The listing lines holding [start, end).
                const long s = fileOffsetOf(blk.bank, blkStart), e = fileOffsetOf(blk.bank, blkEnd);
                long first = -1, last = -1;
                std::vector<LineLayout>& lay = layouts[fileName];
                if (lay.size() != f.lines.size()) lay = layoutLines(f, blk.bank, base, was);
                for (std::size_t i = 0; i < f.lines.size(); ++i) {
                    const long off = lay[i].off;
                    const int size = lay[i].size;
                    if (off < 0 || size <= 0) continue;
                    if (first < 0 && s >= off && s < off + size) {
                        first = static_cast<long>(i);
                        from = off;
                    }
                    if (first >= 0 && e - 1 >= off && e - 1 < off + size) {
                        last = static_cast<long>(i);
                        to = off + size;
                        break;
                    }
                }
                if (first < 0 || last < 0) return fail("no listing lines found for it");
                span = Span{static_cast<std::size_t>(first), static_cast<std::size_t>(last) + 1, false};
                original.assign(f.lines.begin() + first, f.lines.begin() + last + 1);
            }
            const long s = fileOffsetOf(blk.bank, blkStart), e = fileOffsetOf(blk.bank, blkEnd);
            std::vector<std::string> gen;
            gen.push_back(std::string(".if ") + p->asmSymbol + "  ; game fix \"" + p->title + "\" (1 = on), set in bank_val.inc");
            if (s > from) {
                std::vector<u8> pad(rom.bytes().begin() + from, rom.bytes().begin() + s);
                gen.push_back(unchangedLine(pad));
            }
            std::string resolved;
            if (!resolveFixRefs(blk.code, {&labelsOf(fileName, f), &labelsOf("", fixedBank)}, ramInc, &resolved, &why)) return fail(why);
            std::stringstream code(resolved);
            for (std::string line; std::getline(code, line);) gen.push_back(line);
            if (to > e) {
                std::vector<u8> pad(rom.bytes().begin() + e, rom.bytes().begin() + to);
                gen.push_back(unchangedLine(pad));
            }
            gen.push_back(".else");
            gen.insert(gen.end(), original.begin(), original.end());
            gen.push_back(".endif");

            char range[64];
            std::snprintf(range, sizeof range, " at %06lX-%06lX", from, to);
            std::vector<std::string> lines(f.lines.begin(), f.lines.begin() + static_cast<long>(span.begin) - (marked ? 1 : 0));
            lines.push_back(kBeginMarker + name + range);
            lines.insert(lines.end(), gen.begin(), gen.end());
            if (!marked) lines.push_back(kEndMarker + name);
            lines.insert(lines.end(), f.lines.begin() + static_cast<long>(span.end), f.lines.end());
            if (auto known = layouts.find(fileName); known != layouts.end()) {
                // The block instead of the lines it holds, as layoutLines() reports it: its marker has its size.
                std::vector<LineLayout>& lay = known->second;
                const auto at = lay.begin() + static_cast<long>(span.begin) - (marked ? 1 : 0);
                const auto next = lay.erase(at, lay.begin() + static_cast<long>(span.end));
                const auto block = lay.insert(next, gen.size() + (marked ? 1 : 2), LineLayout{});
                *block = {from, static_cast<int>(to - from)};
            }
            f.lines = std::move(lines);
            covered.push_back({from, to});
        }
        // Off: the original lines come back, and data nothing reads can differ there from what the ROM got back.
        if (state == PatchState::NotApplied)
            for (const PatchEdit& orig : p->edits)
                if (orig.spare) {
                    const PatchEdit e = relocatedEdit(orig);
                    const long at = fileOffsetOf(e.bank, e.addr);
                    loose.push_back({at, at + static_cast<long>(e.patched.size())});
                }
        switches.push_back({p->asmSymbol, state == PatchState::Applied});
        res.log.push_back(std::string("game fix \"") + p->title + "\": " + (state == PatchState::Applied ? "on" : "off"));
    }
    std::string valText, valOriginal;
    {
        AsmFile v;
        if (!loadAsm(base + "bank_val.inc", v, error)) return false;
        valOriginal = joinAsm(v);
        Span sp;
        bool m = false;
        if (!findMarked(v, "fix_switches", &sp, &m, &why)) {
            if (error) *error = "bank_val.inc: " + why;
            return false;
        }
        // Switches already in the file stay (a fix turned off is written as 0).
        std::vector<std::pair<std::string, bool>> all;
        if (m)
            for (std::size_t i = sp.begin; i < sp.end; ++i) {
                const std::string t = trim(stripComment(v.lines[i]));
                const std::size_t eq = t.find('=');
                if (eq == std::string::npos) continue;
                all.push_back({trim(t.substr(0, eq)), false});
            }
        for (const auto& [sym, on] : switches) {
            bool found = false;
            for (auto& a : all)
                if (a.first == sym) {
                    a.second = on;
                    found = true;
                }
            if (!found) all.push_back({sym, on});
        }
        if (!all.empty()) {
            std::vector<std::string> gen = {
                "; Optional game fixes written by the Solstice editor (_misc/GAME_CODE_CHANGES.md).",
                "; 1 = the fixed code, 0 = the original code. Each fix's code is in \".if\" blocks in the bank_*.asm files."};
            for (const auto& [sym, on] : all) gen.push_back(sym + " = " + (on ? "1" : "0"));
            if (m) {
                v.lines.erase(v.lines.begin() + static_cast<long>(sp.begin), v.lines.begin() + static_cast<long>(sp.end));
                v.lines.insert(v.lines.begin() + static_cast<long>(sp.begin), gen.begin(), gen.end());
            } else {
                while (!v.lines.empty() && trim(v.lines.back()).empty()) v.lines.pop_back();
                v.lines.push_back("");
                v.lines.push_back("");
                v.lines.push_back(std::string(kBeginMarker) + "fix_switches");
                v.lines.insert(v.lines.end(), gen.begin(), gen.end());
                v.lines.push_back(std::string(kEndMarker) + "fix_switches");
                v.lines.push_back("");
            }
        }
        valText = joinAsm(v);
        if (turnOnExpanded) valText = setAsmExpandedSwitch(valText, true);
    }

    auto isCovered = [&](long off) {
        for (const auto& [a, b] : covered)
            if (off >= a && off < b) return true;
        return false;
    };

    // 2. Every other changed byte: edit the listing line that holds it.
    std::set<long> diffs;
    for (long i = 0; i < static_cast<long>(rom.bytes().size()); ++i)
        if (rom.bytes()[static_cast<std::size_t>(i)] != was.bytes()[static_cast<std::size_t>(i)] && !isCovered(i))
            diffs.insert(i);
    if (!diffs.empty() && *diffs.begin() < static_cast<long>(Rom::kHeaderSize)) {
        if (error) *error = "the iNES header differs (header.bin is not changed by the export)";
        return false;
    }
    int edited = 0;
    for (auto& [name, f] : files) {
        const int bank = bankOfFile(name);
        const long lo = fileOffsetOf(bank, 0x8000), hi = lo + static_cast<long>(Rom::kBankSize);
        if (diffs.empty() || diffs.lower_bound(lo) == diffs.lower_bound(hi)) continue;
        long layEnd = -1;
        const auto lay = layoutLines(f, bank, base, was, &layEnd);
        if (layEnd != fileOffsetOf(bank, 0xFE00)) {
            if (error) *error = name + ": cannot follow its layout (the lines before $FE00 end at " +
                                (layEnd < 0 ? std::string("an unknown address") : where(layEnd)) + ")";
            return false;
        }
        const std::map<long, std::string> symbols = pointerOperands(f, lay, bank, rom, was);
        for (const auto& [off, text] : symbols) diffs.insert(off);
        for (std::size_t i = 0; i < f.lines.size(); ++i) {
            const long off = lay[i].off;
            int size = lay[i].size;
            if (off < lo || off >= hi || size <= 0) continue;
            auto d = diffs.lower_bound(off);
            if (d == diffs.end() || *d >= off + size) continue;
            std::string line = f.lines[i];
            if (!patchListingLine(line, off, rom, was, &size, &why, symbols)) {
                if (error) *error = name + " line " + std::to_string(i + 1) + " (" + where(off) + "): " + why;
                return false;
            }
            f.lines[i] = line;
            ++edited;
            diffs.erase(diffs.lower_bound(off), diffs.lower_bound(off + size));
        }
    }
    if (!diffs.empty()) {
        std::string list;
        int shown = 0;
        for (long d : diffs) {
            if (shown++ == 6) {
                list += ", ...";
                break;
            }
            list += (list.empty() ? "" : ", ") + where(d);
        }
        if (error)
            *error = std::to_string(diffs.size()) + " changed byte(s) have no listing line to edit (" + list +
                     "); the export only edits the disassembly's original listing lines";
        return false;
    }
    if (edited) res.log.push_back(std::to_string(edited) + " listing line(s) edited in place");

    // 3. The result must assemble to exactly this ROM.
    std::map<std::string, std::string> newText, oldText = originalText;
    for (auto& [name, f] : files) newText[name] = joinAsm(f);
    newText["bank_val.inc"] = valText;
    oldText["bank_val.inc"] = valOriginal;
    for (const auto& [name, text] : newText)
        if (!work.writeFile(name, text, error)) return false;
    Rom check;
    if (!work.assemble(tools, check, &why)) {
        if (error) *error = "the exported disassembly does not assemble: " + why;
        return false;
    }
    if (check.bytes().size() == rom.bytes().size())
        for (const auto& [a, b] : loose) std::copy(rom.bytes().begin() + a, rom.bytes().begin() + b, check.bytes().begin() + a);
    if (check.bytes() != rom.bytes()) {
        long first = 0;
        while (check.bytes()[static_cast<std::size_t>(first)] == rom.bytes()[static_cast<std::size_t>(first)]) ++first;
        if (error) *error = "the exported disassembly assembles to a different ROM (first difference at " + where(first) + ")";
        return false;
    }

    for (const auto& [name, text] : newText) {
        if (text == oldText[name]) continue;
        res.changedFiles.push_back(name);
        if (dryRun) continue;
        std::ofstream out(base + name, std::ios::binary | std::ios::trunc);
        if (!out || !(out << text)) {
            if (error) *error = "cannot write " + base + name;
            return false;
        }
    }
    return true;
}

}  // namespace sol
