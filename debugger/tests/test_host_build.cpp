#include "test_framework.h"

#include "build_chain.h"
#include "catalog_build.h"
#include "krdbg/project.h"
#include "krdbg/target_catalog.h"
#include "project_builder.h"
#include "project_host.h"
#include "recent.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "krdbg/session.h"

#if defined(KRDBG_HAVE_KR16)
#include "kr16_adapter.h"
#endif

#if defined(KRDBG_HAVE_KR216)
#include "kr216_adapter.h"
#endif
#if defined(KRDBG_HAVE_KR32)
#include "kr32_adapter.h"
#endif
#if defined(KRDBG_HAVE_KR232)
#include "kr232_adapter.h"
#endif

namespace {

std::string env_value(const char* name) {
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

std::filesystem::path source_root() {
    return std::filesystem::path(KRDBG_SOURCE_ROOT);
}

krdbg::host::BuildOptions build_options(const std::string& target,
                                        const std::string& root) {
    krdbg::host::BuildOptions options;
    options.target = target;
    options.source_root = root;
    return options;
}

[[maybe_unused]] std::unique_ptr<krdbg::DebugSession> load_kr16(
    const std::filesystem::path& image, const std::string& root,
    std::string& error) {
#if defined(KRDBG_HAVE_KR16)
    krdbg::kr16adapter::LoadedProgram loaded;
    krdbg::kr16adapter::Options options;
    options.source_roots = {root};
    if (!krdbg::kr16adapter::load_image(image.string(), options, loaded,
                                        error)) {
        return nullptr;
    }
    return std::make_unique<krdbg::DebugSession>(
        std::move(loaded.target), loaded.info,
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
#else
    (void)image;
    (void)root;
    error = "no KR16 adapter";
    return nullptr;
#endif
}

} // namespace

KRDBG_TEST(host_build_chain_defaults_gc_sections_for_kr216_and_kr232) {
    // The decision table without a toolchain: unset follows the target default
    // (kr216 and kr232 on, kr32 off), and an explicit value, including false
    // for the opt-out, wins.
    krdbg::host::BuildOptions options;
    options.target = "kr216";
    CHECK(krdbg::host::gc_sections_enabled(options));
    options.gc_sections = false;
    CHECK(!krdbg::host::gc_sections_enabled(options));
    options.gc_sections = true;
    CHECK(krdbg::host::gc_sections_enabled(options));
    options.gc_sections.reset();
    options.target = "kr32";
    CHECK(!krdbg::host::gc_sections_enabled(options));
    options.target = "kr232";
    CHECK(krdbg::host::gc_sections_enabled(options));
    options.gc_sections = false;
    CHECK(!krdbg::host::gc_sections_enabled(options));
    options.gc_sections.reset();
    options.gc_sections = true;
    CHECK(krdbg::host::gc_sections_enabled(options));

    // With an installed toolchain the composed link command carries the flag
    // by default and omits it on the explicit opt-out.
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    krdbg::host::BuildChain chain(paths);
    const std::filesystem::path source =
        source_root() / "tests" / "fixtures" / "kr216" / "host_build.c";
    krdbg::host::BuildOptions build =
        build_options("kr216", source_root().string());
    const auto link_has_gc = [](const krdbg::host::BuildResult& result) {
        for (const std::vector<std::string>& command : result.commands) {
            if (command.empty() ||
                command.front().find("krld") == std::string::npos) {
                continue;
            }
            return std::find(command.begin(), command.end(),
                             "--gc-sections") != command.end();
        }
        return false;
    };
    const krdbg::host::BuildResult defaulted = chain.build(source, build);
    CHECK(defaulted.ok);
    std::uintmax_t default_size = 0;
    if (defaulted.ok) {
        CHECK(link_has_gc(defaulted));
        std::error_code size_error;
        default_size = std::filesystem::file_size(defaulted.image, size_error);
        CHECK(!size_error);
    }
    build.gc_sections = false;
    const krdbg::host::BuildResult opted_out = chain.build(source, build);
    CHECK(opted_out.ok);
    if (opted_out.ok) {
        CHECK(!link_has_gc(opted_out));
        std::error_code size_error;
        const auto opted_out_size =
            std::filesystem::file_size(opted_out.image, size_error);
        CHECK(!size_error);
        // The opt-out keeps the full KR216 runtime while the default GC image
        // holds only what the fixture reaches, so the image must be larger.
        CHECK(opted_out_size > default_size);
    }
}

KRDBG_TEST(host_build_chain_builds_c_cpp_and_s) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    CHECK(krdbg::host::discover_toolchain(prefix, paths, error));
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();

#if defined(KRDBG_HAVE_KR16)
    const krdbg::host::BuildResult source = chain.build(
        source_root() / "tests" / "fixtures" / "kr16" / "m4.c",
        build_options("kr16", root));
    CHECK(source.ok);
    if (!source.ok) {
        CHECK_EQ(source.error, std::string{});
        return;
    }
    std::unique_ptr<krdbg::DebugSession> session =
        load_kr16(source.image, root, error);
    CHECK(session != nullptr);
    if (session != nullptr) {
        const krdbg::LineInfo* line =
            session->line_at(session->pc());
        CHECK(line == nullptr || line->line != 0U);
        CHECK(!session->info().functions.empty());
        CHECK(!session->info().sources.empty());
        if (!session->info().sources.empty()) {
            const std::string source_path = session->info().sources[0].path;
            CHECK(session->run_to_line(source_path, 18).kind ==
                  krdbg::StopKind::Retired);
            const std::vector<krdbg::VariableView> locals =
                session->locals(0);
            bool saw_point = false;
            for (const krdbg::VariableView& variable : locals) {
                saw_point = saw_point || variable.name == "point";
            }
            CHECK(saw_point);
            CHECK(session->step(krdbg::StepMode::LineOver).kind ==
                  krdbg::StopKind::Retired);
        }
    }

    const std::filesystem::path cpp_source =
        std::filesystem::path("build") / "m5-host" / "hello.cpp";
    std::filesystem::create_directories(cpp_source.parent_path());
    std::ofstream cpp(cpp_source);
    cpp << "int main() { int value = 3; return value + 4; }\n";
    cpp.close();
    const krdbg::host::BuildResult cpp_built =
        chain.build(cpp_source, build_options("kr16", root));
    CHECK(cpp_built.ok);
    if (cpp_built.ok) {
        std::unique_ptr<krdbg::DebugSession> cpp_session =
            load_kr16(cpp_built.image, root, error);
        CHECK(cpp_session != nullptr);
    }

    const std::filesystem::path assembly =
        std::filesystem::path("build") / "m5-host" / "main.s";
    std::ofstream asm_file(assembly);
    asm_file << ".text\n.global main\nmain:\n MOV R0, #7\n RET\n";
    asm_file.close();
    const krdbg::host::BuildResult assembled =
        chain.build(assembly, build_options("kr16", root));
    CHECK(assembled.ok);
    if (assembled.ok) {
        std::unique_ptr<krdbg::DebugSession> asm_session =
            load_kr16(assembled.image, root, error);
        CHECK(asm_session != nullptr);
    }
#endif

#if defined(KRDBG_HAVE_KR32)
    const krdbg::host::BuildResult kr32 = chain.build(
        source_root() / "tests" / "fixtures" / "kr32" / "m3.c",
        build_options("kr32", root));
    CHECK(kr32.ok);
#endif
#if defined(KRDBG_HAVE_KR232)
    // kr232 builds through the same chain: the prefix must be installed at the
    // revision the log records, or this returns without proving anything.
    const krdbg::host::BuildResult built = chain.build(
        source_root() / "tests" / "fixtures" / "kr232" / "host_build.c",
        build_options("kr232", root));
    CHECK(built.ok);
    if (built.ok) {
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = {root};
        CHECK(krdbg::kr232adapter::load_image(built.image.string(),
                                             adapter_options, loaded, error));
        CHECK(loaded.info.has_value());
        if (loaded.info.has_value() && !loaded.info->lines.empty()) {
            // The catalog runtime/library sources now carry debug info too, so
            // pick the fixture's own source rather than assuming the first one.
            std::string source_path;
            for (const krdbg::SourceFile& file : loaded.info->sources) {
                if (file.path.find("host_build.c") != std::string::npos) {
                    source_path = file.path;
                    break;
                }
            }
            CHECK(!source_path.empty());
            if (source_path.empty()) {
                return;
            }
            auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
            krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
            // Stop on the initialiser line; a line step must retire and move to
            // the return line, or stepping is a no-op in the debugger however
            // well the adapter steps.
            const krdbg::StopResult stopped =
                session.run_to_line(source_path, 2);
            CHECK(stopped.kind == krdbg::StopKind::Retired ||
                  stopped.kind == krdbg::StopKind::Halted);
            CHECK(!session.info().functions.empty());
            const std::uint64_t before = session.pc();
            const krdbg::StopResult stepped =
                session.step(krdbg::StepMode::LineOver);
            CHECK(stepped.kind == krdbg::StopKind::Retired);
            CHECK(session.pc() != before);
            // Stepping off the final return line runs the program to its halt;
            // it must not report a retirement at the same address as if the step
            // had done nothing.
            const std::uint64_t last = session.pc();
            const krdbg::StopResult first =
                session.step(krdbg::StepMode::LineOver);
            CHECK(first.kind == krdbg::StopKind::Halted ||
                  first.kind == krdbg::StopKind::Retired);
            if (first.kind == krdbg::StopKind::Retired) {
                CHECK(session.pc() != last);
            }
        }
    }
#endif
}

KRDBG_TEST(host_rebuild_preserves_line_breakpoints) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
#if defined(KRDBG_HAVE_KR16)
    krdbg::host::ToolchainPaths paths;
    std::string error;
    CHECK(krdbg::host::discover_toolchain(prefix, paths, error));
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();
    const std::filesystem::path source =
        source_root() / "tests" / "fixtures" / "kr16" / "m4.c";
    const krdbg::host::BuildResult first =
        chain.build(source, build_options("kr16", root));
    CHECK(first.ok);
    if (!first.ok) {
        return;
    }
    std::unique_ptr<krdbg::DebugSession> session =
        load_kr16(first.image, root, error);
    CHECK(session != nullptr);
    if (session == nullptr) {
        return;
    }
    session->add_line_breakpoint(
        session->info().sources.empty() ? std::string{} : session->info().sources[0].path,
        18);
    CHECK_EQ(session->breakpoints().size(), 1U);
    const krdbg::host::BuildResult second =
        chain.build(source, build_options("kr16", root));
    CHECK(second.ok);
    if (second.ok) {
        krdbg::kr16adapter::LoadedProgram loaded;
        krdbg::kr16adapter::Options options;
        options.source_roots = {root};
        CHECK(krdbg::kr16adapter::load_image(second.image.string(), options,
                                             loaded, error));
        session->replace_target(std::move(loaded.target), loaded.info);
        CHECK(session->breakpoints().size() == 1U);
    }
#endif
}
#if defined(KRDBG_HAVE_KR232)
KRDBG_TEST(host_build_chain_falls_back_to_the_full_kr232_runtime) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    CHECK(krdbg::host::discover_toolchain(prefix, paths, error));
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();
    // malloc/printf are not in the package-only link: this source exercises
    // the debugger chain's full-runtime fallback.
    const krdbg::host::BuildResult built = chain.build(
        source_root() / "tests" / "fixtures" / "kr232" / "host_build_malloc.c",
        build_options("kr232", root));
    CHECK(built.ok);
    bool saw_libc = false;
    bool saw_fileio = false;
    bool saw_far_calls = false;
    bool saw_gc = false;
    bool saw_staged_far_packages = false;
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
            saw_fileio = saw_fileio || argument.find("fileio_full") != std::string::npos;
            saw_gc = saw_gc || argument == "--gc-sections";
            saw_far_calls = saw_far_calls || argument == "--far-calls";
            saw_staged_far_packages =
                saw_staged_far_packages ||
                argument.find("debug-runtime") != std::string::npos;
        }
    }
    // The retry is the catalog's `full` fallback item: it compiles the full
    // runtime and the selected library sources wide. There is no staged
    // debug-runtime/far package path any more (G-264).
    CHECK(saw_fileio);
    CHECK(saw_libc);
    CHECK(saw_far_calls);
    CHECK(saw_gc);
    CHECK(!saw_staged_far_packages);
    // The failed narrow probe is history when the catalog retry succeeds.
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    if (built.ok) {
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = {root};
        CHECK(krdbg::kr232adapter::load_image(built.image.string(),
                                             adapter_options, loaded, error));
        CHECK(loaded.info.has_value());
    }
}

