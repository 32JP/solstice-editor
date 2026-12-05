#include "core/asm_build.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace sol {

namespace fs = std::filesystem;

namespace {

std::string readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

#ifndef _WIN32
std::string quoted(const std::string& s) { return "\"" + s + "\""; }
#endif

// Runs `program args...` in `cwd` with stdout/stderr appended to soledit_asm.log and no input.
// Returns the exit code, or -1 when it could not be started or ran longer than a minute
// (preparations.lua waits for a key forever after an error).
int runIn(const fs::path& cwd, const std::string& program, const std::vector<std::string>& args) {
#ifdef _WIN32
    // No cmd.exe and no console window (the editor is a GUI program).
    std::wstring cmd = L"\"" + fs::u8path(program).wstring() + L"\"";
    for (const auto& a : args) cmd += L" \"" + fs::u8path(a).wstring() + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE log = CreateFileW((cwd / "soledit_asm.log").wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = log;
    si.hStdError = log;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = cwd.wstring();
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        dir.c_str(), &si, &pi);
    int code = -1;
    if (started) {
        if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0) {
            DWORD c = 0;
            GetExitCodeProcess(pi.hProcess, &c);
            code = static_cast<int>(c);
        } else {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!started) {
        std::ofstream(cwd / "soledit_asm.log", std::ios::app) << "cannot start " << program << "\n";
    }
    return code;
#else
    // macOS has no timeout(1) unless coreutils is installed; run without the limit there.
    std::string cmd = "if command -v timeout >/dev/null 2>&1; then T='timeout 60'; else T=; fi; cd " +
                      quoted(cwd.string()) + " && $T " + quoted(program);
    for (const auto& a : args) cmd += " " + quoted(a);
    cmd += " < /dev/null >> soledit_asm.log 2>&1";
    return std::system(cmd.c_str());
#endif
}

std::string logTail(const fs::path& dir) {
    std::string log = readAll(dir / "soledit_asm.log");
    if (log.size() > 1500) log = "..." + log.substr(log.size() - 1500);
    return log;
}

}  // namespace

std::vector<std::string> asmBankFiles() { return {"bank_00.asm", "bank_01.asm", "bank_02.asm", "bank_FF.asm"}; }

AsmTools findAsmTools(const std::string& disassemblyDir) {
    const fs::path dir = disassemblyDir;
    auto pick = [&](const std::string& name, const std::string& onPath) {
#ifdef _WIN32
        if (fs::exists(dir / (name + ".exe"))) return fs::absolute(dir / (name + ".exe")).u8string();
#else
        if (fs::exists(dir / name)) return fs::absolute(dir / name).u8string();
#endif
        return onPath;
    };
#ifdef _WIN32
    const std::string lua = "lua5.3";
#else
    // Linux packages call it lua5.3; Homebrew only has lua (5.4 runs preparations.lua too).
    std::string lua = "lua5.3";
    if (const char* path = std::getenv("PATH")) {
        auto onPath = [&](const std::string& name) {
            std::string dirs = path;
            for (size_t start = 0; start <= dirs.size();) {
                size_t end = dirs.find(':', start);
                if (end == std::string::npos) end = dirs.size();
                std::error_code ec;
                if (end > start && fs::exists(fs::path(dirs.substr(start, end - start)) / name, ec)) return true;
                start = end + 1;
            }
            return false;
        };
        for (const char* name : {"lua5.3", "lua53", "lua"})
            if (onPath(name)) {
                lua = name;
                break;
            }
    }
#endif
    return {pick("lua53", lua), pick("ca65", "ca65"), pick("ld65", "ld65")};
}

AsmWorkDir::~AsmWorkDir() {
    if (owned_ && !path_.empty()) {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
}

bool AsmWorkDir::create(const std::string& disassemblyDir, std::string* error, const std::string& where) {
    const fs::path src = disassemblyDir;
    if (!fs::exists(src / "bank_FF.asm") || !fs::exists(src / "preparations.lua")) {
        if (error) *error = disassemblyDir + " is not the Solstice disassembly (no bank_FF.asm / preparations.lua)";
        return false;
    }
    fs::path dst = where;
    if (dst.empty()) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dst = fs::temp_directory_path() / ("soledit_asm_" + std::to_string(stamp));
        owned_ = true;
    }
    std::error_code ec;
    fs::remove_all(dst, ec);
    fs::create_directories(dst, ec);
    if (ec) {
        if (error) *error = "cannot create " + dst.string() + ": " + ec.message();
        return false;
    }
    path_ = dst.string();
    for (const auto& e : fs::directory_iterator(src)) {
        const std::string ext = e.path().extension().string();
        const std::string name = e.path().filename().string();
        if (!e.is_regular_file() || name.rfind("copy_", 0) == 0 || name == "PRG_ROM.bin") continue;
        if (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin")
            fs::copy_file(e.path(), dst / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) {
            if (error) *error = "cannot copy " + e.path().string() + ": " + ec.message();
            return false;
        }
    }
    if (fs::exists(src / "incbin")) fs::copy(src / "incbin", dst / "incbin", fs::copy_options::recursive, ec);
    if (ec) {
        if (error) *error = "cannot copy incbin: " + ec.message();
        return false;
    }
    return true;
}

bool AsmWorkDir::writeFile(const std::string& name, const std::string& text, std::string* error) const {
    std::ofstream out(fs::path(path_) / name, std::ios::binary | std::ios::trunc);
    if (!out || !(out << text)) {
        if (error) *error = "cannot write " + (fs::path(path_) / name).string();
        return false;
    }
    return true;
}

bool AsmWorkDir::assemble(const AsmTools& t, Rom& out, std::string* error, std::string* debugInfo) const {
    const fs::path dir = path_;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir)) {
        const std::string n = e.path().filename().string();
        if (n.rfind("copy_", 0) == 0 || e.path().extension() == ".o" || n == "PRG_ROM.bin" || n == "soledit_asm.log")
            fs::remove(e.path(), ec);
    }
    auto fail = [&](const std::string& what) {
        if (error) *error = what + " failed:\n" + logTail(dir);
        return false;
    };
    if (runIn(dir, t.lua, {"preparations.lua"}) != 0) return fail("preparations.lua (" + t.lua + ")");
    for (const char* b : {"00", "01", "02", "FF"})
        if (runIn(dir, t.ca65, debugInfo ? std::vector<std::string>{"-g", "-U", std::string("copy_bank_") + b + ".asm"}
                                          : std::vector<std::string>{"-U", std::string("copy_bank_") + b + ".asm"}) != 0)
            return fail(std::string("ca65 bank_") + b + ".asm");
    std::vector<std::string> link = {"-C", "ld65.cfg", "-o", "PRG_ROM.bin"};
    if (debugInfo) link.insert(link.end(), {"--dbgfile", "soledit.dbg"});
    link.insert(link.end(), {"copy_bank_00.o", "copy_bank_01.o", "copy_bank_02.o", "copy_bank_FF.o"});
    if (runIn(dir, t.ld65, link) != 0) return fail("ld65");
    if (debugInfo) *debugInfo = readAll(dir / "soledit.dbg");
    const std::string bytes = readAll(dir / "header.bin") + readAll(dir / "PRG_ROM.bin");
    if (bytes.size() != Rom::kHeaderSize + Rom::kBankCount * Rom::kBankSize) {
        if (error) *error = "assembled ROM has " + std::to_string(bytes.size()) + " bytes";
        return false;
    }
    out.bytes().assign(bytes.begin(), bytes.end());
    return true;
}

}  // namespace sol
