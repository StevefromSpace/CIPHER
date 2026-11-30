#ifndef CIPHER_SERVE_MODE_HPP
#define CIPHER_SERVE_MODE_HPP

#include "cipher/assistant_backend.hpp"

#include <iosfwd>

namespace cipher {

/**
 * @brief `cipher --serve`: JSON Lines request/response loop for an external voice app.
 *
 * One request per line: {"id":"7","session":"s1","text":"..."}; one response per request:
 * {"id":"7","text":"...","status":"ok|bad_request|too_long|busy|timeout|backend_unavailable"}.
 * `out` carries only these lines. Every failure keeps the loop alive and returns a status with
 * a short speakable text. Blank lines are skipped without a response. Returns 0 at EOF.
 * A null backend answers every valid request with backend_unavailable.
 */
int run_serve(IAssistantBackend* backend, std::istream& in, std::ostream& out, double timeout_seconds = 30.0);

} // namespace cipher

#endif // CIPHER_SERVE_MODE_HPP