// putchar lives in the catalog `full` fallback item (fileio_full.s), so the
// single-source retry matches the project builder: it compiles and links the
// complete fallback item, libc_full included.
KRDBG_TEST(host_build_chain_kr232_putchar_uses_the_catalog_full_fallback) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    CHECK(krdbg::host::discover_toolchain(prefix, paths, error));
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();
    const std::filesystem::path source =
        source_root() / "tests" / "fixtures" / "kr232" / "host_build_putchar.c";
    krdbg::host::BuildOptions build = build_options("kr232", root);
    const krdbg::host::BuildResult built = chain.build(source, build);
    CHECK(built.ok);
    bool saw_fileio = false;
    bool saw_libc = false;
    bool saw_gc = false;
    bool saw_far_calls = false;
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_fileio = saw_fileio || argument.find("fileio_full") != std::string::npos;
            saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
            saw_gc = saw_gc || argument == "--gc-sections";
            saw_far_calls = saw_far_calls || argument == "--far-calls";
        }
    }
    CHECK(saw_fileio);
    CHECK(saw_libc);
    CHECK(saw_far_calls);
    CHECK(saw_gc);
    CHECK(built.log.find("undefined symbol") == std::string::npos);
    if (built.ok) {
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = {root};
        CHECK(krdbg::kr232adapter::load_image(built.image.string(),
                                             adapter_options, loaded, error));
        CHECK(loaded.info.has_value());
    }
    // The explicit opt-out keeps the same catalog fallback recipe and only
    // drops the --gc-sections flag.
    build.gc_sections = false;
    const krdbg::host::BuildResult opted_out = chain.build(source, build);
    CHECK(opted_out.ok);
    bool opted_out_libc = false;
    bool opted_out_gc = false;
    for (const std::vector<std::string>& command : opted_out.commands) {
        for (const std::string& argument : command) {
            opted_out_libc = opted_out_libc ||
                             argument.find("libc_full") != std::string::npos;
            opted_out_gc = opted_out_gc || argument == "--gc-sections";
        }
    }
    CHECK(opted_out_libc);
    CHECK(!opted_out_gc);
}

KRDBG_TEST(host_build_chain_kr232_gc_opt_out_full_runtime) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();
    const std::filesystem::path source =
        source_root() / "tests" / "fixtures" / "kr232" / "host_build_malloc.c";
    const auto links = [](const krdbg::host::BuildResult& result,
                          bool& saw_link, bool& all_gc, bool& saw_far_calls) {
        saw_link = false;
        all_gc = true;
        saw_far_calls = false;
        for (const std::vector<std::string>& command : result.commands) {
            for (const std::string& argument : command) {
                saw_far_calls = saw_far_calls || argument == "--far-calls";
            }
            if (command.empty() ||
                command.front().find("krld") == std::string::npos) {
                continue;
            }
            saw_link = true;
            const bool gc = std::find(command.begin(), command.end(),
                                      "--gc-sections") != command.end();
            all_gc = all_gc && gc;
        }
    };
    krdbg::host::BuildOptions build = build_options("kr232", root);
    const krdbg::host::BuildResult defaulted = chain.build(source, build);
    CHECK(defaulted.ok);
    bool default_link = false;
    bool default_gc = false;
    bool default_far_calls = false;
    links(defaulted, default_link, default_gc, default_far_calls);
    CHECK(default_link);
    CHECK(default_gc);
    CHECK(default_far_calls);
    bool default_user_startup = false;
    for (const std::vector<std::string>& command : defaulted.commands) {
        for (const std::string& argument : command) {
            default_user_startup = default_user_startup ||
                                   argument.find("crt0_user") != std::string::npos;
        }
    }
    CHECK(!default_user_startup);
    std::uintmax_t default_size = 0;
    if (defaulted.ok) {
        std::error_code size_error;
        default_size = std::filesystem::file_size(defaulted.image, size_error);
        CHECK(!size_error);
    }

    // The full-runtime fallback must carry the same opt-out as the plan link;
    // before this was fixed its retry link silently dropped --gc-sections.
    build.gc_sections = false;
    const krdbg::host::BuildResult opted_out = chain.build(source, build);
    CHECK(opted_out.ok);
    bool opt_out_link = false;
    bool opt_out_gc = false;
    bool opt_out_far_calls = false;
    links(opted_out, opt_out_link, opt_out_gc, opt_out_far_calls);
    CHECK(opt_out_link);
    CHECK(!opt_out_gc);
    CHECK(opt_out_far_calls);
    if (opted_out.ok) {
        std::error_code size_error;
        const auto opt_out_size =
            std::filesystem::file_size(opted_out.image, size_error);
        CHECK(!size_error);
        CHECK(opt_out_size > default_size);
    }
}
#endif

// Every source extension the LOAD picker offers must build for every VM: a raw
// `.s` program is the case that needs the build target named to krld, which
// otherwise assembles `.s` input as kr32.
KRDBG_TEST(host_build_chain_builds_every_source_extension_for_every_vm) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    CHECK(krdbg::host::discover_toolchain(prefix, paths, error));
    krdbg::host::BuildChain chain(paths);
    const std::string root = source_root().string();
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path work =
        std::filesystem::path("build") / "m5-host" /
        ("load-extensions-" + std::to_string(stamp));
    std::filesystem::create_directories(work);
    const auto write = [&work](const std::filesystem::path& file,
                               const std::string& text) {
        std::ofstream output(work / file, std::ios::binary);
        output << text;
        CHECK(output.good());
    };

    struct Probe {
        const char* target;
        const char* extension;
        const char* text;
    };
    const Probe probes[] = {
        {"kr32", ".c", "int main(void) { return 3; }\n"},
        {"kr32", ".cpp", "int main() { return 3; }\n"},
        {"kr32", ".s", ".text\n.global main\nmain:\n MOV R0, #7\n RET\n"},
        {"kr216", ".c", "int main(void) { return 3; }\n"},
        {"kr216", ".cpp", "int main() { return 3; }\n"},
        {"kr216", ".s", ".text\n.global main\nmain:\n ld r2, #7\n ret\n"},
        {"kr232", ".c", "int main(void) { return 3; }\n"},
        {"kr232", ".cpp", "int main() { return 3; }\n"},
        {"kr232", ".s", ".text\n.globl main\nmain:\n ld r2, #7\n ret\n"},
    };
    for (const Probe& probe : probes) {
        const std::string language = std::string(probe.extension).substr(1);
        const std::string stem =
            "load-" + std::to_string(stamp) + "-" + probe.target + "-" + language;
        const std::filesystem::path source =
            work / (stem + probe.extension);
        write(source.filename(), probe.text);
        const krdbg::host::BuildResult built =
            chain.build(source, build_options(probe.target, root));
        CHECK(built.ok);
        if (!built.ok) {
            std::fprintf(stderr, "build %s %s: %s\n", probe.target,
                         probe.extension, built.error.c_str());
            continue;
        }
        CHECK(std::filesystem::exists(built.image));
        CHECK_EQ(built.image.extension().string(),
                 "." + std::string(probe.target));
    }
    std::error_code ignored;
    std::filesystem::remove_all(work, ignored);
}

