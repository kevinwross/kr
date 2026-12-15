#include "project_builder.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "process.h"

namespace krdbg::host {
namespace {

namespace fs = std::filesystem;
namespace pm = krdbg::project;

std::string environment_value(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string result(value);
        std::free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

fs::path absolute_or_unchanged(const fs::path& path) {
    if (path.empty()) {
        return path;
    }
    std::error_code code;
    const fs::path absolute = fs::absolute(path, code);
    return code ? path : absolute.lexically_normal();
}

ToolchainPaths absolute_toolchain(ToolchainPaths paths) {
    paths.prefix = absolute_or_unchanged(paths.prefix);
    paths.krc = absolute_or_unchanged(paths.krc);
    paths.krld = absolute_or_unchanged(paths.krld);
    paths.sysroot = absolute_or_unchanged(paths.sysroot);
    return paths;
}

void append_log(std::string& log, const std::string& text) {
    if (text.empty()) {
        return;
    }
    log += text;
    if (log.back() != '\n') {
        log.push_back('\n');
    }
}

void append_diagnostics(pm::Diagnostics& target, const pm::Diagnostics& source) {
    target.items.insert(target.items.end(), source.items.begin(),
                        source.items.end());
}

// A one-line rendering of an argv array for a diagnostic. This is never executed
// and never re-parsed; argument boundaries stay in the vector.
std::string display_command(const std::vector<std::string>& argv) {
    std::string text;
    for (const std::string& argument : argv) {
        if (!text.empty()) {
            text += ' ';
        }
        text += argument;
    }
    return text;
}

std::string enabled_targets_text(const pm::Project& project) {
    std::string text;
    for (const std::string& id : pm::target_ids()) {
        if (project.targets.find(id) == project.targets.end()) {
            continue;
        }
        if (!text.empty()) {
            text += ", ";
        }
        text += id;
    }
    return text.empty() ? "none" : text;
}

// The object stem for one project-relative source. Directory separators become
// "-" so two same-named sources in different folders keep distinct objects;
// `unique_name` settles the remaining same-stem collisions deterministically.
std::string unit_stem(std::string_view relative_path) {
    const std::string normalized = pm::normalize_relative_path(relative_path);
    std::string flattened;
    flattened.reserve(normalized.size());
    for (const char ch : normalized) {
        flattened.push_back(ch == '/' ? '-' : ch);
    }
    const std::string stem = fs::path(flattened).stem().generic_string();
    return stem.empty() ? std::string("unit") : stem;
}

std::string unique_name(std::string base, std::set<std::string>& used) {
    const std::string candidate = std::move(base);
    if (used.insert(candidate).second) {
        return candidate;
    }
    for (unsigned suffix = 2;; ++suffix) {
        const std::string numbered = candidate + "-" + std::to_string(suffix);
        if (used.insert(numbered).second) {
            return numbered;
        }
    }
}

fs::path resolve_path(const std::string& root, const std::string& relative) {
    return fs::path(pm::resolve_relative_path(root, relative));
}

void add_artifact(std::vector<ProjectArtifact>& artifacts, std::string kind,
                  const fs::path& path, std::string unit) {
    artifacts.push_back(ProjectArtifact{std::move(kind), path.generic_string(),
                                        std::move(unit)});
}

// The compile prefix the plan and the kr232 full-runtime retry share. The argv is
// a vector from the first element on; nothing here builds a shell line.
std::vector<std::string> compile_prefix(
    const ToolchainPaths& paths, const std::string& target,
    const std::string& optimization, const std::vector<std::string>& defines,
    const std::vector<std::string>& include_paths, bool far_calls) {
    std::vector<std::string> prefix;
    prefix.push_back(paths.krc.generic_string());
    prefix.push_back("--target=" + target);
    if (!paths.sysroot.empty()) {
        prefix.push_back("--sysroot=" + paths.sysroot.generic_string());
    }
    // -O2 is the compiler default: leaving it off keeps the argv identical to the
    // single-source chain. A lower level is a deliberate choice.
    if (optimization != "-O2") {
        prefix.push_back(optimization);
    }
    for (const std::string& define : defines) {
        prefix.push_back("-D" + define);
    }
    for (const std::string& include : include_paths) {
        prefix.push_back("-I" + include);
    }
    if (far_calls) {
        prefix.push_back("--far-calls");
    }
    return prefix;
}

void append_compile_arguments(std::vector<std::string>& argv,
                              const fs::path& source, const fs::path& object) {
    argv.push_back("-c");
    argv.push_back(source.generic_string());
    argv.push_back("-o");
    argv.push_back(object.generic_string());
}

void add_compile_command(ProjectBuildPlan& plan,
                         const std::vector<std::string>& prefix,
                         const fs::path& source, const fs::path& object,
                         const fs::path& listing, const std::string& unit,
                         bool listings) {
    // `krc -c` on an assembly source assembles it directly and writes no
    // listing, so the plan must not claim one.
    const bool assembly = source.extension() == ".s";
    ProjectCommand command;
    command.kind = "compile";
    command.unit = unit;
    command.argv = prefix;
    append_compile_arguments(command.argv, source, object);
    if (listings && !assembly) {
        command.argv.push_back("--listing=" + listing.generic_string());
    }
    plan.commands.push_back(std::move(command));
    plan.compile_sources.push_back(source.generic_string());
    add_artifact(plan.artifacts, "object", object, unit);
    if (listings && !assembly) {
        add_artifact(plan.artifacts, "listing", listing, unit);
    }
}

// The `.kro` packages the target sysroot installs beside the kr232 runtime.
std::vector<fs::path> kr232_packages(const ToolchainPaths& paths) {
    std::vector<fs::path> packages;
    const fs::path directory = paths.sysroot / "kr232" / "lib";
    std::error_code code;
    fs::directory_iterator iterator(directory, code);
    if (code) {
        return packages;
    }
    while (iterator != fs::directory_iterator()) {
        std::error_code entry_code;
        const fs::path candidate = iterator->path();
        if (fs::is_regular_file(candidate, entry_code) && !entry_code &&
            candidate.extension() == ".kro") {
            packages.push_back(candidate);
        }
        iterator.increment(code);
        if (code) {
            return {};
        }
    }
    std::sort(packages.begin(), packages.end(),
              [](const fs::path& left, const fs::path& right) {
                  return left.generic_string() < right.generic_string();
              });
    return packages;
}

std::vector<std::string> split_path_entries() {
    const std::string value = environment_value("PATH");
#if defined(_WIN32)
    constexpr char separator = ';';
#else
    constexpr char separator = ':';
#endif
    std::vector<std::string> entries;
    std::size_t start = 0;
    while (start <= value.size()) {
        const std::size_t end = value.find(separator, start);
        entries.push_back(value.substr(
            start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return entries;
}

// Resolves the program word of a command. A `<krc>`-style expansion is already
// an absolute path; a bare name such as "cmake" is looked up on PATH because
// `run_process` executes the path it is given and does not search. An empty path
// means the program was not found, so the caller can name it.
fs::path resolve_program(const fs::path& executable,
                         const fs::path& working_directory) {
    const std::string text = executable.generic_string();
    if (text.empty()) {
        return {};
    }
    std::error_code code;
    if (text.find('/') != std::string::npos) {
        fs::path candidate = executable;
        if (executable.is_relative() && !working_directory.empty()) {
            candidate = working_directory / executable;
        }
        candidate = candidate.lexically_normal();
        if (fs::exists(candidate, code) && !code) {
            return candidate;
        }
        return {};
    }
    std::vector<std::string> names{text};
#if defined(_WIN32)
    if (executable.extension().empty()) {
        names.push_back(text + ".exe");
    }
#endif
    for (const std::string& directory : split_path_entries()) {
        if (directory.empty()) {
            continue;
        }
        for (const std::string& name : names) {
            const fs::path candidate = fs::path(directory) / name;
            if (fs::exists(candidate, code) && !code) {
                return candidate;
            }
        }
    }
    return {};
}

// Runs one planned argv array. The composed command is recorded before the
// process starts, so a failure can name the exact invocation and a test can
// assert what reached the command line.
bool run_command(const std::vector<std::string>& argv,
                 const fs::path& working_directory,
                 std::vector<std::vector<std::string>>& executed,
                 std::string& log, std::string& error,
                 const std::function<void(std::string_view)>& progress = {}) {
    if (argv.empty()) {
        error = "empty command";
        return false;
    }
    const fs::path program = resolve_program(argv.front(), working_directory);
    if (program.empty()) {
        error = "cannot find program \"" + argv.front() + "\"";
        return false;
    }
    executed.push_back(argv);
    if (progress) {
        progress("> " + display_command(argv) + "\n");
    }
    const std::vector<std::string> arguments(argv.begin() + 1, argv.end());
    const ProcessResult run = run_process(program, arguments, working_directory);
    append_log(log, run.output);
    if (progress && !run.output.empty()) {
        progress(run.output);
    }
    if (run.exit_code != 0) {
        error = "command failed (exit " + std::to_string(run.exit_code) + "): " +
                display_command(argv);
        return false;
    }
    return true;
}

std::string first_error(const pm::Diagnostics& diagnostics) {
    for (const pm::Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity == pm::DiagnosticSeverity::Error) {
            return pm::format_diagnostic(diagnostic);
        }
    }
    return {};
}

// --- Object cache ----------------------------------------------------------
//
// The manifest beside the objects records one line per planned compile:
//
//   <32-char key>\t<object path relative to the build directory>\t<32-char digest>
//
// A unit is reused only when its computed key matches the record and the object
// bytes still hash to the recorded digest. Anything else is corruption and drops
// the whole manifest (the conservative fallback). See project_builder.h for the
// layout and the key's contents.

constexpr std::string_view kObjectCacheKeyFormat = "krdbg-cache-key-1";
constexpr std::string_view kObjectCacheFormat = "krdbg-object-cache-1";
constexpr std::string_view kObjectCacheDirectory = "cache";
constexpr std::string_view kObjectCacheManifest = "objects.txt";

std::string hex16(std::uint64_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int index = 15; index >= 0; --index) {
        text[static_cast<std::size_t>(index)] =
            digits[static_cast<std::size_t>(value & 0xFU)];
        value >>= 4;
    }
    return text;
}

// A 128-bit digest built from two independent 64-bit FNV-style channels. It is a
// cache key, not a security hash: deterministic across platforms and toolchains.
class StableHash {
public:
    // Length-prefixes every field so "ab"+"c" and "a"+"bc" never collide.
    void add(std::string_view bytes) {
        std::uint64_t length = static_cast<std::uint64_t>(bytes.size());
        for (int shift = 0; shift < 64; shift += 8) {
            feed(static_cast<unsigned char>((length >> shift) & 0xFFU));
        }
        for (const char ch : bytes) {
            feed(static_cast<unsigned char>(ch));
        }
    }

    [[nodiscard]] std::string hex() const {
        return hex16(first_) + hex16(second_);
    }

private:
    void feed(unsigned char byte) {
        first_ ^= byte;
        first_ *= 0x100000001b3ULL;
        second_ ^= byte;
        second_ += 0x9e3779b97f4a7c15ULL;
        second_ *= 0xbf58476d1ce4e5b9ULL;
    }

    std::uint64_t first_ = 0xcbf29ce484222325ULL;
    std::uint64_t second_ = 0x6a09e667f3bcc909ULL;
};

bool is_hex_digest(std::string_view text) {
    if (text.size() != 32) {
        return false;
    }
    for (const char ch : text) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

bool read_file_bytes(const fs::path& file, std::string& bytes) {
    std::error_code code;
    if (!fs::is_regular_file(file, code) || code) {
        return false;
    }
    std::ifstream input(file, std::ios::binary);
    if (!input.is_open()) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input),
                 std::istreambuf_iterator<char>());
    return !input.bad();
}

std::string digest_bytes(std::string_view bytes) {
    StableHash hash;
    hash.add(bytes);
    return hash.hex();
}

// Path, size and modification stamp. A changed toolchain binary or runtime input
// changes the identity even when the path is the same.
std::string file_identity(const fs::path& file) {
    std::error_code size_code;
    const std::uintmax_t size = fs::file_size(file, size_code);
    std::error_code time_code;
    const fs::file_time_type stamp = fs::last_write_time(file, time_code);
    if (size_code || time_code) {
        return file.generic_string() + "|absent";
    }
    return file.generic_string() + "|" + std::to_string(size) + "|" +
           std::to_string(
               static_cast<long long>(stamp.time_since_epoch().count()));
}

// The identity of a directory tree (a sysroot or an include path): every entry's
// relative path, size and stamp, sorted, so a changed header or runtime file
// invalidates the cache. A missing path has a stable "absent" identity.
std::string directory_tree_identity(const fs::path& directory) {
    std::error_code code;
    if (!fs::exists(directory, code) || code) {
        return directory.generic_string() + "|absent";
    }
    std::vector<std::string> entries;
    std::error_code kind_code;
    if (fs::is_regular_file(directory, kind_code) && !kind_code) {
        entries.push_back("file|" + file_identity(directory));
    } else if (fs::is_directory(directory, kind_code) && !kind_code) {
        fs::recursive_directory_iterator iterator(
            directory, fs::directory_options::skip_permission_denied, code);
        if (code) {
            return directory.generic_string() + "|unreadable";
        }
        const fs::recursive_directory_iterator end;
        while (iterator != end) {
            std::error_code entry_code;
            const fs::path entry = iterator->path();
            const fs::path relative = entry.lexically_relative(directory);
            if (fs::is_regular_file(entry, entry_code) && !entry_code) {
                entries.push_back(relative.generic_string() + "|" +
                                  file_identity(entry));
            } else if (fs::is_directory(entry, entry_code) && !entry_code) {
                entries.push_back(relative.generic_string() + "|dir");
            }
            iterator.increment(code);
            if (code) {
                return directory.generic_string() + "|unreadable";
            }
        }
    }
    std::sort(entries.begin(), entries.end());
    StableHash hash;
    for (const std::string& entry : entries) {
        hash.add(entry);
    }
    return directory.generic_string() + "|" + hash.hex();
}

// The path's portable location under `directory`, or empty when it is not
// strictly inside (the build directory itself, an escape, or another drive).
std::string relative_to_build_directory(const fs::path& directory,
                                        const fs::path& path) {
    const fs::path relative = path.lexically_relative(directory);
    if (relative.empty() || relative.is_absolute()) {
        return {};
    }
    const std::string text =
        pm::normalize_relative_path(relative.generic_string());
    if (text.empty() || text == ".." || text.rfind("../", 0) == 0) {
        return {};
    }
    return text;
}

std::string toolchain_identity(const ToolchainPaths& paths) {
    StableHash hash;
    hash.add(file_identity(paths.krc));
    hash.add(file_identity(paths.krld));
    hash.add("sysroot:" + paths.sysroot.generic_string());
    hash.add(directory_tree_identity(paths.sysroot));
    return hash.hex();
}

// The identity of the installed runtime and library inputs the plan links. Inputs
// this build produces live under the build directory and are covered by their own
// compile keys instead.
std::string runtime_identity(const ProjectBuildPlan& plan) {
    StableHash hash;
    const auto add_inputs = [&](const std::vector<std::string>& inputs) {
        for (const std::string& input : inputs) {
            const fs::path path(input);
            if (!relative_to_build_directory(plan.build_directory, path)
                     .empty()) {
                continue;
            }
            hash.add(file_identity(path));
        }
    };
    add_inputs(plan.runtime_inputs);
    add_inputs(plan.library_inputs);
    return hash.hex();
}

std::string include_identity(const std::vector<std::string>& argv) {
    StableHash hash;
    std::size_t count = 0;
    for (const std::string& argument : argv) {
        if (argument.rfind("-I", 0) != 0 || argument.size() <= 2) {
            continue;
        }
        ++count;
        hash.add(directory_tree_identity(fs::path(argument.substr(2))));
    }
    return count == 0 ? std::string{} : hash.hex();
}

std::string argv_value_after(const std::vector<std::string>& argv,
                             std::string_view flag) {
    const auto found = std::find(argv.begin(), argv.end(), std::string(flag));
    if (found == argv.end() || found + 1 == argv.end()) {
        return {};
    }
    return *(found + 1);
}

std::string compile_source_path(const std::vector<std::string>& argv) {
    return argv_value_after(argv, "-c");
}

std::string compile_object_path(const std::vector<std::string>& argv) {
    return argv_value_after(argv, "-o");
}

std::string compile_listing_path(const std::vector<std::string>& argv) {
    const std::string prefix = "--listing=";
    for (const std::string& argument : argv) {
        if (argument.rfind(prefix, 0) == 0) {
            return argument.substr(prefix.size());
        }
    }
    return {};
}

struct ObjectCacheRecord {
    std::string key;
    std::string object;  // relative to the build directory
    std::string digest;  // digest of the object's bytes
};

struct ObjectCacheManifest {
    bool found = false;
    bool valid = false;
    bool corrupt = false;
    std::map<std::string, ObjectCacheRecord> records;  // keyed by object path
};

fs::path object_cache_manifest_path(const fs::path& build_directory) {
    return build_directory / std::string(kObjectCacheDirectory) /
           std::string(kObjectCacheManifest);
}

std::string strip_carriage_return(std::string line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

ObjectCacheManifest load_object_cache_manifest(
    const fs::path& build_directory) {
    ObjectCacheManifest manifest;
    std::ifstream input(object_cache_manifest_path(build_directory),
                        std::ios::binary);
    if (!input.is_open()) {
        return manifest;
    }
    manifest.found = true;
    std::string line;
    if (!std::getline(input, line) ||
        strip_carriage_return(line) != std::string(kObjectCacheFormat)) {
        manifest.corrupt = true;
        return manifest;
    }
    const std::string build_text = build_directory.generic_string();
    while (std::getline(input, line)) {
        line = strip_carriage_return(line);
        if (line.empty()) {
            continue;
        }
        const std::size_t first_tab = line.find('\t');
        const std::size_t second_tab =
            first_tab == std::string::npos
                ? std::string::npos
                : line.find('\t', first_tab + 1);
        if (first_tab == std::string::npos ||
            second_tab == std::string::npos) {
            manifest.corrupt = true;
            return manifest;
        }
        ObjectCacheRecord record;
        record.key = line.substr(0, first_tab);
        record.object =
            line.substr(first_tab + 1, second_tab - first_tab - 1);
        record.digest = line.substr(second_tab + 1);
        if (!is_hex_digest(record.key) || !is_hex_digest(record.digest) ||
            record.object.empty() || pm::is_absolute_path(record.object) ||
            pm::normalize_relative_path(record.object) != record.object ||
            !pm::path_is_inside_root(build_text, record.object) ||
            manifest.records.count(record.object) != 0) {
            manifest.corrupt = true;
            return manifest;
        }
        manifest.records.emplace(record.object, std::move(record));
    }
    if (input.bad()) {
        manifest.corrupt = true;
        return manifest;
    }
    manifest.valid = true;
    return manifest;
}

bool write_object_cache_manifest(const fs::path& build_directory,
                                 const std::vector<ObjectCacheRecord>& records) {
    const fs::path directory =
        build_directory / std::string(kObjectCacheDirectory);
    std::error_code code;
    fs::create_directories(directory, code);
    if (code) {
        return false;
    }
    const fs::path manifest = object_cache_manifest_path(build_directory);
    fs::path temporary = manifest;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            return false;
        }
        output << kObjectCacheFormat << "\n";
        for (const ObjectCacheRecord& record : records) {
            output << record.key << '\t' << record.object << '\t'
                   << record.digest << "\n";
        }
        output.flush();
        if (!output) {
            output.close();
            std::error_code ignored;
            fs::remove(temporary, ignored);
            return false;
        }
    }
    // Windows cannot rename onto an existing file.
    fs::remove(manifest, code);
    code.clear();
    fs::rename(temporary, manifest, code);
    if (code) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return false;
    }
    return true;
}

void drop_object_cache_manifest(const fs::path& build_directory) {
    std::error_code code;
    fs::remove_all(build_directory / std::string(kObjectCacheDirectory), code);
}

// One planned compile's cache decision. `key` is empty when the command could
// not be keyed (no readable source); such a unit is never reused.
struct ObjectCacheUnitPlan {
    std::string unit;
    std::string object;    // absolute
    std::string relative;  // under the build directory
    std::string key;
};

struct ObjectCachePlan {
    bool enabled = false;
    std::vector<bool> reuse;  // aligned with the plan's compile commands
    std::vector<ObjectCacheUnitPlan> units;
    ProjectCacheReport report;
};

ObjectCachePlan plan_object_cache(const ToolchainPaths& paths,
                                  const ProjectBuildPlan& plan) {
    ObjectCachePlan outcome;
    outcome.enabled = true;
    outcome.report.enabled = true;
    const fs::path build_directory = plan.build_directory;
    outcome.report.manifest =
        object_cache_manifest_path(build_directory).generic_string();

    const ObjectCacheManifest manifest =
        load_object_cache_manifest(build_directory);
    outcome.report.manifest_found = manifest.found;
    outcome.report.manifest_valid = manifest.valid;
    outcome.report.corrupt = manifest.corrupt;
    bool corrupt = manifest.corrupt;

    const std::string toolchain = toolchain_identity(paths);
    const std::string runtime = runtime_identity(plan);

    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "compile") {
            continue;
        }
        ObjectCacheUnitPlan unit;
        unit.unit = command.unit;
        unit.object = compile_object_path(command.argv);
        const std::string source_text = compile_source_path(command.argv);
        std::string source_bytes;
        if (!source_text.empty() &&
            read_file_bytes(fs::path(source_text), source_bytes)) {
            ProjectObjectCacheKey key;
            key.target = plan.target;
            key.config = plan.config;
            key.compile_argv = command.argv;
            key.source_digest = digest_bytes(source_bytes);
            key.include_digest = include_identity(command.argv);
            key.runtime_digest = runtime;
            key.toolchain_digest = toolchain;
            unit.key = project_object_cache_key(key);
        }
        bool reuse = false;
        if (!unit.key.empty() && !unit.object.empty()) {
            unit.relative = relative_to_build_directory(
                build_directory, fs::path(unit.object));
            if (!unit.relative.empty() && !corrupt) {
                const auto record = manifest.records.find(unit.relative);
                if (record != manifest.records.end() &&
                    record->second.key == unit.key) {
                    std::string object_bytes;
                    bool valid =
                        read_file_bytes(fs::path(unit.object), object_bytes) &&
                        !object_bytes.empty() &&
                        digest_bytes(object_bytes) == record->second.digest;
                    const std::string listing_text =
                        compile_listing_path(command.argv);
                    if (valid && !listing_text.empty()) {
                        std::error_code code;
                        valid = fs::is_regular_file(fs::path(listing_text),
                                                    code) &&
                                !code;
                    }
                    if (!valid) {
                        // A record that cannot be trusted is corruption, not a
                        // plain miss: recompile everything (conservative).
                        corrupt = true;
                    } else {
                        reuse = true;
                    }
                }
            }
        }
        outcome.reuse.push_back(reuse);
        outcome.units.push_back(std::move(unit));
    }

    if (corrupt) {
        for (std::size_t index = 0; index < outcome.reuse.size(); ++index) {
            outcome.reuse[index] = false;
        }
    }
    outcome.report.corrupt = corrupt;
    outcome.report.units = outcome.units.size();
    for (const bool flag : outcome.reuse) {
        if (flag) {
            ++outcome.report.reused;
        }
    }
    outcome.report.compiled = outcome.report.units - outcome.report.reused;
    outcome.report.invalidated =
        outcome.report.compiled > 0 && (manifest.valid || manifest.corrupt);
    for (std::size_t index = 0; index < outcome.units.size(); ++index) {
        ProjectCacheUnit entry;
        entry.unit = outcome.units[index].unit;
        entry.object = outcome.units[index].object;
        entry.key = outcome.units[index].key;
        entry.reused = outcome.reuse[index];
        outcome.report.entries.push_back(std::move(entry));
    }
    return outcome;
}

