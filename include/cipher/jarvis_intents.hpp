#ifndef CIPHER_JARVIS_INTENTS_HPP
#define CIPHER_JARVIS_INTENTS_HPP

// Serve-mode local abilities (jarvis_abilities = on), answered without a model call.
// Writes go only to the existing memory store and notes folder, through their own checks.
// read file is read-only, inside jarvis_files_dir, size-capped and redacted. No shell, no network.
// Content is never logged.

#include "cipher/memory_commands.hpp"

#include <cstddef>
#include <string>

namespace cipher {

struct JarvisContext {
    MemoryCommands* memory = nullptr; // null = memory intents off
    std::string notes_dir;            // empty = note intents off
    std::string files_dir;            // jarvis_files_dir; empty = read file off
    std::string private_file;         // memory file; never readable through read file
    std::size_t max_reply_bytes = 600;
};

// True when the utterance is a local intent; `reply` then holds the speakable answer.
bool handle_jarvis_intent(const JarvisContext& ctx, const std::string& utterance, std::string& reply);

// Up to 3 memories sharing a word with the utterance that policy lets a model see; empty when none.
std::string jarvis_memory_context(MemoryCommands* memory, const std::string& utterance);

} // namespace cipher

#endif // CIPHER_JARVIS_INTENTS_HPP
