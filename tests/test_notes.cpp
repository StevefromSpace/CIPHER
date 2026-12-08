#include "cipher/notes.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
static int g_fail = 0;
static void check(bool ok, const char* name) {
    std::cout << (ok ? "PASS: " : "FAIL: ") << name << '\n';
    if (!ok) ++g_fail;
}
static std::string slurp(const std::string& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}
static int count_files(const fs::path& d) {
    int n = 0;
    for (auto& e : fs::directory_iterator(d)) { (void)e; ++n; }
    return n;
}

int main() {
    const fs::path root = fs::temp_directory_path() / "cipher_notes_test";
    fs::remove_all(root);
    const fs::path dir = root / "vault";

    {
        cipher::NotesExporter off("");
        check(!off.enabled(), "disabled by default");
        check(!off.write("repl", {}, "t", "b").ok, "write refused when off");
        std::string reply;
        check(cipher::handle_note_command(off, "note hi", reply) && reply.find("off") != std::string::npos,
              "note command reports off");
        check(!cipher::handle_note_command(off, "notebook", reply), "non-note input not handled");
    }

    cipher::NotesExporter n(dir.string());
    auto r = n.write("orchestration", {"Job Result", "../x"}, "../../Evil Title!", "body text\n");
    check(r.ok, "write ok");
    check(fs::path(r.path).parent_path() == fs::absolute(dir).lexically_normal() ||
              fs::equivalent(fs::path(r.path).parent_path(), dir),
          "file inside notes_dir");
    const std::string c = slurp(r.path);
    check(c.rfind("---\ndate: ", 0) == 0 && c.find("source: orchestration") != std::string::npos &&
              c.find("tags: [job-result, x]") != std::string::npos && c.find("body text") != std::string::npos,
          "frontmatter and body");
    check(fs::path(r.path).filename().string().find("..") == std::string::npos &&
              fs::path(r.path).filename().string().rfind("evil-title-", 0) == 0,
          "traversal title neutralized into slug");

    // collision-safe: same title, same second
    for (int i = 0; i < 3; ++i) check(n.write("repl", {}, "same", "x").ok, "repeat write");
    int md = 0;
    for (auto& e : fs::directory_iterator(dir)) md += e.path().extension() == ".md";
    check(md == 4, "no overwrite on collision");
    check(count_files(dir) == 4, "no temp files left");

    // redaction
    auto s = n.write("repl", {}, "s", "key sk-ant-abcdef123456789 and password = hunter2 ghp_abcdefghijkl");
    const std::string sc = slurp(s.path);
    check(sc.find("abcdef123456789") == std::string::npos && sc.find("hunter2") == std::string::npos &&
              sc.find("ghp_abc") == std::string::npos && sc.find("[REDACTED]") != std::string::npos,
          "secrets redacted");

    // size cap
    auto big = n.write("repl", {}, "big", std::string(cipher::kMaxNoteBytes * 2, 'a'));
    check(slurp(big.path).size() < cipher::kMaxNoteBytes + 500, "size capped");

    // note command
    std::string reply;
    check(cipher::handle_note_command(n, "note remember milk", reply) && reply.rfind("note saved: ", 0) == 0,
          "note command saves");
    check(cipher::handle_note_command(n, "note  ", reply) && reply == "usage: note <text>", "empty note usage");

    check(cipher::note_slug("../..") == "note", "slug fallback");

    fs::remove_all(root);
    return g_fail == 0 ? 0 : 1;
}