// Records every planned compile's object digest once the compiles succeeded. A
// missing object is left out: the next build recompiles that unit rather than
// reusing bytes that could not be verified.
void store_object_cache(const ProjectBuildPlan& plan,
                        const std::vector<ObjectCacheUnitPlan>& units) {
    std::vector<ObjectCacheRecord> records;
    records.reserve(units.size());
    for (const ObjectCacheUnitPlan& unit : units) {
        if (unit.key.empty() || unit.relative.empty()) {
            continue;
        }
        std::string bytes;
        if (!read_file_bytes(fs::path(unit.object), bytes)) {
            continue;
        }
        records.push_back(
            ObjectCacheRecord{unit.key, unit.relative, digest_bytes(bytes)});
    }
    write_object_cache_manifest(plan.build_directory, records);
}

// The target-profile values both the plan and the kr232 retry need.
struct NativeSettings {
    std::string optimization;
    std::vector<std::string> include_paths;
    bool far_calls = false;
};

NativeSettings native_settings(const pm::ProjectLocation& location,
                               const ProjectBuildOptions& options,
                               const pm::TargetProfile& profile) {
    NativeSettings settings;
    settings.optimization = options.optimization.empty()
                                ? profile.optimization
                                : options.optimization;
    for (const std::string& include : profile.include_paths) {
        settings.include_paths.push_back(
            pm::resolve_relative_path(location.root, include));
    }
    settings.far_calls = profile.far_calls && options.target == "kr232";
    return settings;
}