// ---------------------------------------------------------------------------
// Host glue: target catalogs, v2 projects, legacy migration, recents and the
// Build-versus-Build-&-Debug seam (docs/project-workflow-implementation.md).
// The CLI/host actions themselves live in debugger/apps/demo/main.cpp; these
// rows cover the model/builder/adapter behaviour the host composes so a host
// regression fails here before the full CLI rows.
// ---------------------------------------------------------------------------
namespace {

std::filesystem::path checkout_root() {
    return source_root().parent_path();
}

std::filesystem::path checkout_catalog(const std::string& target) {
    return checkout_root() / "krc" / "targets" / target / "catalog.json";
}

std::string read_file_bytes(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

// A scratch project root under the build tree (never the system temp dir, never
// the user's real settings or checkouts), removed when the row ends.
struct ScratchTree {
    std::filesystem::path path;
    ScratchTree() {
        static unsigned counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
#if defined(KRDBG_TEST_TEMP_DIR)
        const std::filesystem::path base =
            std::filesystem::path(KRDBG_TEST_TEMP_DIR) / "host-glue";
#else
        const std::filesystem::path base =
            std::filesystem::current_path() / "build" / "host-glue-tests";
#endif
        path = base / ("case-" + std::to_string(stamp) + "-" +
                       std::to_string(counter++));
        std::error_code code;
        std::filesystem::create_directories(path, code);
        CHECK(!code);
    }
    ~ScratchTree() {
        std::error_code code;
        std::filesystem::remove_all(path, code);
    }
    ScratchTree(const ScratchTree&) = delete;
    ScratchTree& operator=(const ScratchTree&) = delete;

    [[nodiscard]] std::string text() const { return path.generic_string(); }
    [[nodiscard]] std::string child(std::string_view relative) const {
        return (path / std::filesystem::path(std::string(relative)))
            .generic_string();
    }
    void make_directory(std::string_view relative) const {
        std::error_code code;
        std::filesystem::create_directories(path / std::string(relative), code);
        CHECK(!code);
    }
    void write(std::string_view relative, std::string_view content) const {
        const std::filesystem::path file =
            path / std::filesystem::path(std::string(relative));
        std::error_code code;
        std::filesystem::create_directories(file.parent_path(), code);
        std::ofstream output(file, std::ios::binary);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.flush();
        CHECK(static_cast<bool>(output));
    }
};

// A minimal valid v2 document: the catalog supplies the default selections.
std::string minimal_v2_project(const std::string& target,
                               const std::string& name = "sample",
                               const std::string& extra = {}) {
    return "{\"format\":\"krproj\",\"version\":2,\"target\":\"" + target +
           "\",\"name\":\"" + name + "\",\"sources\":[\"main.c\"]" + extra +
           "}";
}

// A single-source build has no hard-coded runtime path to fall back on: a
// missing installed catalog fails cleanly and names the expected catalog path,
// without attempting a tool run.
KRDBG_TEST(host_build_chain_diagnoses_a_missing_target_catalog) {
    ScratchTree scratch;
    krdbg::host::ToolchainPaths paths;
    paths.prefix = scratch.path / "prefix";
    paths.krc = paths.prefix / "bin" / "krc";
    paths.krld = paths.prefix / "bin" / "krld";
    paths.sysroot = paths.prefix / "share" / "krc" / "sysroot";
    std::error_code code;
    std::filesystem::create_directories(paths.sysroot, code);
    CHECK(!code);
    scratch.write("main.c", "int main(void) { return 3; }\n");

    krdbg::host::BuildChain chain(paths);
    krdbg::host::BuildOptions build;
    build.target = "kr32";
    const krdbg::host::BuildResult missing =
        chain.build(scratch.path / "main.c", build);
    CHECK(!missing.ok);
    CHECK(missing.commands.empty());
    CHECK(missing.error.find("target catalog") != std::string::npos);
    CHECK(missing.error.find("source builds for this target are unavailable") !=
          std::string::npos);
    const std::string expected =
        (paths.prefix / "share" / "krc" / "targets" / "kr32" / "catalog.json")
            .generic_string();
    CHECK(missing.error.find(expected) != std::string::npos);
}

// The catalog loader validates every asset a source build would link: a
// catalog whose default runtime names a file the prefix does not carry fails
// before any command runs, naming the catalog and the missing asset.
KRDBG_TEST(host_build_chain_diagnoses_a_catalog_asset_that_is_not_installed) {
    ScratchTree scratch;
    const std::filesystem::path checkout = checkout_root();
    const std::filesystem::path prefix = scratch.path / "prefix";
    std::error_code code;
    std::filesystem::create_directories(prefix / "share" / "krc" / "sysroot",
                                       code);
    CHECK(!code);
    std::filesystem::create_directories(
        prefix / "share" / "krc" / "targets", code);
    CHECK(!code);
    for (const std::string& target : krdbg::project::target_ids()) {
        std::error_code copy_code;
        std::filesystem::copy(
            checkout / "krc" / "targets" / target,
            prefix / "share" / "krc" / "targets" / target,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_code);
        CHECK(!copy_code);
    }
    std::filesystem::remove(prefix / "share" / "krc" / "targets" / "kr32" /
                                "runtime" / "libc.c",
                            code);
    CHECK(!code);
    scratch.write("main.c", "int main(void) { return 3; }\n");

    krdbg::host::ToolchainPaths paths;
    paths.prefix = prefix;
    paths.krc = prefix / "bin" / "krc";
    paths.krld = prefix / "bin" / "krld";
    paths.sysroot = prefix / "share" / "krc" / "sysroot";
    krdbg::host::BuildChain chain(paths);
    krdbg::host::BuildOptions build;
    build.target = "kr32";
    const krdbg::host::BuildResult result =
        chain.build(scratch.path / "main.c", build);
    CHECK(!result.ok);
    CHECK(result.commands.empty());
    CHECK(result.error.find("target catalog") != std::string::npos);
    CHECK(result.error.find("runtime/libc.c") != std::string::npos);
}

// The catalog, not a target branch, decides the source build's runtime and
// library units: the default runtime item and every default item of the other
// non-boot groups link in catalog order, and non-default items (including a
// default boot kernel, which is project-build-only) are left out.
KRDBG_TEST(host_build_chain_resolves_runtime_and_libraries_from_the_catalog) {
    ScratchTree scratch;
    const std::filesystem::path prefix = scratch.path / "prefix";
    scratch.write("prefix/bin/krc", "fake krc\n");
    scratch.write("prefix/bin/krld", "fake krld\n");
    scratch.write("prefix/share/krc/sysroot/.keep", "");
    scratch.write(
        "prefix/share/krc/targets/kr32/catalog.json",
        R"json({
  "format": "krdbg-target-catalog", "version": 1,
  "target": "kr32", "display_name": "KR32",
  "project_extension": ".kr32proj",
  "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
  "default_optimization": "-O2", "supports_listings": true,
  "source_extensions": [".c", ".s"],
  "memory": {"regions": [
    {"id": "ram", "label": "RAM", "start": "0x10000", "size": "0x1000", "kind": "ram"}
  ]},
  "groups": [
    {"id": "runtime", "label": "Runtime", "section": "libraries",
     "selection": "one", "required": true,
     "items": [
       {"id": "main", "label": "Main", "default": true,
        "units": [
          {"path": "runtime/alpha.s", "kind": "source"},
          {"path": "runtime/objects/helper.kro", "kind": "object"}
        ]},
       {"id": "other", "label": "Other",
        "units": [{"path": "runtime/other.s", "kind": "source"}]}
     ]},
    {"id": "libraries", "label": "Optional libraries", "section": "libraries",
     "selection": "many",
     "items": [
       {"id": "extra", "label": "Extra", "default": true,
        "units": [{"path": "runtime/beta.s", "kind": "source"}]},
       {"id": "off", "label": "Off",
        "units": [{"path": "runtime/off.s", "kind": "source"}]}
     ]},
    {"id": "boot", "label": "Kernel", "section": "boot",
     "selection": "one", "required": false, "allow_none": true,
     "items": [
       {"id": "tiny", "label": "Tiny", "default": true,
        "units": [{"path": "kernel/tiny.s", "kind": "source"}]}
     ]}
  ]
})json");
    const auto asset = [&prefix](const std::string& relative) {
        return (prefix / "share" / "krc" / "targets" / "kr32" / relative)
            .generic_string();
    };
    for (const char* relative :
         {"runtime/alpha.s", "runtime/objects/helper.kro", "runtime/other.s",
          "runtime/beta.s", "runtime/off.s", "kernel/tiny.s"}) {
        scratch.write(std::string("prefix/share/krc/targets/kr32/") + relative,
                      ".text\n");
    }
    scratch.write("program.s", ".text\n.global main\nmain:\n RET\n");

    krdbg::host::ToolchainPaths paths;
    paths.prefix = prefix;
    paths.krc = prefix / "bin" / "krc";
    paths.krld = prefix / "bin" / "krld";
    paths.sysroot = prefix / "share" / "krc" / "sysroot";
    krdbg::host::BuildChain chain(paths);
    krdbg::host::BuildOptions build;
    build.target = "kr32";
    build.map = true;
    const krdbg::host::BuildResult result =
        chain.build(scratch.path / "program.s", build);
    // The fake tools cannot run, but the composed link argv is recorded before
    // the process starts. Every asset has a direct `.s`/object input, so no
    // compile precedes the link.
    CHECK(!result.ok);
    CHECK_EQ(result.commands.size(), 1U);
    if (result.commands.size() != 1U) {
        return;
    }
    const std::vector<std::string>& link = result.commands.front();
    const auto position = [&link](const std::string& token) {
        const auto found = std::find(link.begin(), link.end(), token);
        return found == link.end()
                   ? std::vector<std::string>::difference_type{-1}
                   : found - link.begin();
    };
    const std::string program = (scratch.path / "program.s").generic_string();
    const auto alpha = position(asset("runtime/alpha.s"));
    const auto helper = position(asset("runtime/objects/helper.kro"));
    const auto user = position(program);
    const auto beta = position(asset("runtime/beta.s"));
    CHECK(alpha >= 0);
    CHECK(helper > alpha);
    CHECK(user > helper);
    CHECK(beta > user);
    CHECK_EQ(position(asset("runtime/other.s")), -1);
    CHECK_EQ(position(asset("runtime/off.s")), -1);
    CHECK_EQ(position(asset("kernel/tiny.s")), -1);
    // Nothing is fetched from the old hard-coded sysroot runtime directories.
    for (const std::string& argument : link) {
        CHECK(argument.find("kr32/lib") == std::string::npos);
    }
    CHECK_EQ(link.front(), paths.krld.generic_string());
    CHECK(std::find(link.begin(), link.end(), "--target=kr32") != link.end());
    CHECK(std::find(link.begin(), link.end(), "--entry=_start") != link.end());
    CHECK(std::find(link.begin(), link.end(), "--base=0x10000") != link.end());
    CHECK(std::find(link.begin(), link.end(), "--gc-sections") == link.end());
    const std::string expected_image =
        (std::filesystem::current_path() / "build" / "krdbg-host" /
         "program.kr32")
            .string();
    CHECK(std::find(link.begin(), link.end(),
                    "--map=" + expected_image + ".map") !=
          link.end());
}

} // namespace

