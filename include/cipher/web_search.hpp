#ifndef CIPHER_WEB_SEARCH_HPP
#define CIPHER_WEB_SEARCH_HPP

// "search for <x>", "search the web for <x>", "look up <x>" against ONE search service the owner configures
// (web_search_url, https only, must contain {query}). Off when the URL is empty. The query text is sent to that
// host; nothing else is. Results are untrusted: they are shown, never sent to a model, never followed.
// Result parsing understands the Wikipedia API shape (query.search[].title/snippet) only.

#include <cstddef>
#include <functional>
#include <string>

namespace cipher {

// Fetches `url` (https) and fills `body` (size-capped). False on any failure.
using WebFetcher = std::function<bool(const std::string& url, std::string& body)>;

// WinHTTP GET: https only, default certificate checks, no redirects, 8 s timeouts, 256 KiB cap.
// Other platforms return false (see src/web_search.cpp).
bool http_get(const std::string& url, std::string& body);

// Percent-encodes everything except unreserved characters (A-Z a-z 0-9 - . _ ~).
std::string url_encode(const std::string& text);

// `text` is the trimmed utterance. Empty `url_template` = off (not an intent, falls through to the model).
// On a match `reply` holds the answer, cut to `max_reply_bytes`.
bool web_search_intent(const std::string& url_template, const WebFetcher& fetcher, const std::string& text,
                       std::size_t max_reply_bytes, std::string& reply);

} // namespace cipher

#endif // CIPHER_WEB_SEARCH_HPP
