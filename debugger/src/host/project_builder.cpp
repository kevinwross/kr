#include "project_builder.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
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

#include "catalog_build.h"
#include "process.h"

namespace krdbg::host {
namespace {

namespace fs = std::filesystem;
namespace pm = krdbg::project;
using catalog_build::catalog_unit_compiles;
using catalog_build::catalog_layer_paths;
using catalog_build::first_catalog_error;
using catalog_build::item_link_settings;
using catalog_build::LinkSettings;
using catalog_build::unit_far_calls;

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
    paths.user_config_directory =
        absolute_or_unchanged(paths.user_config_directory);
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

// The compile prefix the plan and the runtime fallback retry share. The argv is
// a vector from the first element on; nothing here builds a shell line.
std::vector<std::string> compile_prefix(
    const ToolchainPaths& paths, const std::string& target,
    const std::string& optimization, const std::vector<std::string>& defines,
    const std::vector<std::string>& include_paths, bool far_calls,
    const std::vector<std::string>& compile_flags = {}) {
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
    prefix.insert(prefix.end(), compile_flags.begin(), compile_flags.end());
    return prefix;
}

void append_compile_arguments(std::vector<std::string>& argv,
                              const fs::path& source, const fs::path& object) {
    argv.push_back("-c");
    argv.push_back(source.generic_string());
    argv.push_back("-o");
    argv.push_back(object.generic_string());
}

// A compiler input path that is safe and stable for debug records. Commands run
// with the project root as their working directory: a project-relative ../ path
// is passed as written so KDBG records the same portable spelling, while an
// absolute path (another drive) stays absolute. In-root inputs keep the
// existing absolute form, which --source-root rewrites to a relative record.
std::string compile_path_argument(std::string_view root, std::string_view path) {
    const std::string normalized = pm::normalize_relative_path(path);
    if (pm::is_absolute_path(path)) {
        return pm::resolve_relative_path(root, path);
    }
    if (normalized == ".." ||
        (normalized.size() >= 3 && normalized.substr(0, 3) == "../")) {
        return normalized;
    }
    return pm::resolve_relative_path(root, normalized);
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
    // The target catalogs and every asset they name live beside the sysroot
    // (<prefix>/share/krc/targets). Their identity participates so a changed
    // catalog entry or runtime asset invalidates cached objects even when the
    // compiled source text and the sysroot tree are unchanged.
    const fs::path targets = paths.sysroot.parent_path() / "targets";
    hash.add("targets:" + targets.generic_string());
    hash.add(directory_tree_identity(targets));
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
    add_inputs(plan.custom_object_inputs);
    add_inputs(plan.kernel_inputs);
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

// --- Catalog resolution ----------------------------------------------------

// The result of resolving a project's target catalog and validating the project
// against it. `project` is the effective model: catalog defaults are applied to
// a copy, so a caller may pass a draft with omitted selection groups.
struct CatalogContext {
    bool ok = false;
    TargetCatalog catalog;
    pm::Project project;
    pm::Diagnostics diagnostics;
    std::string error;
};

CatalogContext resolve_catalog(const ToolchainPaths& paths,
                               const pm::Project& project,
                               std::string_view target, std::string_view root) {
    CatalogContext context;
    const std::string catalog_path = target_catalog_path_from_sysroot(
        paths.sysroot.generic_string(), target);
    const TargetCatalogLayerPaths layers = catalog_layer_paths(
        paths.sysroot.generic_string(),
        paths.user_config_directory.generic_string(), root, target);
    TargetCatalogLayeredLoadResult loaded = load_target_catalog_layers(layers);
    if (!loaded.ok) {
        const std::string detail =
            first_catalog_error(loaded.diagnostics, catalog_path);
        std::string message = "the target catalog for \"" +
                              std::string(target) + "\" is not installed at " +
                              catalog_path +
                              "; new v2 projects for this target are unavailable";
        if (!detail.empty()) {
            message += " (" + detail + ")";
        }
        context.diagnostics.add_error(pm::DiagnosticCode::UnreadableFile,
                                      "catalog", message);
        context.error = message;
        return context;
    }
    context.catalog = std::move(loaded.catalog);
    context.project = project;
    append_diagnostics(
        context.diagnostics,
        pm::apply_catalog_defaults(context.project, context.catalog));
    append_diagnostics(
        context.diagnostics,
        pm::validate_project(context.project, context.catalog, root));
    if (context.diagnostics.has_errors()) {
        context.error = "the project document is not valid";
        return context;
    }
    context.ok = true;
    return context;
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

// Checks the build target/config before any catalog or toolchain work. The v2
// document has one target; `options.target` may be empty to use it, or must name
// the same target.
bool prepare_target(ProjectBuildPlan& plan, const pm::Project& project,
                    const ProjectBuildOptions& options) {
    const std::string target =
        options.target.empty() ? project.target : options.target;
    plan.target = target;
    plan.config = build_config(options);
    if (project.target.empty()) {
        plan.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget, "target",
                                   "the project has no target");
        plan.error = "the project has no target";
        return false;
    }
    if (!pm::is_target_id(project.target)) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "target",
            "unknown target \"" + project.target + "\"");
        plan.error = "unknown target \"" + project.target + "\"";
        return false;
    }
    if (!pm::is_target_id(target)) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidTarget, "target",
            "unknown target \"" + target + "\"");
        plan.error = "unknown target \"" + target + "\"";
        return false;
    }
    if (target != project.target) {
        const std::string message = "the project target \"" + project.target +
                                    "\" does not match the build target \"" +
                                    target + "\"";
        plan.diagnostics.add_error(pm::DiagnosticCode::TargetMismatch, "target",
                                   message);
        plan.error = message;
        return false;
    }
    if (!is_safe_config(plan.config)) {
        plan.diagnostics.add_error(
            pm::DiagnosticCode::InvalidValue, "config",
            "unsupported build config \"" + plan.config + "\"");
        plan.error = "unsupported build config \"" + plan.config + "\"";
        return false;
    }
    return true;
}

