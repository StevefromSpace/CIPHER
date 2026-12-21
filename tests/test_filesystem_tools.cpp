#include "cipher/filesystem_tools.hpp"
#include "cipher/tool_registry.hpp"

#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

// ---------------------------------------------------------------------------
// test_filesystem_tools.cpp  —  v0.5 Phase 4 read-only filesystem.read
//
// Covers reads under the allowlisted root, traversal and absolute-path
// denial with zero handler calls, missing files and missing roots, the size
// bound, and symlink or junction rejection. Links use a temp directory and
// are skipped (not failed) where the OS refuses to create them.
// ---------------------------------------------------------------------------

namespace {

namespace fs = std::filesystem;

int g_failures = 0;
int g_passes   = 0;

void pass(const std::string& name) {
    std::cout << "PASS: " << name << '\n';
    ++g_passes;
}

void fail(const std::string& name, const std::string& reason) {
    std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
    ++g_failures;
}

void check(bool condition, const std::string& name, const std::string& reason) {
    if (condition) pass(name);
    else           fail(name, reason);
}

void write_text(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// Creates a fresh temp layout: <base>/allowed (root) and <base>/outside (never allowed).
struct Sandbox {
    fs::path base;
    fs::path root;
    fs::path outside;

    Sandbox() {
        base = fs::temp_directory_path() / "cipher_fs_tools_test";
        fs::remove_all(base);
        root = base / "allowed";
        outside = base / "outside";
        fs::create_directories(root);
        fs::create_directories(outside);
        write_text(root / "notes.txt", "hello from allowed");
        write_text(root / "sub" / "deep.txt", "deep file");
        write_text(outside / "secret.txt", "SECRET-OUTSIDE");
    }

    ~Sandbox() {
        std::error_code ignored;
        fs::remove_all(base, ignored);
    }
};

cipher::ToolResult call(cipher::ToolRegistry& registry, const std::string& arguments) {
    return registry.invoke("filesystem.read", "", arguments);
}

void test_reads_file_under_root(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "notes.txt");
    check(result.outcome == cipher::ToolOutcome::Completed && result.executed &&
              result.output == "hello from allowed",
          "filesystem.read: reads a file under the root",
          "Expected Completed with file contents");

    const cipher::ToolResult nested = call(registry, "sub/deep.txt");
    check(nested.outcome == cipher::ToolOutcome::Completed && nested.output == "deep file",
          "filesystem.read: reads a nested file under the root",
          "Expected Completed with nested file contents");
}

void test_descriptions_name_the_allowed_folder(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const std::string read = registry.find("filesystem.read")->description;
    const std::string list = registry.find("filesystem.list")->description;
    check(read.find("\"allowed\"") != std::string::npos && list.find("\"allowed\"") != std::string::npos,
          "filesystem tools: descriptions name the allowed folder",
          "Expected the folder name in both descriptions so the model does not prefix paths with it");
}

void test_denies_traversal_without_running_handler(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "../outside/secret.txt");
    check(result.outcome == cipher::ToolOutcome::Denied && !result.executed &&
              result.output.find("SECRET-OUTSIDE") == std::string::npos,
          "filesystem.read: '..' traversal is denied and never runs",
          "Expected Denied, executed=false and no file contents");

    const cipher::ToolResult dotted = call(registry, "sub/../../outside/secret.txt");
    check(dotted.outcome == cipher::ToolOutcome::Denied && !dotted.executed,
          "filesystem.read: embedded '..' is denied",
          "Expected Denied for an embedded traversal");
}

void test_denies_absolute_paths(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const std::string absolute = (sandbox.outside / "secret.txt").string();
    const cipher::ToolResult result = call(registry, absolute);
    check(result.outcome == cipher::ToolOutcome::Denied && !result.executed,
          "filesystem.read: absolute path is denied",
          "Expected Denied for an absolute path");

    const cipher::ToolResult stream = call(registry, "notes.txt:hidden");
    check(stream.outcome == cipher::ToolOutcome::Denied && !stream.executed,
          "filesystem.read: alternate data stream syntax is denied",
          "Expected Denied for a ':' path");
}