// The host resolves a target catalog from the installed prefix and, in a
// checkout, through the same `<sysroot>/../targets` layout the builder uses. An
// installed prefix carries the catalog plus every asset it names; a missing
// catalog is a clean failure rather than an empty catalog.
KRDBG_TEST(host_target_catalog_resolves_source_and_installed_layouts) {
    const std::filesystem::path checkout = checkout_root();
    for (const std::string& target : krdbg::project::target_ids()) {
        const std::filesystem::path source =
            checkout / "krc" / "targets" / target / "catalog.json";
        CHECK(std::filesystem::is_regular_file(source));
        // `krc/sysroot/../targets/<id>/catalog.json`: the builder's resolution
        // with the checkout's source sysroot.
        const std::string via_sysroot = krdbg::target_catalog_path_from_sysroot(
            (checkout / "krc" / "sysroot").generic_string(), target);
        CHECK_EQ(std::filesystem::path(via_sysroot).lexically_normal(),
                 source.lexically_normal());
        const krdbg::TargetCatalogLoadResult loaded =
            krdbg::load_target_catalog(via_sysroot);
        CHECK(loaded.ok);
        if (loaded.ok) {
            CHECK_EQ(loaded.catalog.target, target);
            CHECK(!loaded.catalog.groups.empty());
            CHECK(loaded.catalog.supports_listings || !loaded.catalog.groups.empty());
        }
        // A source extension the catalog advertises is recognised.
        CHECK(loaded.ok && loaded.catalog.supports_source_extension("main.c"));
    }

    // Installed prefix layout: <prefix>/share/krc/targets/<id>/catalog.json with
    // the assets beside it.
    ScratchTree scratch;
    const std::filesystem::path prefix = scratch.path / "prefix";
    std::error_code code;
    std::filesystem::create_directories(prefix / "share" / "krc" / "targets",
                                        code);
    CHECK(!code);
    for (const std::string& target : krdbg::project::target_ids()) {
        std::error_code copy_code;
        std::filesystem::copy(
            checkout / "krc" / "targets" / target,
            prefix / "share" / "krc" / "targets" / target,
            std::filesystem::copy_options::recursive, copy_code);
        CHECK(!copy_code);
        const std::string path =
            krdbg::target_catalog_path_from_prefix(prefix.generic_string(),
                                                   target);
        CHECK_EQ(std::filesystem::path(path).lexically_normal(),
                 (prefix / "share" / "krc" / "targets" / target /
                  "catalog.json")
                     .lexically_normal());
        const krdbg::TargetCatalogLoadResult installed =
            krdbg::load_target_catalog(path);
        CHECK(installed.ok);
        if (installed.ok) {
            CHECK_EQ(installed.catalog.target, target);
        }
    }
    // Unknown ids have no catalog path; a prefix without the catalog reports the
    // missing file as an error naming its path.
    CHECK(krdbg::target_catalog_path_from_prefix(prefix.generic_string(),
                                                 "kr999")
              .empty());
    const std::string missing = krdbg::target_catalog_path_from_prefix(
        scratch.child("empty-prefix"), "kr32");
    const krdbg::TargetCatalogLoadResult absent =
        krdbg::load_target_catalog(missing);
    CHECK(!absent.ok);
    CHECK(absent.diagnostics.contains(
        krdbg::TargetCatalogCode::UnreadableFile));
}

// v2 projects are single-target: the document target and the extension must
// agree, the catalog validates selections/optimization/defaults, and a v1
// document is returned read-only as legacy data (never as a v2 project).
KRDBG_TEST(host_project_v2_is_validated_against_its_single_target_catalog) {
    const krdbg::TargetCatalogLoadResult kr216 =
        krdbg::load_target_catalog(checkout_catalog("kr216").generic_string());
    const krdbg::TargetCatalogLoadResult kr32 =
        krdbg::load_target_catalog(checkout_catalog("kr32").generic_string());
    CHECK(kr216.ok);
    CHECK(kr32.ok);
    if (!kr216.ok || !kr32.ok) {
        return;
    }
    ScratchTree scratch;
    scratch.write("main.c", "int main(void) { return 3; }\n");
    constexpr std::string_view kDoc = R"json({
  "format": "krproj",
  "version": 2,
  "target": "kr216",
  "name": "v2-sample",
  "sources": ["main.c"]
})json";
    scratch.write("v2-sample.kr216proj", kDoc);

    const krdbg::project::LoadResult loaded = krdbg::project::load_project(
        scratch.child("v2-sample.kr216proj"), &kr216.catalog);
    CHECK(loaded.ok);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.target, std::string("kr216"));
        CHECK_EQ(loaded.project.selections.single("runtime"),
                 std::string("standard"));
        CHECK_EQ(loaded.project.optimization, std::string("-O2"));
        CHECK_EQ(loaded.project.sources.size(), 1U);
        CHECK_EQ(krdbg::project::resolve_output(loaded.project,
                                                loaded.location.root),
                 std::string(".krdbg/build/kr216/debug/v2-sample.kr216"));
    }

    // A target/extension mismatch is diagnosed before anything is built. (A
    // separate root: a second project file beside the sample would itself be a
    // one-project-per-root error.)
    scratch.write("mismatch/main.c", "int main(void) { return 3; }\n");
    scratch.write("mismatch/mismatch.kr32proj", kDoc);
    const krdbg::project::LoadResult mismatch =
        krdbg::project::load_project(scratch.child("mismatch/mismatch.kr32proj"),
                                     &kr32.catalog);
    CHECK(!mismatch.ok);
    CHECK(mismatch.diagnostics.contains(
        krdbg::project::DiagnosticCode::TargetMismatch));

    // A catalog for another machine is a mismatch too: no fallback build.
    const krdbg::project::LoadResult wrong_catalog =
        krdbg::project::load_project(scratch.child("v2-sample.kr216proj"),
                                     &kr32.catalog);
    CHECK(!wrong_catalog.ok);
    CHECK(wrong_catalog.diagnostics.contains(
        krdbg::project::DiagnosticCode::TargetMismatch));

    // Without a catalog the structural rules still hold and the document's target
    // is kept (the load-only path): there is no targets map to fall back to.
    const krdbg::project::LoadResult structural =
        krdbg::project::load_project(scratch.child("v2-sample.kr216proj"),
                                     nullptr);
    CHECK(structural.ok);
    if (structural.ok) {
        CHECK_EQ(structural.project.target, std::string("kr216"));
        CHECK(structural.project.selections.single("runtime").empty());
    }

    // A v1 document is read-only legacy data; the prompt takes its choices from
    // the document's enabled targets.
    scratch.write("legacy/main.c", "int main(void) { return 3; }\n");
    scratch.write("legacy/legacy.krproj", R"json({
  "format": "krproj", "version": 1, "name": "legacy",
  "sources": ["main.c"], "targets": {"kr216": {}, "kr232": {}}
})json");
    const krdbg::project::LoadResult legacy =
        krdbg::project::load_project(scratch.child("legacy/legacy.krproj"),
                                     &kr216.catalog);
    CHECK(legacy.ok);
    CHECK(legacy.legacy);
    CHECK(legacy.project.target.empty());
    CHECK(krdbg::project::legacy_target_choices(legacy.legacy_project) ==
          std::vector<std::string>({"kr216", "kr232"}));
}

// Open Project's picker returns a project *file*, and the host's open_project()
// takes that file directly: discovery resolves the chosen document as the
// active project and its folder as the root, then the catalog validates it.
// Passing the folder still resolves the same single active project; a
// non-project file is refused rather than silently opening something beside it.
KRDBG_TEST(host_open_project_accepts_a_direct_project_file_path) {
    const krdbg::TargetCatalogLoadResult kr232 =
        krdbg::load_target_catalog(checkout_catalog("kr232").generic_string());
    CHECK(kr232.ok);
    if (!kr232.ok) {
        return;
    }
    ScratchTree scratch;
    scratch.write("main.c", "int main(void) { return 0; }\n");
    scratch.write("formtest.kr232proj",
                  minimal_v2_project("kr232", "formtest"));
    const std::string file = scratch.child("formtest.kr232proj");

    const krdbg::project::DiscoveryResult discovered =
        krdbg::project::discover_project(file);
    CHECK(discovered.ok);
    if (discovered.ok) {
        CHECK_EQ(discovered.location.file,
                 std::filesystem::path(file).generic_string());
        CHECK_EQ(discovered.location.root, scratch.text());
        CHECK(!discovered.legacy);
    }
    const krdbg::project::LoadResult loaded = krdbg::project::load_project(
        discovered.ok ? discovered.location.file : file, &kr232.catalog);
    CHECK(loaded.ok);
    if (loaded.ok) {
        CHECK_EQ(loaded.project.target, std::string("kr232"));
        CHECK_EQ(loaded.project.name, std::string("formtest"));
        CHECK_EQ(loaded.location.file,
                 std::filesystem::path(file).generic_string());
        CHECK_EQ(loaded.location.root, scratch.text());
    }

    // A folder still resolves its one active project, and a file that is not a
    // project document is refused instead of falling back to the folder's.
    const krdbg::project::DiscoveryResult by_folder =
        krdbg::project::discover_project(scratch.text());
    CHECK(by_folder.ok);
    if (by_folder.ok && discovered.ok) {
        CHECK_EQ(by_folder.location.file, discovered.location.file);
    }
    scratch.write("notes.txt", "not a project");
    const krdbg::project::DiscoveryResult not_project =
        krdbg::project::discover_project(scratch.child("notes.txt"));
    CHECK(!not_project.ok);
    CHECK(not_project.diagnostics.contains(
        krdbg::project::DiagnosticCode::NotAProjectFile));
}

