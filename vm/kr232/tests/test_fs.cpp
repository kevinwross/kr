#include "harness.h"

#include <kr232/machine.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <chrono>
#include <cstdint>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using kr232::DeviceResult;
using kr232::Machine;

namespace {

unsigned long process_id() {
#if defined(_WIN32)
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// A private sandbox root per case, removed when the case ends.
struct TempRoot {
    std::filesystem::path path;
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code error;
        path = std::filesystem::current_path(error) /
               ("kr232-fs-tests-" + std::to_string(process_id())) /
               ("fs-" + std::to_string(stamp));
        std::filesystem::create_directories(path, error);
    }
    ~TempRoot() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    std::string str() const { return path.string(); }
};

void write_host_file(const std::filesystem::path& path, std::string_view data) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_host_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

void write_guest(Machine& machine, std::uint32_t address, std::string_view text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        (void)machine.memory().write8(address + static_cast<std::uint32_t>(index),
                                      static_cast<std::uint8_t>(text[index]));
    }
    (void)machine.memory().write8(address + static_cast<std::uint32_t>(text.size()), 0);
}

std::string read_guest(Machine& machine, std::uint32_t address, std::uint32_t count) {
    std::string text;
    for (std::uint32_t index = 0; index < count; ++index) {
        std::uint8_t byte = 0;
        (void)machine.memory().read8(address + index, byte);
        text.push_back(static_cast<char>(byte));
    }
    return text;
}

// Executes one SYS instruction at 0x1000 with R7 = call and R2/R3/R4 = args.
std::uint32_t syscall(Machine& machine, std::uint32_t call, std::uint32_t a,
                      std::uint32_t b = 0, std::uint32_t c = 0) {
    (void)machine.memory().write8(0x1000, 0x73);  // SYS
    machine.set_pc(0x1000);
    machine.set_reg(7, call);
    machine.set_reg(2, a);
    machine.set_reg(3, b);
    machine.set_reg(4, c);
    (void)machine.step();
    return machine.reg(2);
}

constexpr std::uint32_t kBlockPage = 0xFFF01000u;

}  // namespace

TEST_CASE(fs_read) {
    TempRoot root;
    write_host_file(root.path / "data.txt", "hello");
    Machine machine(0x10000, {root.str(), false, 1024 * 1024});

    write_guest(machine, 0x2000, "data.txt");
    const std::uint32_t descriptor = syscall(machine, 35, 0x2000, 0);  // open read
    CHECK(descriptor == 3);
    const std::uint32_t got = syscall(machine, 37, descriptor, 0x2100, 5);  // read
    CHECK(got == 5);
    CHECK(read_guest(machine, 0x2100, 5) == "hello");
    CHECK(syscall(machine, 36, descriptor) == 0);  // close

    // The page-1 block device is the register-level face of the same sandbox:
    // open through SYS, then read through the device aperture.
    const std::uint32_t second = syscall(machine, 35, 0x2000, 0);
    CHECK(second == 4);
    (void)machine.devices().write(kBlockPage + 0x04, 4, second);   // FD
    (void)machine.devices().write(kBlockPage + 0x08, 4, 0x2200);   // BUFFER
    (void)machine.devices().write(kBlockPage + 0x0C, 4, 5);        // COUNT
    CHECK(machine.devices().write(kBlockPage + 0x00, 4, 1) == DeviceResult::Ok);  // READ
    std::uint32_t result = 0;
    CHECK(machine.devices().read(kBlockPage + 0x10, 4, result) == DeviceResult::Ok);
    CHECK(result == 5);
    CHECK(read_guest(machine, 0x2200, 5) == "hello");
    (void)syscall(machine, 36, second);
}