void test_missing_file_and_empty_argument_are_denied(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult missing = call(registry, "no-such-file.txt");
    check(missing.outcome == cipher::ToolOutcome::Denied && !missing.executed,
          "filesystem.read: missing file is denied before the handler",
          "Expected Denied for a missing file");

    const cipher::ToolResult empty = call(registry, "   ");
    check(empty.outcome == cipher::ToolOutcome::Denied && !empty.executed,
          "filesystem.read: empty argument is denied",
          "Expected Denied for an empty argument");

    const cipher::ToolResult directory = call(registry, "sub");
    check(directory.outcome == cipher::ToolOutcome::Denied && !directory.executed,
          "filesystem.read: a directory is not a regular file",
          "Expected Denied for a directory");
}

void test_missing_root_denies_instead_of_crashing(const Sandbox& sandbox) {
    const fs::path absent = sandbox.base / "does-not-exist";
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, absent.string());

    const cipher::ToolResult result = call(registry, "notes.txt");
    check(result.outcome == cipher::ToolOutcome::Denied && !result.executed,
          "filesystem.read: missing root denies the call",
          "Expected Denied when the allowed folder does not exist");
}

void test_size_bound_fails_after_permission(const Sandbox& sandbox) {
    write_text(sandbox.root / "big.txt", std::string(64 * 1024 + 1, 'x'));
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "big.txt");
    check(result.outcome == cipher::ToolOutcome::Failed && result.executed &&
              result.output.find("64 KiB") != std::string::npos,
          "filesystem.read: file over 64 KiB fails with the size message",
          "Expected Failed with the size limit message");
}

void test_exact_limit_file_is_read_whole(const Sandbox& sandbox) {
    write_text(sandbox.root / "edge.txt", std::string(64 * 1024, 'y'));
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "edge.txt");
    check(result.outcome == cipher::ToolOutcome::Completed && result.output.size() == 64 * 1024,
          "filesystem.read: file of exactly 64 KiB is returned whole",
          "Expected the full 64 KiB at the limit");
}

void test_symlink_is_rejected(const Sandbox& sandbox) {
    std::error_code error;
    fs::create_directory_symlink(sandbox.outside, sandbox.root / "link-dir", error);
    if (error) {
        std::cout << "SKIP: symlink rejection (cannot create directory symlink: " << error.message() << ")\n";
        return;
    }
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "link-dir/secret.txt");
    check(result.outcome == cipher::ToolOutcome::Denied && !result.executed,
          "filesystem.read: symlinked directory is rejected",
          "Expected Denied for a path through a symlink");
}

#ifdef _WIN32
void test_junction_is_rejected(const Sandbox& sandbox) {
    const std::string command = "cmd /c mklink /J \"" + (sandbox.root / "junction-dir").string() + "\" \"" +
                                sandbox.outside.string() + "\" >nul 2>&1";
    if (std::system(command.c_str()) != 0) {
        std::cout << "SKIP: junction rejection (mklink /J failed)\n";
        return;
    }
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const cipher::ToolResult result = call(registry, "junction-dir/secret.txt");
    check(result.outcome == cipher::ToolOutcome::Denied && !result.executed &&
              result.output.find("SECRET-OUTSIDE") == std::string::npos,
          "filesystem.read: junction pointing outside the root is rejected",
          "Expected Denied for a path through a junction");
}
#endif

void test_errors_do_not_leak_absolute_paths(const Sandbox& sandbox) {
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string());

    const std::string too_long(40000, 'a');
    for (const std::string& path : {std::string("bad<name.txt"), std::string("con/x"), too_long}) {
        const cipher::ToolResult result = call(registry, path);
        check(result.output.find(sandbox.base.string()) == std::string::npos &&
                  result.output.find("cipher_fs_tools_test") == std::string::npos,
              "filesystem.read: error output has no absolute path: " + path.substr(0, 12),
              "Output leaked a path: " + result.output);
    }
}