// --- Native plan -----------------------------------------------------------

std::string build_config(const ProjectBuildOptions& options) {
    return options.config.empty() ? std::string("debug") : options.config;
}

// A config names one directory under the target: no separators, no "." or "..",
// no absolute path. The cache manifest and clean both resolve through it, so an
// unsafe value could name another directory.
bool is_safe_config(std::string_view config) {
    if (config.empty() || config == "." || config == "..") {
        return false;
    }
    if (config.find('/') != std::string_view::npos ||
        config.find('\\') != std::string_view::npos) {
        return false;
    }
    return pm::normalize_relative_path(config) == config;
}

std::string build_directory_relative(const pm::Project& project,
                                     const ProjectBuildOptions& options) {
    return pm::resolve_build_root(project) + "/" + options.target + "/" +
           build_config(options);
}

ProjectBuildPlan plan_native(const ToolchainPaths& paths,
                             const pm::Project& project,
                             const pm::ProjectLocation& location,
                             const ProjectBuildOptions& options) {
    ProjectBuildPlan plan;
    plan.target = options.target;
    plan.config = build_config(options);
    plan.location = location;
    const std::string root = location.root;

    append_diagnostics(plan.diagnostics, pm::validate_project(project, root));
    if (plan.diagnostics.has_errors()) {
        plan.error = "the project document is not valid";
        return plan;
    }
    if (!pm::is_target_id(options.target)) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget, "targets",
                                   "unknown target \"" + options.target + "\"");
        plan.error = "unknown target \"" + options.target + "\"";
        return plan;
    }
    if (!is_safe_config(plan.config)) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidValue, "config",
                                   "unsupported build config \"" + plan.config +
                                       "\"");
        plan.error = "unsupported build config \"" + plan.config + "\"";
        return plan;
    }
    const auto profile_it = project.targets.find(options.target);
    if (profile_it == project.targets.end()) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "targets." + options.target,
            "the project does not enable target \"" + options.target +
                "\" (enabled: " + enabled_targets_text(project) + ")");
        plan.error = "target \"" + options.target +
                     "\" is not enabled in the project (enabled: " +
                     enabled_targets_text(project) + ")";
        return plan;
    }
    if (paths.krc.empty() || paths.krld.empty() || paths.sysroot.empty()) {
        plan.error =
            "the toolchain is not discovered (krc, krld and the sysroot are "
            "required for a native build)";
        return plan;
    }
    const pm::TargetProfile& profile = profile_it->second;
    const NativeSettings settings =
        native_settings(location, options, profile);
    if (!pm::is_optimization_level(settings.optimization)) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidOptimization,
            "targets." + options.target + ".optimization",
            "unsupported optimization \"" + settings.optimization +
                "\"; expected -O0, -O1 or -O2");
        plan.error = "unsupported optimization \"" + settings.optimization + "\"";
        return plan;
    }

    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(project) + "/" + options.target + "/" +
                  plan.config));
    const fs::path object_directory = plan.build_directory / "obj";
    const fs::path runtime_directory = plan.build_directory / "runtime";
    const std::string output = pm::resolve_output(project, options.target, root);
    if (output.empty()) {
        plan.error = "the project does not resolve an output for target \"" +
                     options.target + "\"";
        return plan;
    }
    plan.image = fs::path(pm::resolve_relative_path(root, output));
    if (options.map) {
        plan.map = fs::path(plan.image.generic_string() + ".map");
    }
    plan.source_root = options.source_root.empty() ? root : options.source_root;

    const auto prefix = [&](bool far_calls) {
        return compile_prefix(paths, options.target, settings.optimization,
                              profile.defines, settings.include_paths, far_calls);
    };

    std::set<std::string> used_names;

    // 1. Runtime and startup. Automatic mode follows the sysroot conventions the
    // single-source chain already uses; manual mode uses the profile's objects.
    if (profile.runtime == pm::AutoMode::Auto) {
        if (options.target == "kr32") {
            // kr32 assembles its runtime inside krld: the .s files are link
            // inputs, not objects this build compiles. The shared display
            // object and its SYS 60 trampoline are staged beside the C runtime.
            for (const char* name : {"crt0.s", "fileio.s", "eh.s"}) {
                plan.runtime_inputs.push_back(
                    (paths.sysroot / "kr32" / "lib" / name).generic_string());
            }
            for (const char* name : {"display.kro", "display_call.s"}) {
                const fs::path display = paths.sysroot / "kr32" / "lib" / name;
                if (fs::exists(display)) {
                    plan.runtime_inputs.push_back(display.generic_string());
                }
            }
        } else if (options.target == "kr216") {
            for (const char* name :
                 {"crt0.s", "syscalls.s", "eh.s", "libc.c", "display.c"}) {
                const fs::path source = paths.sysroot / "kr216" / "lib" / name;
                const std::string stem = unique_name(
                    "runtime-" + fs::path(name).stem().generic_string(),
                    used_names);
                const fs::path object = runtime_directory / (stem + ".kro");
                const fs::path listing = runtime_directory / (stem + ".lst");
                add_compile_command(plan, prefix(settings.far_calls), source,
                                    object, listing,
                                    "runtime/" + std::string(name),
                                    options.listings);
                plan.runtime_inputs.push_back(object.generic_string());
            }
        } else {
            // kr232 compiles its startup and takes the installed packages.
            const fs::path source = paths.sysroot / "kr232" / "lib" / "crt0.s";
            const std::string stem = unique_name("runtime-crt0", used_names);
            const fs::path object = runtime_directory / (stem + ".kro");
            const fs::path listing = runtime_directory / (stem + ".lst");
            add_compile_command(plan, prefix(settings.far_calls), source, object,
                                listing, "runtime/crt0.s", options.listings);
            plan.runtime_inputs.push_back(object.generic_string());
        }
    } else {
        for (const std::string& unit : profile.runtime_units) {
            plan.runtime_inputs.push_back(
                resolve_path(root, unit).generic_string());
        }
    }

    // 2. Libraries in automatic mode, or the profile's explicit objects.
    if (profile.libraries == pm::AutoMode::Auto) {
        if (options.target == "kr32") {
            plan.library_inputs.push_back(
                (paths.sysroot / "kr32" / "lib" / "libkrcrt.kro")
                    .generic_string());
        } else if (options.target == "kr232") {
            for (const fs::path& package : kr232_packages(paths)) {
                plan.library_inputs.push_back(package.generic_string());
            }
        }
        // kr216's libc and display are runtime sources compiled above.
    } else {
        for (const std::string& object : profile.library_objects) {
            plan.library_inputs.push_back(
                resolve_path(root, object).generic_string());
        }
    }

    // 3. The user units, in document order (shared list, then target additions),
    // minus target exclusions. An assembly unit is assembled by krld, as the
    // single-source chain does.
    std::vector<std::string> units;
    const auto excluded = [&profile](const std::string& normalized) {
        for (const std::string& entry : profile.sources.exclude) {
            if (pm::normalize_relative_path(entry) == normalized) {
                return true;
            }
        }
        return false;
    };
    for (const std::string& source : project.sources) {
        const std::string normalized = pm::normalize_relative_path(source);
        if (!normalized.empty() && !excluded(normalized)) {
            units.push_back(normalized);
        }
    }
    for (const std::string& addition : profile.sources.add) {
        const std::string normalized = pm::normalize_relative_path(addition);
        if (normalized.empty()) {
            continue;
        }
        if (std::find(units.begin(), units.end(), normalized) == units.end()) {
            units.push_back(normalized);
        }
    }
    plan.units = units;

    for (const std::string& unit : units) {
        const fs::path source = resolve_path(root, unit);
        if (source.extension() == ".s") {
            plan.unit_inputs.push_back(source.generic_string());
            continue;
        }
        const std::string stem = unique_name(unit_stem(unit), used_names);
        const fs::path object = object_directory / (stem + ".kro");
        const fs::path listing = object_directory / (stem + ".lst");
        add_compile_command(plan, prefix(settings.far_calls), source, object,
                            listing, unit, options.listings);
        plan.unit_inputs.push_back(object.generic_string());
    }

    // 4. The link, in the plan's order: runtime/startup, then the manifest's
    // user units, then the libraries. Entry and base come from the profile or the
    // target's toolchain defaults.
    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + options.target);
    link.insert(link.end(), plan.runtime_inputs.begin(),
                plan.runtime_inputs.end());
    link.insert(link.end(), plan.unit_inputs.begin(), plan.unit_inputs.end());
    link.insert(link.end(), plan.library_inputs.begin(),
                plan.library_inputs.end());
    link.push_back("-o");
    link.push_back(plan.image.generic_string());
    link.push_back("--entry=" + (profile.entry.empty() ? std::string("_start")
                                                       : profile.entry));
    if (!profile.base.empty()) {
        link.push_back("--base=" + profile.base);
    }
    if (options.gc_sections.value_or(options.target == "kr216" ||
                                     options.target == "kr232")) {
        link.push_back("--gc-sections");
    }
    if (options.map) {
        link.push_back("--map=" + plan.map.generic_string());
    }
    if (!plan.source_root.empty()) {
        link.push_back("--source-root=" + plan.source_root);
    }
    plan.commands.push_back(ProjectCommand{"link", "", std::move(link)});
    add_artifact(plan.artifacts, "image", plan.image, "");
    if (options.map) {
        add_artifact(plan.artifacts, "map", plan.map, "");
    }
    plan.ok = true;
    return plan;
}