TEST_CASE(fs_write) {
    TempRoot root;
    Machine machine(0x10000, {root.str(), false, 1024 * 1024});

    write_guest(machine, 0x2000, "out.txt");
    write_guest(machine, 0x2100, "written");
    const std::uint32_t descriptor = syscall(machine, 35, 0x2000, 1 | 4 | 8);
    CHECK(descriptor >= 3);
    CHECK(syscall(machine, 38, descriptor, 0x2100, 7) == 7);  // write
    CHECK(syscall(machine, 36, descriptor) == 0);
    CHECK(read_host_file(root.path / "out.txt") == "written");

    // The page-1 device writes through the same path.
    const std::uint32_t second = syscall(machine, 35, 0x2000, 1 | 4 | 8);
    write_guest(machine, 0x2200, "again");
    (void)machine.devices().write(kBlockPage + 0x04, 4, second);
    (void)machine.devices().write(kBlockPage + 0x08, 4, 0x2200);
    (void)machine.devices().write(kBlockPage + 0x0C, 4, 5);
    CHECK(machine.devices().write(kBlockPage + 0x00, 4, 2) == DeviceResult::Ok);  // WRITE
    std::uint32_t result = 0;
    CHECK(machine.devices().read(kBlockPage + 0x10, 4, result) == DeviceResult::Ok);
    CHECK(result == 5u);
    (void)syscall(machine, 36, second);
    CHECK(read_host_file(root.path / "out.txt") == "again");
}

TEST_CASE(fs_quota) {
    TempRoot root;
    write_host_file(root.path / "big.txt", "");
    Machine machine(0x10000, {root.str(), false, 4});  // four bytes, then no space

    write_guest(machine, 0x2000, "big.txt");
    write_guest(machine, 0x2100, "12345");
    const std::uint32_t descriptor = syscall(machine, 35, 0x2000, 1 | 8);
    CHECK(descriptor >= 3);
    CHECK(syscall(machine, 38, descriptor, 0x2100, 5) == 0xFFFFFFFBu);  // no space
    CHECK(syscall(machine, 38, descriptor, 0x2100, 3) == 3);
    CHECK(syscall(machine, 38, descriptor, 0x2100, 2) == 0xFFFFFFFBu);
    (void)syscall(machine, 36, descriptor);
}

TEST_CASE(fs_read_only) {
    TempRoot root;
    write_host_file(root.path / "keep.txt", "safe");
    Machine machine(0x10000, {root.str(), true, 1024 * 1024});

    write_guest(machine, 0x2000, "keep.txt");
    const std::uint32_t read = syscall(machine, 35, 0x2000, 0);
    CHECK(read == 3);
    CHECK(syscall(machine, 36, read) == 0);

    write_guest(machine, 0x2100, "new.txt");
    CHECK(syscall(machine, 35, 0x2100, 1 | 4) == 0xFFFFFFFCu);  // write refused
    CHECK(syscall(machine, 52, 0x2000) == 0xFFFFFFFCu);         // unlink refused
    CHECK(syscall(machine, 55, 0x2000, 0) == 0xFFFFFFFCu);      // truncate refused
    CHECK(std::filesystem::exists(root.path / "keep.txt"));
}

TEST_CASE(fs_sandbox_escape) {
    TempRoot root;
    const std::filesystem::path outside = root.path.parent_path() / "kr232-fs-outside.txt";
    write_host_file(outside, "outside");
    Machine machine(0x10000, {root.str(), false, 1024 * 1024});

    write_guest(machine, 0x2000, "../kr232-fs-outside.txt");
    CHECK(syscall(machine, 35, 0x2000, 0) == 0xFFFFFFFCu);  // parent traversal
    write_guest(machine, 0x2100, outside.string());
    CHECK(syscall(machine, 35, 0x2100, 0) == 0xFFFFFFFCu);  // absolute path
    write_guest(machine, 0x2200, "..");
    CHECK(syscall(machine, 57, 0x2200) == 0xFFFFFFFCu);     // chdir out
    CHECK(read_host_file(outside) == "outside");
    std::error_code error;
    std::filesystem::remove(outside, error);
}
