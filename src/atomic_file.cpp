#include "cipher/atomic_file.hpp"

#include <atomic>
#include <random>
#include <filesystem>
#include <fstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cipher {
namespace {

// Per-process unique temp name so two processes never share one.
std::string unique_temp_path(const std::string& filepath) {
    static std::atomic<unsigned> counter{0};
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    return filepath + ".tmp." + std::to_string(pid) + "." + std::to_string(counter.fetch_add(1)) + "." + std::to_string(std::random_device{}());  // unpredictable suffix
}

// Forces file (or, on POSIX, directory) data to stable storage. Returns false on failure.
bool sync_to_disk(const std::string& path, bool is_directory) {
#if defined(_WIN32)
    if (is_directory) return true;  // MoveFileEx(MOVEFILE_WRITE_THROUGH) covers the rename on Windows
    HANDLE h = CreateFileW(std::filesystem::path(path).wstring().c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    const int fd = ::open(path.c_str(), is_directory ? (O_RDONLY | O_DIRECTORY) : O_RDONLY);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
#endif
}

bool replace_file(const std::string& from, const std::string& to) {
#if defined(_WIN32)
    return MoveFileExW(std::filesystem::path(from).wstring().c_str(), std::filesystem::path(to).wstring().c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
#endif
}

}  // namespace

bool write_file_atomically(const std::string& path, const std::string& contents) {
    const std::string temp = unique_temp_path(path);
    std::error_code ec;
    {
        std::ofstream out(temp, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(temp, ec);
            return false;
        }
    }
    // Data must be on disk before the rename, or a crash can leave a renamed but empty file.
    if (!sync_to_disk(temp, false) || !replace_file(temp, path)) {
        std::filesystem::remove(temp, ec);
        return false;
    }
#if !defined(_WIN32)
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (parent.empty()) parent = ".";
    if (!sync_to_disk(parent.string(), true)) return false;
#endif
    return true;
}

}  // namespace cipher
