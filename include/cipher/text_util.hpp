#ifndef CIPHER_TEXT_UTIL_HPP
#define CIPHER_TEXT_UTIL_HPP

#include <string>

namespace cipher {

/** Copy of `text` without leading/trailing spaces, tabs, CR and LF. */
inline std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

} // namespace cipher

#endif // CIPHER_TEXT_UTIL_HPP
