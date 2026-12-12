#include "cipher/frontier_backend.hpp"

#include "cipher/atomic_file.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <utility>

namespace cipher {

namespace {

constexpr const char* kChatPath = "/v1/chat/completions";

long long utc_day_number() {
    using namespace std::chrono;
    return duration_cast<hours>(system_clock::now().time_since_epoch()).count() / 24;
}

AssistantResponse failure(AssistantStatus status, const std::string& message) {
    AssistantResponse resp;
    resp.status = status;
    resp.error = message;
    resp.route = ProcessingRoute::RemoteCloud;
    return resp;
}

// Visible ASCII only, so the key cannot smuggle CR/LF or spaces into the header block.
bool is_header_safe(const std::string& key) {
    if (key.empty()) return false;
    for (const char c : key) {
        if (c < 0x21 || c > 0x7e) return false;
    }
    return true;
}

// choices[0].message.content as a string, or nullptr when the body is not that shape.
const nlohmann::json* message_content(const nlohmann::json& reply) {
    if (!reply.is_object()) return nullptr;
    const auto choices = reply.find("choices");
    if (choices == reply.end() || !choices->is_array() || choices->empty() || !(*choices)[0].is_object()) return nullptr;
    const auto message = (*choices)[0].find("message");
    if (message == (*choices)[0].end() || !message->is_object()) return nullptr;
    const auto content = message->find("content");
    return content != message->end() && content->is_string() ? &*content : nullptr;
}

struct DayUsage {
    long long day{0};
    unsigned long long requests{0}, bytes{0};
};

// false = the file exists but cannot be read or parsed; the caller fails closed instead of resetting to zero.
bool read_usage(const std::string& path, long long today, DayUsage& out) {
    out = DayUsage{today, 0, 0};
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return !ec;
    std::ifstream in(path);
    DayUsage stored;
    std::string extra;
    if (!(in >> stored.day >> stored.requests >> stored.bytes) || (in >> extra)) return false;
    if (stored.day == today) out = stored;
    return true;
}

// Temp file plus rename, so a reader never sees a half-written file.
// shortcut: two processes can lose one update between read and rename; the cap may overshoot by a request then.
// On Windows the rename can also fail while another process has the file open: that request is refused, never overspent.
bool write_usage(const std::string& path, const DayUsage& usage) {
    return write_file_atomically(path, std::to_string(usage.day) + ' ' + std::to_string(usage.requests) + ' ' +
                                           std::to_string(usage.bytes) + '\n');
}

} // namespace

HttpResult frontier_loopback_transport(int port, const std::string& path, const std::string& body,
                                       const std::string& api_key, double timeout_seconds) {
    return loopback_http_request_headers(port, "POST", path, body, timeout_seconds,
                                         "Authorization: Bearer " + api_key + "\r\n");
}

std::string validate_frontier_config(const FrontierConfig& config) {
    if (config.cli) return std::string();
    if (config.port < 1 || config.port > 65535) return "frontier port is not set.";
    if (config.model.empty()) return "frontier model is not set.";
    if (!is_header_safe(config.api_key)) return "frontier API key is missing or not a single printable token.";
    return std::string();
}

std::string read_env_value(const std::string& name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name.c_str()) != 0 || value == nullptr) return std::string();
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name.c_str());
    return value ? value : std::string();
#endif
}

FrontierBackend::FrontierBackend(FrontierConfig config, FrontierTransport transport, LogSink log, DayClock day)
    : config_(std::move(config)),
      transport_(std::move(transport)),
      log_(std::move(log)),
      day_(day ? std::move(day) : DayClock(utc_day_number)),
      valid_(validate_frontier_config(config_).empty() && transport_ != nullptr),
      current_day_(day_()) {}

AssistantCapabilities FrontierBackend::capabilities() const {
    AssistantCapabilities caps;
    caps.processing_route = ProcessingRoute::RemoteCloud;
    return caps;
}

