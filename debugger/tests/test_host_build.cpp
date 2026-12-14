#include "test_framework.h"

#include "build_chain.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "krdbg/session.h"

#if defined(KRDBG_HAVE_KR16)
#include "kr16_adapter.h"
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
    if (defaulted.ok) {
        CHECK(link_has_gc(defaulted));
    }
    build.gc_sections = false;
    const krdbg::host::BuildResult opted_out = chain.build(source, build);
    CHECK(opted_out.ok);
    if (opted_out.ok) {
        CHECK(!link_has_gc(opted_out));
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
            const std::string source_path = loaded.info->sources.front().path;
            auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
            krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
            const krdbg::StopResult stopped =
                session.run_to_line(source_path, 3);
            CHECK(stopped.kind == krdbg::StopKind::Retired ||
                  stopped.kind == krdbg::StopKind::Halted);
            CHECK(!session.info().functions.empty());
            // A line step is what the UI's OVER button and F10 ask for: it must
            // retire and move the program counter, or stepping is a no-op in the
            // debugger however well the adapter steps.
            const std::uint64_t before = session.pc();
            const krdbg::StopResult stepped =
                session.step(krdbg::StepMode::LineOver);
            CHECK(stepped.kind == krdbg::StopKind::Retired);
            CHECK(session.pc() != before);
            // From the entry point, where the debugger starts and where a reader
            // first presses OVER, the program counter is inside the start-up
            // routine: a line step must leave it there for a later line rather
            // than report success at the same address.
            const std::uint64_t entry = session.pc();
            const krdbg::StopResult first =
                session.step(krdbg::StepMode::LineOver);
            CHECK(first.kind == krdbg::StopKind::Retired);
            CHECK(session.pc() != entry);
        }
    }
#endif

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
            const std::string source_path = loaded.info->sources.front().path;
            auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
            krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
            const krdbg::StopResult stopped =
                session.run_to_line(source_path, 3);
            CHECK(stopped.kind == krdbg::StopKind::Retired ||
                  stopped.kind == krdbg::StopKind::Halted);
            CHECK(!session.info().functions.empty());
            // A line step is what the UI's OVER button and F10 ask for: it must
            // retire and move the program counter, or stepping is a no-op in the
            // debugger however well the adapter steps.
            const std::uint64_t before = session.pc();
            const krdbg::StopResult stepped =
                session.step(krdbg::StepMode::LineOver);
            CHECK(stepped.kind == krdbg::StopKind::Retired);
            CHECK(session.pc() != before);
            // From the entry point, where the debugger starts and where a reader
            // first presses OVER, the program counter is inside the start-up
            // routine: a line step must leave it there for a later line rather
            // than report success at the same address.
            const std::uint64_t entry = session.pc();
            const krdbg::StopResult first =
                session.step(krdbg::StepMode::LineOver);
            CHECK(first.kind == krdbg::StopKind::Retired);
            CHECK(session.pc() != entry);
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
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
            saw_fileio = saw_fileio || argument.find("fileio_full") != std::string::npos;
        }
    }
    CHECK(saw_fileio);
    CHECK(saw_libc);
    if (built.ok) {
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = {root};
        CHECK(krdbg::kr232adapter::load_image(built.image.string(),
                                             adapter_options, loaded, error));
        CHECK(loaded.info.has_value());
    }
}

KRDBG_TEST(host_build_chain_prefers_fileio_before_libc_for_kr232) {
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
    for (const std::vector<std::string>& command : built.commands) {
        for (const std::string& argument : command) {
            saw_fileio = saw_fileio || argument.find("fileio_full") != std::string::npos;
            saw_libc = saw_libc || argument.find("libc_full") != std::string::npos;
            saw_gc = saw_gc || argument == "--gc-sections";
        }
    }
    // putchar is in fileio_full.s: the fileio-only retry must satisfy the link
    // without compiling or linking libc_full, under the default GC.
    CHECK(saw_fileio);
    CHECK(!saw_libc);
    CHECK(saw_gc);
    if (built.ok) {
        krdbg::kr232adapter::LoadedProgram loaded;
        krdbg::kr232adapter::Options adapter_options;
        adapter_options.source_roots = {root};
        CHECK(krdbg::kr232adapter::load_image(built.image.string(),
                                             adapter_options, loaded, error));
        CHECK(loaded.info.has_value());
    }
    // The explicit opt-out keeps the fileio-only recipe and only drops the
    // --gc-sections flag.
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
    CHECK(!opted_out_libc);
    CHECK(!opted_out_gc);
}
#endif