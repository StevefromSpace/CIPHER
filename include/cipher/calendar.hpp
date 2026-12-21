#ifndef CIPHER_CALENDAR_HPP
#define CIPHER_CALENDAR_HPP

// Read-only local .ics calendar ability (cipher_calendar_file).
// Parses VEVENT blocks (SUMMARY, DTSTART, DTEND) without RRULE expansion or external libraries.

#include <cstddef>
#include <ctime>
#include <string>

namespace cipher {

// True when `utterance` is a calendar query; `reply` holds the speakable answer.
bool calendar_intent(const std::string& calendar_file, std::time_t now, const std::string& utterance,
                     std::size_t max_reply_bytes, std::string& reply);

} // namespace cipher

#endif // CIPHER_CALENDAR_HPP