// The host's legacy conversion path: convert a v1 document for one chosen
// target, write the new target-extension file, rename the v1 file to its .bak
// sibling, and move the recents entry to the new path. A collision keeps the
// legacy file and the history untouched.
KRDBG_TEST(host_legacy_migration_writes_v2_backs_up_old_file_and_moves_recents) {
    const krdbg::TargetCatalogLoadResult kr32 =
        krdbg::load_target_catalog(checkout_catalog("kr32").generic_string());
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    ScratchTree scratch;
    scratch.write("shared.c", "int main(void) { return 0; }\n");
    scratch.write("only32.c", "int helper(void) { return 1; }\n");
    scratch.write("runtime/extra.s", ".text\n");
    scratch.write("objects/extra.o", "object bytes");
    constexpr std::string_view kLegacy = R"json({
  "format": "krproj",
  "version": 1,
  "name": "legacy-demo",
  "sources": ["shared.c"],
  "targets": {
    "kr32": {
      "sources": {"add": ["only32.c"], "exclude": ["shared.c"]},
      "optimization": "-Os",
      "output": "app.kr32",
      "entry": "start32",
      "base": "0x10000",
      "far_calls": true,
      "include_paths": ["inc"],
      "defines": ["MODE=2"],
      "runtime": ["runtime/extra.s"],
      "libraries": ["objects/extra.o"]
    },
    "kr232": {"output": "app.kr232"}
  }
})json";
    scratch.write("project.krproj", kLegacy);
    const std::string legacy_file = scratch.child("project.krproj");

    // A legacy root is in the history as a project-root entry: loading migrates
    // it to the legacy document; two enabled targets keep it unresolved.
    krdbg::SettingsDocument user;
    user.recent_project_roots = {scratch.text()};
    krdbg::project::ProjectHost host;
    host.load(user);
    host.set_recent_writes_enabled(true);
    CHECK_EQ(host.recent_entries().size(), 1U);
    if (host.recent_entries().size() == 1U) {
        CHECK_EQ(host.recent_entries()[0].kind,
                 krdbg::RecentEntryKind::Project);
        CHECK_EQ(host.recent_entries()[0].path,
                 krdbg::canonical_recent_path(legacy_file));
        CHECK(host.recent_entries()[0].target.empty());
    }

    // Opening the root stops with the read-only v1 model: nothing is recorded
    // before a conversion is confirmed and saved.
    const krdbg::project::OpenProjectResult opened =
        host.open(scratch.text(), &kr32.catalog);
    CHECK(opened.ok);
    CHECK(opened.legacy);
    CHECK(opened.project.target.empty());
    CHECK_EQ(host.recent_entries().size(), 1U);

    const krdbg::project::LoadResult v1 =
        krdbg::project::load_project(legacy_file, nullptr);
    CHECK(v1.ok);
    CHECK(v1.legacy);
    if (!v1.ok || !v1.legacy) {
        return;
    }
    CHECK(krdbg::project::legacy_target_choices(v1.legacy_project) ==
          std::vector<std::string>({"kr32", "kr232"}));

    // A target the legacy document does not enable is refused.
    const krdbg::project::LegacyConversionResult bad =
        krdbg::project::convert_legacy_project(v1.legacy_project, kr32.catalog,
                                               "kr216");
    CHECK(!bad.ok);

    const krdbg::project::LegacyConversionResult converted =
        krdbg::project::convert_legacy_project(v1.legacy_project, kr32.catalog,
                                               "kr32");
    CHECK(converted.ok);
    if (!converted.ok) {
        return;
    }
    CHECK_EQ(converted.project.target, std::string("kr32"));
    CHECK(converted.project.listings);  // v1 behaviour preserved
    CHECK_EQ(converted.project.optimization, std::string("-Os"));
    CHECK_EQ(converted.project.output, std::string("app.kr32"));
    CHECK_EQ(converted.project.entry, std::string("start32"));
    CHECK_EQ(converted.project.base, std::string("0x10000"));
    CHECK(converted.project.far_calls);
    CHECK(converted.project.sources ==
          std::vector<std::string>({"only32.c"}));
    CHECK(converted.project.custom_objects ==
          std::vector<std::string>({"runtime/extra.s", "objects/extra.o"}));
    CHECK(converted.diagnostics.contains(
        krdbg::project::DiagnosticCode::LegacyTargetsDropped));
    CHECK(converted.diagnostics.contains(
        krdbg::project::DiagnosticCode::LegacyManualObjects));
    CHECK(!converted.diagnostics.has_errors());

    const std::string new_file = krdbg::project::resolve_project_file(
        converted.project, scratch.text());
    CHECK_EQ(std::filesystem::path(new_file).filename().string(),
             std::string("legacy-demo.kr32proj"));
    const std::string legacy_before = read_file_bytes(legacy_file);
    const krdbg::project::LegacySaveResult saved =
        krdbg::project::save_converted_legacy_project(
            legacy_file, new_file, converted.project, kr32.catalog);
    CHECK(saved.ok);
    if (!saved.ok) {
        std::fprintf(stderr, "legacy save: %s\n",
                     krdbg::project::first_project_error(saved.diagnostics)
                         .c_str());
        return;
    }
    CHECK(std::filesystem::is_regular_file(new_file));
    CHECK(!std::filesystem::exists(legacy_file));
    const std::string backup = krdbg::project::legacy_backup_path(legacy_file);
    CHECK_EQ(backup, legacy_file + ".bak");
    CHECK(std::filesystem::is_regular_file(backup));
    CHECK_EQ(read_file_bytes(backup), legacy_before);  // original preserved
    CHECK_EQ(saved.location.file, krdbg::canonical_recent_path(new_file));

    // The written v2 document is complete: catalog defaults are materialised and
    // the converted fields survive a reload.
    const krdbg::project::LoadResult reloaded =
        krdbg::project::load_project(new_file, &kr32.catalog);
    CHECK(reloaded.ok);
    if (reloaded.ok) {
        CHECK_EQ(reloaded.project.target, std::string("kr32"));
        CHECK(reloaded.project.listings);
        CHECK(reloaded.project.sources ==
              std::vector<std::string>({"only32.c"}));
        CHECK_EQ(reloaded.project.entry, std::string("start32"));
        CHECK_EQ(reloaded.project.selections.single("runtime"),
                 std::string("standard"));
    }

    // The recents entry moves from the legacy document to the new one with the
    // chosen target; a locked model still never sees another target's entry.
    std::string recent_error;
    CHECK(host.record_conversion(legacy_file, new_file, "kr32", &recent_error));
    CHECK_EQ(host.recent_entries().size(), 1U);
    if (host.recent_entries().size() == 1U) {
        CHECK_EQ(host.recent_entries()[0].path,
                 krdbg::canonical_recent_path(new_file));
        CHECK_EQ(host.recent_entries()[0].target, std::string("kr32"));
    }
    CHECK(host.newest_compatible("kr32") != nullptr);
    CHECK(host.newest_compatible("kr232") == nullptr);
    krdbg::SettingsDocument stored;
    host.store(stored);
    CHECK_EQ(stored.recent_entries.size(), 1U);
    CHECK_EQ(stored.recent_project_roots.size(), 1U);
    if (stored.recent_project_roots.size() == 1U) {
        CHECK_EQ(stored.recent_project_roots[0],
                 krdbg::recent_project_root(
                     krdbg::canonical_recent_path(new_file)));
    }

    // Collision: an existing backup refuses the conversion; the legacy file and
    // the backup survive byte-for-byte and no new project file appears.
    ScratchTree collision;
    collision.write("shared.c", "int main(void) { return 0; }\n");
    collision.write("only32.c", "int helper(void) { return 1; }\n");
    collision.write("runtime/extra.s", ".text\n");
    collision.write("objects/extra.o", "object bytes");
    collision.write("project.krproj", kLegacy);
    collision.write("project.krproj.bak", "previous backup");
    const std::string legacy2 = collision.child("project.krproj");
    const krdbg::project::LoadResult v1b =
        krdbg::project::load_project(legacy2, nullptr);
    CHECK(v1b.ok);
    CHECK(v1b.legacy);
    if (v1b.ok && v1b.legacy) {
        const krdbg::project::LegacyConversionResult converted2 =
            krdbg::project::convert_legacy_project(v1b.legacy_project,
                                                   kr32.catalog, "kr32");
        CHECK(converted2.ok);
        if (converted2.ok) {
            const std::string new2 = krdbg::project::resolve_project_file(
                converted2.project, collision.text());
            const krdbg::project::LegacySaveResult refused =
                krdbg::project::save_converted_legacy_project(
                    legacy2, new2, converted2.project, kr32.catalog);
            CHECK(!refused.ok);
            CHECK(refused.diagnostics.contains(
                krdbg::project::DiagnosticCode::FileExists));
            CHECK(std::filesystem::is_regular_file(legacy2));
            CHECK(!std::filesystem::exists(new2));
            CHECK_EQ(read_file_bytes(collision.child("project.krproj.bak")),
                     std::string("previous backup"));
        }
    }
}

