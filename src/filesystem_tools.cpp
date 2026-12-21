#include "cipher/filesystem_tools.hpp"
#include "cipher/text_util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cipher {
namespace {

namespace fs = std::filesystem;

// shortcut: whole-file read capped at 64 KiB, upgrade with a streaming reader when larger files are needed
constexpr std::uintmax_t MAX_READ_BYTES = 64 * 1024;

// Windows junctions and mount points are reparse points that std::filesystem may not
// report as symlinks, so the attribute is checked directly. POSIX has no junctions.
bool is_reparse_point_or_symlink(const fs::path& path) {
    if (fs::is_symlink(path)) {
        return true;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return false;
#endif
}

// A private file, or one of its per-process save temp files (<private>.tmp*, written next to it by MemoryStore::save).
bool is_private(const fs::path& path, const std::vector<std::string>& private_files) {
    auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    for (const std::string& private_file : private_files) {
        if (private_file.empty()) continue;
        std::error_code error;
        if (fs::equivalent(path, private_file, error) && !error) return true;
        const fs::path priv(private_file);
        const std::string prefix = lower(priv.filename().string() + ".tmp");
        if (lower(path.filename().string()).compare(0, prefix.size(), prefix) != 0) continue;
        error.clear();
        if (fs::equivalent(path.parent_path(), priv.parent_path().empty() ? fs::path(".") : priv.parent_path(), error) && !error) return true;
    }
    return false;
}

// Returns the canonical path of a regular file under the canonical root.
// Throws std::runtime_error with the reason when the argument is refused.
// `tool` names the caller in refusals. With `want_directory` the target must be a directory and an empty
// argument means the root itself; otherwise it must be a regular file.
fs::path resolve_under_root(const fs::path& canonical_root, const std::string& argument,
                            const std::vector<std::string>& private_files,
                            const std::string& tool = "filesystem.read", bool want_directory = false) {
    std::string relative_text = trim(argument);
    if (want_directory && relative_text == ".") relative_text.clear();
    if (relative_text.empty() && !want_directory) {
        throw std::runtime_error(tool + " needs a relative path under the allowed folder.");
    }

    const fs::path relative(relative_text);
    if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory()) {
        throw std::runtime_error(tool + " accepts only relative paths.");
    }
    // shortcut: ':' is refused outright so Windows alternate data streams (file.txt:stream) cannot be read
    if (relative_text.find(':') != std::string::npos) {
        throw std::runtime_error(tool + " refuses ':' in paths.");
    }

    fs::path current = canonical_root;
    for (const fs::path& component : relative) {
        if (component == ".." || component == ".") {
            throw std::runtime_error(tool + " refuses '.' and '..' path components.");
        }
        current /= component;
        if (is_reparse_point_or_symlink(current)) {
            throw std::runtime_error(tool + " refuses symlinks and junctions.");
        }
    }

    if (want_directory ? !fs::is_directory(current) : !fs::is_regular_file(current)) {
        throw std::runtime_error(tool + (want_directory ? ": not a directory under the allowed folder."
                                                        : ": not a regular file under the allowed folder."));
    }
    if (!want_directory) {
        std::error_code hl_error;
        const auto links = fs::hard_link_count(current, hl_error);
        if (hl_error || links > 1) {
            throw std::runtime_error(tool + " refuses hard-linked files.");
        }
    }

    // Final check on the canonical result: it must still sit under the canonical root.
    const fs::path canonical_file = fs::canonical(current);
    const std::string root_prefix = canonical_root.string() + static_cast<char>(fs::path::preferred_separator);
    const bool is_root = want_directory && canonical_file == canonical_root;
    if (!is_root && canonical_file.string().compare(0, root_prefix.size(), root_prefix) != 0) {
        throw std::runtime_error(tool + ": path resolves outside the allowed folder.");
    }

    // Memory, log and config files are CIPHER's own data and stay behind memory_deny and the owner's REPL.
    // equivalent() compares file identity, so case, 8.3 names and hard links cannot dodge it; a private
    // path that does not exist yet yields an error and no match, and is checked again on the next call.
    if (is_private(canonical_file, private_files)) {
        throw std::runtime_error("filesystem.read refuses CIPHER's own memory, log and configuration files.");
    }
    return canonical_file;
}

// shortcut: first 100 entries by name; upgrade with paging when a model needs larger folders.
constexpr std::size_t MAX_LIST_ENTRIES = 100;

// Names only (directories end in '/'). Symlinks, junctions and CIPHER's private files are left out.
std::string list_directory(const fs::path& directory, const std::vector<std::string>& private_files) {
    std::vector<std::string> names;
    std::error_code open_error;
    fs::directory_iterator iterator(directory, open_error);
    // Fixed message: a filesystem_error would embed the absolute root path.
    if (open_error) throw std::runtime_error("filesystem.list: the folder could not be read.");
    for (const fs::directory_entry& entry : iterator) {
        if (is_reparse_point_or_symlink(entry.path())) continue;
        std::error_code error;
        const bool is_dir = entry.is_directory(error);
        if (error || (!is_dir && !entry.is_regular_file(error)) || error) continue;
        if (!is_dir && is_private(entry.path(), private_files)) continue;
        if (!is_dir) {
            std::error_code hl_error;
            const auto links = fs::hard_link_count(entry.path(), hl_error);
            if (hl_error || links > 1) continue;
        }
        std::string name = entry.path().filename().string();
        // Control characters (including newline) must not reach the model prompt or split a listing line.
        for (char& c : name) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
        names.push_back(name + (is_dir ? "/" : ""));
    }
    std::sort(names.begin(), names.end());
    if (names.empty()) return "(empty directory)";
    std::string listing;
    for (std::size_t i = 0; i < names.size() && i < MAX_LIST_ENTRIES; ++i) listing += names[i] + "\n";
    if (names.size() > MAX_LIST_ENTRIES) listing += "... " + std::to_string(names.size() - MAX_LIST_ENTRIES) + " more not shown\n";
    return listing;
}

// Canonical root is computed per call, so a missing folder denies the call instead of stopping startup.
fs::path canonical_root_or_throw(const std::string& root) {
    std::error_code error;
    const fs::path canonical = fs::canonical(root, error);
    if (error) {
        throw std::runtime_error("filesystem.read: the allowed folder could not be opened.");
    }
    return canonical;
}

// filesystem_error::what() embeds absolute paths; the model and user get a fixed message instead.
template <typename Body>
std::string without_path_leaks(const std::string& tool, Body body) {
    try {
        return body();
    } catch (const fs::filesystem_error&) {
        throw std::runtime_error(tool + ": the path could not be accessed.");
    }
}

} // namespace

