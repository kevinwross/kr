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
    // Directory containing the active user settings document. Its
    // `targets/<id>/overlay.json` is the user catalog overlay layer; empty
    // means no user overlay is read. Set by the host after the settings
    // location is resolved.
    std::filesystem::path user_config_directory;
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
    // Linker options, passed to krld. `base` is honoured for kr32 only: a kr232
    // container records its own base and a kr216 image is self-addressed; a
    // catalog runtime item's own base still overrides.
    std::string base = "0x10000";
    std::string entry = "_start";
    bool map = false;
    // Unset uses the target default: gc_sections_enabled() turns it on for
    // kr216 and kr232 and leaves kr32 off. An explicit true or false is the
    // caller's (or the user's setting) override, so false is the opt-out; the
    // KR232 full-runtime retry inherits the same choice.
    std::optional<bool> gc_sections;
    // Passed to krc as -l on every compile, writing a listing beside each
    // object.
    bool listing = false;
    std::string source_root;
    // Root of the project catalog overlay for this build (`<root>/.krdbg/
    // targets/<id>/overlay.json`); empty applies only the toolchain and user
    // layers. A single-source build has no project document, so the host passes
    // the source/workspace root here.
    std::string project_overlay_root;
};

// The effective `--gc-sections` decision for a build: an explicit BuildOptions
// value wins; otherwise kr216 and kr232 default on and kr32 off.
[[nodiscard]] bool gc_sections_enabled(const BuildOptions& options);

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

// The single-source build engine. Runtime and library inputs come from the
// target catalog layers (`<sysroot>/../targets/<id>/catalog.json` plus the
// optional user and project overlays, precedence project > user > toolchain;
// ADR 0087), using the same default selections and the same kr232 `standard` ->
// `fallback` retry as the project builder (docs/project-workflow-implementation.md
// §8; G-264). The
// source image still lands in `<cwd>/build/krdbg-host/<stem>.<target>`, and the
// compile settings (`-O0/-O1/-O2`, defines, includes, listings, entry, base,
// gc-sections, map) keep their source-build meanings.
//
// Selection rules shared with the project builder: the default `runtime` item,
// every default item in the other non-boot groups (in catalog order), no boot
// kernel (a source build is always one standalone image). A catalog source unit
// compiles with krc unless it is `.s` assembly with no far-call or compile
// flag, which is a direct krld input; object units link as-is. Link order is
// runtime units, the user source, then library items. A failed kr232
// standard-runtime link retries through the runtime item's catalog `fallback`
// item, recompiling the fallback units, the user source and the selected
// library source units wide; the failed probe is kept out of the visible log
// when the retry succeeds.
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
