#ifndef CIPHER_ROUTER_BACKEND_HPP
#define CIPHER_ROUTER_BACKEND_HPP

#include "cipher/assistant_backend.hpp"

#include <cstddef>
#include <string>

namespace cipher {

/** Heuristic route choice for one prompt of the serve prompt shape ("System: ...\n\nUser: <text>\nAssistant:"). */
enum class RouteChoice { Local, Frontier };

/** The newest user utterance inside a built serve prompt; the whole prompt when it has no "User:" marker. */
std::string latest_utterance(const std::string& prompt);

/**
 * Long (>= long_utterance_bytes), hard (reasoning/coding/analysis cue words) or tool-heavy (tool/run cue words)
 * utterances go to the frontier; everything else stays local. Only the utterance is classified, so the
 * system prompt's own wording cannot trigger a route.
 */
RouteChoice choose_route(const std::string& prompt, std::size_t long_utterance_bytes = 400);

/**
 * @brief Wraps a local backend and an optional frontier backend. Local is the default and the fallback.
 *
 * The frontier is used only when `enabled`, the request is not local_only, and choose_route says Frontier.
 * Any frontier failure (unreachable, capped, auth, error, empty reply) falls back to one local call.
 * Reports ProcessingRoute::Mixed, so local_only requests are rejected by AssistantManager::submit and, as a
 * second guard, never forwarded to the frontier here.
 */
class RouterBackend : public IAssistantBackend {
public:
    RouterBackend(IAssistantBackend* local, IAssistantBackend* frontier, bool enabled)
        : local_(local), frontier_(frontier), enabled_(enabled) {}

    std::string backend_id() const override { return "router"; }
    bool is_available() override {
        if (local_ != nullptr && local_->is_available()) return true;
        return enabled_ && frontier_ != nullptr && frontier_->is_available();  // frontier-only Jarvis, no local model running
    }
    AssistantCapabilities capabilities() const override;
    AssistantResponse execute_request(const AssistantRequest& request) override;

private:
    IAssistantBackend* local_;
    IAssistantBackend* frontier_;
    bool enabled_;
};

} // namespace cipher

#endif // CIPHER_ROUTER_BACKEND_HPP
