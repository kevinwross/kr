// The kr216 host filesystem (gaps.md G-021): kr32's sandbox semantics on a 16-bit
// machine, exercised through the SYS numbers the guest runtime will call.
#include "host_fs.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "kr216 host fs: FAILED %s\n", what);
        ++failures;
    }
}

void write_guest_string(kr216::Machine& machine, std::uint16_t address,
                        const std::string& text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        machine.write_memory(static_cast<std::uint16_t>(address + index),
                             static_cast<std::uint8_t>(text[index]));
    }
    machine.write_memory(static_cast<std::uint16_t>(address + text.size()), 0);
}

std::uint16_t call(kr216::Machine& machine, kr216::vm::HostFs& host,
                   std::uint16_t number, std::uint16_t a0, std::uint16_t a1 = 0,
                   std::uint16_t a2 = 0) {
    machine.state().r[2] = a0;
    machine.state().r[3] = a1;
    machine.state().r[4] = a2;
    if (!host.handle(machine, number)) {
        return 0xFFFF;
    }
    return machine.state().r[2];
}

std::string read_host_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

} // namespace

int main() {
    std::error_code error;
    const std::filesystem::path base =
        std::filesystem::current_path(error) / "kr216-host-fs-test";
    std::filesystem::remove_all(base, error);
    std::filesystem::create_directories(base, error);

    // Read/write through SYS 35-38.
    {
        const auto root = base / "rw";
        kr216::vm::HostFs host({root.string(), 1024U * 1024U, false});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "a.txt");
        const std::uint16_t open_flags =
            kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly;
        const std::uint16_t descriptor =
            call(machine, host, kr216::vm::file_syscall::Open, 0x0200, open_flags);
        check(descriptor >= 3, "open for write returns a descriptor");
        write_guest_string(machine, 0x0300, "hello");
        const std::uint16_t written =
            call(machine, host, kr216::vm::file_syscall::Write, descriptor, 0x0300, 5);
        check(written == 5, "write reports the byte count");
        check(call(machine, host, kr216::vm::file_syscall::Close, descriptor) == 0,
              "close succeeds");
        check(read_host_file(root / "a.txt") == "hello", "the host file holds the bytes");

        const std::uint16_t read_descriptor =
            call(machine, host, kr216::vm::file_syscall::Open, 0x0200, 0);
        check(read_descriptor >= 3, "open for read returns a descriptor");
        for (int index = 0; index < 8; ++index) {
            machine.write_memory(static_cast<std::uint16_t>(0x0400 + index), 0xEE);
        }
        const std::uint16_t got =
            call(machine, host, kr216::vm::file_syscall::Read, read_descriptor, 0x0400, 5);
        check(got == 5, "read reports the byte count");
        check(machine.read_memory(0x0400) == 'h' && machine.read_memory(0x0404) == 'o',
              "read fills the guest buffer");
        check(call(machine, host, kr216::vm::file_syscall::Close, read_descriptor) == 0,
              "second close succeeds");
    }

    // Quota: the run's writes are bounded, and the rejected write reports -5.
    {
        const auto root = base / "quota";
        kr216::vm::HostFs host({root.string(), 4, false});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "b.txt");
        const std::uint16_t descriptor = call(
            machine, host, kr216::vm::file_syscall::Open, 0x0200,
            kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly);
        write_guest_string(machine, 0x0300, "abcd");
        check(call(machine, host, kr216::vm::file_syscall::Write, descriptor, 0x0300, 4) == 4,
              "the quota allows the first write");
        write_guest_string(machine, 0x0300, "e");
        check(call(machine, host, kr216::vm::file_syscall::Write, descriptor, 0x0300, 1) ==
                  0xFFFB,
              "the quota rejects the write past it with -5");
        (void)call(machine, host, kr216::vm::file_syscall::Close, descriptor);
        check(read_host_file(root / "b.txt") == "abcd", "the quota bounds the file");
    }

    // Read-only: every write open is rejected and no file appears.
    {
        const auto root = base / "readonly";
        kr216::vm::HostFs host({root.string(), 1024U * 1024U, true});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "c.txt");
        const std::uint16_t result = call(
            machine, host, kr216::vm::file_syscall::Open, 0x0200,
            kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly);
        check(result == 0xFFFF, "read-only rejects a write open");
        check(!std::filesystem::exists(root / "c.txt"), "read-only creates no file");
    }

    // Sandbox escape: `..` is rejected and nothing lands outside the root.
    {
        const auto root = base / "sandbox";
        kr216::vm::HostFs host({root.string(), 1024U * 1024U, false});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "../escape.txt");
        const std::uint16_t result = call(
            machine, host, kr216::vm::file_syscall::Open, 0x0200,
            kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly);
        check(result == 0xFFFF, "parent traversal is rejected");
        check(!std::filesystem::exists(base / "escape.txt"),
              "nothing is written outside the sandbox root");
        check(host.last_error().find("outside the sandbox") != std::string::npos,
              "the rejection says it was outside the sandbox");
    }

    std::filesystem::remove_all(base, error);
    if (failures != 0) {
        std::fprintf(stderr, "kr216 host fs: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("kr216 host fs: ok\n");
    return 0;
}