// The values shared by every compile command in one plan (or one fallback
// retry). `project` is the effective model with catalog defaults applied.
struct CompileContext {
    const ToolchainPaths& paths;
    const pm::Project& project;
    const ProjectBuildOptions& options;
    CompileContext(const ToolchainPaths& toolchain,
                   const pm::Project& model,
                   const ProjectBuildOptions& build_options)
        : paths(toolchain), project(model), options(build_options) {}
    std::string target;
    bool listings = false;
    std::vector<std::string> includes;
    std::string root;
    bool record_absolute_paths = false;
};

std::vector<std::string> prefix_for(
    const CompileContext& context, bool far_calls,
    const std::vector<std::string>& flags = {}) {
    std::vector<std::string> extra = flags;
    if (context.record_absolute_paths) {
        extra.push_back("--record-absolute-paths");
    }
    return compile_prefix(context.paths, context.target,
                          context.project.optimization, context.project.defines,
                          context.includes, far_calls, extra);
}

// A catalog item can carry user-mode replacement units (the kr232 user display
// trampoline and the Standard/Full user runtimes). The normal units stay the
// kernel-mode choice.
const std::vector<TargetCatalogUnit>& selected_units(
    const TargetCatalogItem& item, bool user_mode) {
    if (user_mode && !item.user_units.empty()) {
        return item.user_units;
    }
    return item.units;
}

bool project_uses_user_runtime(const TargetCatalog& catalog,
                               const pm::Project& project) {
    const TargetCatalogGroup* user_group = catalog.find_group("user_runtime");
    if (user_group == nullptr ||
        project.selections.for_group("user_runtime").empty()) {
        return false;
    }
    for (const TargetCatalogGroup& group : catalog.groups) {
        if (group.section == "boot" &&
            !project.selections.for_group(group.id).empty()) {
            return true;
        }
    }
    return false;
}

// Adds one catalog item's units to `inputs` in item order, compiling the source
// units that need krc. `object_directory` is where their objects/listings go
// (runtime/ for runtime and library items, kernel/obj for the boot item).
void add_catalog_item_inputs(ProjectBuildPlan& plan,
                             const CompileContext& compile,
                             const TargetCatalog& catalog,
                             const TargetCatalogItem& item,
                             const fs::path& object_directory,
                             const std::string& stem_prefix,
                             std::set<std::string>& used_names,
                             std::vector<std::string>& inputs,
                             bool user_mode = false) {
    for (const TargetCatalogUnit& unit : selected_units(item, user_mode)) {
        const std::string asset = catalog.asset_path(unit);
        const bool far_calls =
            unit_far_calls(compile.project.far_calls, item, unit);
        if (!catalog_unit_compiles(unit, far_calls)) {
            inputs.push_back(asset);
            continue;
        }
        const std::string stem = unique_name(
            stem_prefix + fs::path(unit.path).stem().generic_string(),
            used_names);
        const fs::path object = object_directory / (stem + ".kro");
        const fs::path listing = object_directory / (stem + ".lst");
        add_compile_command(plan,
                            prefix_for(compile, far_calls, unit.compile_flags),
                            fs::path(asset), object, listing, unit.path,
                            compile.listings);
        inputs.push_back(object.generic_string());
    }
}

// The program link: the project's entry/base, then the selected runtime item's
// non-empty override. The default entry is `_start`.
LinkSettings program_link_settings(
    const pm::Project& project,
    const std::vector<const TargetCatalogItem*>& runtime_items) {
    LinkSettings settings;
    settings.entry =
        project.entry.empty() ? std::string("_start") : project.entry;
    settings.base = project.base;
    for (const TargetCatalogItem* item : runtime_items) {
        const LinkSettings override = item_link_settings(*item);
        if (!override.entry.empty()) {
            settings.entry = override.entry;
        }
        if (!override.base.empty()) {
            settings.base = override.base;
        }
    }
    return settings;
}

// A kr232 user image must be based at the start of the target's user RAM region
// (0x08000000) for a kernel pair to be loadable. The catalog describes that
// region; a boot-kernel project that leaves `base` empty gets the region start
// as the program link base. An explicit project base or runtime item override
// wins, and the kernel link never inherits it.
std::string user_memory_base(const TargetCatalog& catalog) {
    for (const TargetMemoryRegion& region : catalog.memory_regions) {
        if (region.kind != TargetMemoryRegionKind::User) {
            continue;
        }
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "0x%08llx",
                      static_cast<unsigned long long>(region.start));
        return buffer;
    }
    return {};
}

