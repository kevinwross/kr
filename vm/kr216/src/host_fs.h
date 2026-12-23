#pragma once

// The kr216 host filesystem (gaps.md G-021). It is the kr32 semantics on a 16-bit
// machine: guest paths are relative to one sandbox root, absolute paths and `..`
// components are rejected, a canonical containment check catches the rest, a
// read-only root rejects every open that writes, and a byte quota bounds what the
// run may write in total.
//
// The guest calls the SYS numbers below; they are kr32's host-service numbers so a
// guest runtime source reads the same, and kr216's own SYS 0-5 keep their meaning.
// The call ABI is kr216's: R7 = number, R2..R5 = arguments, result in R2. Errors
// are the low 16 bits of kr32's negative values: -1 I/O, -4 invalid argument,
// -5 no space left, -14 EFAULT for a guest buffer outside 0x0100-0xFEFF.

#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <string>

#include "kr216/machine.h"

namespace kr216::vm {

// kr32's host-service numbers, kept for uniformity of the guest runtime.
namespace file_syscall {
inline constexpr std::uint16_t Open = 35;
inline constexpr std::uint16_t Close = 36;
inline constexpr std::uint16_t Read = 37;
inline constexpr std::uint16_t Write = 38;
inline constexpr std::uint16_t Seek = 39;
} // namespace file_syscall

// Open flags, the same bit layout as kr32's host: 0-1 access (0 read, 1 write,
// 2 read/write), bit 2 create, bit 3 truncate, bit 4 append.
namespace file_flags {
inline constexpr std::uint16_t AccessMask = 3;
inline constexpr std::uint16_t ReadOnly = 0;
inline constexpr std::uint16_t WriteOnly = 1;
inline constexpr std::uint16_t ReadWrite = 2;
inline constexpr std::uint16_t Create = 4;
inline constexpr std::uint16_t Truncate = 8;
inline constexpr std::uint16_t Append = 16;
} // namespace file_flags

struct FsOptions {
    std::string root = ".";
    std::uint64_t quota = 1024U * 1024U;
    bool read_only = false;
};

class HostFs {
public:
    explicit HostFs(FsOptions options);

    // Handles one SYS number; false leaves the call to the machine's trap.
    [[nodiscard]] bool handle(Machine& machine, std::uint16_t call);
    void reset();

    [[nodiscard]] const std::string& last_error() const { return last_error_; }
    [[nodiscard]] const std::string& root() const { return root_; }

private:
    struct File {
        std::fstream stream;
        std::string path;
        bool readable = false;
        bool writable = false;
    };

    [[nodiscard]] std::string resolve(const std::string& path, bool write, bool& ok);
    [[nodiscard]] int open(const std::string& path, std::uint16_t flags, bool& ok);
    [[nodiscard]] bool read(std::uint16_t descriptor, Machine& machine,
                            std::uint16_t address, std::uint16_t count,
                            std::uint16_t& result);
    [[nodiscard]] bool write(std::uint16_t descriptor, Machine& machine,
                             std::uint16_t address, std::uint16_t count,
                             std::uint16_t& result);
    [[nodiscard]] bool seek(std::uint16_t descriptor, std::int16_t offset,
                            std::uint16_t whence, std::uint16_t& result);
    [[nodiscard]] bool read_guest_string(Machine& machine, std::uint16_t address,
                                         std::string& value);

    FsOptions options_;
    std::string root_;
    std::map<int, std::shared_ptr<File>> files_;
    int next_fd_ = 3;
    std::string last_error_;
    std::uint64_t bytes_written_ = 0;
};

} // namespace kr216::vm
