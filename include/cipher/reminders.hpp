#ifndef CIPHER_REMINDERS_HPP
#define CIPHER_REMINDERS_HPP

// "remind me in 10 minutes to ..." kept in one owner-chosen file (cipher_reminders_file), one
// "<due epoch seconds><TAB><text>" line each. Clients poll serve with kDueRemindersUtterance and speak the
// answer; due entries are removed as they are handed out. Local only: no shell, no network, no logging of text.

#include <ctime>
#include <string>

namespace cipher {

inline constexpr const char* kDueRemindersUtterance = "__due_reminders__";

// `text` is the trimmed utterance. True when it is a reminder intent; `reply` then holds the speakable answer.
// `file` empty = reminders off (the intent still answers, saying how to turn it on).
bool reminders_intent(const std::string& file, std::time_t now, const std::string& text, std::string& reply);

} // namespace cipher

#endif // CIPHER_REMINDERS_HPP
