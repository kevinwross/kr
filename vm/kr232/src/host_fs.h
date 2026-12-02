#pragma once

// The kr232 host-side filesystem: one sandbox root, a quota on bytes written and
// an optional read-only mode, with the same semantics as kr32's host services
// (vm/kr32/src/vm/host.cpp): relative paths only, no parent traversal, a resolved
// path must stay under the root, and every refusal is a negative status rather
// than a silent clamp.
//
// Guest descriptors start at 3 (0/1/2 are the display standard streams). Results
// use the family error values: 0xFFFFFFFF I/O, 0xFFFFFFFC invalid, 0xFFFFFFFB no
// space.

#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace kr232 {

inline constexpr std::uint32_t kFsIoError = 0xFFFF'FFFFU;
inline constexpr std::uint32_t kFsInvalid = 0xFFFF'FFFCU;
inline constexpr std::uint32_t kFsNoSpace = 0xFFFF'FFFBU;

namespace fs_stat {
inline constexpr std::uint32_t Size = 16;
inline constexpr std::uint32_t Regular = 0x8000;
inline constexpr std::uint32_t Directory = 0x4000;
}  // namespace fs_stat

class HostFileSystem {
public:
    struct Options {
        std::string root = ".";
        bool read_only = false;
        std::uint64_t quota = 1024U * 1024U;  // 0 = unlimited
    };

    HostFileSystem();
    explicit HostFileSystem(Options options);
    ~HostFileSystem();

    HostFileSystem(const HostFileSystem&) = delete;
    HostFileSystem& operator=(const HostFileSystem&) = delete;

    void reset();

    // Returns a descriptor, or one of the negative status values above.
    [[nodiscard]] std::uint32_t open(std::string_view path, std::uint32_t flags);
    [[nodiscard]] std::uint32_t close(std::uint32_t descriptor);
    // The buffer is a host pointer; the caller copies it from or to guest memory.
    [[nodiscard]] std::uint32_t read(std::uint32_t descriptor, void* buffer,
                                     std::uint32_t count);
    [[nodiscard]] std::uint32_t write(std::uint32_t descriptor, const void* buffer,
                                      std::uint32_t count);
    [[nodiscard]] std::uint32_t seek(std::uint32_t descriptor, std::int32_t offset,
                                     std::uint32_t whence);
    [[nodiscard]] std::uint32_t unlink(std::string_view path);
    [[nodiscard]] std::uint32_t rename(std::string_view from, std::string_view to);
    struct StatResult {
        std::uint32_t size = 0;
        std::uint32_t mode = 0;
        std::uint32_t modified = 0;
    };
    [[nodiscard]] std::uint32_t stat(std::string_view path, StatResult& result);
    [[nodiscard]] std::uint32_t truncate(std::string_view path, std::uint32_t length);
    [[nodiscard]] std::uint32_t getcwd(std::string& path);
    [[nodiscard]] std::uint32_t chdir(std::string_view path);

    [[nodiscard]] const std::string& root() const noexcept { return root_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }

private:
    struct File;
    [[nodiscard]] std::string resolve(const std::string& path, bool write, bool& ok);
    [[nodiscard]] int descriptor_of(std::uint32_t value) const;

    Options options_;
    std::string root_;
    std::string cwd_;
    std::map<int, std::shared_ptr<File>> files_;
    int next_fd_ = 3;
    std::uint64_t bytes_written_ = 0;
    std::string last_error_;
};

}  // namespace kr232
