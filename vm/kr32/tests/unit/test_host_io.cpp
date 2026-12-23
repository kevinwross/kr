#include "doctest.h"

#include "kr32/core/machine.h"
#include "kr32/vm/host.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using kr32::core::Machine;
using kr32::vm::Host;
using kr32::vm::HostOptions;

namespace {

constexpr std::uint32_t kRamBytes = 1U * 1024U * 1024U;
constexpr std::uint32_t kRamEnd = kr32::core::kRamBase + kRamBytes;
constexpr std::uint32_t kBuffer = 0x0003'0000U;
constexpr std::uint32_t kPath = 0x0004'0000U;
constexpr std::uint32_t kErrorInvalid = 0xFFFF'FFFCU;

std::string unique_root() {
    static int counter = 0;
    // Scratch space lives under the working directory (the build tree under
    // CTest), not the system temp directory: CI/sandboxes may allow writes
    // only inside the workspace, and an uncreatable fs_root makes Host::open
    // report kErrorIo.
    std::error_code error;
    std::filesystem::path base = std::filesystem::current_path(error);
    if (error) {
        base = ".";
    }
#if defined(_WIN32)
    const long long process = _getpid();
#else
    const long long process = getpid();
#endif
    return (base / ("kr32_host_io_" + std::to_string(process) + "_" +
                    std::to_string(++counter)))
        .string();
}

void put_string(Machine& machine, std::uint32_t address, const std::string& text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        REQUIRE(machine.write8(address + static_cast<std::uint32_t>(index),
                               static_cast<std::uint8_t>(text[index])));
    }
    REQUIRE(machine.write8(address + static_cast<std::uint32_t>(text.size()), 0));
}

std::uint32_t call(Host& host, Machine& machine, std::uint32_t vector,
                   std::uint32_t a0, std::uint32_t a1, std::uint32_t a2) {
    machine.set_reg(0, a0);
    machine.set_reg(1, a1);
    machine.set_reg(2, a2);
    REQUIRE(host.handle(machine, vector));
    return machine.reg(0);
}

std::uint32_t open_file(Host& host, Machine& machine, const std::string& name) {
    put_string(machine, kPath, name);
    // Read/write access (2) with create (4).
    return call(host, machine, kr32::vm::syscall::Open, kPath, 6, 0);
}

} // namespace

TEST_CASE("host read rejects a huge count before allocating and wrapping counts") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    HostOptions options;
    options.fs_root = root;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    const std::uint32_t descriptor = open_file(host, machine, "data.bin");
    REQUIRE(descriptor >= 3U);
    REQUIRE_MESSAGE(descriptor < 0xFFFF'0000U,
                    "open failed: " << host.last_error());

    // std::vector<char>(count) must never see a guest count of ~4 GiB.
    CHECK(call(host, machine, kr32::vm::syscall::Read, descriptor, kBuffer,
               0xFFFF'FFF0U) == kErrorInvalid);
    // address + count wraps past 2^32.
    CHECK(call(host, machine, kr32::vm::syscall::Read, descriptor, 0xFFFF'FFFCU, 8) ==
          kErrorInvalid);
    // A range that starts in RAM but ends beyond it is not writable either.
    CHECK(call(host, machine, kr32::vm::syscall::Read, descriptor, kRamEnd - 4U, 8) ==
          kErrorInvalid);
    // A zero-length read still succeeds at any address.
    CHECK(call(host, machine, kr32::vm::syscall::Read, descriptor, 0xFFFF'FFFCU, 0) == 0);

    host.reset();
    std::error_code remove_error;
    std::filesystem::remove_all(root, remove_error);
}

TEST_CASE("host write rejects huge and wrapping counts without touching the file") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    HostOptions options;
    options.fs_root = root;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    const std::uint32_t descriptor = open_file(host, machine, "data.bin");
    REQUIRE(descriptor >= 3U);
    REQUIRE_MESSAGE(descriptor < 0xFFFF'0000U,
                    "open failed: " << host.last_error());

    const char bytes[] = {'a', 'b', 'c', 'd'};
    for (std::uint32_t index = 0; index < 4U; ++index) {
        REQUIRE(machine.write8(kBuffer + index,
                               static_cast<std::uint8_t>(bytes[index])));
    }

    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, kBuffer,
               0xFFFF'FFF0U) == kErrorInvalid);
    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, 0xFFFF'FFFCU, 8) ==
          kErrorInvalid);
    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, kRamEnd - 4U, 8) ==
          kErrorInvalid);
    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, 0xFFFF'FFFCU, 0) == 0);
    CHECK(std::filesystem::file_size(std::filesystem::path(root) / "data.bin") == 0);

    // The rejected requests must not consume the quota or break the descriptor.
    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, kBuffer, 4) == 4);
    host.reset(); // closes the stream so the file size reflects the write
    CHECK(std::filesystem::file_size(std::filesystem::path(root) / "data.bin") == 4);

    std::error_code remove_error;
    std::filesystem::remove_all(root, remove_error);
}

