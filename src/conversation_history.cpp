#include "cipher/conversation_history.hpp"

#include <algorithm>
#include <sstream>

namespace cipher {

namespace {

std::string turn_text(const std::string& user, const std::string& assistant) {
    return "User: " + user + "\nAssistant: " + assistant + "\n\n";
}

} // namespace

ConversationHistory::ConversationHistory(std::size_t max_sessions, std::size_t max_turns_per_session)
    : max_sessions_(std::max<std::size_t>(max_sessions, 1)),
      max_turns_per_session_(std::max<std::size_t>(max_turns_per_session, 1)) {}

ConversationHistory::Session* ConversationHistory::find(const std::string& session_id) {
    for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
        if (it->id == session_id) {
            sessions_.splice(sessions_.begin(), sessions_, it); // mark most recently used
            return &sessions_.front();
        }
    }
    return nullptr;
}

void ConversationHistory::add_turn(const std::string& session_id, std::string user, std::string assistant) {
    Session* s = find(session_id);
    if (!s) {
        sessions_.push_front(Session{session_id, {}});
        s = &sessions_.front();
        while (sessions_.size() > max_sessions_) sessions_.pop_back();
    }
    s->turns.push_back(Turn{std::move(user), std::move(assistant)});
    while (s->turns.size() > max_turns_per_session_) s->turns.pop_front();
}

ConversationHistory::BuildResult ConversationHistory::build_prompt(
    const std::string& session_id, const std::string& system_prompt,
    const std::string& utterance, const ContextBudget& budget) {
    BuildResult result;
    const std::string head = "System: " + system_prompt + "\n\n";
    const std::string tail = "User: " + utterance + "\nAssistant:";
    const std::size_t limit = std::min(budget.max_context_bytes, budget.max_prompt_bytes);

    if (head.size() + tail.size() > limit) {
        std::ostringstream oss;
        oss << "Context budget violation: system prompt and current utterance alone ("
            << head.size() + tail.size() << " bytes) exceed the budget (" << limit << " bytes).";
        result.error = oss.str();
        return result;
    }

    // Newest turns first; stop at the first one that does not fit so kept turns stay contiguous.
    const Session* s = find(session_id);
    const std::size_t n = s ? s->turns.size() : 0;
    std::size_t used = head.size() + tail.size();
    std::size_t first = n; // index of the oldest kept turn
    while (first > 0 && n - first < budget.max_history_turns) {
        const Turn& t = s->turns[first - 1];
        const std::size_t cost = turn_text(t.user, t.assistant).size();
        if (used + cost > limit) break;
        used += cost;
        --first;
    }

    static const std::string kOmittedMarker = "(Earlier conversation omitted.)\n\n";
    result.turns_omitted = first;
    result.prompt = head;
    if (first > 0 && used + kOmittedMarker.size() <= limit) result.prompt += kOmittedMarker;
    for (std::size_t i = first; i < n; ++i) result.prompt += turn_text(s->turns[i].user, s->turns[i].assistant);
    result.prompt += tail;
    result.turns_included = n - first;
    result.ok = true;
    return result;
}

std::size_t ConversationHistory::turn_count(const std::string& session_id) const {
    for (const auto& s : sessions_) if (s.id == session_id) return s.turns.size();
    return 0;
}

bool ConversationHistory::has_session(const std::string& session_id) const {
    return std::any_of(sessions_.begin(), sessions_.end(),
                       [&](const Session& s) { return s.id == session_id; });
}

} // namespace cipher
