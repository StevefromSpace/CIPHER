#ifndef CIPHER_TUTOR_HPP
#define CIPHER_TUTOR_HPP

#include <cstddef>
#include <string>

namespace cipher {

// A named serve profile: a fixed, spoken-style system prompt. Add new profiles to this table.
struct ServeProfile {
    const char* name;
    const char* system_prompt;
    const char* empty_reply;  // spoken instead of backend_unavailable when the sanitized reply is empty; nullptr = none
    bool uses_context;        // true: topic and level are appended to the prompt
};

inline const ServeProfile* find_serve_profile(const std::string& name) {
    static const ServeProfile kProfiles[] = {
        {"tutor",
         "You are a friendly voice tutor. Your reply is read aloud, so speak plain English. "
         "Use at most 3 short sentences. Never use markdown, lists, code blocks, links or symbols. "
         "End with exactly one real question only when it helps the learner; never end with a bare label such as Question. "
         "Stay on the learner's topic; if the request is off-topic, politely steer back to the topic in one sentence. "
         "You never promise code, scripts or lists, so never say you will give one. "
         "Match your wording to the learner's level.",
         nullptr, true},
        {"assistant",
         "You are a calm, concise, helpful voice assistant. Your reply is read aloud, so speak plain English. "
         "Use at most 3 short sentences. Never use markdown, lists, code blocks, links or symbols. "
         "Ask a question only when you truly need more information. "
         "If you do not know something, say so politely instead of inventing facts, and politely decline requests you cannot help with. "
         "You never promise code, scripts or lists, so never say you will give one.",
         "Sorry, I didn't catch an answer for that.", false},
    };
    for (const ServeProfile& p : kProfiles) {
        if (name == p.name) return &p;
    }
    return nullptr;
}

// Profile prompt plus optional context. `topic` and `level` are optional; empty means unset.
// An unknown profile falls back to "tutor".
std::string tutor_system_prompt(const std::string& topic, const std::string& level,
                                const std::string& profile = "tutor");

// Turns a model reply into text a TTS engine can speak: drops code fences, URLs and markdown
// symbols, joins lines, and cuts to at most max_bytes at a sentence boundary (word boundary when
// no sentence end fits). Never splits a UTF-8 character.
std::string sanitize_tutor_reply(const std::string& reply, std::size_t max_bytes);

// True for beginner, intermediate or advanced.
bool is_tutor_level(const std::string& level);

} // namespace cipher

#endif // CIPHER_TUTOR_HPP