// --- External plan ---------------------------------------------------------

ProjectBuildPlan plan_external(const ToolchainPaths& paths,
                               const pm::Project& project,
                               const pm::ProjectLocation& location,
                               const ProjectBuildOptions& options) {
    ProjectBuildPlan plan;
    plan.target = options.target;
    plan.config = build_config(options);
    plan.location = location;
    const std::string root = location.root;

    append_diagnostics(plan.diagnostics, pm::validate_project(project, root));
    if (plan.diagnostics.has_errors()) {
        plan.error = "the project document is not valid";
        return plan;
    }
    if (!project.build.has_value()) {
        plan.error = "the project has no external build section";
        return plan;
    }
    if (!pm::is_target_id(options.target)) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget, "targets",
                                   "unknown target \"" + options.target + "\"");
        plan.error = "unknown target \"" + options.target + "\"";
        return plan;
    }
    if (!is_safe_config(plan.config)) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidValue, "config",
                                   "unsupported build config \"" + plan.config +
                                       "\"");
        plan.error = "unsupported build config \"" + plan.config + "\"";
        return plan;
    }
    if (project.targets.find(options.target) == project.targets.end()) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "targets." + options.target,
            "the project does not enable target \"" + options.target +
                "\" (enabled: " + enabled_targets_text(project) + ")");
        plan.error = "target \"" + options.target +
                     "\" is not enabled in the project (enabled: " +
                     enabled_targets_text(project) + ")";
        return plan;
    }
    const pm::BuildToolchain toolchain{paths.krc.generic_string(),
                                       paths.krld.generic_string(),
                                       paths.sysroot.generic_string()};
    const pm::CommandResult expanded =
        pm::expand_build_command(project.build->command, toolchain);
    append_diagnostics(plan.diagnostics, expanded.diagnostics);
    if (!expanded.ok || expanded.argv.empty()) {
        plan.error = "the external build command is not valid";
        return plan;
    }
    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(project) + "/" + options.target + "/" +
                  plan.config));
    plan.image = resolve_path(root, project.build->image);
    plan.external = true;
    plan.requires_confirmation = !options.external_command_confirmed;
    plan.commands.push_back(ProjectCommand{"external", "", expanded.argv});
    add_artifact(plan.artifacts, "image", plan.image, "");
    plan.ok = true;
    return plan;
}

