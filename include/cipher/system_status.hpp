#ifndef CIPHER_SYSTEM_STATUS_HPP
#define CIPHER_SYSTEM_STATUS_HPP

// Read-only machine status for the "system status" ability. Numbers only; no process or file contents.

#include <cstdint>
#include <string>

namespace cipher {

struct SystemStatus {
    std::uint64_t memory_total_bytes = 0; // 0 = unknown
    std::uint64_t memory_used_bytes = 0;
    int battery_percent = -1;             // -1 = no battery
    bool charging = false;
    std::uint64_t disk_free_bytes = 0;    // drive of the current directory; 0 = unknown
};

SystemStatus probe_system_status();

// Short speakable text for the utterance's topic ("battery", "memory", "disk"); anything else = all three.
std::string format_system_status(const SystemStatus& status, const std::string& lowered_utterance);

// True (with `reply` set) for "system status", "how much memory", "battery", "disk space" style requests.
bool system_status_intent(const std::string& lowered_text, std::string& reply);

} // namespace cipher

#endif // CIPHER_SYSTEM_STATUS_HPP