TEST_CASE("host read and write stream buffers larger than one staging chunk") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    HostOptions options;
    options.fs_root = root;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    constexpr std::uint32_t kCount = 100'000U; // crosses the 64 KiB staging chunk
    constexpr std::uint32_t kSource = 0x0005'0000U;
    constexpr std::uint32_t kDestination = 0x0007'0000U;
    for (std::uint32_t index = 0; index < kCount; ++index) {
        REQUIRE(machine.write8(kSource + index,
                               static_cast<std::uint8_t>(index & 0xFFU)));
    }

    const std::uint32_t descriptor = open_file(host, machine, "large.bin");
    REQUIRE(descriptor >= 3U);
    REQUIRE_MESSAGE(descriptor < 0xFFFF'0000U,
                    "open failed: " << host.last_error());
    CHECK(call(host, machine, kr32::vm::syscall::Write, descriptor, kSource, kCount) ==
          kCount);
    CHECK(call(host, machine, kr32::vm::syscall::Seek, descriptor, 0, 0) == 0);
    CHECK(call(host, machine, kr32::vm::syscall::Read, descriptor, kDestination,
               kCount) == kCount);
    for (std::uint32_t index = 0; index < kCount; index += 997U) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kDestination + index, value));
        CHECK(value == static_cast<std::uint8_t>(index & 0xFFU));
    }
    std::uint8_t last = 0;
    REQUIRE(machine.read8(kDestination + kCount - 1U, last));
    CHECK(last == static_cast<std::uint8_t>((kCount - 1U) & 0xFFU));

    host.reset();
    CHECK(std::filesystem::file_size(std::filesystem::path(root) / "large.bin") ==
          kCount);
    std::error_code remove_error;
    std::filesystem::remove_all(root, remove_error);
}

TEST_CASE("the arg syscall reports a failed guest write instead of success") {
    HostOptions options;
    options.echo_console = false;
    options.args = {"hello"};
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    // A ROM buffer cannot take a store: the copy fails and must not report a length.
    CHECK(call(host, machine, kr32::vm::syscall::Arg, 0, kr32::core::kRomBase, 8) ==
          kErrorInvalid);
    // A wrapping range is refused up front.
    CHECK(call(host, machine, kr32::vm::syscall::Arg, 0, 0xFFFF'FFFCU, 8) ==
          kErrorInvalid);

    // A good buffer gets "hel" plus the terminator and reports the copied length.
    CHECK(call(host, machine, kr32::vm::syscall::Arg, 0, kBuffer, 4) == 3);
    for (std::uint32_t index = 0; index < 4U; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kBuffer + index, value));
        CHECK(value == (index < 3U ? static_cast<std::uint8_t>("hel"[index]) : 0));
    }
}

TEST_CASE("file operations report a missing path as ENOENT") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    HostOptions options;
    options.fs_root = root;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    namespace sys = kr32::vm::syscall;
    constexpr std::uint32_t kNoEntry = kr32::vm::host_error::NoEntry;
    put_string(machine, kPath, "absent.txt");
    CHECK(call(host, machine, sys::Open, kPath, 0, 0) == kNoEntry);
    CHECK(call(host, machine, sys::Stat, kPath, kBuffer, 16) == kNoEntry);
    CHECK(call(host, machine, sys::Unlink, kPath, 0, 0) == kNoEntry);
    CHECK(call(host, machine, sys::Truncate, kPath, 0, 0) == kNoEntry);
    CHECK(call(host, machine, sys::Chdir, kPath, 0, 0) == kNoEntry);

    put_string(machine, kPath + 0x100U, "other.txt");
    CHECK(call(host, machine, sys::Rename, kPath, kPath + 0x100U, 0) == kNoEntry);

    host.reset();
    std::error_code error;
    std::filesystem::remove_all(root, error);
}

TEST_CASE("a read-only host reports permission failure as EACCES") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        std::ofstream file(std::filesystem::path(root) / "present.txt", std::ios::binary);
        file << "data";
    }
    HostOptions options;
    options.fs_root = root;
    options.read_only = true;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    namespace sys = kr32::vm::syscall;
    constexpr std::uint32_t kAccess = kr32::vm::host_error::Access;
    put_string(machine, kPath, "present.txt");
    CHECK(call(host, machine, sys::Open, kPath, 1, 0) == kAccess); // write-only open
    CHECK(call(host, machine, sys::Unlink, kPath, 0, 0) == kAccess);
    CHECK(call(host, machine, sys::Truncate, kPath, 0, 0) == kAccess);
    put_string(machine, kPath + 0x100U, "renamed.txt");
    CHECK(call(host, machine, sys::Rename, kPath, kPath + 0x100U, 0) == kAccess);
    CHECK(std::filesystem::exists(std::filesystem::path(root) / "present.txt"));

    host.reset();
    std::error_code error;
    std::filesystem::remove_all(root, error);
}

TEST_CASE("sandbox violations report the sandbox error code") {
    const std::string root = unique_root();
    std::filesystem::remove_all(root);
    HostOptions options;
    options.fs_root = root;
    options.quota = 0;
    options.echo_console = false;
    Host host(options);
    Machine machine(Machine::Options{kRamBytes, 0, false});
    host.install(machine);

    namespace sys = kr32::vm::syscall;
    constexpr std::uint32_t kSandbox = kr32::vm::host_error::Sandbox;
    put_string(machine, kPath, "../kr32_escape_probe.txt");
    CHECK(call(host, machine, sys::Open, kPath, 1 | 4, 0) == kSandbox);
    CHECK(call(host, machine, sys::Stat, kPath, kBuffer, 16) == kSandbox);
#if defined(_WIN32)
    put_string(machine, kPath, "C:\\kr32_absolute_probe.txt");
#else
    put_string(machine, kPath, "/kr32_absolute_probe.txt");
#endif
    CHECK(call(host, machine, sys::Open, kPath, 1 | 4, 0) == kSandbox);
    put_string(machine, kPath, "..");
    CHECK(call(host, machine, sys::Chdir, kPath, 0, 0) == kSandbox);
    put_string(machine, kPath, "sub/../escape.txt");
    CHECK(call(host, machine, sys::Open, kPath, 0, 0) == kSandbox);

    host.reset();
    std::error_code error;
    std::filesystem::remove_all(root, error);
}