// --- Execution -------------------------------------------------------------

// Checks every compile input the plan names, so a missing source or an
// uninstalled staged runtime is reported as that file rather than as a tool
// failure. The link's runtime and library inputs are checked after the compiles
// have written the objects this build produces.
bool check_compile_inputs(const ProjectBuildPlan& plan, const std::string& root,
                          std::string& error) {
    std::error_code code;
    for (const std::string& unit : plan.units) {
        if (!fs::exists(resolve_path(root, unit), code) || code) {
            error = "source unit \"" + unit + "\" does not exist under " + root;
            return false;
        }
    }
    for (const std::string& source : plan.compile_sources) {
        if (!fs::exists(fs::path(source), code) || code) {
            error = "compile input is not installed at " + source;
            return false;
        }
    }
    return true;
}

bool check_link_inputs(const ProjectBuildPlan& plan, std::string& error) {
    std::error_code code;
    for (const std::string& input : plan.runtime_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "the runtime is not installed at " + input;
            return false;
        }
    }
    for (const std::string& input : plan.library_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "a library object is not installed at " + input;
            return false;
        }
    }
    return true;
}

// Runs only the compile commands whose cache decision is a miss. `reuse` is
// aligned with the plan's compile commands in order; an empty vector compiles
// everything (the cache disabled / non-native paths).
bool execute_compiles(const ProjectBuildPlan& plan,
                      const std::vector<bool>& reuse,
                      std::vector<std::vector<std::string>>& executed,
                      std::string& log, std::string& error,
                      const std::function<void(std::string_view)>& progress) {
    const fs::path root(plan.location.root);
    std::size_t index = 0;
    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "compile") {
            continue;
        }
        const bool cached = index < reuse.size() && reuse[index];
        ++index;
        if (cached) {
            continue;
        }
        if (progress) {
            progress("compiling " + command.unit + "\n");
        }
        std::string failure;
        if (!run_command(command.argv, root, executed, log, failure, progress)) {
            error = "krc failed to compile \"" + command.unit + "\"";
            if (!failure.empty()) {
                error += " (" + failure + ")";
            }
            return false;
        }
    }
    return true;
}

