#include "core/layout.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <utility>

namespace sol {

namespace {

bool isHex4(const std::string& s, std::size_t at) {
    if (at + 4 > s.size()) return false;
    for (std::size_t i = at; i < at + 4; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(s[i])) || std::islower(static_cast<unsigned char>(s[i]))) return false;
    return at + 4 == s.size() || s[at + 4] == '_';
}

// Per bank: (original address, address now), sorted by the original address, from $8000 (the bank's start)
// to $FE00 (bank___FE00_FFF9.asm), which never move.
std::array<std::vector<std::pair<u16, u16>>, Rom::kExpandedBankCount> g_map;  // banks 4-7: the expanded ROM's
bool g_moved = false;
std::set<std::pair<int, u16>> g_uncertain;

}  // namespace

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

void setLayout(const std::vector<AsmLabel>& labels) {
    for (auto& m : g_map) m.clear();
    g_moved = false;
    g_uncertain.clear();
    for (const auto& l : labels) {
        const long a = addressInName(l.name);
        if (a < 0x8000 || a >= 0xFE00 || l.bank < 0 || l.bank >= Rom::kExpandedBankCount) continue;
        // Generated game-fix labels ("bra_8942_fix") name the original code's address but are elsewhere.
        if (l.name.size() > 4 && l.name.compare(l.name.size() - 4, 4, "_fix") == 0) continue;
        g_map[static_cast<std::size_t>(l.bank)].emplace_back(static_cast<u16>(a), l.value);
        g_moved |= a != l.value;
    }
    for (auto& m : g_map) {
        if (!g_moved) {
            m.clear();  // nothing moved: the plain addresses, and no lookups
            continue;
        }
        m.emplace_back(u16{0x8000}, u16{0x8000});
        m.emplace_back(u16{0xFE00}, u16{0xFE00});
        std::sort(m.begin(), m.end());
        m.erase(std::unique(m.begin(), m.end(), [](const auto& x, const auto& y) { return x.first == y.first; }), m.end());
    }
}

bool layoutMoved() { return g_moved; }

namespace {
u16 lookUp(int bank, u16 original, bool record) {
    // $FE00-$FFFF (bank___FE00_FFF9.asm, the vectors) is placed at a fixed address in every bank.
    if (!g_moved || bank < 0 || bank >= Rom::kExpandedBankCount || original >= 0xFE00 || original < 0x8000) return original;
    const auto& m = g_map[static_cast<std::size_t>(bank)];
    auto it = std::upper_bound(m.begin(), m.end(), std::make_pair(original, u16{0xFFFF}));
    if (it == m.begin()) return original;
    const auto next = it;
    --it;
    // Not a label itself, and the code between the labels around it changed size: it could be anywhere there.
    if (record && it->first != original && next != m.end() && next->second - it->second != next->first - it->first)
        g_uncertain.insert({bank, original});
    return static_cast<u16>(original + (it->second - it->first));
}
}  // namespace

u16 addrOf(int bank, u16 original) { return lookUp(bank, original, true); }
u16 addrOfVerified(int bank, u16 original) { return lookUp(bank, original, false); }

u16 originalOf(int bank, u16 now) {
    if (!g_moved || bank < 0 || bank >= Rom::kExpandedBankCount || now >= 0xFE00 || now < 0x8000) return now;
    const auto& m = g_map[static_cast<std::size_t>(bank)];
    const std::pair<u16, u16>* best = nullptr;
    for (const auto& e : m)
        if (e.second <= now && (!best || e.second >= best->second)) best = &e;
    return best ? static_cast<u16>(now - (best->second - best->first)) : now;
}

std::vector<std::string> uncertainAddresses() {
    std::vector<std::string> out;
    for (const auto& [bank, a] : g_uncertain) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "bank %d $%04X", bank, a);
        out.emplace_back(buf);
    }
    return out;
}

}  // namespace sol
