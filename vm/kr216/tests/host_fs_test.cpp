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

void test_guest_buffer_validation(const std::filesystem::path& base) {
    constexpr std::uint16_t kFault = 0xFFF2;
    std::error_code error;

    // read (37) and write (38): a bad guest buffer is EFAULT with no trap and leaves
    // the file position, file contents and quota unchanged.
    {
        const auto root = base / "buffers";
        std::filesystem::create_directories(root, error);
        {
            std::ofstream file(root / "d.bin", std::ios::binary | std::ios::trunc);
            file << "hello";
        }
        kr216::vm::HostFs host({root.string(), 1024U * 1024U, false});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "d.bin");

        const std::uint16_t rd =
            call(machine, host, kr216::vm::file_syscall::Open, 0x0200, 0);
        check(rd >= 3, "the buffer fixture opens for read");
        for (int i = 0; i < 8; ++i) {
            machine.write_memory(static_cast<std::uint16_t>(0x3000 + i), 0xEE);
        }
        machine.write_memory(0xFEFF, 0xEE);
        check(call(machine, host, kr216::vm::file_syscall::Read, rd, 0x0000, 2) == kFault,
              "a file read with a null buffer returns EFAULT");
        check(call(machine, host, kr216::vm::file_syscall::Read, rd, 0xFEFF, 2) == kFault,
              "a file read with a cross-window buffer returns EFAULT");
        check(call(machine, host, kr216::vm::file_syscall::Read, rd, 0xFF00, 1) == kFault,
              "a file read into the I/O window returns EFAULT");
        check(machine.read_memory(0xFEFF) == 0xEE,
              "a rejected file read writes no guest byte");
        check(!machine.trap().valid, "a rejected file read raises no trap");
        check(call(machine, host, kr216::vm::file_syscall::Read, rd, 0x0000, 0) == 0,
              "a zero-length file read succeeds at a null buffer");
        check(call(machine, host, kr216::vm::file_syscall::Read, rd, 0x3000, 3) == 3,
              "the file position is unchanged after rejected reads");
        check(machine.read_memory(0x3000) == 'h' && machine.read_memory(0x3001) == 'e' &&
                  machine.read_memory(0x3002) == 'l',
              "the valid file read starts at the beginning of the file");
        check(call(machine, host, kr216::vm::file_syscall::Close, rd) == 0,
              "the read buffer fixture closes");

        const std::uint16_t wr = call(machine, host, kr216::vm::file_syscall::Open, 0x0200,
                                      kr216::vm::file_flags::ReadWrite);
        check(wr >= 3, "the buffer fixture opens read/write");
        write_guest_string(machine, 0x3100, "XY");
        check(call(machine, host, kr216::vm::file_syscall::Write, wr, 0x3100, 2) == 2,
              "a valid file write still works");
        check(call(machine, host, kr216::vm::file_syscall::Write, wr, 0x0000, 2) == kFault,
              "a file write with a null buffer returns EFAULT");
        check(call(machine, host, kr216::vm::file_syscall::Write, wr, 0xFEFF, 2) == kFault,
              "a file write with a cross-window buffer returns EFAULT");
        check(call(machine, host, kr216::vm::file_syscall::Write, wr, 0xFF00, 1) == kFault,
              "a file write from the I/O window returns EFAULT");
        check(!machine.trap().valid, "a rejected file write raises no trap");
        check(call(machine, host, kr216::vm::file_syscall::Seek, wr, 0, 1) == 2,
              "the file position is unchanged after rejected writes");
        check(call(machine, host, kr216::vm::file_syscall::Close, wr) == 0,
              "the write buffer fixture closes");
        check(read_host_file(root / "d.bin") == "XYllo",
              "valid writes apply and rejected writes change no file bytes");
    }

    // Quota: a rejected write consumes no quota, and the quota still applies afterwards.
    {
        const auto root = base / "quota_buffers";
        kr216::vm::HostFs host({root.string(), 4, false});
        kr216::Machine machine;
        write_guest_string(machine, 0x0200, "q.bin");
        const std::uint16_t fd = call(
            machine, host, kr216::vm::file_syscall::Open, 0x0200,
            kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly);
        check(fd >= 3, "the buffer quota fixture opens");
        write_guest_string(machine, 0x3100, "ab");
        check(call(machine, host, kr216::vm::file_syscall::Write, fd, 0x3100, 2) == 2,
              "the buffer quota fixture first write succeeds");
        check(call(machine, host, kr216::vm::file_syscall::Write, fd, 0x0000, 2) == kFault,
              "a bad-buffer write returns EFAULT under a quota");
        write_guest_string(machine, 0x3100, "cd");
        check(call(machine, host, kr216::vm::file_syscall::Write, fd, 0x3100, 2) == 2,
              "a rejected write consumes no quota");
        write_guest_string(machine, 0x3100, "e");
        check(call(machine, host, kr216::vm::file_syscall::Write, fd, 0x3100, 1) == 0xFFFB,
              "the quota is still enforced after a rejected write");
        check(call(machine, host, kr216::vm::file_syscall::Close, fd) == 0,
              "the buffer quota fixture closes");
        check(read_host_file(root / "q.bin") == "abcd",
              "rejected writes leave the file contents unchanged");
    }

    // SYS 35: a bad path pointer is an error in R2, not a trap.
    {
        const auto root = base / "bad_path";
        kr216::vm::HostFs host({root.string(), 1024U * 1024U, false});
        kr216::Machine machine;
        check(call(machine, host, kr216::vm::file_syscall::Open, 0x0000,
                   kr216::vm::file_flags::Create | kr216::vm::file_flags::WriteOnly) == 0xFFFC,
              "a null path pointer returns invalid argument");
        check(!machine.trap().valid, "a null path pointer raises no trap");
        machine.write_memory(0xFEFF, 'x');
        check(call(machine, host, kr216::vm::file_syscall::Open, 0xFEFF, 0) == 0xFFFC,
              "a path string that leaves the window returns invalid argument");
        check(!machine.trap().valid, "a cross-window path string raises no trap");
    }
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

    test_guest_buffer_validation(base);

    std::filesystem::remove_all(base, error);
    if (failures != 0) {
        std::fprintf(stderr, "kr216 host fs: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("kr216 host fs: ok\n");
    return 0;
}