bool execute_link(const ProjectBuildPlan& plan,
                  std::vector<std::vector<std::string>>& executed,
                  std::string& log, std::string& error,
                  const std::function<void(std::string_view)>& progress) {
    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "link") {
            continue;
        }
        // The package-runtime link is a probe: if it fails, the builder retries
        // with the full runtime. Show the command live, but hold its output until
        // it succeeds, so a transient undefined-symbol probe does not flash a
        // failure in the BUILD LOG before the successful retry replaces it.
        if (progress) {
            progress("linking " + plan.image.filename().generic_string() + "\n");
            progress("> " + display_command(command.argv) + "\n");
        }
        const std::size_t log_start = log.size();
        if (!run_command(command.argv, fs::path(plan.location.root), executed,
                         log, error)) {
            return false;
        }
        if (progress && log.size() > log_start) {
            progress(std::string_view(log).substr(log_start));
        }
        return true;
    }
    error = "the plan has no link command";
    return false;
}

// The kr232 sysroot stages its long runtime beside the packages. A program that
// uses malloc, printf or stdio leaves symbols unresolved against the package-only
// link; retry with the staged full runtime and wide calls, exactly as the
// single-source chain does. Returns true only when the retry writes the image.
bool retry_kr232_full_runtime(const ToolchainPaths& paths,
                              const pm::Project& project,
                              const pm::ProjectLocation& location,
                              const ProjectBuildOptions& options,
                              const ProjectBuildPlan& plan,
                              std::vector<std::vector<std::string>>& executed,
                              std::vector<ProjectArtifact>& artifacts,
                              std::string& log, std::string& retry_error) {
    retry_error.clear();
    if (plan.target != "kr232") {
        return false;
    }
    const auto profile_it = project.targets.find(plan.target);
    if (profile_it == project.targets.end() ||
        profile_it->second.runtime != pm::AutoMode::Auto) {
        return false;
    }
    const NativeSettings settings =
        native_settings(location, options, profile_it->second);
    const fs::path runtime_directory = plan.build_directory / "runtime";
    const fs::path full_runtime = paths.sysroot / "kr232" / "lib" / "debug-runtime";
    if (!fs::exists(full_runtime)) {
        retry_error = "the toolchain prefix is missing the staged full runtime at " +
                      full_runtime.generic_string() +
                      "; refresh the toolchain prefix for the full-runtime fallback";
        return false;
    }
    std::error_code code;
    fs::create_directories(runtime_directory, code);
    if (code) {
        retry_error = "cannot create " + runtime_directory.generic_string();
        return false;
    }

    const auto compile = [&](const fs::path& source, bool far_calls,
                             const std::string& unit) {
        const fs::path object = runtime_directory / ("debug-" + unit + ".kro");
        std::vector<std::string> argv =
            compile_prefix(paths, plan.target, settings.optimization,
                           profile_it->second.defines, settings.include_paths,
                           far_calls);
        append_compile_arguments(argv, source, object);
        if (options.progress) {
            options.progress("compiling " + unit + "\n");
        }
        std::string failure;
        if (!run_command(argv, fs::path(location.root), executed, log,
                         failure, options.progress)) {
            retry_error = "runtime compile " + source.generic_string() + ": " +
                          failure;
            return fs::path{};
        }
        add_artifact(artifacts, "object", object, "runtime/" + unit);
        return object;
    };
    const pm::TargetProfile& profile = profile_it->second;
    // Append the link tail shared by the fileio-only retry and the full-runtime
    // retry. The initial plan's image, entry, base, GC choice, map and
    // source-root are the same; only the objects before them change.
    const auto append_link_tail = [&](std::vector<std::string>& argv) {
        argv.push_back("-o");
        argv.push_back(plan.image.generic_string());
        argv.push_back("--entry=" + (profile.entry.empty() ? std::string("_start")
                                                           : profile.entry));
        if (!profile.base.empty()) {
            argv.push_back("--base=" + profile.base);
        }
        if (options.gc_sections.value_or(options.target == "kr216" ||
                                         options.target == "kr232")) {
            argv.push_back("--gc-sections");
        }
        if (!plan.map.empty()) {
            argv.push_back("--map=" + plan.map.generic_string());
        }
        if (!plan.source_root.empty()) {
            argv.push_back("--source-root=" + plan.source_root);
        }
    };

    // `putchar` and `exit` live in fileio_full.s, not libc_full.c. Try a
    // fileio-only link with the already-compiled narrow objects first: a
    // putchar-only program then loads ~238 B (with GC) instead of ~60 KB. The
    // failed attempt is an internal probe, so its log is kept out of the build
    // log; the full fallback below still owns the visible retry log.
    const fs::path fileio_source = full_runtime / "fileio_full.s";
    if (!fs::exists(fileio_source)) {
        retry_error = "the staged full runtime is missing " +
                      fileio_source.generic_string();
        return false;
    }
    const fs::path fileio_object = compile(fileio_source, true, "fileio_full");
    if (fileio_object.empty()) {
        return false;
    }
    {
        std::vector<std::string> fileio_link;
        fileio_link.push_back(paths.krld.generic_string());
        fileio_link.push_back("--target=" + plan.target);
        fileio_link.insert(fileio_link.end(), plan.runtime_inputs.begin(),
                           plan.runtime_inputs.end());
        fileio_link.push_back(fileio_object.generic_string());
        fileio_link.insert(fileio_link.end(), plan.unit_inputs.begin(),
                           plan.unit_inputs.end());
        fileio_link.insert(fileio_link.end(), plan.library_inputs.begin(),
                           plan.library_inputs.end());
        append_link_tail(fileio_link);
        std::string fileio_log;
        std::string fileio_failure;
        if (run_command(fileio_link, fs::path(location.root), executed,
                        fileio_log, fileio_failure, options.progress)) {
            log += fileio_log;
            std::error_code fileio_code;
            return fs::exists(plan.image, fileio_code) && !fileio_code;
        }
    }

    // The sysroot's packages are narrow objects. A full far-call image can put
    // package-internal calls (cons_putc -> __kr232_syscall6) out of rel16 range,
    // so the full fallback requires the far-call package copies staged beside
    // the runtime sources. The fileio-only probe above keeps the narrow packages
    // and succeeds without them; manual library_inputs are the caller's own
    // objects and stay untouched.
    std::vector<std::string> fallback_libraries = plan.library_inputs;
    if (profile.libraries == pm::AutoMode::Auto) {
        const auto far_packages = kr232_far_packages(paths);
        if (far_packages.empty()) {
            retry_error = "the toolchain prefix is missing the staged KR232 far-call packages at " +
                          (full_runtime / "far").generic_string() +
                          "; refresh the toolchain prefix for the full-runtime fallback";
            return false;
        }
        fallback_libraries.clear();
        for (const fs::path& package : far_packages) {
            fallback_libraries.push_back(package.generic_string());
        }
    }

    std::vector<std::string> full_objects;
    for (const auto& [name, far_calls] : std::vector<std::pair<const char*, bool>>{
             {"libc_full.c", true}, {"eh.s", false}}) {
        const fs::path source = full_runtime / name;
        if (!fs::exists(source)) {
            retry_error = "the staged full runtime is missing " +
                          source.generic_string();
            return false;
        }
        const std::string unit = fs::path(name).stem().generic_string();
        const fs::path object = compile(source, far_calls, unit);
        if (object.empty()) {
            return false;
        }
        full_objects.push_back(object.generic_string());
    }
    full_objects.insert(full_objects.begin() + 1, fileio_object.generic_string());
    // The initial plan compiled crt0 with the profile's far-calls setting. The
    // full-runtime image is larger, so recompile crt0 wide as well instead of
    // reusing the narrow startup object.
    std::vector<std::string> retry_runtime = plan.runtime_inputs;
    const fs::path crt0_source = full_runtime.parent_path() / "crt0.s";
    if (fs::exists(crt0_source)) {
        const fs::path crt0_object = compile(crt0_source, true, "crt0");
        if (crt0_object.empty()) {
            return false;
        }
        for (std::string& input : retry_runtime) {
            if (fs::path(input).filename() == "runtime-crt0.kro") {
                input = crt0_object.generic_string();
            }
        }
    }
    // Recompile the program units with wide calls: the full runtime makes the
    // image exceed a short call range, as the single-source chain found.
    std::vector<std::string> wide_units;
    for (const std::string& unit : plan.units) {
        const fs::path source = resolve_path(location.root, unit);
        if (source.extension() == ".s") {
            wide_units.push_back(source.generic_string());
            continue;
        }
        const fs::path object = [&]() {
            for (const ProjectArtifact& artifact : plan.artifacts) {
                if (artifact.kind == "object" && artifact.unit == unit) {
                    return fs::path(artifact.path);
                }
            }
            return fs::path{};
        }();
        if (object.empty()) {
            continue;
        }
        std::vector<std::string> argv =
            compile_prefix(paths, plan.target, settings.optimization,
                           profile_it->second.defines, settings.include_paths,
                           true);
        append_compile_arguments(argv, source, object);
        if (options.progress) {
            options.progress("compiling " + unit + "\n");
        }
        std::string failure;
        if (!run_command(argv, fs::path(location.root), executed, log,
                         failure, options.progress)) {
            retry_error = "wide compile " + source.generic_string() + ": " +
                          failure;
            return false;
        }
        wide_units.push_back(object.generic_string());
    }

    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + plan.target);
    link.insert(link.end(), retry_runtime.begin(), retry_runtime.end());
    link.insert(link.end(), full_objects.begin(), full_objects.end());
    link.insert(link.end(), wide_units.begin(), wide_units.end());
    link.insert(link.end(), fallback_libraries.begin(),
                fallback_libraries.end());
    append_link_tail(link);
    if (options.progress) {
        options.progress("linking " + plan.image.filename().generic_string() +
                         "\n");
    }
    std::string failure;
    if (!run_command(link, fs::path(location.root), executed, log, failure,
                     options.progress)) {
        retry_error = "retry link: " + failure;
        return false;
    }
    return fs::exists(plan.image, code) && !code;
}

} // namespace

