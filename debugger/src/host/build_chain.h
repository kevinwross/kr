#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace krdbg::host {

struct ToolchainPaths {
    std::filesystem::path prefix;
    std::filesystem::path krc;
    std::filesystem::path krld;
    std::filesystem::path sysroot;
};

// Finds <prefix>/bin/krc and <prefix>/bin/krld plus the installed sysroot.
// This is the installed KRCompiler package layout; no build tree is inspected.
bool discover_toolchain(const std::filesystem::path& prefix,
                        ToolchainPaths& paths, std::string& error);

struct BuildOptions {
    std::string target = "kr32";
    std::string optimization = "-O2";
    // Passed to krc as -DNAME or -DNAME=VALUE, in order.
    std::vector<std::string> defines;
    // Passed to krc as -I, in order.
    std::vector<std::string> include_paths;
    // Linker options, passed to krld. `base` is honoured for kr32 only.
    std::string base = "0x10000";
    std::string entry = "_start";
    bool map = false;
    // Unset uses the target default: gc_sections_enabled() turns it on for
    // kr216 and kr232 and leaves kr32 off. An explicit true or false is the
    // caller's (or the user's setting) override, so false is the opt-out; the
    // KR232 fileio and full-runtime retries inherit the same choice.
    std::optional<bool> gc_sections;
    // Passed to krc as -l on every compile, writing a listing beside each
    // object.
    bool listing = false;
    std::string source_root;
};

// The effective `--gc-sections` decision for a build: an explicit BuildOptions
// value wins; otherwise kr216 and kr232 default on and kr32 off.
[[nodiscard]] bool gc_sections_enabled(const BuildOptions& options);

// The staged KR232 far-call package objects under
// kr232/lib/debug-runtime/far, sorted by name. A full wide image can put a
// narrow package's internal rel16 calls out of range, so the full-runtime
// fallback requires these and fails with a message naming the directory when
// they are missing. The fileio-first retry does not need them.
[[nodiscard]] std::vector<std::filesystem::path> kr232_far_packages(
    const ToolchainPaths& paths);

struct BuildResult {
    bool ok = false;
    std::filesystem::path image;
    std::string log;
    std::string error;
    // Every process the build ran, executable and arguments, in order. The
    // focused tests assert the settings that reach the command line without
    // having to scrape the tool output.
    std::vector<std::vector<std::string>> commands;
};

class BuildChain {
public:
    explicit BuildChain(ToolchainPaths paths);

    BuildResult build(const std::filesystem::path& source,
                      const BuildOptions& options) const;

    const ToolchainPaths& paths() const { return paths_; }

private:
    ToolchainPaths paths_;
};

} // namespace krdbg::host
