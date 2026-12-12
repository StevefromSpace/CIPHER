#include "cipher/apps.hpp"

#include "cipher/text_util.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace cipher {
namespace {

constexpr std::uintmax_t kMaxFileBytes = 64 * 1024;
constexpr std::size_t kMaxEntries = 100;
constexpr std::size_t kMaxEchoedName = 40;

struct App { std::string name, target; };

std::string strip(const std::string& s) { return trim(s); }

std::vector<App> read_apps(const std::string& file) {
    std::vector<App> apps;
    std::error_code ec;
    if (std::filesystem::file_size(file, ec) > kMaxFileBytes || ec) return apps;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line) && apps.size() < kMaxEntries) {
        const auto eq = line.find('=');
        if (eq == std::string::npos || strip(line).rfind('#', 0) == 0) continue;
        const std::string name = strip(line.substr(0, eq)), target = strip(line.substr(eq + 1));
        if (!name.empty() && !target.empty()) apps.push_back({to_lower(name), target});
    }
    return apps;
}

std::string echo(const std::string& s) {
    std::string out = s.substr(0, kMaxEchoedName);
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    return s.size() > kMaxEchoedName ? out + "..." : out;
}

} // namespace

bool launch_target(const std::string& target) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, target.c_str(), -1, nullptr, 0);
    if (n <= 0) return false;
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, target.c_str(), -1, &wide[0], n);
    return reinterpret_cast<std::intptr_t>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
#else
    const char* argv[] = {"xdg-open", target.c_str(), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, "xdg-open", nullptr, nullptr, const_cast<char* const*>(argv), environ) != 0) return false;
    int status = 0;
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

bool apps_intent(const std::string& file, const AppLauncher& launcher, const std::string& text, std::string& reply) {
    if (file.empty()) return false;
    const std::string low = to_lower(text);
    std::size_t skip = 0;
    for (const char* verb : {"open ", "launch ", "start "}) {
        if (low.rfind(verb, 0) == 0) skip = std::string(verb).size();
    }
    if (skip == 0) return false;
    std::string name = text.substr(skip);
    while (!name.empty() && (name.back() == '.' || name.back() == '!' || name.back() == '?')) name.pop_back();
    name = trim(name);
    for (const App& app : read_apps(file)) {
        if (app.name != to_lower(name)) continue;
        const bool ok = (launcher ? launcher : AppLauncher(launch_target))(app.target);
        reply = (ok ? "Opening " : "Couldn't open ") + echo(name) + ".";
        return true;
    }
    reply = "I don't have " + echo(name) + " in your apps list.";
    return true;
}

} // namespace cipher
