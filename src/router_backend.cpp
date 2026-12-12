#include "cipher/router_backend.hpp"
#include "cipher/text_util.hpp"

#include <algorithm>
#include <cctype>

namespace cipher {

namespace {

// shortcut: plain keyword cues, no classifier; upgrade only if routing quality needs measuring.
constexpr const char* kHardCues[] = {"step by step", "explain why", "analyze", "analyse", "compare", "debug",
                                     "implement", "refactor", "write code", "write a program", "algorithm",
                                     "prove", "derive", "essay", "in detail", "pros and cons"};
constexpr const char* kToolCues[] = {"tool", "execute", "run the", "run a ", "browse", "search the web"};

template <std::size_t N>
bool has_cue(const std::string& text, const char* const (&cues)[N]) {
    return std::any_of(std::begin(cues), std::end(cues),
                       [&](const char* cue) { return text.find(cue) != std::string::npos; });
}

} // namespace

std::string latest_utterance(const std::string& prompt) {
    static const std::string kUser = "User: ";
    static const std::string kTail = "\nAssistant:";
    const std::size_t at = prompt.rfind(kUser);
    if (at == std::string::npos) return prompt;
    std::string text = prompt.substr(at + kUser.size());
    if (text.size() >= kTail.size() && text.compare(text.size() - kTail.size(), kTail.size(), kTail) == 0) {
        text.erase(text.size() - kTail.size());
    }
    return text;
}

RouteChoice choose_route(const std::string& prompt, std::size_t long_utterance_bytes) {
    const std::string text = latest_utterance(prompt);
    if (text.size() >= long_utterance_bytes) return RouteChoice::Frontier;
    const std::string lower = to_lower(text);
    return has_cue(lower, kHardCues) || has_cue(lower, kToolCues) ? RouteChoice::Frontier : RouteChoice::Local;
}

AssistantCapabilities RouterBackend::capabilities() const {
    AssistantCapabilities caps;
    caps.processing_route = ProcessingRoute::Mixed;
    return caps;
}

AssistantResponse RouterBackend::execute_request(const AssistantRequest& request) {
    const bool remote_ok = enabled_ && frontier_ != nullptr && !request.local_only;
    if (local_ == nullptr) {
        // Frontier-only CIPHER (no local model configured): the frontier answers, its caps still apply.
        if (remote_ok) return frontier_->execute_request(request);
        AssistantResponse resp;
        resp.status = AssistantStatus::Unavailable;
        resp.error = "Router has no local backend.";
        return resp;
    }
    // When the local model is not running, every non-local_only request may use the frontier, not only hard ones.
    const bool try_frontier = remote_ok && (choose_route(request.prompt) == RouteChoice::Frontier || !local_->is_available());
    if (try_frontier && frontier_->is_available()) {
        AssistantResponse reply = frontier_->execute_request(request);
        if (reply.is_ok() && !reply.text.empty()) return reply;
    }
    return local_->execute_request(request);
}

} // namespace cipher
