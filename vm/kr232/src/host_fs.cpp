#include "host_fs.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

namespace kr232 {
namespace {

bool begins_with(const std::string& candidate, const std::string& root) {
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

}  // namespace

struct HostFileSystem::File {
    std::fstream stream;
    std::string path;
    bool readable = false;
    bool writable = false;
};

HostFileSystem::HostFileSystem() : HostFileSystem(Options{}) {}

HostFileSystem::HostFileSystem(Options options) : options_(std::move(options)) {
    std::error_code error;
    std::filesystem::path root =
        std::filesystem::absolute(options_.root, error);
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

HostFileSystem::~HostFileSystem() = default;

void HostFileSystem::reset() {
    files_.clear();
    cwd_.clear();
    next_fd_ = 3;
    bytes_written_ = 0;
    last_error_.clear();
}

int HostFileSystem::descriptor_of(std::uint32_t value) const {
    return static_cast<int>(value);
}

// The sandbox rule, identical to kr32: no absolute paths, no "..", and the
// canonical result must lie under the root. A write under read-only is refused
// before the filesystem is touched.
std::string HostFileSystem::resolve(const std::string& path, bool write, bool& ok) {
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
    std::filesystem::path relative(path);
    if (relative.is_absolute()) {
        last_error_ = "absolute paths are outside the sandbox";
        return {};
    }
    if (!cwd_.empty()) {
        relative = std::filesystem::path(cwd_) / relative;
    }
    for (const auto& component : relative) {
        if (component == "..") {
            last_error_ = "parent traversal is outside the sandbox";
            return {};
        }
    }
    std::error_code error;
    std::filesystem::path candidate = std::filesystem::path(root_) / relative;
    candidate = std::filesystem::weakly_canonical(candidate, error);
    if (error) {
        candidate = candidate.lexically_normal();
    }
    const std::string result = candidate.string();
    if (!begins_with(result, root_)) {
        last_error_ = "path escapes the sandbox root";
        return {};
    }
    ok = true;
    return result;
}

std::uint32_t HostFileSystem::open(std::string_view path_view, std::uint32_t flags) {
    const std::string path(path_view);
    bool ok = false;
    const bool write = (flags & 3U) != 0U;
    const std::string resolved = resolve(path, write, ok);
    if (!ok) {
        return kFsInvalid;
    }
    std::error_code error;
    const bool exists = std::filesystem::exists(resolved, error);
    if (!exists && (flags & 4U) == 0U) {
        last_error_ = "file does not exist";
        return kFsIoError;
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
        return kFsIoError;
    }
    file.path = resolved;
    file.readable = access != 1U;
    file.writable = access != 0U;
    const int descriptor = next_fd_++;
    files_.emplace(descriptor, std::make_shared<File>(std::move(file)));
    return static_cast<std::uint32_t>(descriptor);
}

std::uint32_t HostFileSystem::close(std::uint32_t descriptor) {
    const auto found = files_.find(descriptor_of(descriptor));
    if (found == files_.end()) {
        return kFsInvalid;
    }
    found->second->stream.close();
    files_.erase(found);
    return 0;
}

std::uint32_t HostFileSystem::read(std::uint32_t descriptor, void* buffer,
                                   std::uint32_t count) {
    const auto found = files_.find(descriptor_of(descriptor));
    if (found == files_.end() || !found->second->readable) {
        return kFsInvalid;
    }
    found->second->stream.read(static_cast<char*>(buffer),
                               static_cast<std::streamsize>(count));
    return static_cast<std::uint32_t>(found->second->stream.gcount());
}

std::uint32_t HostFileSystem::write(std::uint32_t descriptor, const void* buffer,
                                    std::uint32_t count) {
    const auto found = files_.find(descriptor_of(descriptor));
    if (found == files_.end() || !found->second->writable) {
        return kFsInvalid;
    }
    if (options_.quota != 0 && bytes_written_ + count > options_.quota) {
        return kFsNoSpace;
    }
    found->second->stream.write(static_cast<const char*>(buffer),
                                static_cast<std::streamsize>(count));
    if (!found->second->stream) {
        return kFsIoError;
    }
    bytes_written_ += count;
    return count;
}

std::uint32_t HostFileSystem::seek(std::uint32_t descriptor, std::int32_t offset,
                                   std::uint32_t whence) {
    const auto found = files_.find(descriptor_of(descriptor));
    if (found == files_.end()) {
        return kFsInvalid;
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
        return kFsIoError;
    }
    return static_cast<std::uint32_t>(position);
}

std::uint32_t HostFileSystem::unlink(std::string_view path_view) {
    bool ok = false;
    const std::string resolved = resolve(std::string(path_view), true, ok);
    if (!ok) {
        return kFsInvalid;
    }
    std::error_code error;
    if (std::filesystem::is_directory(resolved, error)) {
        last_error_ = "unlink requires a regular file";
        return kFsInvalid;
    }
    const bool removed = std::filesystem::remove(resolved, error);
    if (error || !removed) {
        last_error_ = error ? error.message() : "file does not exist";
        return kFsIoError;
    }
    return 0;
}

std::uint32_t HostFileSystem::rename(std::string_view from_view,
                                     std::string_view to_view) {
    bool from_ok = false;
    bool to_ok = false;
    const std::string from = resolve(std::string(from_view), true, from_ok);
    const std::string to = resolve(std::string(to_view), true, to_ok);
    if (!from_ok || !to_ok) {
        return kFsInvalid;
    }
    std::error_code error;
    std::filesystem::rename(from, to, error);
    if (error) {
        last_error_ = error.message();
        return kFsIoError;
    }
    return 0;
}

std::uint32_t HostFileSystem::stat(std::string_view path_view, StatResult& result) {
    bool ok = false;
    const std::string resolved = resolve(std::string(path_view), false, ok);
    if (!ok) {
        return kFsInvalid;
    }
    std::error_code error;
    const std::filesystem::file_status status =
        std::filesystem::status(resolved, error);
    if (error || !std::filesystem::exists(status)) {
        last_error_ = error ? error.message() : "file does not exist";
        return kFsIoError;
    }
    if (std::filesystem::is_directory(status)) {
        result.mode = fs_stat::Directory;
    } else if (std::filesystem::is_regular_file(status)) {
        result.mode = fs_stat::Regular;
        result.size = static_cast<std::uint32_t>(
            std::filesystem::file_size(resolved, error));
        if (error) {
            return kFsIoError;
        }
    } else {
        result.mode = fs_stat::Regular;
    }
    const auto stamp = std::filesystem::last_write_time(resolved, error);
    if (!error) {
        result.modified = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                stamp.time_since_epoch())
                .count());
    }
    return 0;
}

std::uint32_t HostFileSystem::truncate(std::string_view path_view,
                                       std::uint32_t length) {
    bool ok = false;
    const std::string resolved = resolve(std::string(path_view), true, ok);
    if (!ok) {
        return kFsInvalid;
    }
    std::error_code error;
    if (std::filesystem::is_directory(resolved, error)) {
        return kFsInvalid;
    }
    std::filesystem::resize_file(resolved, length, error);
    if (error) {
        last_error_ = error.message();
        return kFsIoError;
    }
    return 0;
}

std::uint32_t HostFileSystem::getcwd(std::string& path) {
    path = cwd_.empty() ? "/" : "/" + cwd_;
    return 0;
}

std::uint32_t HostFileSystem::chdir(std::string_view path_view) {
    bool ok = false;
    const std::string resolved = resolve(std::string(path_view), false, ok);
    std::error_code error;
    if (!ok || !std::filesystem::is_directory(resolved, error)) {
        return kFsInvalid;
    }
    const std::filesystem::path relative =
        std::filesystem::relative(resolved, root_, error);
    if (error) {
        return kFsIoError;
    }
    cwd_ = relative == "." ? std::string() : relative.generic_string();
    return 0;
}

}  // namespace kr232