// Recents are written only by the interactive window: every mutator is refused
// while writes are off, and with them on the identity is canonical path +
// target with a recorded kind, bounded to five entries. Compatibility never
// falls back to another target for a locked model.
KRDBG_TEST(host_recents_record_only_with_writes_enabled_and_key_on_path_and_target) {
    const krdbg::TargetCatalogLoadResult kr32 =
        krdbg::load_target_catalog(checkout_catalog("kr32").generic_string());
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    ScratchTree scratch;
    scratch.write("main.c", "int main(void) { return 0; }\n");
    scratch.write("app.kr32", "image bytes");
    scratch.write("app.kr32proj", minimal_v2_project("kr32", "app"));
    const std::string project_file = scratch.child("app.kr32proj");
    const std::string source = scratch.child("main.c");
    const std::string image = scratch.child("app.kr32");

    krdbg::project::ProjectHost host;
    // Writes off (headless/DAP/golden/test): opening a v2 project leaves the
    // history untouched and every mutation is refused.
    const krdbg::project::OpenProjectResult opened =
        host.open(project_file, &kr32.catalog);
    CHECK(opened.ok);
    CHECK(host.recent_entries().empty());
    std::string error;
    CHECK(!host.record_recent(krdbg::RecentEntryKind::Image, image, "kr32",
                              &error));
    CHECK(error.find("read-only") != std::string::npos);
    CHECK(host.recent_entries().empty());
    CHECK(!host.forget_recent(image, "kr32", &error));
    CHECK(!host.relocate_recent(image, "kr32", source, &error));

    // Interactive window: writes on.
    host.set_recent_writes_enabled(true);
    const krdbg::project::OpenProjectResult reopened =
        host.open(project_file, &kr32.catalog);
    CHECK(reopened.ok);
    CHECK_EQ(host.recent_entries().size(), 1U);
    if (host.recent_entries().size() == 1U) {
        CHECK_EQ(host.recent_entries()[0].kind,
                 krdbg::RecentEntryKind::Project);
        CHECK_EQ(host.recent_entries()[0].path,
                 krdbg::canonical_recent_path(project_file));
        CHECK_EQ(host.recent_entries()[0].target, std::string("kr32"));
    }
    error.clear();
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source, source, "kr32",
                             &error));
    CHECK(host.record_recent(krdbg::RecentEntryKind::Image, image, "kr32",
                             &error));
    CHECK_EQ(host.recent_entries().size(), 3U);
    CHECK_EQ(host.recent_entries()[0].kind, krdbg::RecentEntryKind::Image);
    CHECK_EQ(host.recent_entries()[1].kind, krdbg::RecentEntryKind::Source);
    CHECK_EQ(host.recent_entries()[2].kind,
             krdbg::RecentEntryKind::Project);

    // The same source built for another target is a distinct identity.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Source, source, "kr216",
                             &error));
    CHECK_EQ(host.recent_entries().size(), 4U);
    CHECK_EQ(host.recent_entries()[0].target, std::string("kr216"));
    // Re-recording promotes, never duplicates.
    CHECK(host.record_recent(krdbg::RecentEntryKind::Image, image, "kr32",
                             &error));
    CHECK_EQ(host.recent_entries().size(), 4U);
    CHECK_EQ(host.recent_entries()[0].kind, krdbg::RecentEntryKind::Image);

    // Compatibility: krdbg_demo (empty target) can open any row; a locked model
    // only sees its own target and the newest compatible entry, never a fallback
    // to another machine's row.
    CHECK(host.newest_compatible("") != nullptr);
    CHECK(host.newest_compatible("kr32") != nullptr);
    CHECK(host.newest_compatible("kr216") != nullptr);
    CHECK(host.newest_compatible("kr232") == nullptr);
    if (const krdbg::RecentEntry* newest = host.newest_compatible("kr32")) {
        CHECK_EQ(newest->kind, krdbg::RecentEntryKind::Image);
        CHECK_EQ(newest->path, krdbg::canonical_recent_path(image));
        CHECK_EQ(newest->target, std::string("kr32"));
    }
    for (const krdbg::RecentEntry& entry : host.recent_entries_for("kr216")) {
        CHECK_EQ(entry.target, std::string("kr216"));
    }

    // Forget and Locate use canonical path + target identity.
    CHECK(host.forget_recent(source, "kr216", &error));
    CHECK_EQ(host.recent_entries().size(), 3U);
    CHECK(host.newest_compatible("kr216") == nullptr);
    const std::string renamed = scratch.child("renamed.c");
    scratch.write("renamed.c", "int main(void) { return 0; }\n");
    CHECK(host.relocate_recent(source, "kr32", renamed, &error));
    bool saw_moved = false;
    for (const krdbg::RecentEntry& entry : host.recent_entries()) {
        if (entry.kind == krdbg::RecentEntryKind::Source &&
            entry.target == "kr32") {
            CHECK_EQ(entry.path, krdbg::canonical_recent_path(renamed));
            saw_moved = true;
        }
    }
    CHECK(saw_moved);

    // At most five entries; the oldest is dropped, the newest is first.
    for (int index = 0; index < 6; ++index) {
        const std::string name = "more" + std::to_string(index) + ".c";
        scratch.write(name, "int f(void) { return 0; }\n");
        CHECK(host.record_recent(krdbg::RecentEntryKind::Source,
                                 scratch.child(name), "kr32", &error));
    }
    CHECK_EQ(host.recent_entries().size(), krdbg::kMaxRecentEntries);
    if (!host.recent_entries().empty()) {
        CHECK_EQ(host.recent_entries()[0].path,
                 krdbg::canonical_recent_path(scratch.child("more5.c")));
    }
    // The legacy shim derives project roots only; no second history is kept.
    std::size_t project_entries = 0;
    for (const krdbg::RecentEntry& entry : host.recent_entries()) {
        if (entry.kind == krdbg::RecentEntryKind::Project) {
            ++project_entries;
        }
    }
    CHECK_EQ(host.recent_roots().size(), project_entries);

    // The history persists in the user document and reloads identically.
    krdbg::SettingsDocument user;
    host.store(user);
    CHECK_EQ(user.recent_entries.size(), host.recent_entries().size());
    krdbg::project::ProjectHost restored;
    restored.load(user);
    CHECK(restored.recent_entries() == host.recent_entries());
    restored.set_recent_writes_enabled(false);
    CHECK(!restored.record_recent(krdbg::RecentEntryKind::Image, image, "kr32",
                                  &error));
    CHECK(restored.recent_entries() == host.recent_entries());
}

// Build & Debug at the builder/adapter seam. For every catalog target a v2
// project builds through the catalog-driven ProjectBuilder, writes image + map,
// and only an explicit adapter load replaces the program. A kr232 project with a
// boot kernel builds kernel+user+their maps and loads through load_kernel with
// the builder's default user base; RESET reloads the same pair.
#if defined(KRDBG_HAVE_KR32) || defined(KRDBG_HAVE_KR216) || \
    defined(KRDBG_HAVE_KR232)
KRDBG_TEST(host_build_then_explicit_load_and_kr232_kernel_pair) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    // Resolve catalogs and source assets from the checkout (`krc/sysroot/../
    // targets`), so a throwaway prefix with no installed catalogs still works.
    paths.sysroot = checkout_root() / "krc" / "sysroot";
    if (!std::filesystem::is_directory(paths.sysroot.parent_path() / "targets")) {
        return;
    }
    ScratchTree scratch;

    const char* const targets[] = {"kr32", "kr216", "kr232"};
    for (const std::string target : targets) {
        const krdbg::TargetCatalogLoadResult catalog_result =
            krdbg::load_target_catalog(checkout_catalog(target).generic_string());
        CHECK(catalog_result.ok);
        if (!catalog_result.ok) {
            continue;
        }
        const std::string dir = scratch.child("build-" + target);
        scratch.write("build-" + target + "/main.c",
                      "int main(void) { return 3; }\n");
        const std::string extra =
            target == "kr232"
                ? std::string(",\"selections\":{\"runtime\":\"standard\","
                              "\"libraries\":[]}")
                : std::string{};
        scratch.write("build-" + target + "/sample." + target + "proj",
                      minimal_v2_project(target, "sample", extra));
        const std::string project_file = scratch.child("build-" + target +
                                                       "/sample." + target +
                                                       "proj");
        const krdbg::project::LoadResult loaded = krdbg::project::load_project(
            project_file, &catalog_result.catalog);
        CHECK(loaded.ok);
        if (!loaded.ok) {
            std::fprintf(stderr, "load %s: %s\n", target.c_str(),
                         krdbg::project::first_project_error(
                             loaded.diagnostics)
                             .c_str());
            continue;
        }
        krdbg::host::ProjectBuildOptions options;
        options.target = target;
        options.source_root = loaded.location.root;
        options.config = "debug";
        options.cache = false;
        const krdbg::host::ProjectBuilder builder(paths);
        const krdbg::host::ProjectBuildResult built = builder.build(
            loaded.project, loaded.location, options,
            krdbg::host::ProjectBuildMode::Native);
        CHECK(built.ok);
        if (!built.ok) {
            std::fprintf(stderr, "build %s: %s\n%s\n", target.c_str(),
                         built.error.c_str(), built.log.c_str());
            continue;
        }
        CHECK_EQ(built.plan.target, target);
        CHECK(std::filesystem::is_regular_file(built.image));
        CHECK(!built.map.empty());
        CHECK(std::filesystem::is_regular_file(built.map));
        CHECK(built.kernel.empty());
        CHECK(built.kernel_map.empty());
        CHECK_EQ(built.image.extension().string(), "." + target);

        // The image loads through its own adapter once Build & Debug asks;
        // nothing above loaded or touched a debug session.
#if defined(KRDBG_HAVE_KR32)
        if (target == "kr32") {
            krdbg::kr32adapter::LoadedProgram program;
            krdbg::kr32adapter::Options adapter_options;
            adapter_options.source_roots = {loaded.location.root};
            std::string load_error;
            CHECK(krdbg::kr32adapter::load_standalone(
                built.image.string(), adapter_options, program, load_error));
            CHECK(program.info.has_value());
            if (program.info.has_value()) {
                CHECK(!program.info->functions.empty());
            }
        }
#endif
#if defined(KRDBG_HAVE_KR216)
        if (target == "kr216") {
            krdbg::kr216adapter::LoadedProgram program;
            krdbg::kr216adapter::Options adapter_options;
            adapter_options.source_roots = {loaded.location.root};
            std::string load_error;
            CHECK(krdbg::kr216adapter::load_image(
                built.image.string(), adapter_options, program, load_error));
            CHECK(program.info.has_value());
            if (program.info.has_value()) {
                CHECK(!program.info->functions.empty());
            }
        }
#endif
#if defined(KRDBG_HAVE_KR232)
        if (target == "kr232") {
            krdbg::kr232adapter::LoadedProgram program;
            krdbg::kr232adapter::Options adapter_options;
            adapter_options.source_roots = {loaded.location.root};
            std::string load_error;
            CHECK(krdbg::kr232adapter::load_image(
                built.image.string(), adapter_options, program, load_error));
            CHECK(program.info.has_value());
        }
#endif
    }