std::string project_object_cache_key(const ProjectObjectCacheKey& key) {
    StableHash hash;
    hash.add(kObjectCacheKeyFormat);
    hash.add(key.target);
    hash.add(key.config);
    hash.add(key.source_digest);
    hash.add(key.include_digest);
    hash.add(key.runtime_digest);
    hash.add(key.toolchain_digest);
    hash.add(std::to_string(key.compile_argv.size()));
    for (const std::string& argument : key.compile_argv) {
        hash.add(argument);
    }
    return hash.hex();
}

ProjectLoad load_project(std::string_view root_or_file,
                         const std::filesystem::path& working_directory) {
    ProjectLoad result;
    std::string request(root_or_file);
    if (request.empty()) {
        std::error_code code;
        const fs::path directory = working_directory.empty()
                                       ? fs::current_path(code)
                                       : working_directory;
        if (code) {
            result.diagnostics.add_error(
                pm::DiagnosticCode::RootNotFound, "",
                "cannot resolve the working directory");
            return result;
        }
        request = directory.generic_string();
    }
    pm::LoadResult loaded = pm::load_project(request);
    result.ok = loaded.ok;
    result.location = std::move(loaded.location);
    result.project = std::move(loaded.project);
    result.diagnostics = std::move(loaded.diagnostics);
    return result;
}

ProjectBuilder::ProjectBuilder(ToolchainPaths paths)
    : paths_(absolute_toolchain(std::move(paths))) {}

ProjectBuildPlan ProjectBuilder::plan(const pm::Project& project,
                                      const pm::ProjectLocation& location,
                                      const ProjectBuildOptions& options,
                                      ProjectBuildMode mode) const {
    const bool external = mode == ProjectBuildMode::External ||
                          (mode == ProjectBuildMode::Auto &&
                           project.build.has_value());
    if (external) {
        return plan_external(paths_, project, location, options);
    }
    return plan_native(paths_, project, location, options);
}

ProjectBuildPlan ProjectBuilder::plan(
    std::string_view root_or_file, const ProjectBuildOptions& options,
    ProjectBuildMode mode, const std::filesystem::path& working_directory) const {
    const ProjectLoad loaded = load_project(root_or_file, working_directory);
    if (!loaded.ok) {
        ProjectBuildPlan plan;
        plan.target = options.target;
        plan.config = build_config(options);
        plan.diagnostics = loaded.diagnostics;
        plan.error = first_error(loaded.diagnostics);
        if (plan.error.empty()) {
            plan.error = "cannot load the project";
        }
        return plan;
    }
    return plan(loaded.project, loaded.location, options, mode);
}

