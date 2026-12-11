#ifndef CIPHER_NOTES_HPP
#define CIPHER_NOTES_HPP

// ---------------------------------------------------------------------------
// cipher/notes.hpp  —  Notes export (CIPHER plan P2)
//
// Writes plain markdown notes (frontmatter: date, source, tags) into one
// owner-configured folder, so Obsidian or any editor can open it as a vault.
// No Obsidian API. Off when the folder is empty.
//
// Invariants:
//   - Every file lands directly inside the folder; names are generated here from
//     a slug, never taken from input, and the final path is re-checked to be
//     inside the folder.
//   - A file is written to a temp name and renamed, so readers never see half a note.
//   - Existing notes are never overwritten (-2, -3, ... suffix).
//   - Text is bounded (kMaxNoteBytes) and known secret shapes are redacted.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace cipher {

constexpr std::size_t kMaxNoteBytes = 64 * 1024;

struct NoteResult {
    bool ok = false;
    std::string path;   // written file when ok
    std::string error;  // reason when !ok
};

// Replaces API keys, tokens, private key blocks and `password/secret/token/key = value` pairs with [REDACTED].
std::string redact_secrets(const std::string& text);

// Lowercase [a-z0-9-] slug, at most 40 chars; "note" when nothing usable remains.
std::string note_slug(const std::string& text);

class NotesExporter {
public:
    // Empty directory = disabled.
    explicit NotesExporter(std::string directory) : directory_(std::move(directory)) {}

    bool enabled() const noexcept { return !directory_.empty(); }

    // title feeds the file name; source is e.g. "repl", "orchestration", "tutor".
    NoteResult write(const std::string& source, const std::vector<std::string>& tags, const std::string& title,
                     const std::string& body) const;

private:
    std::string directory_;
};

// Handles `note <text>`. Returns false when the input is not a note command; otherwise fills `reply`.
bool handle_note_command(const NotesExporter& notes, const std::string& input, std::string& reply);

}  // namespace cipher

#endif  // CIPHER_NOTES_HPP
