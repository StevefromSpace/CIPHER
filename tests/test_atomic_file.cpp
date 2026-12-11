#include "cipher/atomic_file.hpp"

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
static std::string slurp(const fs::path& p) {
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
    const fs::path root = fs::temp_directory_path() / "cipher_atomic_file_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const fs::path target = root / "data.txt";

    check(cipher::write_file_atomically(target.string(), "one\n"), "write creates file");
    check(slurp(target) == "one\n", "contents match");
    const std::string binary("a\0b\n", 4);
    check(cipher::write_file_atomically(target.string(), binary), "overwrite succeeds");
    check(slurp(target) == binary, "overwrite replaces contents byte for byte");
    check(count_files(root) == 1, "no temp files left after success");

    const fs::path missing = root / "no_such_dir" / "data.txt";
    check(!cipher::write_file_atomically(missing.string(), "x"), "missing directory fails");
    check(!fs::exists(root / "no_such_dir"), "failure creates nothing");
    check(slurp(target) == binary, "failed write leaves other files untouched");

    fs::remove_all(root);
    return g_fail == 0 ? 0 : 1;
}