ProjectBuildResult ProjectBuilder::build(const pm::Project& project,
                                         const pm::ProjectLocation& location,
                                         const ProjectBuildOptions& options,
                                         ProjectBuildMode mode) const {
    ProjectBuildResult result;
    result.plan = plan(project, location, options, mode);
    result.image = result.plan.image;
    result.artifacts = result.plan.artifacts;
    if (!result.plan.ok) {
        result.error = result.plan.error;
        if (result.error.empty()) {
            result.error = first_error(result.plan.diagnostics);
        }
        return result;
    }
    const fs::path root(location.root);
    if (result.plan.external) {
        if (!options.external_command_confirmed) {
            result.error =
                "the external build command is not confirmed; show " +
                display_command(result.plan.commands.front().argv) +
                " to the user and confirm before running it";
            return result;
        }
        std::string failure;
        if (!run_command(result.plan.commands.front().argv, root,
                         result.commands, result.log, failure,
                         options.progress)) {
            result.error = "the external build command failed: " + failure;
            return result;
        }
        std::error_code code;
        if (!fs::exists(result.plan.image, code) || code) {
            result.error = "the external build command did not write " +
                           result.plan.image.generic_string();
            return result;
        }
        result.ok = true;
        return result;
    }

    if (!check_compile_inputs(result.plan, location.root, result.error)) {
        return result;
    }
    std::error_code code;
    fs::create_directories(result.plan.build_directory / "obj", code);
    if (code) {
        result.error = "cannot create the build directory " +
                       (result.plan.build_directory / "obj").generic_string();
        return result;
    }
    code.clear();
    fs::create_directories(result.plan.build_directory / "runtime", code);
    if (code) {
        result.error = "cannot create the build directory " +
                       (result.plan.build_directory / "runtime")
                           .generic_string();
        return result;
    }

    // The conservative object cache: plan every compile's decision before running
    // any, then run only the misses.
    ObjectCachePlan cached;
    if (options.cache) {
        cached = plan_object_cache(paths_, result.plan);
        result.cache = cached.report;
    }
    if (!execute_compiles(result.plan, cached.reuse, result.commands,
                          result.log, result.error, options.progress)) {
        return result;
    }
    if (options.cache) {
        store_object_cache(result.plan, cached.units);
    } else {
        // A forced rebuild must not leave a manifest that describes the objects
        // the previous build wrote.
        result.cache.enabled = false;
        drop_object_cache_manifest(result.plan.build_directory);
    }
    if (!check_link_inputs(result.plan, result.error)) {
        return result;
    }
    const std::size_t link_log_start = result.log.size();
    if (!execute_link(result.plan, result.commands, result.log, result.error,
                      options.progress)) {
        const std::string original_error = result.error;
        // The minimal kr232 package runtime may lack a libc symbol the program
        // needs (strcpy is the common case). The full-runtime retry below is an
        // internal fallback; its successful link is the build's result, so do
        // not leave the failed probe in the user-visible BUILD log.
        const std::size_t failed_probe_log_end = result.log.size();
        result.artifacts = result.plan.artifacts;
        // The kr232 retry recompiles the planned units with wide calls, so the
        // objects no longer match a manifest's narrow-call keys. Discard it before
        // any overwrite can happen.
        drop_object_cache_manifest(result.plan.build_directory);
        result.cache.manifest_found = false;
        result.cache.manifest_valid = false;
        result.cache.manifest_discarded = true;
        std::string retry_error;
        if (!retry_kr232_full_runtime(paths_, project, location, options,
                                      result.plan, result.commands,
                                      result.artifacts, result.log,
                                      retry_error)) {
            result.error = original_error;
            if (!retry_error.empty()) {
                result.error += "\nfull-runtime retry failed: " + retry_error;
            }
            return result;
        }
        if (failed_probe_log_end >= link_log_start) {
            result.log.erase(link_log_start, failed_probe_log_end - link_log_start);
        }
        // The retry wrote the image; the first link's failure is history.
        result.error.clear();
    }
    code.clear();
    if (!fs::exists(result.plan.image, code) || code) {
        result.error = "the build did not write " +
                       result.plan.image.generic_string();
        return result;
    }
    if (options.map && !result.plan.map.empty() &&
        (!fs::exists(result.plan.map, code) || code)) {
        result.error =
            "the link did not write the map " + result.plan.map.generic_string();
        return result;
    }
    result.ok = true;
    return result;
}

ProjectBuildResult ProjectBuilder::build(
    std::string_view root_or_file, const ProjectBuildOptions& options,
    ProjectBuildMode mode, const std::filesystem::path& working_directory) const {
    const ProjectLoad loaded = load_project(root_or_file, working_directory);
    if (!loaded.ok) {
        ProjectBuildResult result;
        result.plan.target = options.target;
        result.plan.config = build_config(options);
        result.plan.diagnostics = loaded.diagnostics;
        result.error = first_error(loaded.diagnostics);
        if (result.error.empty()) {
            result.error = "cannot load the project";
        }
        return result;
    }
    return build(loaded.project, loaded.location, options, mode);
}

ProjectCleanResult ProjectBuilder::clean(
    const pm::Project& project, const pm::ProjectLocation& location,
    const ProjectBuildOptions& options) const {
    ProjectCleanResult result;
    result.target = options.target;
    result.config = build_config(options);
    if (location.root.empty()) {
        result.error = "the project root is empty";
        return result;
    }
    if (!pm::is_target_id(options.target)) {
        result.error = "unknown target \"" + options.target + "\"";
        return result;
    }
    if (!is_safe_config(result.config)) {
        result.error =
            "unsupported build config \"" + result.config + "\"";
        return result;
    }
    const std::string relative = build_directory_relative(project, options);
    const std::string normalized = pm::normalize_relative_path(relative);
    if (normalized.empty() || normalized == ".." ||
        normalized.rfind("../", 0) == 0 ||
        !pm::path_is_inside_root(location.root, relative)) {
        result.error = "refusing to clean \"" + relative +
                       "\": it is outside the project root";
        return result;
    }
    const fs::path directory = resolve_path(location.root, normalized);
    if (directory.lexically_normal() ==
        fs::path(location.root).lexically_normal()) {
        result.error = "refusing to clean the project root";
        return result;
    }
    result.build_directory = directory;
    std::error_code code;
    const bool existed = fs::is_directory(directory, code) && !code;
    fs::remove_all(directory, code);
    if (code) {
        result.error = "cannot clean " + directory.generic_string();
        return result;
    }
    std::error_code verify_code;
    if (fs::exists(directory, verify_code) && !verify_code) {
        result.error = "cannot clean " + directory.generic_string();
        return result;
    }
    result.removed = existed;
    result.ok = true;
    return result;
}

ProjectCleanResult ProjectBuilder::clean(
    std::string_view root_or_file, const ProjectBuildOptions& options,
    const std::filesystem::path& working_directory) const {
    const ProjectLoad loaded = load_project(root_or_file, working_directory);
    if (!loaded.ok) {
        ProjectCleanResult result;
        result.target = options.target;
        result.config = build_config(options);
        result.error = first_error(loaded.diagnostics);
        if (result.error.empty()) {
            result.error = "cannot load the project";
        }
        return result;
    }
    return clean(loaded.project, loaded.location, options);
}

} // namespace krdbg::host