#if defined(KRDBG_HAVE_KR232)
    // kr232 kernel+user pair: no `base` in the project; the builder defaults the
    // user image to the catalog's user memory region start (0x08000000).
    const krdbg::TargetCatalogLoadResult k232 =
        krdbg::load_target_catalog(checkout_catalog("kr232").generic_string());
    CHECK(k232.ok);
    if (k232.ok) {
        scratch.write("pair/main.c", "int main(void) { return 3; }\n");
        scratch.write(
            "pair/pair.kr232proj",
            minimal_v2_project(
                "kr232", "pair",
                ",\"selections\":{\"runtime\":\"standard\",\"libraries\":[],"
                "\"kernel\":\"minimal\"}"));
        const std::string project_file = scratch.child("pair/pair.kr232proj");
        const krdbg::project::LoadResult loaded = krdbg::project::load_project(
            project_file, &k232.catalog);
        CHECK(loaded.ok);
        if (loaded.ok) {
            CHECK_EQ(loaded.project.selections.single("kernel"),
                     std::string("minimal"));
            krdbg::host::ProjectBuildOptions options;
            options.target = "kr232";
            options.source_root = loaded.location.root;
            options.cache = false;
            const krdbg::host::ProjectBuilder builder(paths);
            const krdbg::host::ProjectBuildResult built = builder.build(
                loaded.project, loaded.location, options,
                krdbg::host::ProjectBuildMode::Native);
            CHECK(built.ok);
            if (built.ok) {
                CHECK(built.plan.has_kernel());
                CHECK(!built.kernel.empty());
                CHECK(!built.kernel_map.empty());
                CHECK(std::filesystem::is_regular_file(built.image));
                CHECK(std::filesystem::is_regular_file(built.kernel));
                CHECK(std::filesystem::is_regular_file(built.kernel_map));
                krdbg::kr232adapter::LoadedProgram pair;
                krdbg::kr232adapter::Options adapter_options;
                adapter_options.source_roots = {loaded.location.root};
                std::string pair_error;
                const bool pair_loaded = krdbg::kr232adapter::load_kernel(
                    built.kernel.string(), built.image.string(),
                    adapter_options, pair, pair_error);
                CHECK(pair_loaded);
                if (!pair_loaded) {
                    std::fprintf(stderr, "pair load: %s\n",
                                 pair_error.c_str());
                } else {
                    CHECK(pair.info.has_value());
                    // RESET reloads the same pair: the host keeps both paths and
                    // replaces the target with a freshly loaded pair.
                    auto session = std::make_unique<krdbg::DebugSession>(
                        std::move(pair.target), pair.info,
                        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
                    session->set_reload(
                        [&](krdbg::IDebugTarget&, std::string& reload_error) {
                            krdbg::kr232adapter::LoadedProgram refreshed;
                            krdbg::kr232adapter::Options options;
                            options.source_roots = {loaded.location.root};
                            if (!krdbg::kr232adapter::load_kernel(
                                    built.kernel.string(), built.image.string(),
                                    options, refreshed, reload_error)) {
                                return false;
                            }
                            session->replace_target(std::move(refreshed.target),
                                                    refreshed.info);
                            return true;
                        });
                    std::string reset_error;
                    CHECK(session->restart(reset_error));
                }
            }
        }
    }
#endif
}

#if defined(KRDBG_HAVE_KR32)
// BUILD compiles and links only; the loaded program is replaced only by the
// explicit Build & Debug load. A failed adapter load leaves the previous
// program exactly as it was. `krdbg_demo` drives the same sequence in
// debugger/apps/demo/main.cpp.
KRDBG_TEST(host_build_does_not_replace_the_loaded_program_until_explicit_load) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    paths.sysroot = checkout_root() / "krc" / "sysroot";
    if (!std::filesystem::is_directory(paths.sysroot.parent_path() / "targets")) {
        return;
    }
    const krdbg::TargetCatalogLoadResult kr32 =
        krdbg::load_target_catalog(checkout_catalog("kr32").generic_string());
    CHECK(kr32.ok);
    if (!kr32.ok) {
        return;
    }
    // The program currently loaded in the debugger: the checked-in kr32 fixture.
    const std::string fixture =
        (source_root() / "tests" / "fixtures" / "kr32" / "m3.kr32")
            .generic_string();
    if (!std::filesystem::is_regular_file(fixture)) {
        return;
    }
    krdbg::kr32adapter::LoadedProgram existing;
    krdbg::kr32adapter::Options existing_options;
    if (!krdbg::kr32adapter::load_standalone(fixture, existing_options, existing,
                                             error)) {
        return;
    }
    CHECK(existing.info.has_value());
    if (!existing.info.has_value()) {
        return;
    }
    const std::uint64_t existing_pc = existing.target->pc();
    const std::size_t existing_functions = existing.info->functions.size();
    auto session = std::make_unique<krdbg::DebugSession>(
        std::move(existing.target), existing.info,
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});

    // Build a different program: compile/link only.
    ScratchTree scratch;
    scratch.write("main.c", "int main(void) { return 7; }\n");
    scratch.write("other.kr32proj", minimal_v2_project("kr32", "other"));
    const krdbg::project::LoadResult loaded = krdbg::project::load_project(
        scratch.child("other.kr32proj"), &kr32.catalog);
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::host::ProjectBuildOptions options;
    options.target = "kr32";
    options.source_root = loaded.location.root;
    options.cache = false;
    const krdbg::host::ProjectBuilder builder(paths);
    const krdbg::host::ProjectBuildResult built = builder.build(
        loaded.project, loaded.location, options,
        krdbg::host::ProjectBuildMode::Native);
    CHECK(built.ok);
    if (!built.ok) {
        return;
    }
    // Build alone leaves the loaded program untouched.
    CHECK_EQ(session->pc(), existing_pc);
    CHECK_EQ(session->info().functions.size(), existing_functions);

    // A rejected adapter load also leaves it untouched (the adapter loads into
    // temporaries and the host replaces the target only on success).
    krdbg::kr32adapter::LoadedProgram rejected;
    krdbg::kr32adapter::Options rejected_options;
    std::string rejected_error;
    CHECK(!krdbg::kr32adapter::load_standalone(
        scratch.child("not-an-image.kr32"), rejected_options, rejected,
        rejected_error));
    CHECK_EQ(session->pc(), existing_pc);
    CHECK_EQ(session->info().functions.size(), existing_functions);

    // The explicit Build & Debug load replaces the program.
    krdbg::kr32adapter::LoadedProgram replacement;
    krdbg::kr32adapter::Options replacement_options;
    replacement_options.source_roots = {loaded.location.root};
    std::string load_error;
    CHECK(krdbg::kr32adapter::load_standalone(
        built.image.string(), replacement_options, replacement, load_error));
    session->replace_target(std::move(replacement.target), replacement.info);
    CHECK(session->info().functions.size() > 0U);
    // The new program is the one just built: its source mapping names main.c.
    bool found_source = false;
    for (const krdbg::SourceFile& source : session->info().sources) {
        if (source.path.find("main.c") != std::string::npos) {
            found_source = true;
        }
    }
    CHECK(found_source);
}
#endif

// G-264: a single-source build and a one-source project build of the same
// program agree. Both resolve the catalog's default runtime and library units,
// compile them with the same flags, link them in the same order and use the
// kr232 standard -> full fallback. With the same toolchain, source root and
// linker entry/base the two images are byte-identical for every target.
KRDBG_TEST(host_build_chain_and_project_build_agree_for_every_target) {
    const std::string prefix = env_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    // Catalog assets come from the checkout's `krc/targets`, resolved through
    // the same `<sysroot>/../targets` layout the builder uses.
    paths.sysroot = checkout_root() / "krc" / "sysroot";
    if (!std::filesystem::is_directory(paths.sysroot.parent_path() / "targets")) {
        return;
    }
    krdbg::host::BuildChain chain(paths);
    krdbg::host::ProjectBuilder builder(paths);
    ScratchTree scratch;
    // Per-run stems so the two debugger test binaries can run this row
    // concurrently in the same working directory without sharing source-build
    // objects or images under build/krdbg-host/.
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();

    struct Probe {
        const char* target;
        const char* name;
        const char* source_text;
        const char* extra;
    };
    const Probe probes[] = {
        {"kr32", "plain", "int main(void) { return 3; }\n",
         ",\"base\":\"0x10000\""},
        {"kr216", "plain", "int main(void) { return 3; }\n", ""},
        {"kr232", "plain", "int main(void) { return 3; }\n", ""},
        // malloc is not in the standard package runtime: both engines retry
        // wide through the catalog's `full` fallback item.
        {"kr232", "heap",
         "extern void *malloc(unsigned int);\n"
         "int main(void) { return malloc(4) == 0; }\n",
         ""},
    };
    for (const Probe& probe : probes) {
        const std::string target = probe.target;
        const std::string stem = target + "-" + probe.name;
        const std::string source_name = std::string(probe.name) + "-" +
                                        std::to_string(stamp) + ".c";
        scratch.write(stem + "/" + source_name, probe.source_text);
        const std::string root = scratch.child(stem);
        const std::string source = scratch.child(stem + "/" + source_name);
        // One source, catalog defaults, the same link settings (kr32 compares
        // with an explicit 0x10000 base; kr216/232 take their own defaults) and
        // entry.
        scratch.write(stem + "/sample." + target + "proj",
                      "{\"format\":\"krproj\",\"version\":2,\"target\":\"" +
                          target + "\",\"name\":\"sample\",\"sources\":[\"" +
                          source_name + "\"]" + probe.extra + "}");
        const std::string project_file =
            scratch.child(stem + "/sample." + target + "proj");
        const krdbg::TargetCatalogLoadResult catalog =
            krdbg::load_target_catalog(checkout_catalog(target).generic_string());
        CHECK(catalog.ok);
        if (!catalog.ok) {
            continue;
        }
        const krdbg::project::LoadResult loaded =
            krdbg::project::load_project(project_file, &catalog.catalog);
        CHECK(loaded.ok);
        if (!loaded.ok) {
            continue;
        }
        krdbg::host::ProjectBuildOptions project_options;
        project_options.target = target;
        project_options.source_root = root;
        project_options.cache = false;
        const krdbg::host::ProjectBuildResult project_built = builder.build(
            loaded.project, loaded.location, project_options,
            krdbg::host::ProjectBuildMode::Native);
        CHECK(project_built.ok);

        krdbg::host::BuildOptions source_options;
        source_options.target = target;
        source_options.source_root = root;
        source_options.map = true;
        const krdbg::host::BuildResult source_built =
            chain.build(source, source_options);
        CHECK(source_built.ok);
        if (!project_built.ok || !source_built.ok) {
            std::fprintf(stderr, "%s: project=%s source=%s\n", stem.c_str(),
                         project_built.error.c_str(),
                         source_built.error.c_str());
            continue;
        }
        CHECK_EQ(source_built.image.extension().string(), "." + target);
        const std::string project_bytes =
            read_file_bytes(project_built.image.generic_string());
        const std::string source_bytes =
            read_file_bytes(source_built.image.generic_string());
        CHECK(!project_bytes.empty());
        CHECK(!source_bytes.empty());
        CHECK(project_bytes == source_bytes);
        if (project_bytes != source_bytes) {
            std::fprintf(stderr, "%s: source and project images differ\n",
                         stem.c_str());
        }
    }
}
#endif

