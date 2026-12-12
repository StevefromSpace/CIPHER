#ifndef CIPHER_APPS_HPP
#define CIPHER_APPS_HPP

// "open <name>" from an owner-edited list (cipher_apps_file), one "name = target" line each; "#" starts a comment.
// The utterance only selects an entry by exact (case-insensitive) name. It never becomes argv, a path or a URL.

#include <functional>
#include <string>

namespace cipher {

using AppLauncher = std::function<bool(const std::string& target)>;

// Opens `target` with the system opener (Windows ShellExecuteW "open", POSIX xdg-open). No shell involved.
bool launch_target(const std::string& target);

// `text` is the trimmed utterance. True when it starts "open|launch|start "; `reply` then holds the answer.
// Empty `file` = apps off (not an intent, so the sentence falls through to the model).
bool apps_intent(const std::string& file, const AppLauncher& launcher, const std::string& text, std::string& reply);

} // namespace cipher

#endif // CIPHER_APPS_HPP
