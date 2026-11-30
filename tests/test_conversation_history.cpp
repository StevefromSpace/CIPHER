#include "cipher/conversation_history.hpp"

#include <iostream>
#include <string>

namespace {
int g_failures = 0;
void check(bool ok, const std::string& name) {
    if (ok) std::cout << "PASS: " << name << '\n';
    else { std::cerr << "FAIL: " << name << '\n'; ++g_failures; }
}
bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

cipher::ContextBudget budget(std::size_t turns, std::size_t bytes) {
    cipher::ContextBudget b;
    b.max_history_turns = turns;
    b.max_context_bytes = bytes;
    b.max_prompt_bytes = 1u << 20;
    return b;
}
} // namespace

int main() {
    using cipher::ConversationHistory;

    { // turn cap: oldest dropped first
        ConversationHistory h;
        for (int i = 1; i <= 5; ++i) h.add_turn("s", "q" + std::to_string(i), "a" + std::to_string(i));
        auto r = h.build_prompt("s", "SYS", "now", budget(2, 100000));
        check(r.ok && r.turns_included == 2, "turn cap keeps 2 turns");
        check(!has(r.prompt, "q3") && has(r.prompt, "q4") && has(r.prompt, "q5"), "turn cap drops oldest");
    }
    { // byte cap
        ConversationHistory h;
        h.add_turn("s", "old", "old");
        h.add_turn("s", "new", "new");
        auto full = h.build_prompt("s", "SYS", "now", budget(10, 100000));
        const std::size_t one_less = full.prompt.size() - 1; // forces dropping the oldest turn
        auto r = h.build_prompt("s", "SYS", "now", budget(10, one_less));
        check(r.ok && r.turns_included == 1 && r.prompt.size() <= one_less, "byte cap drops a turn");
        check(!has(r.prompt, "old") && has(r.prompt, "new"), "byte cap drops oldest first");
    }
    { // never-dropped parts and fail closed
        ConversationHistory h;
        h.add_turn("s", "q", "a");
        auto r = h.build_prompt("s", "SYS", "now", budget(10, 33));
        check(r.ok && r.turns_included == 0 && has(r.prompt, "SYS") && has(r.prompt, "now"),
              "system prompt and utterance survive with no history");
        auto bad = h.build_prompt("s", "SYS", "now", budget(10, 5));
        check(!bad.ok && bad.prompt.empty() && !bad.error.empty(), "fails closed when fixed parts exceed budget");
        auto zero = h.build_prompt("s", "SYS", "now", budget(0, 100000));
        check(zero.ok && zero.turns_included == 0, "zero history turns allowed");
    }
    { // max_prompt_bytes also bounds the result
        ConversationHistory h;
        cipher::ContextBudget b = budget(10, 100000);
        b.max_prompt_bytes = 5;
        check(!h.build_prompt("s", "SYS", "now", b).ok, "max_prompt_bytes respected");
    }
    { // session isolation
        ConversationHistory h;
        h.add_turn("a", "alpha", "x");
        h.add_turn("b", "beta", "y");
        auto r = h.build_prompt("a", "SYS", "now", budget(10, 100000));
        check(has(r.prompt, "alpha") && !has(r.prompt, "beta"), "sessions are isolated");
        check(h.build_prompt("unknown", "SYS", "now", budget(10, 100000)).turns_included == 0, "unknown session empty");
    }
    { // LRU eviction (default cap 4)
        ConversationHistory h;
        for (const char* id : {"a", "b", "c", "d"}) h.add_turn(id, "q", "a");
        h.build_prompt("a", "S", "u", budget(10, 100000)); // touch a; b is now LRU
        h.add_turn("e", "q", "a");
        check(h.session_count() == 4, "session cap is 4");
        check(!h.has_session("b") && h.has_session("a") && h.has_session("e"), "least recently used evicted");
    }
    { // non-ASCII counted in bytes, not characters
        ConversationHistory h;
        h.add_turn("s", "caf\xC3\xA9", "ok");
        const std::string turn = "User: caf\xC3\xA9\nAssistant: ok\n\n";
        check(turn.size() == 27, "multi-byte char is 2 bytes (27 bytes, 26 chars)");
        const std::size_t fixed = std::string("System: SYS\n\n").size() + std::string("User: now\nAssistant:").size();
        auto exact = h.build_prompt("s", "SYS", "now", budget(10, fixed + 27));
        auto tight = h.build_prompt("s", "SYS", "now", budget(10, fixed + 26));
        check(exact.turns_included == 1 && tight.turns_included == 0, "non-ASCII counted as bytes");
    }
    { // per-session ring
        ConversationHistory h(4, 2);
        for (int i = 0; i < 5; ++i) h.add_turn("s", "q", "a");
        check(h.turn_count("s") == 2, "per-session ring cap");
    }
    return g_failures == 0 ? 0 : 1;
}