// G-263(d): the single-source BuildChain resolves the same layered catalog as
// the project builder. The user layer's units resolve under the user overlay
// directory, the project layer's units under the project root, and project
// overrides user overrides toolchain.
KRDBG_TEST(host_build_chain_layers_user_and_project_catalog_overlays) {
    ScratchTree scratch;
    const std::filesystem::path prefix = scratch.path / "prefix";
    scratch.write("prefix/bin/krc", "fake krc\n");
    scratch.write("prefix/bin/krld", "fake krld\n");
    scratch.write("prefix/share/krc/sysroot/.keep", "");
    scratch.write(
        "prefix/share/krc/targets/kr32/catalog.json",
        R"json({
  "format": "krdbg-target-catalog", "version": 1,
  "target": "kr32", "display_name": "KR32",
  "project_extension": ".kr32proj",
  "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
  "default_optimization": "-O2", "supports_listings": true,
  "source_extensions": [".c", ".s"],
  "memory": {"regions": [
    {"id": "ram", "label": "RAM", "start": "0x10000", "size": "0x1000", "kind": "ram"}
  ]},
  "groups": [
    {"id": "runtime", "label": "Runtime", "section": "libraries",
     "selection": "one", "required": true,
     "items": [
       {"id": "main", "label": "Main", "default": true,
        "units": [{"path": "runtime/alpha.s", "kind": "source"}]},
       {"id": "other", "label": "Other",
        "units": [{"path": "runtime/other.s", "kind": "source"}]}
     ]},
    {"id": "libraries", "label": "Optional libraries", "section": "libraries",
     "selection": "many",
     "items": [
       {"id": "extra", "label": "Extra", "default": true,
        "units": [{"path": "runtime/beta.s", "kind": "source"}]},
       {"id": "off", "label": "Off",
        "units": [{"path": "runtime/off.s", "kind": "source"}]}
     ]}
  ]
})json");
    for (const char* relative :
         {"runtime/alpha.s", "runtime/other.s", "runtime/beta.s",
          "runtime/off.s"}) {
        scratch.write(std::string("prefix/share/krc/targets/kr32/") +
                          relative,
                      ".text\n");
    }
    scratch.write("user-config/targets/kr32/overlay.json",
                  R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":"kr32",
                    "groups":[
                      {"id":"runtime","items":[
                        {"id":"main","units":[{"path":"runtime/user.s","kind":"source"}]}]},
                      {"id":"libraries","items":[
                        {"id":"userlib","label":"User lib","default":true,
                         "units":[{"path":"runtime/user-lib.s","kind":"source"}]}]}
                    ]})json");
    scratch.write("user-config/targets/kr32/runtime/user.s", ".text\n");
    scratch.write("user-config/targets/kr32/runtime/user-lib.s", ".text\n");
    scratch.write(".krdbg/targets/kr32/overlay.json",
                  R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":"kr32",
                    "groups":[
                      {"id":"runtime","items":[
                        {"id":"main","units":[{"path":"proj/runtime.s","kind":"source"}]}]},
                      {"id":"libraries","items":[
                        {"id":"projlib","label":"Project lib","default":true,
                         "units":[{"path":"proj/lib.s","kind":"source"}]}]}
                    ]})json");
    scratch.write("proj/runtime.s", ".text\n");
    scratch.write("proj/lib.s", ".text\n");
    scratch.write("program.s", ".text\n.global main\nmain:\n RET\n");

    krdbg::host::ToolchainPaths paths;
    paths.prefix = prefix;
    paths.krc = prefix / "bin" / "krc";
    paths.krld = prefix / "bin" / "krld";
    paths.sysroot = prefix / "share" / "krc" / "sysroot";
    paths.user_config_directory = scratch.path / "user-config";
    krdbg::host::BuildChain chain(paths);

    const std::string project_runtime =
        (scratch.path / "proj" / "runtime.s").generic_string();
    const std::string user_runtime =
        (scratch.path / "user-config" / "targets" / "kr32" / "runtime" /
         "user.s")
            .generic_string();
    const std::string user_library =
        (scratch.path / "user-config" / "targets" / "kr32" / "runtime" /
         "user-lib.s")
            .generic_string();
    const std::string project_library =
        (scratch.path / "proj" / "lib.s").generic_string();
    const std::string base_library =
        (prefix / "share" / "krc" / "targets" / "kr32" / "runtime" / "beta.s")
            .generic_string();
    const std::string base_runtime =
        (prefix / "share" / "krc" / "targets" / "kr32" / "runtime" /
         "alpha.s")
            .generic_string();
    const std::string off_library =
        (prefix / "share" / "krc" / "targets" / "kr32" / "runtime" / "off.s")
            .generic_string();
    const std::string program = (scratch.path / "program.s").generic_string();

    krdbg::host::BuildOptions build;
    build.target = "kr32";
    build.project_overlay_root = scratch.text();
    const krdbg::host::BuildResult layered =
        chain.build(scratch.path / "program.s", build);
    CHECK_EQ(layered.commands.size(), static_cast<std::size_t>(1));
    if (layered.commands.size() == 1U) {
        const std::vector<std::string>& link = layered.commands.front();
        const auto position = [&link](const std::string& token) {
            const auto found = std::find(link.begin(), link.end(), token);
            return found == link.end()
                       ? std::vector<std::string>::difference_type{-1}
                       : found - link.begin();
        };
        const auto runtime_at = position(project_runtime);
        const auto program_at = position(program);
        const auto base_at = position(base_library);
        const auto user_at = position(user_library);
        const auto project_at = position(project_library);
        CHECK(runtime_at >= 0);
        CHECK(program_at > runtime_at);
        CHECK(base_at > program_at);
        CHECK(user_at > base_at);
        CHECK(project_at > user_at);
        CHECK_EQ(position(user_runtime), -1);
        CHECK_EQ(position(base_runtime), -1);
        CHECK_EQ(position(off_library), -1);
    }

    // Without the project layer the user overlay's runtime and library units
    // apply; the project-only item is gone.
    build.project_overlay_root.clear();
    const krdbg::host::BuildResult user_only =
        chain.build(scratch.path / "program.s", build);
    CHECK_EQ(user_only.commands.size(), static_cast<std::size_t>(1));
    if (user_only.commands.size() == 1U) {
        const std::vector<std::string>& link = user_only.commands.front();
        const auto contains = [&link](const std::string& token) {
            return std::find(link.begin(), link.end(), token) != link.end();
        };
        CHECK(contains(user_runtime));
        CHECK(contains(user_library));
        CHECK(!contains(project_runtime));
        CHECK(!contains(project_library));
        CHECK(!contains(base_runtime));
    }
}

// The shared layer-path helper the project builder and BuildChain both use:
// toolchain sysroot path plus optional user/project overlays; workspace user
// settings (in the project's .krdbg directory) name the same document as the
// project overlay and are loaded once as the project layer.
KRDBG_TEST(host_catalog_layer_paths_select_and_dedupe_overlays) {
    const std::string sysroot = "C:/toolchain/share/krc/sysroot";
    const krdbg::TargetCatalogLayerPaths plain =
        krdbg::host::catalog_build::catalog_layer_paths(sysroot, "", "", "kr32");
    CHECK_EQ(plain.toolchain,
             krdbg::target_catalog_path_from_sysroot(sysroot, "kr32"));
    CHECK(plain.user.file.empty());
    CHECK(plain.project.file.empty());

    const krdbg::TargetCatalogLayerPaths layered =
        krdbg::host::catalog_build::catalog_layer_paths(
            sysroot, "C:/config/krdbg", "C:/work/app", "kr232");
    CHECK_EQ(layered.user.file,
             std::string("C:/config/krdbg/targets/kr232/overlay.json"));
    CHECK(layered.user.asset_root.empty());
    CHECK_EQ(layered.project.file,
             std::string("C:/work/app/.krdbg/targets/kr232/overlay.json"));
    CHECK_EQ(layered.project.asset_root, std::string("C:/work/app"));

    const krdbg::TargetCatalogLayerPaths workspace =
        krdbg::host::catalog_build::catalog_layer_paths(
            sysroot, "C:/work/app/.krdbg", "C:/work/app", "kr232");
    CHECK(workspace.user.file.empty());
    CHECK_EQ(workspace.project.file,
             std::string("C:/work/app/.krdbg/targets/kr232/overlay.json"));
    CHECK_EQ(workspace.project.asset_root, std::string("C:/work/app"));
}

// The demo host's catalog cache identity is content-aware: same-size rewrites,
// removals and additions of an overlay or base document all change the
// signature, and an unchanged set keeps it stable.
KRDBG_TEST(host_catalog_layer_signature_tracks_overlay_and_base_content) {
    ScratchTree scratch;
    const std::string base = scratch.child("catalog.json");
    const std::string user = scratch.child("user/overlay.json");
    const std::string project = scratch.child("project/overlay.json");
    scratch.write("catalog.json", "base-one\n");
    scratch.write("user/overlay.json", "user-one\n");
    scratch.write("project/overlay.json", "project-one\n");
    krdbg::TargetCatalogOverlayLayer user_layer;
    user_layer.file = user;
    krdbg::TargetCatalogOverlayLayer project_layer;
    project_layer.file = project;
    const std::vector<std::string> candidates = {base};
    const auto signature = [&]() {
        return krdbg::host::catalog_build::catalog_layer_signature(
            candidates, user_layer, project_layer);
    };
    const std::string start = signature();
    CHECK_EQ(signature(), start);

    scratch.write("project/overlay.json", "project-two\n");
    const std::string project_edited = signature();
    CHECK(project_edited != start);

    scratch.write("user/overlay.json", "user-two\n");
    const std::string user_edited = signature();
    CHECK(user_edited != project_edited);

    scratch.write("catalog.json", "base-two\n");
    const std::string base_edited = signature();
    CHECK(base_edited != user_edited);

    std::error_code code;
    std::filesystem::remove(project, code);
    CHECK(!code);
    const std::string project_removed = signature();
    CHECK(project_removed != base_edited);

    project_layer.file = scratch.child("project/new-overlay.json");
    const std::string absent = signature();
    scratch.write("project/new-overlay.json", "new\n");
    const std::string present = signature();
    CHECK(present != absent);
    CHECK(present != project_removed);
}
