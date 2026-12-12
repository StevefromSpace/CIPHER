#ifndef CIPHER_FRONTIER_BACKEND_HPP
#define CIPHER_FRONTIER_BACKEND_HPP

#include "cipher/assistant_backend.hpp"
#include "cipher/loopback_http.hpp"

#include <cstddef>
#include <functional>
#include <string>

namespace cipher {

/** Spend caps. Session counters live in memory; day counters too unless FrontierConfig::usage_file is set. */
struct FrontierLimits {
    std::size_t max_requests_session{20};
    std::size_t max_requests_day{100};
    std::size_t max_bytes_session{40000};  // bytes sent plus received
    std::size_t max_bytes_day{200000};
};

struct FrontierConfig {
    bool cli{false};  // true: frontier_transport = claude_cli or codex_cli; port, model and key are not required
    int port{0};
    std::string model;
    std::string api_key;  // read from an environment variable by the caller; never logged
    FrontierLimits limits;
    std::string usage_file;  // empty: day counters reset on restart; else "day requests bytes", shared across runs
    std::size_t max_prompt_bytes{0};  // 0: no limit; else longer prompts are refused before they count against the caps
};

/** One OpenAI-compatible POST to 127.0.0.1:port. Injectable so tests never open a socket. */
using FrontierTransport = std::function<HttpResult(
    int port, const std::string& path, const std::string& body, const std::string& api_key, double timeout_seconds)>;

/** Production transport: loopback_http_request_headers with an Authorization bearer header. */
HttpResult frontier_loopback_transport(int port, const std::string& path, const std::string& body,
                                       const std::string& api_key, double timeout_seconds);

/** Returns an error text for a config that must not start (empty = valid). Never echoes the key. */
std::string validate_frontier_config(const FrontierConfig& config);

/** Reads an environment variable by NAME; empty string when unset or empty. */
std::string read_env_value(const std::string& name);

/**
 * @brief OpenAI-compatible chat backend reached through a loopback proxy. Reports ProcessingRoute::RemoteCloud.
 *
 * Fails closed: an invalid config makes the backend unavailable. Caps are checked before any call; a hit returns
 * PolicyViolation without touching the transport. `log` receives byte counts only, never prompt, reply or key.
 */
class FrontierBackend : public IAssistantBackend {
public:
    using LogSink = std::function<void(const std::string&)>;
    using DayClock = std::function<long long()>;  // day number; the "day" counters reset when it changes

    explicit FrontierBackend(FrontierConfig config, FrontierTransport transport = frontier_loopback_transport,
                             LogSink log = nullptr, DayClock day = nullptr);

    std::string backend_id() const override { return "frontier"; }
    bool is_available() override { return valid_; }
    AssistantCapabilities capabilities() const override;
    AssistantResponse execute_request(const AssistantRequest& request) override;

private:
    /** Checks the caps and counts one request of `body_bytes`; empty = go ahead, else why it is refused. */
    std::string reserve_request(std::size_t body_bytes);
    void record_received(std::size_t received_bytes);

    FrontierConfig config_;
    FrontierTransport transport_;
    LogSink log_;
    DayClock day_;
    bool valid_;
    std::size_t requests_session_{0}, bytes_session_{0}, requests_day_{0}, bytes_day_{0};
    long long current_day_{0};
};

} // namespace cipher

#endif // CIPHER_FRONTIER_BACKEND_HPP
