#ifndef CIPHER_CONVERSATION_HISTORY_HPP
#define CIPHER_CONVERSATION_HISTORY_HPP

#include "cipher/assistant_backend.hpp"

#include <cstddef>
#include <deque>
#include <list>
#include <string>

namespace cipher {

/**
 * @brief In-process, per-session ring of (user, assistant) turns.
 *
 * Nothing is persisted. At most max_sessions sessions are kept; the least
 * recently used one is evicted. Each session keeps at most max_turns_per_session
 * turns (oldest dropped first).
 */
class ConversationHistory {
public:
    struct BuildResult {
        bool ok{false};
        std::string prompt;          // plain role-tagged text, empty when !ok
        std::string error;           // set when !ok
        std::size_t turns_included{0};
        std::size_t turns_omitted{0}; // stored turns left out of the prompt
    };

    explicit ConversationHistory(std::size_t max_sessions = 4,
                                 std::size_t max_turns_per_session = 20);

    void add_turn(const std::string& session_id, std::string user, std::string assistant);

    /**
     * @brief Builds "System/User/Assistant" prompt text. Oldest turns are dropped
     * first until budget.max_history_turns and the byte ceiling
     * (min(max_context_bytes, max_prompt_bytes)) are met. The system prompt and
     * the current utterance are never dropped; if they alone exceed the byte
     * ceiling the result fails closed (ok == false). When turns were omitted a
     * short "(Earlier conversation omitted.)" line follows the system head, but
     * only if it still fits the byte ceiling.
     */
    BuildResult build_prompt(const std::string& session_id,
                             const std::string& system_prompt,
                             const std::string& utterance,
                             const ContextBudget& budget);

    std::size_t session_count() const { return sessions_.size(); }
    std::size_t turn_count(const std::string& session_id) const;
    bool has_session(const std::string& session_id) const;

private:
    struct Turn { std::string user; std::string assistant; };
    struct Session { std::string id; std::deque<Turn> turns; };

    Session* find(const std::string& session_id);

    std::size_t max_sessions_;
    std::size_t max_turns_per_session_;
    std::list<Session> sessions_; // front = most recently used
};

} // namespace cipher

#endif // CIPHER_CONVERSATION_HISTORY_HPP