void register_filesystem_tools(ToolRegistry& registry, const std::string& root,
                               std::vector<std::string> private_files) {
    // Naming the folder keeps a small model from prefixing paths with it (notes/notes/...).
    fs::path folder_path = fs::path(root).lexically_normal();
    if (!folder_path.has_filename()) folder_path = folder_path.parent_path();
    const std::string folder = folder_path.filename().string();
    registry.register_tool(ToolDefinition{
        "filesystem.read",
        "Reads one text file in the allowed folder \"" + folder + "\". Arguments are a path relative to that folder, without the folder name.",
        "filesystem",
        RiskTier::Monitor,
        SideEffect::ReadLocal,
        [root, private_files](const std::string& arguments) {
            return without_path_leaks("filesystem.read", [&] {
            const fs::path file = resolve_under_root(canonical_root_or_throw(root), arguments, private_files);
            if (fs::file_size(file) > MAX_READ_BYTES) {
                throw std::runtime_error("filesystem.read: file is larger than the 64 KiB limit.");
            }
            std::ifstream stream(file, std::ios::binary);
            if (!stream) {
                throw std::runtime_error("filesystem.read: file could not be opened.");
            }
            // Bounded read: a file that grew after the size check must not be read unbounded.
            std::string content(static_cast<std::size_t>(MAX_READ_BYTES) + 1, '\0');
            stream.read(content.data(), static_cast<std::streamsize>(content.size()));
            content.resize(static_cast<std::size_t>(stream.gcount()));
            if (content.size() > MAX_READ_BYTES) {
                throw std::runtime_error("filesystem.read: file is larger than the 64 KiB limit.");
            }
            return content;
            });
        },
        [root, private_files](const std::string& arguments) {
            return without_path_leaks("filesystem.read", [&] {
                return resolve_under_root(canonical_root_or_throw(root), arguments, private_files).string();
            });
        }});
    registry.register_tool(ToolDefinition{
        "filesystem.list",
        "Lists file and folder names in the allowed folder \"" + folder + "\". Optional argument is a folder path relative to that folder, without the folder name; omit it to list the allowed folder itself.",
        "filesystem",
        RiskTier::Monitor,
        SideEffect::ReadLocal,
        [root, private_files](const std::string& arguments) {
            return without_path_leaks("filesystem.list", [&] {
                const fs::path dir = resolve_under_root(canonical_root_or_throw(root), arguments, private_files,
                                                        "filesystem.list", true);
                return list_directory(dir, private_files);
            });
        },
        [root, private_files](const std::string& arguments) {
            return without_path_leaks("filesystem.list", [&] {
                return resolve_under_root(canonical_root_or_throw(root), arguments, private_files,
                                          "filesystem.list", true).string();
            });
        }});
}

} // namespace cipher
