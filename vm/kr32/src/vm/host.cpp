#include "kr32/vm/host.h"

#include "kr32/vm/display_bridge.h"
#include "kr32/vm/memory_bridge.h"

#include <krcm/display/display_service.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <time.h>
#include <unistd.h>
#endif

namespace kr32::vm {
namespace {

constexpr std::uint32_t kErrorIo = host_error::Io;
constexpr std::uint32_t kErrorNoEntry = host_error::NoEntry;
constexpr std::uint32_t kErrorInvalid = host_error::Invalid;
constexpr std::uint32_t kErrorNoSpace = host_error::NoSpace;
constexpr std::uint32_t kErrorAccess = host_error::Access;
constexpr std::uint32_t kErrorSandbox = host_error::Sandbox;
// The bulk-memory services report the family's errno values so a guest can tell
// a bad range from a bad argument.
constexpr std::uint32_t kErrorFault = host_error::Fault;  // -EFAULT (14)
constexpr std::uint32_t kErrorValue = host_error::Value;  // -EINVAL (22)
// Guest read/write counts are not used to size a host allocation: bytes move
// through a fixed staging buffer after the whole guest range is validated.
constexpr std::uint32_t kIoChunkBytes = 64U * 1024U;

// Map an OS filesystem error onto the guest-visible path classes; anything
// else stays the generic I/O failure.
std::uint32_t filesystem_error(std::error_code error) {
    if (error == std::errc::no_such_file_or_directory) {
        return kErrorNoEntry;
    }
    if (error == std::errc::permission_denied ||
        error == std::errc::operation_not_permitted ||
        error == std::errc::read_only_file_system) {
        return kErrorAccess;
    }
    return kErrorIo;
}

// std::fstream reports a failed open only through errno. Classify the same
// permission/missing cases as the error_code path.
std::uint32_t errno_error(int code) {
    if (code == ENOENT) {
        return kErrorNoEntry;
    }
    if (code == EACCES || code == EPERM) {
        return kErrorAccess;
    }
    return kErrorIo;
}

bool range_overflows(std::uint32_t address, std::uint32_t count) {
    return static_cast<std::uint64_t>(address) + count >
           static_cast<std::uint64_t>(0xFFFF'FFFFU) + 1U;
}

bool write_guest_u32(core::Machine& machine, std::uint32_t address, std::uint32_t value) {
    for (std::uint32_t index = 0; index < 4; ++index) {
        if (!machine.write8(address + index,
                            static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU))) {
            return false;
        }
    }
    return true;
}

bool starts_with_path(const std::string& candidate, const std::string& root) {
    if (candidate == root) {
        return true;
    }
    if (candidate.size() <= root.size()) {
        return false;
    }
    if (candidate.compare(0, root.size(), root) != 0) {
        return false;
    }
    const char separator = candidate[root.size()];
    return separator == '/' || separator == '\\';
}

} // namespace

void sleep_milliseconds(std::uint32_t milliseconds) {
    if (milliseconds == 0) {
        return;
    }
#if defined(_WIN32)
    ::Sleep(static_cast<DWORD>(milliseconds));
#else
    // POSIX: EINTR means the sleep was interrupted early, so continue with the
    // time that was left rather than returning before the request elapsed.
    struct timespec remaining {};
    remaining.tv_sec = static_cast<time_t>(milliseconds / 1000U);
    remaining.tv_nsec = static_cast<long>((milliseconds % 1000U) * 1000000U);
    while (::nanosleep(&remaining, &remaining) != 0 && errno == EINTR) {
    }
#endif
}

bool dispatch_argument(core::Machine& machine,
                       const std::vector<std::string>& arguments) {
    const std::uint32_t index = machine.reg(0);
    const std::uint32_t address = machine.reg(1);
    const std::uint32_t size = machine.reg(2);
    if (index >= arguments.size() || size == 0) {
        machine.set_reg(0, kErrorInvalid);
        return true;
    }
    const std::string& argument = arguments[index];
    const std::uint32_t count =
        std::min<std::uint32_t>(size - 1U, static_cast<std::uint32_t>(argument.size()));
    if (static_cast<std::uint64_t>(address) + count + 1U > 0x1'0000'0000ULL) {
        machine.set_reg(0, kErrorInvalid);
        return true;
    }
    for (std::uint32_t offset = 0; offset < count; ++offset) {
        if (!machine.write8(address + offset,
                            static_cast<std::uint8_t>(argument[offset]))) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
    }
    if (!machine.write8(address + count, 0)) {
        machine.set_reg(0, kErrorInvalid);
        return true;
    }
    machine.set_reg(0, count);
    return true;
}

Host::Host(HostOptions options) : options_(std::move(options)) {
    input_ = options_.input;
    display_input_ = options_.display_input;
    display_input_given_ = options_.display_input_given;
    std::error_code error;
    std::filesystem::path root = std::filesystem::absolute(options_.fs_root, error);
    if (error) {
        root = std::filesystem::path(options_.fs_root);
    }
    root = std::filesystem::weakly_canonical(root, error);
    if (error) {
        root = root.lexically_normal();
    }
    std::filesystem::create_directories(root, error);
    root_ = root.string();
}

void Host::reset() {
    files_.clear();
    cwd_.clear();
    next_fd_ = 3;
    console_.clear();
    input_ = options_.input;
    last_error_.clear();
    authorized_paths_.clear();
    random_state_ = 0x4B523332U;
    bytes_written_ = 0;
    display_.reset();
    display_input_ = options_.display_input;
    display_position_ = 0;
    display_input_given_ = options_.display_input_given;
}

std::string Host::resolve(const std::string& path, bool write, bool& ok,
                          std::uint32_t& error) {
    ok = false;
    error = kErrorInvalid;
    last_error_.clear();
    if (path.empty() || path.find('\0') != std::string::npos) {
        last_error_ = "empty or invalid path";
        return {};
    }
    if (write && options_.read_only) {
        last_error_ = "sandbox is read-only";
        error = kErrorAccess;
        return {};
    }
    if (authorized_paths_.count(path) != 0) {
        ok = true;
        error = 0;
        return path;
    }
    std::error_code fs_error;
    std::filesystem::path requested(path);
    std::filesystem::path canonical = std::filesystem::weakly_canonical(requested, fs_error);
    if (fs_error) {
        canonical = requested.lexically_normal();
    }
    if (!canonical.empty() && authorized_paths_.count(canonical.string()) != 0) {
        ok = true;
        error = 0;
        return canonical.string();
    }
    std::filesystem::path relative(path);
    if (relative.is_absolute()) {
        last_error_ = "absolute paths are outside the sandbox";
        error = kErrorSandbox;
        return {};
    }
    if (!cwd_.empty()) {
        relative = std::filesystem::path(cwd_) / relative;
    }
    for (const auto& component : relative) {
        if (component == "..") {
            last_error_ = "parent traversal is outside the sandbox";
            error = kErrorSandbox;
            return {};
        }
    }
    std::filesystem::path candidate = std::filesystem::path(root_) / relative;
    candidate = std::filesystem::weakly_canonical(candidate, fs_error);
    if (fs_error) {
        candidate = candidate.lexically_normal();
    }
    const std::string result = candidate.string();
    if (!starts_with_path(result, root_)) {
        last_error_ = "path escapes the sandbox root";
        error = kErrorSandbox;
        return {};
    }
    ok = true;
    error = 0;
    return result;
}

int Host::open(const std::string& path, std::uint32_t flags, bool& ok,
               std::uint32_t& error) {
    ok = false;
    error = kErrorIo;
    const bool write = (flags & 3U) != 0U;
    std::string resolved = resolve(path, write, ok, error);
    if (!ok) {
        return -1;
    }
    ok = false; // only a successfully opened file sets ok at the end
    std::error_code fs_error;
    const bool exists = std::filesystem::exists(resolved, fs_error);
    if (fs_error && fs_error != std::errc::no_such_file_or_directory) {
        last_error_ = fs_error.message();
        error = filesystem_error(fs_error);
        return -1;
    }
    if (!exists && (flags & 4U) == 0U) {
        last_error_ = "file does not exist";
        error = kErrorNoEntry;
        return -1;
    }
    std::ios::openmode mode = std::ios::binary;
    const std::uint32_t access = flags & 3U;
    if (!exists || (flags & 8U) != 0U) {
        mode |= std::ios::trunc;
    }
    if (access == 0U) {
        mode |= std::ios::in;
    } else if (access == 1U) {
        mode |= std::ios::out;
        if (exists && (flags & 8U) == 0U && (flags & 16U) == 0U) {
            mode |= std::ios::in;
        }
    } else {
        mode |= std::ios::in | std::ios::out;
    }
    if ((flags & 16U) != 0U) {
        mode |= std::ios::app;
    }
    File file;
    errno = 0;
    file.stream.open(resolved, mode);
    if (!file.stream.is_open() && write) {
        std::ofstream create(resolved, std::ios::binary | std::ios::trunc);
        if (create) {
            create.close();
            errno = 0;
            file.stream.clear();
            file.stream.open(resolved, mode);
        }
    }
    if (!file.stream.is_open()) {
        const int saved_errno = errno;
        last_error_ = "cannot open file: " + resolved;
        error = errno_error(saved_errno);
        return -1;
    }
    file.path = std::move(resolved);
    file.readable = access != 1U;
    file.writable = access != 0U;
    const int descriptor = next_fd_++;
    files_.emplace(descriptor, std::make_shared<File>(std::move(file)));
    ok = true;
    error = 0;
    return descriptor;
}

bool Host::read_guest_string(core::Machine& machine,
                             std::uint32_t address,
                             std::string& value) {
    value.clear();
    for (std::uint32_t offset = 0; offset < 4096; ++offset) {
        std::uint8_t byte = 0;
        if (!machine.read8(address + offset, byte)) {
            return false;
        }
        if (byte == 0) {
            return true;
        }
        value.push_back(static_cast<char>(byte));
    }
    return false;
}

bool Host::read(std::uint32_t descriptor,
                core::Machine& machine,
                std::uint32_t address,
                std::uint32_t count,
                std::uint32_t& result) {
    const auto found = files_.find(static_cast<int>(descriptor));
    if (found == files_.end() || !found->second->readable) {
        result = kErrorInvalid;
        return false;
    }
    if (count == 0) {
        result = 0;
        return true;
    }
    // Validate the whole guest destination before allocating or reading: a huge
    // or wrapping count must not reach std::vector's size, and a rejected range
    // leaves guest memory unchanged.
    if (range_overflows(address, count) ||
        !machine.valid_virtual_range(address, count, true)) {
        result = kErrorInvalid;
        return false;
    }
    std::vector<char> buffer(std::min(count, kIoChunkBytes));
    std::uint32_t total = 0;
    while (total < count) {
        const std::uint32_t chunk = std::min(count - total, kIoChunkBytes);
        found->second->stream.read(buffer.data(), static_cast<std::streamsize>(chunk));
        const std::streamsize bytes = found->second->stream.gcount();
        if (bytes <= 0) {
            break;
        }
        for (std::streamsize index = 0; index < bytes; ++index) {
            if (!machine.write8(address + total + static_cast<std::uint32_t>(index),
                                static_cast<std::uint8_t>(
                                    buffer[static_cast<std::size_t>(index)]))) {
                result = kErrorIo;
                return false;
            }
        }
        total += static_cast<std::uint32_t>(bytes);
        if (bytes < static_cast<std::streamsize>(chunk)) {
            break;
        }
    }
    result = total;
    return true;
}

bool Host::write(std::uint32_t descriptor,
                 core::Machine& machine,
                 std::uint32_t address,
                 std::uint32_t count,
                 std::uint32_t& result) {
    const int descriptor_number = static_cast<int>(descriptor);
    const auto found = files_.find(descriptor_number);
    if (found == files_.end()) {
        // Descriptors 1 and 2 name the display's standard output and standard
        // error until a guest-level redirection puts an entry in the table.
        if (descriptor_number != 1 && descriptor_number != 2) {
            result = kErrorInvalid;
            return false;
        }
        if (count == 0) {
            result = 0;
            return true;
        }
        if (range_overflows(address, count) ||
            !machine.valid_virtual_range(address, count, false)) {
            result = kErrorInvalid;
            return false;
        }
        for (std::uint32_t index = 0; index < count; ++index) {
            std::uint8_t byte = 0;
            if (!machine.read8(address + index, byte)) {
                result = kErrorInvalid;
                return false;
            }
            display_.put(static_cast<std::uint16_t>(byte));
            if (descriptor_number == 1) {
                console_.push_back(static_cast<char>(byte));
                if (options_.mirror_stdio) {
                    std::fputc(byte, stdout);
                    std::fflush(stdout);
                }
            } else if (options_.mirror_stdio) {
                std::fputc(byte, stderr);
                std::fflush(stderr);
            }
        }
        result = count;
        return true;
    }
    if (!found->second->writable) {
        result = kErrorInvalid;
        return false;
    }
    if (count == 0) {
        result = 0;
        return true;
    }
    if (range_overflows(address, count) ||
        !machine.valid_virtual_range(address, count, false)) {
        result = kErrorInvalid;
        return false;
    }
    if (options_.quota != 0 && bytes_written_ + count > options_.quota) {
        result = kErrorNoSpace;
        return false;
    }
    std::vector<char> buffer(std::min(count, kIoChunkBytes));
    for (std::uint32_t total = 0; total < count;) {
        const std::uint32_t chunk = std::min(count - total, kIoChunkBytes);
        for (std::uint32_t index = 0; index < chunk; ++index) {
            std::uint8_t byte = 0;
            if (!machine.read8(address + total + index, byte)) {
                result = kErrorIo;
                return false;
            }
            buffer[index] = static_cast<char>(byte);
        }
        found->second->stream.write(buffer.data(), static_cast<std::streamsize>(chunk));
        if (!found->second->stream) {
            result = kErrorIo;
            return false;
        }
        total += chunk;
    }
    bytes_written_ += count;
    result = count;
    return true;
}

bool Host::seek(std::uint32_t descriptor,
                std::int32_t offset,
                std::uint32_t whence,
                std::uint32_t& result) {
    const auto found = files_.find(static_cast<int>(descriptor));
    if (found == files_.end()) {
        result = kErrorInvalid;
        return false;
    }
    std::ios::seekdir direction = std::ios::beg;
    if (whence == 1) {
        direction = std::ios::cur;
    } else if (whence == 2) {
        direction = std::ios::end;
    }
    found->second->stream.clear();
    found->second->stream.seekg(offset, direction);
    found->second->stream.seekp(offset, direction);
    std::streampos position = found->second->stream.tellg();
    if (position < 0) {
        position = found->second->stream.tellp();
    }
    if (position < 0) {
        result = kErrorIo;
        return false;
    }
    result = static_cast<std::uint32_t>(position);
    return true;
}

std::uint32_t Host::random_value() {
    random_state_ ^= random_state_ << 13U;
    random_state_ ^= random_state_ >> 17U;
    random_state_ ^= random_state_ << 5U;
    return random_state_;
}

std::uint32_t Host::argument_count() const {
    return static_cast<std::uint32_t>(options_.args.size());
}

void Host::install(core::Machine& machine) {
    machine.set_syscall_handler([this](core::Machine& current, std::uint32_t vector) {
        return handle(current, vector);
    });
}

bool Host::handle(core::Machine& machine, std::uint32_t vector) {
    switch (vector) {
    case syscall::Exit:
        machine.halt(machine.reg(0));
        return true;
    case syscall::PutChar: {
        const char character = static_cast<char>(machine.reg(0) & 0xFFU);
        console_.push_back(character);
        // The family's stdio is the DISPLAY terminal page: kr216 and kr232's
        // putchar writes their text display, and kr32's common display (SYS 60)
        // is the same page. Keep the console/echo behavior for the CLI runner
        // while putting the character on the screen a front end renders.
        display_.put(static_cast<std::uint16_t>(machine.reg(0) & 0xFFU));
        if (options_.echo_console) {
            std::putchar(character);
            std::fflush(stdout);
        }
        return true;
    }
    case syscall::GetChar: {
        if (input_.empty() && options_.console) {
            // A line, read only when the guest asks: execution blocks where a
            // terminal would wait rather than spinning on an empty queue.
            std::string line;
            if (std::getline(std::cin, line)) {
                input_ = line + "\n";
            }
        }
        if (input_.empty()) {
            machine.set_reg(0, kErrorIo);
        } else {
            machine.set_reg(0, static_cast<std::uint32_t>(static_cast<unsigned char>(input_.front())));
            input_.erase(input_.begin());
        }
        return true;
    }
    case syscall::Display:
        handle_display(machine);
        return true;
    case syscall::Open: {
        std::string path;
        if (!read_guest_string(machine, machine.reg(0), path)) {
            last_error_ = "invalid guest path pointer";
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool ok = false;
        std::uint32_t code = kErrorIo;
        const int descriptor = open(path, machine.reg(1), ok, code);
        machine.set_reg(0, ok ? static_cast<std::uint32_t>(descriptor) : code);
        return true;
    }
    case syscall::Close: {
        const auto found = files_.find(static_cast<int>(machine.reg(0)));
        if (found == files_.end()) {
            machine.set_reg(0, kErrorInvalid);
        } else {
            std::shared_ptr<File> file = found->second;
            files_.erase(found);
            if (file.use_count() == 1) {
                file->stream.close();
            }
            machine.set_reg(0, 0);
        }
        return true;
    }
    case syscall::Dup: {
        const auto found = files_.find(static_cast<int>(machine.reg(0)));
        if (found == files_.end()) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        const int descriptor = next_fd_++;
        files_.emplace(descriptor, found->second);
        machine.set_reg(0, static_cast<std::uint32_t>(descriptor));
        return true;
    }
    case syscall::Dup2: {
        const int source = static_cast<int>(machine.reg(0));
        const int target = static_cast<int>(machine.reg(1));
        const auto found = files_.find(source);
        if (found == files_.end()) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        if (source == target) {
            machine.set_reg(0, static_cast<std::uint32_t>(target));
            return true;
        }
        const auto existing = files_.find(target);
        if (existing != files_.end()) {
            std::shared_ptr<File> file = existing->second;
            files_.erase(existing);
            if (file.use_count() == 1) {
                file->stream.close();
            }
        }
        files_.emplace(target, found->second);
        machine.set_reg(0, static_cast<std::uint32_t>(target));
        return true;
    }
    case syscall::Read: {
        std::uint32_t result = 0;
        (void)read(machine.reg(0), machine, machine.reg(1), machine.reg(2), result);
        machine.set_reg(0, result);
        return true;
    }
    case syscall::Write: {
        std::uint32_t result = 0;
        (void)write(machine.reg(0), machine, machine.reg(1), machine.reg(2), result);
        machine.set_reg(0, result);
        return true;
    }
    case syscall::Seek: {
        std::uint32_t result = 0;
        (void)seek(machine.reg(0), static_cast<std::int32_t>(machine.reg(1)), machine.reg(2),
                   result);
        machine.set_reg(0, result);
        return true;
    }
    case syscall::Time: {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        machine.set_reg(0, static_cast<std::uint32_t>(
                               std::chrono::duration_cast<std::chrono::seconds>(now).count() &
                               0xFFFF'FFFFU));
        return true;
    }
    case syscall::Sleep:
        // Block the host, not the guest: the CPU is released to the operating
        // system and the guest retires no instructions while it waits.
        sleep_milliseconds(machine.reg(0));
        machine.set_reg(0, 0);
        return true;
    case syscall::Random:
        machine.set_reg(0, random_value());
        return true;
    case syscall::Argc:
        machine.set_reg(0, argument_count());
        return true;
    case syscall::Arg: {
        return dispatch_argument(machine, options_.args);
    }
    case syscall::FileDialog: {
        const std::uint32_t mode = machine.reg(0);
        const std::uint32_t flags = machine.reg(1);
        const std::uint32_t address = machine.reg(2);
        const std::uint32_t capacity = machine.reg(3);
        if (mode > file_dialog::Save || (flags & ~(file_dialog::MustExist |
                                                   file_dialog::OverwritePrompt)) != 0 ||
            address == 0 || capacity == 0) {
            machine.set_reg(0, file_dialog::Invalid);
            return true;
        }
        if (!options_.file_dialog) {
            machine.set_reg(0, file_dialog::Unavailable);
            return true;
        }
        FileDialogOptions dialog;
        dialog.kind = mode == file_dialog::Save ? FileDialogKind::Save
                                                : FileDialogKind::Open;
        dialog.title = dialog.kind == FileDialogKind::Save ? "Save File" : "Open File";
        dialog.filter = options_.dialog_filter;
        dialog.default_extension = dialog.kind == FileDialogKind::Save ? "k32" : "";
        dialog.must_exist = (flags & file_dialog::MustExist) != 0;
        dialog.overwrite_prompt = (flags & file_dialog::OverwritePrompt) != 0;
        const FileDialogResult result = options_.file_dialog(dialog);
        if (result.status == FileDialogStatus::Canceled) {
            machine.set_reg(0, file_dialog::Canceled);
            return true;
        }
        if (result.status == FileDialogStatus::Unavailable) {
            machine.set_reg(0, file_dialog::Unavailable);
            last_error_ = result.error;
            return true;
        }
        if (result.status != FileDialogStatus::Selected || result.path.empty()) {
            machine.set_reg(0, file_dialog::Error);
            last_error_ = result.error.empty() ? "file dialog failed" : result.error;
            return true;
        }
        const std::uint32_t length =
            static_cast<std::uint32_t>(result.path.size());
        if (capacity <= length) {
            machine.set_reg(1, length + 1U);
            machine.set_reg(0, file_dialog::NoSpace);
            return true;
        }
        for (std::uint32_t index = 0; index < length; ++index) {
            if (!machine.write8(address + index,
                                static_cast<std::uint8_t>(result.path[index]))) {
                machine.set_reg(0, file_dialog::Fault);
                return true;
            }
        }
        if (!machine.write8(address + length, 0)) {
            machine.set_reg(0, file_dialog::Fault);
            return true;
        }
        std::error_code error;
        std::filesystem::path selected(result.path);
        std::filesystem::path canonical =
            std::filesystem::weakly_canonical(selected, error);
        if (error) {
            canonical = selected.lexically_normal();
        }
        authorized_paths_.insert(result.path);
        authorized_paths_.insert(canonical.string());
        machine.set_reg(0, length);
        return true;
    }
    case syscall::Unlink: {
        std::string path;
        if (!read_guest_string(machine, machine.reg(0), path)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool ok = false;
        std::uint32_t code = kErrorIo;
        const std::string resolved = resolve(path, true, ok, code);
        if (!ok) {
            machine.set_reg(0, code);
            return true;
        }
        std::error_code error;
        if (std::filesystem::is_directory(resolved, error)) {
            last_error_ = "unlink requires a regular file";
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        const bool removed = std::filesystem::remove(resolved, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        if (!removed) {
            last_error_ = "file does not exist";
            machine.set_reg(0, kErrorNoEntry);
            return true;
        }
        machine.set_reg(0, 0);
        return true;
    }
    case syscall::Rename: {
        std::string source;
        std::string target;
        if (!read_guest_string(machine, machine.reg(0), source) ||
            !read_guest_string(machine, machine.reg(1), target)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool source_ok = false;
        bool target_ok = false;
        std::uint32_t source_code = kErrorIo;
        std::uint32_t target_code = kErrorIo;
        const std::string resolved_source = resolve(source, true, source_ok, source_code);
        const std::string resolved_target = resolve(target, true, target_ok, target_code);
        if (!source_ok) {
            machine.set_reg(0, source_code);
            return true;
        }
        if (!target_ok) {
            machine.set_reg(0, target_code);
            return true;
        }
        std::error_code error;
        std::filesystem::rename(resolved_source, resolved_target, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        machine.set_reg(0, 0);
        return true;
    }
    case syscall::Stat: {
        std::string path;
        if (!read_guest_string(machine, machine.reg(0), path)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        const std::uint32_t address = machine.reg(1);
        const std::uint32_t capacity = machine.reg(2);
        if (capacity < stat_abi::Size) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool ok = false;
        std::uint32_t code = kErrorIo;
        const std::string resolved = resolve(path, false, ok, code);
        if (!ok) {
            machine.set_reg(0, code);
            return true;
        }
        std::error_code error;
        const std::filesystem::file_status status =
            std::filesystem::status(resolved, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        if (!std::filesystem::exists(status)) {
            last_error_ = "file does not exist";
            machine.set_reg(0, kErrorNoEntry);
            return true;
        }
        std::uint32_t size = 0;
        std::uint32_t mode = 0;
        std::uint32_t modified = 0;
        if (std::filesystem::is_directory(status)) {
            mode = stat_abi::Directory;
        } else if (std::filesystem::is_regular_file(status)) {
            mode = stat_abi::Regular;
            size = static_cast<std::uint32_t>(
                std::filesystem::file_size(resolved, error));
            if (error) {
                last_error_ = error.message();
                machine.set_reg(0, filesystem_error(error));
                return true;
            }
        } else {
            mode = stat_abi::Regular;
        }
        const auto stamp = std::filesystem::last_write_time(resolved, error);
        if (!error) {
            modified = static_cast<std::uint32_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    stamp.time_since_epoch())
                    .count());
        }
        if (!write_guest_u32(machine, address, size) ||
            !write_guest_u32(machine, address + 4, mode) ||
            !write_guest_u32(machine, address + 8, modified) ||
            !write_guest_u32(machine, address + 12, 0)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        machine.set_reg(0, 0);
        return true;
    }
    case syscall::Truncate: {
        std::string path;
        if (!read_guest_string(machine, machine.reg(0), path)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool ok = false;
        std::uint32_t code = kErrorIo;
        const std::string resolved = resolve(path, true, ok, code);
        if (!ok) {
            machine.set_reg(0, code);
            return true;
        }
        const std::uint32_t length = machine.reg(1);
        std::error_code error;
        if (std::filesystem::is_directory(resolved, error)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        std::filesystem::resize_file(resolved, length, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        machine.set_reg(0, 0);
        return true;
    }
    case syscall::GetCwd: {
        const std::string path = cwd_.empty() ? "/" : "/" + cwd_;
        const std::uint32_t address = machine.reg(0);
        const std::uint32_t capacity = machine.reg(1);
        if (capacity < path.size() + 1) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        for (std::size_t index = 0; index < path.size(); ++index) {
            if (!machine.write8(address + static_cast<std::uint32_t>(index),
                                static_cast<std::uint8_t>(path[index]))) {
                machine.set_reg(0, kErrorInvalid);
                return true;
            }
        }
        (void)machine.write8(address + static_cast<std::uint32_t>(path.size()), 0);
        machine.set_reg(0, static_cast<std::uint32_t>(path.size()));
        return true;
    }
    case syscall::Chdir: {
        std::string path;
        if (!read_guest_string(machine, machine.reg(0), path)) {
            machine.set_reg(0, kErrorInvalid);
            return true;
        }
        bool ok = false;
        std::uint32_t code = kErrorIo;
        const std::string resolved = resolve(path, false, ok, code);
        if (!ok) {
            machine.set_reg(0, code);
            return true;
        }
        std::error_code error;
        const bool directory = std::filesystem::is_directory(resolved, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        if (!directory) {
            std::error_code exists_error;
            const bool exists = std::filesystem::exists(resolved, exists_error);
            if (exists_error &&
                exists_error != std::errc::no_such_file_or_directory) {
                last_error_ = exists_error.message();
                machine.set_reg(0, filesystem_error(exists_error));
                return true;
            }
            last_error_ = exists ? "not a directory" : "file does not exist";
            machine.set_reg(0, exists ? kErrorInvalid : kErrorNoEntry);
            return true;
        }
        const std::filesystem::path relative =
            std::filesystem::relative(resolved, root_, error);
        if (error) {
            last_error_ = error.message();
            machine.set_reg(0, filesystem_error(error));
            return true;
        }
        cwd_ = relative == "." ? std::string() : relative.generic_string();
        machine.set_reg(0, 0);
        return true;
    }
    case syscall::Memory:
        // The family memory hypercall (SYS 61, krcm/docs/memory-abi.md). The
        // shared bridge decodes and validates the six-word block and performs
        // the move through the host implementation, so `kr32 vm` and the
        // debugger adapter answer the same requests.
        machine.set_reg(0, static_cast<std::uint32_t>(dispatch_memory(machine)));
        return true;
    case syscall::MemCopy: {
        const std::uint32_t destination = machine.reg(0);
        const std::uint32_t source = machine.reg(1);
        const std::uint32_t count = machine.reg(2);
        if (range_overflows(destination, count) || range_overflows(source, count)) {
            machine.set_reg(0, kErrorValue);
            return true;
        }
        machine.set_reg(0, machine.copy_memory(destination, source, count)
                               ? count
                               : kErrorFault);
        return true;
    }
    case syscall::MemFill: {
        const std::uint32_t destination = machine.reg(0);
        const std::uint32_t pattern = machine.reg(1);
        const std::uint32_t count = machine.reg(2);
        const std::uint32_t element_size = machine.reg(3);
        if (range_overflows(destination, count)) {
            machine.set_reg(0, kErrorValue);
            return true;
        }
        if (element_size != 1U && element_size != 2U && element_size != 4U) {
            machine.set_reg(0, kErrorValue);
            return true;
        }
        machine.set_reg(0, machine.fill_memory(destination, pattern, element_size,
                                               count)
                               ? count
                               : kErrorFault);
        return true;
    }
    case 46: // thread yield
        machine.set_reg(0, 0);
        return true;
    case 50: // thread self
        machine.set_reg(0, 1);
        return true;
    default:
        // Let the guest's vector table handle OS-owned syscalls.
        return false;
    }
}

void Host::refill_display_input(bool line_command) {
    if (!display_input_given_ || display_.input_closed()) {
        return;
    }
    // A completed line belongs to the next poll; queue nothing behind it so the
    // editor and the delivered line do not interleave.
    if (display_.line_ready()) {
        return;
    }
    if (display_position_ >= display_input_.size()) {
        // More input can arrive only while a window is open.
        if (!display_interactive_) {
            display_.close_input();
        }
        return;
    }
    // A line command's first poll arms the editor; queue its text only then, so
    // the bytes are edited (echo, caret) rather than queued as raw keys.
    if (line_command && !display_.editor_active()) {
        return;
    }
    std::size_t end = display_input_.find('\n', display_position_);
    end = end == std::string::npos ? display_input_.size() : end + 1;
    display_.push_text(std::string_view(display_input_)
                           .substr(display_position_, end - display_position_));
    display_position_ = end;
}

void Host::handle_display(core::Machine& machine) {
    using krcm::display::Command;

    const auto command = static_cast<Command>(machine.reg(0));

    // Polled input commands get the scripted source when their poll runs, the
    // same arming rule the shared device documents: READ_LINE arms the editor
    // first, GET_KEY drains raw keys.
    if (command == Command::ReadLine || command == Command::ReadLinePrefill) {
        refill_display_input(true);
    } else if (command == Command::GetKey) {
        refill_display_input(false);
    }

    (void)dispatch_display(machine, display_);
}

} // namespace kr32::vm