// A kernel's entry/base come from its boot item (and its units), never from the
// program's base: a user base would turn the kernel container into a user image.
LinkSettings kernel_link_settings(const TargetCatalogItem& item) {
    LinkSettings settings = item_link_settings(item);
    if (settings.entry.empty()) {
        settings.entry = "_start";
    }
    return settings;
}

void append_link_tail(std::vector<std::string>& argv,
                      const ProjectBuildOptions& options,
                      const std::string& target, const fs::path& image,
                      const fs::path& map, const LinkSettings& settings,
                      const std::string& source_root) {
    argv.push_back("-o");
    argv.push_back(image.generic_string());
    argv.push_back("--entry=" + settings.entry);
    if (!settings.base.empty()) {
        argv.push_back("--base=" + settings.base);
    }
    if (options.gc_sections.value_or(target == "kr216" ||
                                     target == "kr232")) {
        argv.push_back("--gc-sections");
    }
    if (!map.empty()) {
        argv.push_back("--map=" + map.generic_string());
    }
    if (!source_root.empty()) {
        argv.push_back("--source-root=" + source_root);
    }
}

ProjectBuildPlan plan_native(const ToolchainPaths& paths,
                             const pm::Project& project,
                             const pm::ProjectLocation& location,
                             const ProjectBuildOptions& options) {
    ProjectBuildPlan plan;
    plan.location = location;
    if (!prepare_target(plan, project, options)) {
        return plan;
    }
    const std::string target = plan.target;
    const std::string root = location.root;
    if (paths.krc.empty() || paths.krld.empty() || paths.sysroot.empty()) {
        plan.error =
            "the toolchain is not discovered (krc, krld and the sysroot are "
            "required for a native build)";
        return plan;
    }
    CatalogContext resolved = resolve_catalog(paths, project, target, root);
    append_diagnostics(plan.diagnostics, resolved.diagnostics);
    if (!resolved.ok) {
        plan.error = resolved.error;
        return plan;
    }
    const TargetCatalog& catalog = resolved.catalog;
    const pm::Project& effective = resolved.project;

    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(effective) + "/" + target + "/" +
                  plan.config));
    const fs::path object_directory = plan.build_directory / "obj";
    const fs::path runtime_directory = plan.build_directory / "runtime";
    const std::string output = pm::resolve_output(effective, root);
    if (output.empty()) {
        plan.error = "the project does not resolve an output for target \"" +
                     target + "\"";
        return plan;
    }
    plan.image = fs::path(pm::resolve_relative_path(root, output));
    if (options.map) {
        plan.map = fs::path(plan.image.generic_string() + ".map");
    }
    plan.source_root = options.source_root.empty() ? root : options.source_root;

    CompileContext compile(paths, effective, options);
    compile.target = target;
    compile.listings = options.listings.value_or(effective.listings);
    compile.root = root;
    compile.record_absolute_paths = !effective.external.empty();
    for (const std::string& include : effective.include_paths) {
        compile.includes.push_back(compile_path_argument(root, include));
    }

    // Resolve the selected catalog items in catalog order: runtime items first,
    // library items in their selection order, then a boot item. The catalog and
    // selections were validated, so every selected id resolves.
    std::vector<const TargetCatalogItem*> runtime_items;
    std::vector<const TargetCatalogItem*> user_runtime_items;
    std::vector<const TargetCatalogItem*> library_items;
    std::vector<const TargetCatalogItem*> boot_items;
    std::string boot_group;
    for (const TargetCatalogGroup& group : catalog.groups) {
        const std::vector<std::string> ids =
            effective.selections.for_group(group.id);
        for (const std::string& id : ids) {
            const TargetCatalogItem* item = group.find_item(id);
            if (item == nullptr) {
                continue;
            }
            if (group.id == "runtime") {
                runtime_items.push_back(item);
            } else if (group.id == "user_runtime") {
                user_runtime_items.push_back(item);
            } else if (group.section == "boot") {
                if (!boot_items.empty()) {
                    const std::string message =
                        "at most one boot item can be selected; \"" + id +
                        "\" would build a second kernel";
                    plan.diagnostics.add_error(
                        pm::DiagnosticCode::InvalidSelection,
                        "selections." + group.id, message);
                    plan.error = message;
                    return plan;
                }
                boot_items.push_back(item);
                boot_group = group.id;
            } else {
                library_items.push_back(item);
            }
        }
    }
    if (!runtime_items.empty()) {
        plan.runtime_item = runtime_items.front()->id;
    }
    const bool user_mode =
        !user_runtime_items.empty() && !boot_items.empty();
    for (const TargetCatalogItem* item : library_items) {
        plan.library_items.push_back(item->id);
    }

    std::set<std::string> used_names;

    // 1. Runtime item units (the startup is part of the item).
    for (const TargetCatalogItem* item : runtime_items) {
        add_catalog_item_inputs(plan, compile, catalog, *item,
                                runtime_directory, "runtime-", used_names,
                                plan.runtime_inputs, user_mode);
    }

    // 2. User sources in document order. A `.s` project source is assembled by
    // krld as a direct link input, as it always was.
    for (const std::string& source : effective.sources) {
        const std::string unit =
            pm::is_absolute_path(source)
                ? pm::resolve_relative_path(root, source)
                : pm::normalize_relative_path(source);
        if (!unit.empty()) {
            plan.units.push_back(unit);
        }
    }
    for (const std::string& unit : plan.units) {
        const fs::path source = resolve_path(root, unit);
        const fs::path compile_source = fs::path(compile_path_argument(root, unit));
        if (source.extension() == ".s") {
            plan.unit_inputs.push_back(compile_source.generic_string());
            continue;
        }
        const std::string stem = unique_name(unit_stem(unit), used_names);
        const fs::path object = object_directory / (stem + ".kro");
        const fs::path listing = object_directory / (stem + ".lst");
        add_compile_command(plan, prefix_for(compile, effective.far_calls),
                            compile_source, object, listing, unit, compile.listings);
        plan.unit_inputs.push_back(object.generic_string());
    }

    // 3. Selected library items, in selection order.
    for (const TargetCatalogItem* item : library_items) {
        add_catalog_item_inputs(plan, compile, catalog, *item,
                                runtime_directory, "runtime-", used_names,
                                plan.library_inputs, user_mode);
    }

    // 4. Custom objects, linked as-is in document order.
    for (const std::string& object : effective.custom_objects) {
        plan.custom_object_inputs.push_back(
            resolve_path(root, object).generic_string());
    }

    // 5. An optional boot kernel: its own units, object directory, image and map
    // under build_directory/kernel, with its own entry/base/far-call settings.
    const fs::path kernel_directory = plan.build_directory / "kernel";
    if (!boot_items.empty()) {
        const TargetCatalogItem& kernel_item = *boot_items.front();
        plan.kernel_group = boot_group;
        plan.kernel_item = kernel_item.id;
        plan.kernel = kernel_directory / (kernel_item.id + "." + target);
        if (options.map) {
            plan.kernel_map =
                fs::path(plan.kernel.generic_string() + ".map");
        }
        std::set<std::string> kernel_names;
        add_catalog_item_inputs(plan, compile, catalog, kernel_item,
                                kernel_directory / "obj", "kernel-",
                                kernel_names, plan.kernel_inputs);
        std::vector<std::string> kernel_link;
        kernel_link.push_back(paths.krld.generic_string());
        kernel_link.push_back("--target=" + target);
        kernel_link.insert(kernel_link.end(), plan.kernel_inputs.begin(),
                           plan.kernel_inputs.end());
        append_link_tail(kernel_link, options, target, plan.kernel,
                         plan.kernel_map, kernel_link_settings(kernel_item),
                         plan.source_root);
        plan.commands.push_back(
            ProjectCommand{"kernel-link", "", std::move(kernel_link)});
        add_artifact(plan.artifacts, "kernel", plan.kernel, "");
        if (options.map) {
            add_artifact(plan.artifacts, "kernel-map", plan.kernel_map, "");
        }
    }

    // 6. The program link: runtime units, user units, library units, custom
    // objects.
    LinkSettings settings = program_link_settings(effective, runtime_items);
    if (!boot_items.empty() && settings.base.empty()) {
        settings.base = user_memory_base(catalog);
    }
    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + target);
    link.insert(link.end(), plan.runtime_inputs.begin(),
                plan.runtime_inputs.end());
    link.insert(link.end(), plan.unit_inputs.begin(), plan.unit_inputs.end());
    link.insert(link.end(), plan.library_inputs.begin(),
                plan.library_inputs.end());
    link.insert(link.end(), plan.custom_object_inputs.begin(),
                plan.custom_object_inputs.end());
    append_link_tail(link, options, target, plan.image, plan.map, settings,
                     plan.source_root);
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
    plan.location = location;
    if (!prepare_target(plan, project, options)) {
        return plan;
    }
    const std::string target = plan.target;
    const std::string root = location.root;
    if (!project.build.has_value()) {
        plan.error = "the project has no external build section";
        return plan;
    }
    CatalogContext resolved = resolve_catalog(paths, project, target, root);
    append_diagnostics(plan.diagnostics, resolved.diagnostics);
    if (!resolved.ok) {
        plan.error = resolved.error;
        return plan;
    }
    const pm::Project& effective = resolved.project;
    const pm::BuildToolchain toolchain{paths.krc.generic_string(),
                                       paths.krld.generic_string(),
                                       paths.sysroot.generic_string()};
    const pm::CommandResult expanded =
        pm::expand_build_command(effective.build->command, toolchain);
    append_diagnostics(plan.diagnostics, expanded.diagnostics);
    if (!expanded.ok || expanded.argv.empty()) {
        plan.error = "the external build command is not valid";
        return plan;
    }
    plan.build_directory = fs::path(pm::resolve_relative_path(
        root, pm::resolve_build_root(effective) + "/" + target + "/" +
                  plan.config));
    plan.image = resolve_path(root, effective.build->image);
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
        if (!fs::exists(resolve_path(root, source), code) || code) {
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
    for (const std::string& input : plan.custom_object_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "a custom object does not exist at " + input;
            return false;
        }
    }
    for (const std::string& input : plan.kernel_inputs) {
        if (!fs::exists(fs::path(input), code) || code) {
            error = "a kernel input is not installed at " + input;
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
        // The runtime link is a probe when the selected item declares a
        // fallback: if it fails, the builder retries with the fallback item.
        // Show the command live, but hold its output until it succeeds, so a
        // transient undefined-symbol probe does not flash a failure in the
        // BUILD LOG before the successful retry replaces it.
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

// Runs the boot kernel link when the plan selected a boot item. Its failure is
// not retried: the program runtime fallback applies to the program link only.
bool execute_kernel_link(const ProjectBuildPlan& plan,
                         std::vector<std::vector<std::string>>& executed,
                         std::string& log, std::string& error,
                         const std::function<void(std::string_view)>& progress) {
    for (const ProjectCommand& command : plan.commands) {
        if (command.kind != "kernel-link") {
            continue;
        }
        if (progress) {
            progress("linking kernel " +
                     plan.kernel.filename().generic_string() + "\n");
            progress("> " + display_command(command.argv) + "\n");
        }
        const std::size_t log_start = log.size();
        std::string failure;
        if (!run_command(command.argv, fs::path(plan.location.root), executed,
                         log, failure)) {
            error = "the kernel link failed";
            if (!failure.empty()) {
                error += " (" + failure + ")";
            }
            return false;
        }
        if (progress && log.size() > log_start) {
            progress(std::string_view(log).substr(log_start));
        }
        return true;
    }
    error = "the plan has no kernel link command";
    return false;
}

// Retries the program link with the runtime item's catalog `fallback` item
// (kr232 standard -> full). The fallback item's units are compiled with its
// far-call settings, every selected library source unit and the program units
// are recompiled with the same wide-call setting, and the link is composed in
// the plan's order. Returns true only when the retry writes the program image.
bool retry_with_fallback(const ToolchainPaths& paths,
                         const TargetCatalog& catalog,
                         const pm::Project& project,
                         const pm::ProjectLocation& location,
                         const ProjectBuildOptions& options,
                         const ProjectBuildPlan& plan,
                         const TargetCatalogItem& fallback_item,
                         std::vector<std::vector<std::string>>& executed,
                         std::vector<ProjectArtifact>& artifacts,
                         std::string& log, std::string& retry_error) {
    retry_error.clear();
    const std::string target = plan.target;
    const std::string root = location.root;
    const bool listings = options.listings.value_or(project.listings);
    // A far-call fallback item makes the whole retry image wide: its own units
    // (through unit_far_calls), the selected library source units, and the
    // program units.
    const bool wide = project.far_calls || fallback_item.far_calls;
    const bool user_mode = project_uses_user_runtime(catalog, project);

    CompileContext compile(paths, project, options);
    compile.target = target;
    compile.listings = listings;
    compile.root = root;
    compile.record_absolute_paths = !project.external.empty();
    for (const std::string& include : project.include_paths) {
        compile.includes.push_back(compile_path_argument(root, include));
    }

    const fs::path runtime_directory = plan.build_directory / "runtime";
    const fs::path object_directory = plan.build_directory / "obj";
    std::error_code code;
    fs::create_directories(runtime_directory, code);
    if (code) {
        retry_error = "cannot create " + runtime_directory.generic_string();
        return false;
    }

    // The planned object for a unit path inside one directory, so a fallback
    // recompile overwrites the object the plan already named (crt0.s) rather
    // than linking a second copy; fallback-only units get new names.
    const auto planned_object = [&](const fs::path& directory,
                                    const std::string& unit) -> fs::path {
        for (const ProjectArtifact& artifact : plan.artifacts) {
            if (artifact.kind != "object" || artifact.unit != unit) {
                continue;
            }
            const fs::path path(artifact.path);
            if (path.parent_path().lexically_normal() ==
                directory.lexically_normal()) {
                return path;
            }
        }
        return {};
    };
    const auto has_artifact = [&](const std::string& path) {
        for (const ProjectArtifact& artifact : artifacts) {
            if (artifact.path == path) {
                return true;
            }
        }
        return false;
    };
    std::set<std::string> used_names;
    for (const ProjectArtifact& artifact : plan.artifacts) {
        if (artifact.kind != "object") {
            continue;
        }
        const fs::path path(artifact.path);
        if (path.parent_path().lexically_normal() ==
            runtime_directory.lexically_normal()) {
            used_names.insert(path.stem().generic_string());
        }
    }

    const auto compile_unit = [&](const fs::path& source, const fs::path& object,
                                  bool far_calls,
                                  const std::vector<std::string>& flags,
                                  const std::string& unit) -> bool {
        std::vector<std::string> argv = prefix_for(compile, far_calls, flags);
        append_compile_arguments(argv, source, object);
        const bool assembly = source.extension() == ".s";
        fs::path listing = object;
        listing.replace_extension(".lst");
        if (listings && !assembly) {
            argv.push_back("--listing=" + listing.generic_string());
        }
        if (options.progress) {
            options.progress("compiling " + unit + "\n");
        }
        std::string failure;
        if (!run_command(argv, fs::path(root), executed, log, failure,
                         options.progress)) {
            retry_error = "fallback compile " + source.generic_string() + ": " +
                          failure;
            return false;
        }
        if (!has_artifact(object.generic_string())) {
            add_artifact(artifacts, "object", object, unit);
        }
        if (listings && !assembly && !has_artifact(listing.generic_string())) {
            add_artifact(artifacts, "listing", listing, unit);
        }
        return true;
    };

    // Adds one item's units to `inputs`; `planned_directory` is the directory
    // whose planned objects may be overwritten in place. A wide fallback forces
    // every source unit (assembly included, as the old far-call package copies
    // did) through krc with --far-calls.
    const auto add_item = [&](const TargetCatalogItem& item,
                              const std::string& stem_prefix,
                              const fs::path& planned_directory,
                              bool force_far_calls,
                              std::vector<std::string>& inputs) -> bool {
        for (const TargetCatalogUnit& unit : selected_units(item, user_mode)) {
            const std::string asset = catalog.asset_path(unit);
            const bool far_calls =
                force_far_calls ||
                unit_far_calls(project.far_calls, item, unit);
            if (!catalog_unit_compiles(unit, far_calls)) {
                inputs.push_back(asset);
                continue;
            }
            fs::path object = planned_object(planned_directory, unit.path);
            if (object.empty()) {
                const std::string stem = unique_name(
                    stem_prefix +
                        fs::path(unit.path).stem().generic_string(),
                    used_names);
                object = runtime_directory / (stem + ".kro");
            }
            if (!compile_unit(fs::path(asset), object, far_calls,
                              unit.compile_flags, unit.path)) {
                return false;
            }
            inputs.push_back(object.generic_string());
        }
        return true;
    };

    // 1. The fallback runtime item replaces the selected runtime item's units.
    std::vector<std::string> runtime_retry;
    if (!add_item(fallback_item, "runtime-", runtime_directory, wide,
                  runtime_retry)) {
        return false;
    }

    // 2. Recompile the program units wide when the fallback item is wide.
    std::vector<std::string> wide_units;
    for (const std::string& unit : plan.units) {
        const fs::path source = resolve_path(root, unit);
        const fs::path compile_source = fs::path(compile_path_argument(root, unit));
        if (source.extension() == ".s") {
            wide_units.push_back(compile_source.generic_string());
            continue;
        }
        const fs::path object = planned_object(object_directory, unit);
        if (object.empty()) {
            retry_error =
                "the fallback retry could not find the planned object for \"" +
                unit + "\"";
            return false;
        }
        if (!compile_unit(compile_source, object, wide, {}, unit)) {
            return false;
        }
        wide_units.push_back(object.generic_string());
    }

    // 3. Recompile the selected library items' compiled units wide as well, in
    // selection order. Object units and directly assembled `.s` units stay as
    // they are; custom objects are never touched.
    std::vector<std::string> library_retry;
    for (const TargetCatalogGroup& group : catalog.groups) {
        if (group.id == "runtime" || group.id == "user_runtime" ||
            group.section != "libraries") {
            continue;
        }
        for (const std::string& id :
             project.selections.for_group(group.id)) {
            const TargetCatalogItem* item = group.find_item(id);
            if (item == nullptr) {
                continue;
            }
            if (!add_item(*item, "runtime-", runtime_directory, wide,
                          library_retry)) {
                return false;
            }
        }
    }

    std::vector<std::string> custom_inputs;
    for (const std::string& object : project.custom_objects) {
        custom_inputs.push_back(resolve_path(root, object).generic_string());
    }

    // 4. Relink the program with the plan's flags and the fallback item's
    // entry/base override when it has one.
    LinkSettings settings;
    settings.entry =
        project.entry.empty() ? std::string("_start") : project.entry;
    settings.base = project.base;
    // Keep the selected runtime item's entry/base override when the fallback
    // item leaves the field empty; the fallback item's own non-empty value wins.
    if (const TargetCatalogGroup* runtime_group =
            catalog.find_group("runtime")) {
        for (const std::string& id :
             project.selections.for_group("runtime")) {
            const TargetCatalogItem* runtime_item =
                runtime_group->find_item(id);
            if (runtime_item == nullptr) {
                continue;
            }
            const LinkSettings selected =
                item_link_settings(*runtime_item);
            if (!selected.entry.empty()) {
                settings.entry = selected.entry;
            }
            if (!selected.base.empty()) {
                settings.base = selected.base;
            }
        }
    }
    const LinkSettings override = item_link_settings(fallback_item);
    if (!override.entry.empty()) {
        settings.entry = override.entry;
    }
    if (!override.base.empty()) {
        settings.base = override.base;
    }
    std::vector<std::string> link;
    link.push_back(paths.krld.generic_string());
    link.push_back("--target=" + target);
    link.insert(link.end(), runtime_retry.begin(), runtime_retry.end());
    link.insert(link.end(), wide_units.begin(), wide_units.end());
    link.insert(link.end(), library_retry.begin(), library_retry.end());
    link.insert(link.end(), custom_inputs.begin(), custom_inputs.end());
    append_link_tail(link, options, target, plan.image, plan.map, settings,
                     plan.source_root);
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

namespace {

std::string resolve_request(std::string_view root_or_file,
                            const std::filesystem::path& working_directory,
                            pm::Diagnostics& diagnostics) {
    std::string request(root_or_file);
    if (request.empty()) {
        std::error_code code;
        const fs::path directory = working_directory.empty()
                                       ? fs::current_path(code)
                                       : working_directory;
        if (code) {
            diagnostics.add_error(pm::DiagnosticCode::RootNotFound, "",
                                  "cannot resolve the working directory");
            return {};
        }
        request = directory.generic_string();
    }
    return request;
}

void copy_load_result(ProjectLoad& result, pm::LoadResult& loaded) {
    result.ok = loaded.ok;
    result.legacy = loaded.legacy;
    result.multi_target = loaded.multi_target;
    result.location = std::move(loaded.location);
    result.project = std::move(loaded.project);
    result.multi_project = std::move(loaded.multi_project);
    result.legacy_project = std::move(loaded.legacy_project);
    result.diagnostics = std::move(loaded.diagnostics);
}

} // namespace

ProjectLoad load_project(std::string_view root_or_file,
                         const std::filesystem::path& working_directory,
                         std::string_view target) {
    ProjectLoad result;
    const std::string request =
        resolve_request(root_or_file, working_directory, result.diagnostics);
    if (request.empty()) {
        return result;
    }
    pm::LoadResult probe = pm::load_project(request);
    if (probe.multi_target) {
        std::string choice_error;
        const std::string chosen = pm::choose_target_profile(probe.multi_project, target, {}, &choice_error);
        if (chosen.empty()) {
            result.multi_target = true;
            result.multi_project = std::move(probe.multi_project);
            result.location = std::move(probe.location);
            result.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget,
                                         "target", choice_error);
            return result;
        }
        pm::LoadResult loaded = pm::load_project(request, nullptr, chosen);
        copy_load_result(result, loaded);
        return result;
    }
    pm::LoadResult loaded = pm::load_project(request, nullptr, target);
    copy_load_result(result, loaded);
    return result;
}

ProjectLoad load_project(std::string_view root_or_file,
                         const TargetCatalog& catalog,
                         const std::filesystem::path& working_directory,
                         std::string_view target) {
    ProjectLoad result;
    const std::string request =
        resolve_request(root_or_file, working_directory, result.diagnostics);
    if (request.empty()) {
        return result;
    }
    pm::LoadResult probe = pm::load_project(request);
    if (probe.multi_target) {
        std::string choice_error;
        const std::string chosen = pm::choose_target_profile(probe.multi_project, target, {}, &choice_error);
        if (chosen.empty()) {
            result.multi_target = true;
            result.multi_project = std::move(probe.multi_project);
            result.location = std::move(probe.location);
            result.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget,
                                         "target", choice_error);
            return result;
        }
        if (catalog.target != chosen) {
            result.multi_target = true;
            result.multi_project = std::move(probe.multi_project);
            result.location = std::move(probe.location);
            result.diagnostics.add_error(
                pm::DiagnosticCode::TargetMismatch, "target",
                "the supplied catalog is for target \"" + catalog.target +
                    "\", not the selected \"" + chosen + "\"");
            return result;
        }
        pm::LoadResult loaded = pm::load_project(request, &catalog, chosen);
        copy_load_result(result, loaded);
        return result;
    }
    pm::LoadResult loaded = pm::load_project(request, &catalog, target);
    copy_load_result(result, loaded);
    return result;
}

ProjectBuilder::ProjectBuilder(ToolchainPaths paths)
    : paths_(absolute_toolchain(std::move(paths))) {}

ProjectLoad ProjectBuilder::load_project(
    std::string_view root_or_file,
    const std::filesystem::path& working_directory,
    std::string_view target) const {
    ProjectLoad result;
    const std::string request =
        resolve_request(root_or_file, working_directory, result.diagnostics);
    if (request.empty()) {
        return result;
    }
    // Parse structurally first: a v1 document is returned read-only and has no
    // target catalog yet; a v2 document names the catalog to resolve, and a v3
    // document's profile for `target` (or its first profile) does.
    pm::LoadResult probe = pm::load_project(request);
    if (probe.legacy) {
        copy_load_result(result, probe);
        return result;
    }
    std::string chosen;
    if (probe.multi_target) {
        std::string choice_error;
        chosen = pm::choose_target_profile(probe.multi_project, target, {},
                                           &choice_error);
        if (chosen.empty()) {
            result.multi_target = true;
            result.multi_project = std::move(probe.multi_project);
            result.location = std::move(probe.location);
            result.diagnostics.add_error(pm::DiagnosticCode::InvalidTarget,
                                         "target", choice_error);
            return result;
        }
    } else if (!probe.ok) {
        copy_load_result(result, probe);
        return result;
    } else {
        chosen = probe.project.target;
    }
    const std::string catalog_path = target_catalog_path_from_sysroot(
        paths_.sysroot.generic_string(), chosen);
    const TargetCatalogLayerPaths layers = catalog_layer_paths(
        paths_.sysroot.generic_string(),
        paths_.user_config_directory.generic_string(), probe.location.root,
        chosen);
    TargetCatalogLayeredLoadResult catalog =
        load_target_catalog_layers(layers);
    if (!catalog.ok) {
        const std::string detail =
            first_catalog_error(catalog.diagnostics, catalog_path);
        std::string message = "the target catalog for \"" +
                              chosen +
                              "\" is not installed at " + catalog_path +
                              "; projects for this target are unavailable";
        if (!detail.empty()) {
            message += " (" + detail + ")";
        }
        result.multi_target = probe.multi_target;
        result.multi_project = std::move(probe.multi_project);
        result.location = std::move(probe.location);
        result.diagnostics = std::move(probe.diagnostics);
        result.diagnostics.add_error(pm::DiagnosticCode::UnreadableFile,
                                     "catalog", message);
        return result;
    }
    pm::LoadResult validated = pm::load_project(request, &catalog.catalog,
                                                chosen);
    copy_load_result(result, validated);
    return result;
}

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
    // Structural load only: the plan resolves the target catalog itself and
    // reports a missing/invalid catalog in its own diagnostics.
    const ProjectLoad loaded =
        krdbg::host::load_project(root_or_file, working_directory,
                                  options.target);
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
    result.map = result.plan.map;
    result.kernel = result.plan.kernel;
    result.kernel_map = result.plan.kernel_map;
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
    if (result.plan.has_kernel()) {
        code.clear();
        fs::create_directories(result.plan.build_directory / "kernel" / "obj",
                               code);
        if (code) {
            result.error = "cannot create the build directory " +
                           (result.plan.build_directory / "kernel" / "obj")
                               .generic_string();
            return result;
        }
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
    // A selected boot item links its own kernel image (and map) before the
    // program. Its failure is not retried.
    if (result.plan.has_kernel()) {
        if (!execute_kernel_link(result.plan, result.commands, result.log,
                                 result.error, options.progress)) {
            return result;
        }
        code.clear();
        if (!fs::exists(result.plan.kernel, code) || code) {
            result.error = "the kernel link did not write " +
                           result.plan.kernel.generic_string();
            return result;
        }
        if (!result.plan.kernel_map.empty() &&
            (!fs::exists(result.plan.kernel_map, code) || code)) {
            result.error = "the kernel link did not write the map " +
                           result.plan.kernel_map.generic_string();
            return result;
        }
    }
    code.clear();
    const std::size_t link_log_start = result.log.size();
    if (!execute_link(result.plan, result.commands, result.log, result.error,
                      options.progress)) {
        const std::string original_error = result.error;
        // The selected runtime item may lack a libc symbol the program needs; its
        // catalog `fallback` item is the internal retry. The failed probe is not
        // part of the user-visible BUILD log when the retry succeeds.
        const std::size_t failed_probe_log_end = result.log.size();
        result.artifacts = result.plan.artifacts;
        // The fallback retry recompiles the planned units with wide calls, so the
        // objects no longer match a manifest's narrow-call keys. Discard it before
        // any overwrite can happen.
        drop_object_cache_manifest(result.plan.build_directory);
        result.cache.manifest_found = false;
        result.cache.manifest_valid = false;
        result.cache.manifest_discarded = true;
        std::string retry_error;
        const CatalogContext retry_context =
            resolve_catalog(paths_, project, result.plan.target, location.root);
        const TargetCatalogItem* fallback_item = nullptr;
        const TargetCatalogGroup* runtime_group =
            retry_context.ok ? retry_context.catalog.find_group("runtime")
                             : nullptr;
        if (runtime_group != nullptr &&
            !result.plan.runtime_item.empty()) {
            const TargetCatalogItem* runtime_item =
                runtime_group->find_item(result.plan.runtime_item);
            if (runtime_item != nullptr && !runtime_item->fallback.empty()) {
                fallback_item =
                    runtime_group->find_item(runtime_item->fallback);
            }
        }
        bool retried = false;
        if (!retry_context.ok) {
            retry_error =
                "cannot resolve the target catalog for the runtime fallback: " +
                retry_context.error;
        } else if (fallback_item == nullptr) {
            retry_error = "the selected runtime item has no catalog fallback";
        } else {
            retried = retry_with_fallback(
                paths_, retry_context.catalog, retry_context.project, location,
                options, result.plan, *fallback_item, result.commands,
                result.artifacts, result.log, retry_error);
        }
        if (!retried) {
            result.error = original_error;
            if (!retry_error.empty()) {
                result.error += "\nruntime fallback failed: " + retry_error;
            }
            return result;
        }
        if (failed_probe_log_end >= link_log_start) {
            result.log.erase(link_log_start,
                             failed_probe_log_end - link_log_start);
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
    if (!result.plan.map.empty() &&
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
    const ProjectLoad loaded =
        krdbg::host::load_project(root_or_file, working_directory,
                                  options.target);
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
    result.target =
        options.target.empty() ? project.target : options.target;
    result.config = build_config(options);
    if (location.root.empty()) {
        result.error = "the project root is empty";
        return result;
    }
    if (project.target.empty()) {
        result.error = "the project has no target";
        return result;
    }
    if (!pm::is_target_id(project.target)) {
        result.error = "unknown target \"" + project.target + "\"";
        return result;
    }
    if (!pm::is_target_id(result.target)) {
        result.error = "unknown target \"" + result.target + "\"";
        return result;
    }
    if (result.target != project.target) {
        result.error = "the project target \"" + project.target +
                       "\" does not match the clean target \"" +
                       result.target + "\"";
        return result;
    }
    if (!is_safe_config(result.config)) {
        result.error = "unsupported build config \"" + result.config + "\"";
        return result;
    }
    const std::string relative = pm::resolve_build_root(project) + "/" +
                                 result.target + "/" + result.config;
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
    const ProjectLoad loaded =
        krdbg::host::load_project(root_or_file, working_directory,
                                  options.target);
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
