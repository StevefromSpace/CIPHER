#include "cipher/serve_mode.hpp"

#include "cipher/cipher_core.hpp"
#include "cipher/serve_gate.hpp"

#include <nlohmann/json.hpp>

#include <exception>
#include <istream>
#include <ostream>
#include <string>

namespace cipher {
namespace {

using nlohmann::json;

const char* const kBadRequestText = "Sorry, I did not understand that request.";
const char* const kTooLongText = "That was too long for me. Please say it in a shorter way.";
const char* const kUnavailableText = "Sorry, I cannot answer right now.";
const char* const kBusyText = "One moment, please.";
const char* const kTimeoutText = "Sorry, that took too long. Please ask again.";

void write_line(std::ostream& out, const std::string& id, const std::string& text, const char* status) {
    const json reply{{"id", id}, {"text", text}, {"status", status}};
    out << reply.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
}

bool is_blank(const std::string& line) {
    return line.find_first_not_of(" \t\r\n") == std::string::npos;
}

// Answers one non-blank line. May throw on unexpected errors; run_serve turns those into a status.
void handle_line(const std::string& line, IAssistantBackend* backend, std::ostream& out, double timeout_seconds) {
    const json request = json::parse(line, nullptr, false);
    const bool shaped = request.is_object() && request.contains("id") && request["id"].is_string() &&
                        request.contains("text") && request["text"].is_string();
    const bool has_id = request.is_object() && request.contains("id") && request["id"].is_string();
    const std::string id = has_id ? request["id"].get<std::string>() : std::string();
    if (!shaped || is_blank(request["text"].get<std::string>())) {
        write_line(out, id, kBadRequestText, "bad_request");
        return;
    }

    AssistantRequest backend_request;
    backend_request.prompt = request["text"].get<std::string>();
    backend_request.timeout_seconds = timeout_seconds;
    if (backend_request.prompt.size() > backend_request.budget.max_prompt_bytes) {
        write_line(out, id, kTooLongText, "too_long");
        return;
    }
    if (backend == nullptr) {
        write_line(out, id, kUnavailableText, "backend_unavailable");
        return;
    }

    const ServeGate gate;
    if (!gate.acquired()) {
        write_line(out, id, kBusyText, "busy");
        return;
    }
    const AssistantResponse response = AssistantManager::submit(backend, backend_request);
    if (response.is_ok()) {
        write_line(out, id, response.text, "ok");
    } else if (response.status == AssistantStatus::Timeout) {
        write_line(out, id, kTimeoutText, "timeout");
    } else {
        write_line(out, id, kUnavailableText, "backend_unavailable");
    }
}

} // namespace

int run_serve(IAssistantBackend* backend, std::istream& in, std::ostream& out, double timeout_seconds) {
    std::string line;
    while (std::getline(in, line)) {
        line = strip_utf8_bom(line);
        if (is_blank(line)) continue;
        try {
            handle_line(line, backend, out, timeout_seconds);
        } catch (const std::exception&) {
            write_line(out, "", kUnavailableText, "backend_unavailable");
        }
    }
    return 0;
}

} // namespace cipher
