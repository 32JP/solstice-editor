#include "core/asm_project.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <sstream>

#include "core/asm_build.hpp"

namespace sol {

namespace fs = std::filesystem;

namespace {

// Value of `key=` in a debug-file line ("sym\tid=1,name=\"x\",val=0x9D42,..."), or "".
std::string field(const std::string& line, const std::string& key) {
    std::size_t p = 0;
    while ((p = line.find(key + "=", p)) != std::string::npos) {
        if (p == 0 || line[p - 1] == ',' || line[p - 1] == '\t') break;
        p += key.size();
    }
    if (p == std::string::npos) return {};
    p += key.size() + 1;
    if (p < line.size() && line[p] == '"') {
        const std::size_t e = line.find('"', p + 1);
        return line.substr(p + 1, e == std::string::npos ? std::string::npos : e - p - 1);
    }
    const std::size_t e = line.find(',', p);
    return line.substr(p, e == std::string::npos ? std::string::npos : e - p);
}

bool isHex4(const std::string& s, std::size_t at) {
    if (at + 4 > s.size()) return false;
    for (std::size_t i = at; i < at + 4; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(s[i])) || std::islower(static_cast<unsigned char>(s[i]))) return false;
    return at + 4 == s.size() || s[at + 4] == '_';
}

// The address in a label's name: "tbl_9D42_exit_rules" -> $9D42, "_off001_BACE_01" -> $BACE; -1 if none.
long addressInName(const std::string& n) {
    std::size_t p = 0;
    if (n.rfind("_off", 0) == 0) {
        p = n.find('_', 1);
        if (p == std::string::npos) return -1;
        ++p;
    } else {
        while (p < n.size() && std::islower(static_cast<unsigned char>(n[p]))) ++p;
        if (p == 0 || p >= n.size() || n[p] != '_') return -1;
        ++p;
    }
    if (!isHex4(n, p)) return -1;
    return std::strtol(n.substr(p, 4).c_str(), nullptr, 16);
}

}  // namespace

bool isAsmProject(const std::string& dir) {
    std::error_code ec;
    const fs::path d = fs::u8path(dir);
    return fs::exists(d / "bank_FF.asm", ec) && fs::exists(d / "preparations.lua", ec);
}

std::vector<AsmLabel> parseLd65Labels(const std::string& debugInfo) {
    std::map<int, int> scopeModule;  // scope id -> module (bank) index
    std::vector<std::string> syms;
    std::istringstream in(debugInfo);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("scope\t", 0) == 0) scopeModule[std::atoi(field(line, "id").c_str())] = std::atoi(field(line, "mod").c_str());
        else if (line.rfind("sym\t", 0) == 0) syms.push_back(line);
    }
    std::vector<AsmLabel> out;
    for (const auto& s : syms) {
        if (field(s, "type") != "lab") continue;
        const std::string scope = field(s, "scope"), val = field(s, "val");
        const auto m = scopeModule.find(std::atoi(scope.c_str()));
        if (scope.empty() || val.empty() || m == scopeModule.end() || m->second < 0 || m->second > 3) continue;
        AsmLabel l;
        l.bank = m->second;
        l.name = field(s, "name");
        l.value = static_cast<u16>(std::strtoul(val.c_str(), nullptr, 16));
        out.push_back(std::move(l));
    }
    return out;
}

std::vector<std::string> movedLabels(const std::vector<AsmLabel>& labels) {
    std::vector<std::string> out;
    for (const auto& l : labels) {
        const long a = addressInName(l.name);
        // Generated game-fix labels ("bra_8942_fix") name the original code's address on purpose.
        if (a < 0 || a == l.value || (l.name.size() > 4 && l.name.compare(l.name.size() - 4, 4, "_fix") == 0)) continue;
        char buf[160];
        std::snprintf(buf, sizeof buf, "bank %d %s is at $%04X", l.bank, l.name.c_str(), l.value);
        out.emplace_back(buf);
    }
    return out;
}

bool assembleProject(const std::string& dir, AsmProjectBuild& out, std::string* error, const AsmTools* tools) {
    if (!isAsmProject(dir)) {
        if (error) *error = dir + " is not the Solstice disassembly (no bank_FF.asm / preparations.lua)";
        return false;
    }
    AsmWorkDir work;
    if (!work.create(dir, error)) return false;
    std::string dbg;
    if (!work.assemble(tools ? *tools : findAsmTools(dir), out.rom, error, &dbg)) return false;
    out.labels = parseLd65Labels(dbg);
    out.moved = movedLabels(out.labels);
    return true;
}

AsmFingerprint asmFingerprint(const std::string& dir) {
    AsmFingerprint f;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::u8path(dir), ec)) {
        const std::string name = e.path().filename().u8string();
        const std::string ext = e.path().extension().u8string();
        if (name.rfind("copy_", 0) == 0 || (ext != ".asm" && ext != ".inc" && ext != ".cfg" && ext != ".lua")) continue;
        std::error_code e2;
        const auto size = e.file_size(e2);
        const auto time = e.last_write_time(e2).time_since_epoch().count();
        f.entries.push_back(name + "|" + std::to_string(size) + "|" + std::to_string(static_cast<long long>(time)));
    }
    if (fs::exists(fs::u8path(dir) / "incbin", ec))
        for (const auto& e : fs::recursive_directory_iterator(fs::u8path(dir) / "incbin", ec)) {
            if (!e.is_regular_file()) continue;
            std::error_code e2;
            f.entries.push_back("incbin/" + e.path().filename().u8string() + "|" + std::to_string(e.file_size(e2)) + "|" +
                                std::to_string(static_cast<long long>(e.last_write_time(e2).time_since_epoch().count())));
        }
    std::sort(f.entries.begin(), f.entries.end());
    return f;
}

std::vector<std::string> changedFiles(const AsmFingerprint& before, const AsmFingerprint& after) {
    auto names = [](const AsmFingerprint& f) {
        std::map<std::string, std::string> m;
        for (const auto& e : f.entries) m[e.substr(0, e.find('|'))] = e;
        return m;
    };
    const auto a = names(before), b = names(after);
    std::vector<std::string> out;
    for (const auto& [n, e] : b)
        if (!a.count(n) || a.at(n) != e) out.push_back(n);
    for (const auto& [n, e] : a)
        if (!b.count(n)) out.push_back(n);
    return out;
}

}  // namespace sol
