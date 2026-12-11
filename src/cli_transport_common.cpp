#include "cipher/cli_transport_common.hpp"

#include <nlohmann/json.hpp>

namespace cipher::cli_transport {

HttpResult failure(HttpOutcome outcome, const std::string& tag, const char* detail) {
    HttpResult r;
    r.outcome = outcome;
    r.detail = tag + ": " + detail;
    return r;
}

std::optional<HttpResult> read_request(const std::string& body, std::size_t max_prompt_bytes, const std::string& tag,
                                       CliRequest& out) {
    const nlohmann::json request = nlohmann::json::parse(body, nullptr, false);
    if (!request.is_object() || !request.contains("messages") || !request["messages"].is_array() ||
        request["messages"].empty() || !request["messages"][0].is_object() ||
        !request["messages"][0].contains("content") || !request["messages"][0]["content"].is_string()) {
        return failure(HttpOutcome::MalformedResponse, tag, "request has no prompt");
    }
    out.prompt = request["messages"][0]["content"].get<std::string>();
    out.model = request.contains("model") && request["model"].is_string() ? request["model"].get<std::string>() : "";
    if (out.prompt.empty() || out.prompt.size() > max_prompt_bytes || out.prompt[0] == '-') {
        return failure(HttpOutcome::TransportFailed, tag, "prompt refused");
    }
    if (out.model.find_first_of(" \t\r\n") != std::string::npos || (!out.model.empty() && out.model[0] == '-')) {
        return failure(HttpOutcome::TransportFailed, tag, "model refused");
    }
    return std::nullopt;
}

HttpResult reply(const std::string& text) {
    const nlohmann::json message{{"role", "assistant"}, {"content", text}};
    const nlohmann::json body{{"choices", nlohmann::json::array({nlohmann::json{{"message", message}}})}};
    HttpResult ok;
    ok.outcome = HttpOutcome::Ok;
    ok.status_code = 200;
    ok.body = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return ok;
}

} // namespace cipher::cli_transport