void test_private_files_are_refused(const Sandbox& sandbox) {
    write_text(sandbox.root / "cipher_memory.txt", "PRIVATE-MEMORY");
    write_text(sandbox.root / "logs" / "cipher.log", "PRIVATE-LOG");
    cipher::ToolRegistry registry;
    cipher::register_filesystem_tools(registry, sandbox.root.string(),
                                      {(sandbox.root / "cipher_memory.txt").string(),
                                       (sandbox.root / "logs" / "cipher.log").string(),
                                       (sandbox.root / "not-yet-created.conf").string(), ""});

    for (const char* path : {"cipher_memory.txt", "logs/cipher.log"}) {
        const cipher::ToolResult result = call(registry, path);
        check(result.outcome == cipher::ToolOutcome::Denied && !result.executed &&
                  result.output.find("PRIVATE-") == std::string::npos,
              std::string("filesystem.read: private file is denied: ") + path,
              "Expected Denied, executed=false and no contents");
    }

    // Other spellings of the same file must hit the same denial.
    const cipher::ToolResult redundant = call(registry, "logs//cipher.log");
    check(redundant.outcome == cipher::ToolOutcome::Denied && !redundant.executed,
          "filesystem.read: redundant separators do not dodge the private-file check",
          "Expected Denied for logs//cipher.log");
#ifdef _WIN32
    const cipher::ToolResult upper = call(registry, "CIPHER_MEMORY.TXT");
    check(upper.outcome == cipher::ToolOutcome::Denied && !upper.executed,
          "filesystem.read: case variant of a private file is denied",
          "Expected Denied for a differently cased name");
    const cipher::ToolResult backslash = call(registry, "logs\\cipher.log");
    check(backslash.outcome == cipher::ToolOutcome::Denied && !backslash.executed,
          "filesystem.read: backslash spelling of a private file is denied",
          "Expected Denied for logs\\cipher.log");
#endif

    // A hard link is the same file, so it cannot be used to read the private content.
    std::error_code error;
    fs::create_hard_link(sandbox.root / "cipher_memory.txt", sandbox.root / "alias.txt", error);
    if (error) {
        std::cout << "SKIP: hard-link alias (cannot create hard link: " << error.message() << ")\n";
    } else {
        const cipher::ToolResult alias = call(registry, "alias.txt");
        check(alias.outcome == cipher::ToolOutcome::Denied && !alias.executed,
              "filesystem.read: hard link to a private file is denied",
              "Expected Denied for a hard link alias");
    }

    // Any hard-linked file inside the allowed root is refused, even if it points to a non-private outside file.
    error.clear();
    fs::create_hard_link(sandbox.outside / "secret.txt", sandbox.root / "outside_link.txt", error);
    if (error) {
        std::cout << "SKIP: hard-link outside (cannot create hard link: " << error.message() << ")\n";
    } else {
        const cipher::ToolResult outside_link = call(registry, "outside_link.txt");
        check(outside_link.outcome == cipher::ToolOutcome::Denied && !outside_link.executed,
              "filesystem.read: hard link to an outside file is denied",
              "Expected Denied for a hard link to an outside file");
    }

    // A private path that did not exist at registration is protected once it appears.
    write_text(sandbox.root / "not-yet-created.conf", "PRIVATE-CONF");
    const cipher::ToolResult later = call(registry, "not-yet-created.conf");
    check(later.outcome == cipher::ToolOutcome::Denied && !later.executed,
          "filesystem.read: private file created after registration is denied",
          "Expected Denied once the file exists");

    // Unlisted neighbours stay readable.
    const cipher::ToolResult neighbour = call(registry, "notes.txt");
    check(neighbour.outcome == cipher::ToolOutcome::Completed && neighbour.output == "hello from allowed",
          "filesystem.read: non-private files still read with a private list set",
          "Expected Completed for an unlisted file");
}

} // namespace

int main() {
    std::cout << "=== Filesystem tool tests ===\n";

    const Sandbox sandbox;
    test_reads_file_under_root(sandbox);
    test_descriptions_name_the_allowed_folder(sandbox);
    test_denies_traversal_without_running_handler(sandbox);
    test_denies_absolute_paths(sandbox);
    test_missing_file_and_empty_argument_are_denied(sandbox);
    test_missing_root_denies_instead_of_crashing(sandbox);
    test_size_bound_fails_after_permission(sandbox);
    test_exact_limit_file_is_read_whole(sandbox);
    test_symlink_is_rejected(sandbox);
#ifdef _WIN32
    test_junction_is_rejected(sandbox);
#endif
    test_errors_do_not_leak_absolute_paths(sandbox);
    test_private_files_are_refused(sandbox);

    std::cout << "\nResults: " << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