// A request counts against the caps as soon as it is sent, whether or not it succeeds.
std::string FrontierBackend::reserve_request(std::size_t body_bytes) {
    const long long today = day_();
    if (today != current_day_) {
        current_day_ = today;
        requests_day_ = bytes_day_ = 0;
    }
    const bool persisted = !config_.usage_file.empty();
    DayUsage usage{today, requests_day_, bytes_day_};
    if (persisted && !read_usage(config_.usage_file, today, usage)) {
        if (log_) log_("frontier usage file unreadable; delete it to reset the day count: " + config_.usage_file);
        return "Frontier usage file is unreadable.";
    }
    const FrontierLimits& cap = config_.limits;
    if (requests_session_ >= cap.max_requests_session || usage.requests >= cap.max_requests_day ||
        bytes_session_ + body_bytes > cap.max_bytes_session || usage.bytes + body_bytes > cap.max_bytes_day) {
        return "Frontier request cap reached.";
    }
    usage.requests += 1;
    usage.bytes += body_bytes;
    if (persisted && !write_usage(config_.usage_file, usage)) {
        if (log_) log_("frontier usage file not writable: " + config_.usage_file);
        return "Frontier usage file is not writable.";
    }
    ++requests_session_;
    bytes_session_ += body_bytes;
    requests_day_ = static_cast<std::size_t>(usage.requests);
    bytes_day_ = static_cast<std::size_t>(usage.bytes);
    return std::string();
}

void FrontierBackend::record_received(std::size_t received_bytes) {
    bytes_session_ += received_bytes;
    bytes_day_ += received_bytes;
    DayUsage usage;
    if (!config_.usage_file.empty() && read_usage(config_.usage_file, current_day_, usage)) {
        usage.bytes += received_bytes;
        // The request itself was already counted, so a failed write only loses the received bytes.
        if (!write_usage(config_.usage_file, usage) && log_) log_("frontier usage file not writable: " + config_.usage_file);
    }
}

AssistantResponse FrontierBackend::execute_request(const AssistantRequest& request) {
    if (!valid_) return failure(AssistantStatus::Unavailable, "Frontier backend is not configured.");
    if (config_.max_prompt_bytes != 0 && request.prompt.size() > config_.max_prompt_bytes) {
        return failure(AssistantStatus::PolicyViolation, "Frontier prompt is too long.");
    }

    const nlohmann::json message{{"role", "user"}, {"content", request.prompt}};
    const nlohmann::json payload{{"model", config_.model}, {"messages", nlohmann::json::array({message})}, {"stream", false}};
    const std::string body = payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    if (const std::string refused = reserve_request(body.size()); !refused.empty()) {
        return failure(AssistantStatus::PolicyViolation, refused);
    }

    const auto started = std::chrono::steady_clock::now();
    const HttpResult http = transport_(config_.port, kChatPath, body, config_.api_key, request.timeout_seconds);
    record_received(http.body.size());
    if (log_) {
        log_("frontier request sent_bytes=" + std::to_string(body.size()) +
             " received_bytes=" + std::to_string(http.body.size()));
    }

    AssistantResponse resp;
    resp.model = config_.model;
    resp.route = ProcessingRoute::RemoteCloud;
    resp.duration_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();

    if (http.outcome != HttpOutcome::Ok) {
        resp.status = http.outcome == HttpOutcome::TimedOut ? AssistantStatus::Timeout : AssistantStatus::ConnectionError;
        resp.error = "Frontier request failed: " + http.detail;
        return resp;
    }
    if (http.status_code == 401 || http.status_code == 403) {
        resp.status = AssistantStatus::AuthError;
        resp.error = "Frontier rejected the credentials.";
        return resp;
    }
    // The error body is deliberately not quoted: a proxy may echo request text.
    if (http.status_code != 200) {
        resp.status = AssistantStatus::Error;
        resp.error = "Frontier returned HTTP " + std::to_string(http.status_code) + ".";
        return resp;
    }

    const nlohmann::json reply = nlohmann::json::parse(http.body, nullptr, false);
    const nlohmann::json* content = message_content(reply);
    if (content == nullptr) {
        resp.status = AssistantStatus::Error;
        resp.error = "Frontier response has no message content.";
        return resp;
    }
    resp.text = content->get<std::string>();
    resp.status = AssistantStatus::Ok;
    return resp;
}

} // namespace cipher
