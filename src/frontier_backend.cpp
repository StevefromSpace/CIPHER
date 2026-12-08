#include "cipher/frontier_backend.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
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

AssistantResponse FrontierBackend::execute_request(const AssistantRequest& request) {
    if (!valid_) return failure(AssistantStatus::Unavailable, "Frontier backend is not configured.");

    const nlohmann::json message{{"role", "user"}, {"content", request.prompt}};
    const nlohmann::json payload{{"model", config_.model}, {"messages", nlohmann::json::array({message})}, {"stream", false}};
    const std::string body = payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    if (const long long today = day_(); today != current_day_) {
        current_day_ = today;
        requests_day_ = bytes_day_ = 0;
    }
    const FrontierLimits& cap = config_.limits;
    if (requests_session_ >= cap.max_requests_session || requests_day_ >= cap.max_requests_day ||
        bytes_session_ + body.size() > cap.max_bytes_session || bytes_day_ + body.size() > cap.max_bytes_day) {
        return failure(AssistantStatus::PolicyViolation, "Frontier request cap reached.");
    }

    const auto started = std::chrono::steady_clock::now();
    const HttpResult http = transport_(config_.port, kChatPath, body, config_.api_key, request.timeout_seconds);

    // A request counts against the caps as soon as it is sent, whether or not it succeeds.
    const std::size_t used = body.size() + http.body.size();
    ++requests_session_, ++requests_day_;
    bytes_session_ += used, bytes_day_ += used;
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
