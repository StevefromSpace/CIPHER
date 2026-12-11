// Write a whole file so a crash or a concurrent reader never sees a half-written one.
#pragma once

#include <string>

namespace cipher {

// Writes contents to a unique temp file next to path, flushes it to disk, then renames it over path.
// Returns false on any failure; the temp file is removed and an existing target is left untouched.
bool write_file_atomically(const std::string& path, const std::string& contents);

}  // namespace cipher
