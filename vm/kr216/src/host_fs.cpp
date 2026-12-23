#include "host_fs.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

namespace kr216::vm {
namespace {

constexpr std::uint16_t kErrorIo = 0xFFFF;      // -1
constexpr std::uint16_t kErrorInvalid = 0xFFFC; // -4
constexpr std::uint16_t kErrorNoSpace = 0xFFFB; // -5
constexpr std::uint16_t kErrorFault = 0xFFF2;   // -14 EFAULT: guest buffer outside 0x0100-0xFEFF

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

HostFs::HostFs(FsOptions options) : options_(std::move(options)) {
    std::error_code error;
    std::filesystem::path root = std::filesystem::absolute(options_.root, error);
    if (error) {
        root = std::filesystem::path(options_.root);
    }
    root = std::filesystem::weakly_canonical(root, error);
    if (error) {
        root = root.lexically_normal();
    }
    std::filesystem::create_directories(root, error);
    root_ = root.string();
}

void HostFs::reset() {
    files_.clear();
    next_fd_ = 3;
    last_error_.clear();
    bytes_written_ = 0;
}

std::string HostFs::resolve(const std::string& path, bool write, bool& ok) {
    ok = false;
    last_error_.clear();
    if (path.empty() || path.find('\0') != std::string::npos) {
        last_error_ = "empty or invalid path";
        return {};
    }
    if (write && options_.read_only) {
        last_error_ = "sandbox is read-only";
        return {};
    }
    std::filesystem::path requested(path);
    if (requested.is_absolute()) {
        last_error_ = "absolute paths are outside the sandbox";
        return {};
    }
    for (const auto& component : requested) {
        if (component == "..") {
            last_error_ = "parent traversal is outside the sandbox";
            return {};
        }
    }
    std::error_code error;
    std::filesystem::path candidate = std::filesystem::path(root_) / requested;
    candidate = std::filesystem::weakly_canonical(candidate, error);
    if (error) {
        candidate = candidate.lexically_normal();
    }
    const std::string result = candidate.string();
    if (!starts_with_path(result, root_)) {
        last_error_ = "path escapes the sandbox root";
        return {};
    }
    ok = true;
    return result;
}

int HostFs::open(const std::string& path, std::uint16_t flags, bool& ok) {
    ok = false;
    const bool write = (flags & file_flags::AccessMask) != file_flags::ReadOnly;
    std::string resolved = resolve(path, write, ok);
    if (!ok) {
        return -1;
    }
    std::error_code error;
    const bool exists = std::filesystem::exists(resolved, error);
    if (!exists && (flags & file_flags::Create) == 0U) {
        last_error_ = "file does not exist";
        return -1;
    }
    std::ios::openmode mode = std::ios::binary;
    const std::uint16_t access = flags & file_flags::AccessMask;
    if (!exists || (flags & file_flags::Truncate) != 0U) {
        mode |= std::ios::trunc;
    }
    if (access == file_flags::ReadOnly) {
        mode |= std::ios::in;
    } else if (access == file_flags::WriteOnly) {
        mode |= std::ios::out;
        if (exists && (flags & file_flags::Truncate) == 0U &&
            (flags & file_flags::Append) == 0U) {
            mode |= std::ios::in;
        }
    } else {
        mode |= std::ios::in | std::ios::out;
    }
    if ((flags & file_flags::Append) != 0U) {
        mode |= std::ios::app;
    }
    File file;
    file.stream.open(resolved, mode);
    if (!file.stream.is_open() && write) {
        std::ofstream create(resolved, std::ios::binary | std::ios::trunc);
        if (create) {
            create.close();
            file.stream.clear();
            file.stream.open(resolved, mode);
        }
    }
    if (!file.stream.is_open()) {
        last_error_ = "cannot open file: " + resolved;
        return -1;
    }
    file.path = std::move(resolved);
    file.readable = access != file_flags::WriteOnly;
    file.writable = access != file_flags::ReadOnly;
    const int descriptor = next_fd_++;
    files_.emplace(descriptor, std::make_shared<File>(std::move(file)));
    ok = true;
    return descriptor;
}

bool HostFs::read_guest_string(Machine& machine, std::uint16_t address,
                               std::string& value) {
    value.clear();
    if (!machine.guest_range_valid(address, 1)) {
        return false;
    }
    for (std::uint32_t offset = 0; offset < 0x1000; ++offset) {
        const auto current = static_cast<std::uint32_t>(address) + offset;
        if (current >= 0xFF00) {
            return false;
        }
        const std::uint8_t byte =
            machine.read_memory(static_cast<std::uint16_t>(current));
        if (byte == 0) {
            return true;
        }
        value.push_back(static_cast<char>(byte));
    }
    return false;
}

bool HostFs::read(std::uint16_t descriptor, Machine& machine, std::uint16_t address,
                  std::uint16_t count, std::uint16_t& result) {
    const auto found = files_.find(static_cast<int>(descriptor));
    if (found == files_.end() || !found->second->readable) {
        result = kErrorInvalid;
        return true;
    }
    if (!machine.guest_range_valid(address, count)) {
        result = kErrorFault;
        return true;
    }
    if (count == 0) {
        result = 0;
        return true;
    }
    std::vector<char> buffer(count);
    found->second->stream.read(buffer.data(), static_cast<std::streamsize>(count));
    const std::streamsize bytes = found->second->stream.gcount();
    for (std::streamsize index = 0; index < bytes; ++index) {
        machine.write_memory(
            static_cast<std::uint16_t>(address + index),
            static_cast<std::uint8_t>(buffer[static_cast<std::size_t>(index)]));
    }
    result = static_cast<std::uint16_t>(bytes);
    return true;
}

bool HostFs::write(std::uint16_t descriptor, Machine& machine, std::uint16_t address,
                   std::uint16_t count, std::uint16_t& result) {
    const auto found = files_.find(static_cast<int>(descriptor));
    if (found == files_.end() || !found->second->writable) {
        result = kErrorInvalid;
        return true;
    }
    if (!machine.guest_range_valid(address, count)) {
        result = kErrorFault;
        return true;
    }
    if (count == 0) {
        result = 0;
        return true;
    }
    if (options_.quota != 0 && bytes_written_ + count > options_.quota) {
        result = kErrorNoSpace;
        return true;
    }
    std::vector<char> buffer(count);
    for (std::uint16_t index = 0; index < count; ++index) {
        buffer[index] =
            static_cast<char>(machine.read_memory(static_cast<std::uint16_t>(address + index)));
    }
    found->second->stream.write(buffer.data(), static_cast<std::streamsize>(count));
    if (!found->second->stream) {
        result = kErrorIo;
        return true;
    }
    bytes_written_ += count;
    result = count;
    return true;
}

bool HostFs::seek(std::uint16_t descriptor, std::int16_t offset, std::uint16_t whence,
                  std::uint16_t& result) {
    const auto found = files_.find(static_cast<int>(descriptor));
    if (found == files_.end()) {
        result = kErrorInvalid;
        return true;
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
        return true;
    }
    result = static_cast<std::uint16_t>(position);
    return true;
}

bool HostFs::handle(Machine& machine, std::uint16_t call) {
    switch (call) {
    case file_syscall::Open: {
        std::string path;
        if (!read_guest_string(machine, machine.state().r[2], path)) {
            last_error_ = "invalid guest path pointer";
            machine.state().r[2] = kErrorInvalid;
            return true;
        }
        bool ok = false;
        const int descriptor = open(path, machine.state().r[3], ok);
        machine.state().r[2] =
            ok ? static_cast<std::uint16_t>(descriptor) : kErrorIo;
        return true;
    }
    case file_syscall::Close: {
        const auto found = files_.find(static_cast<int>(machine.state().r[2]));
        if (found == files_.end()) {
            machine.state().r[2] = kErrorInvalid;
        } else {
            std::shared_ptr<File> file = found->second;
            files_.erase(found);
            if (file.use_count() == 1) {
                file->stream.close();
            }
            machine.state().r[2] = 0;
        }
        return true;
    }
    case file_syscall::Read: {
        std::uint16_t result = 0;
        (void)read(machine.state().r[2], machine, machine.state().r[3],
                   machine.state().r[4], result);
        machine.state().r[2] = result;
        return true;
    }
    case file_syscall::Write: {
        std::uint16_t result = 0;
        (void)write(machine.state().r[2], machine, machine.state().r[3],
                    machine.state().r[4], result);
        machine.state().r[2] = result;
        return true;
    }
    case file_syscall::Seek: {
        std::uint16_t result = 0;
        (void)seek(machine.state().r[2], static_cast<std::int16_t>(machine.state().r[3]),
                   machine.state().r[4], result);
        machine.state().r[2] = result;
        return true;
    }
    default:
        return false;
    }
}

} // namespace kr216::vm
