#include "cipher/system_status.hpp"

#include <cstdio>
#include <filesystem>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/sysinfo.h>
#endif

namespace cipher {

SystemStatus probe_system_status() {
    SystemStatus s;
#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof mem;
    if (GlobalMemoryStatusEx(&mem)) {
        s.memory_total_bytes = mem.ullTotalPhys;
        s.memory_used_bytes = mem.ullTotalPhys - mem.ullAvailPhys;
    }
    SYSTEM_POWER_STATUS power{};
    // BatteryFlag 128 = no battery, 255 = unknown.
    if (GetSystemPowerStatus(&power) && power.BatteryFlag != 128 && power.BatteryFlag != 255 &&
        power.BatteryLifePercent <= 100) {
        s.battery_percent = power.BatteryLifePercent;
        s.charging = power.ACLineStatus == 1;
    }
#else
    struct sysinfo info{};
    if (sysinfo(&info) == 0) {
        const std::uint64_t unit = info.mem_unit ? info.mem_unit : 1;
        s.memory_total_bytes = info.totalram * unit;
        s.memory_used_bytes = (info.totalram - info.freeram) * unit;
    }
#endif
    std::error_code ec;
    const auto space = std::filesystem::space(std::filesystem::current_path(ec), ec);
    if (!ec) s.disk_free_bytes = space.available;
    return s;
}

namespace {

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;

std::string gb(std::uint64_t bytes, const char* format = "%.1f") {
    char buf[32];
    std::snprintf(buf, sizeof buf, format, static_cast<double>(bytes) / kGiB);
    return buf;
}

std::string memory_text(const SystemStatus& s) {
    if (s.memory_total_bytes == 0) return "Memory use is not available.";
    const int pct = static_cast<int>(100.0 * static_cast<double>(s.memory_used_bytes) /
                                         static_cast<double>(s.memory_total_bytes) + 0.5);
    return "Memory: " + gb(s.memory_used_bytes) + " of " + gb(s.memory_total_bytes) + " gigabytes used, " +
           std::to_string(pct) + " percent.";
}

std::string battery_text(const SystemStatus& s) {
    if (s.battery_percent < 0) return "Battery is not available.";
    return "Battery: " + std::to_string(s.battery_percent) + " percent" + (s.charging ? ", charging." : ".");
}

std::string disk_text(const SystemStatus& s) {
    if (s.disk_free_bytes == 0) return "Disk space is not available.";
    return "Disk: " + gb(s.disk_free_bytes) + " gigabytes free.";
}

bool has(const std::string& t, const char* word) { return t.find(word) != std::string::npos; }

} // namespace

std::string format_system_status(const SystemStatus& s, const std::string& low) {
    if (has(low, "battery")) return battery_text(s);
    if (has(low, "memory") || has(low, "ram")) return memory_text(s);
    if (has(low, "disk") || has(low, "storage")) return disk_text(s);
    return memory_text(s) + " " + battery_text(s) + " " + disk_text(s);
}

bool system_status_intent(const std::string& low, std::string& reply) {
    static const char* const kPhrases[] = {"system status", "how much memory", "how much ram", "memory usage",
                                           "battery", "disk space", "how much disk", "how much storage"};
    for (const char* p : kPhrases) {
        if (low.rfind(p, 0) == 0 || (std::string(p) == "battery" && has(low, "battery") && low.size() < 40)) {
            reply = format_system_status(probe_system_status(), low);
            return true;
        }
    }
    return false;
}

} // namespace cipher
