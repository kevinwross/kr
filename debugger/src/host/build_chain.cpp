#include "build_chain.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "krc/target/target.h"
#include "process.h"
#include "tool_settings.h"

namespace krdbg::host {
namespace {

std::filesystem::path executable(const std::filesystem::path& directory,
                                 const std::string& name) {
#if defined(_WIN32)
    return directory / (name + ".exe");
#else
    return directory / name;
#endif
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return value;
}

void append(std::string& log, const std::string& text) {
    if (!text.empty()) {
        log += text;
        if (log.back() != '\n') {
            log.push_back('\n');
        }
    }
}

} // namespace

bool discover_toolchain(const std::filesystem::path& prefix,
                        ToolchainPaths& paths, std::string& error) {
    if (prefix.empty()) {
        error = "toolchain prefix is empty";
        return false;
    }
    paths.prefix = prefix;
    // An installed prefix keeps the tools in bin/; a build collection (the tree's
    // canonical bin/ and bin/debug/) keeps them directly in the collection root.
    paths.krc = executable(prefix / "bin", "krc");
    paths.krld = executable(prefix / "bin", "krld");
    if (!std::filesystem::exists(paths.krc) || !std::filesystem::exists(paths.krld)) {
        paths.krc = executable(prefix, "krc");
        paths.krld = executable(prefix, "krld");
    }
    paths.sysroot = prefix / "share" / "krc" / "sysroot";
    if (!std::filesystem::exists(paths.krc)) {
        error = "krc is not installed under " + paths.krc.string();
        return false;
    }
    if (!std::filesystem::exists(paths.krld)) {
        error = "krld is not installed under " + paths.krld.string();
        return false;
    }
    if (!std::filesystem::exists(paths.sysroot)) {
        error = "the target sysroot is not installed under " +
                paths.sysroot.string();
        return false;
    }
    return true;
}

bool gc_sections_enabled(const BuildOptions& options) {
    return options.gc_sections.value_or(options.target == "kr216" ||
                                        options.target == "kr232");
}

std::vector<std::filesystem::path> kr232_far_packages(
    const ToolchainPaths& paths) {
    std::vector<std::filesystem::path> packages;
    const std::filesystem::path directory =
        paths.sysroot / "kr232" / "lib" / "debug-runtime" / "far";
    std::error_code code;
    std::filesystem::directory_iterator iterator(directory, code);
    if (code) {
        return packages;
    }
    while (iterator != std::filesystem::directory_iterator()) {
        std::error_code entry_code;
        const std::filesystem::path candidate = iterator->path();
        if (iterator->is_regular_file(entry_code) && !entry_code &&
            candidate.extension() == ".kro") {
            packages.push_back(candidate);
        }
        iterator.increment(code);
        if (code) {
            return {};
        }
    }
    std::sort(packages.begin(), packages.end(),
              [](const std::filesystem::path& left,
                 const std::filesystem::path& right) {
                  return left.generic_string() < right.generic_string();
              });
    return packages;
}

BuildChain::BuildChain(ToolchainPaths paths) : paths_(std::move(paths)) {}

BuildResult BuildChain::build(const std::filesystem::path& source,
                              const BuildOptions& options) const {
    BuildResult result;
    const std::string extension = lower(source.extension().string());
    const bool assembly = extension == ".s";
    if (!assembly && extension != ".c" && extension != ".cpp" &&
        extension != ".cc" && extension != ".cxx") {
        result.error = "unsupported source type '" + extension + "'";
        return result;
    }
    if (!krdbg::is_supported_target(options.target)) {
        result.error = "unsupported target '" + options.target +
                       "' (expected " + krdbg::supported_targets_text() + ")";
        return result;
    }
    // -O2 is the compiler default and the family default for source builds.
    // Validate here so a bad settings file names the field instead of failing
    // inside krc.
    if (options.optimization != "-O0" && options.optimization != "-O1" &&
        options.optimization != "-O2") {
        result.error = "unsupported optimization '" + options.optimization +
                       "' (expected -O0, -O1 or -O2)";
        return result;
    }

    std::error_code code;
    const std::filesystem::path output_directory =
        std::filesystem::current_path(code) / "build" / "krdbg-host";
    if (code) {
        result.error = "cannot resolve the build directory";
        return result;
    }
    std::filesystem::create_directories(output_directory, code);
    if (code) {
        result.error = "cannot create " + output_directory.string();
        return result;
    }

    const std::string stem = source.stem().string();
    // The image suffix comes from the compiler's one table, so a target added
    // there produces the right file name here without another branch.
    const auto target_id = krc::target::parse_target(options.target);
    const std::string image_suffix =
        target_id.has_value()
            ? std::string(krc::target::image_extension(*target_id))
            : std::string(".bin");
    const std::filesystem::path image = output_directory / (stem + image_suffix);
    const std::filesystem::path object = output_directory / (stem + ".kro");

    std::vector<std::string> common = {
        "--target=" + options.target,
        "--sysroot=" + paths_.sysroot.string(),
    };
    // Leave -O2 off the command line: it is the compiler default. An explicit
    // lower level is a deliberate debugging choice and is passed through.
    if (options.optimization != "-O2") {
        common.push_back(options.optimization);
    }
    for (const std::string& define : options.defines) {
        common.push_back("-D" + define);
    }
    for (const std::string& include : options.include_paths) {
        common.push_back("-I" + include);
    }
    if (options.listing) {
        common.push_back("-l");
    }

    // Every process the build starts is recorded before it runs, so a failed
    // tool can name the exact command and the settings tests can assert what
    // reached the command line without scraping the output.
    const auto run = [&result](const std::filesystem::path& executable,
                               const std::vector<std::string>& arguments) {
        std::vector<std::string> command;
        command.push_back(executable.string());
        command.insert(command.end(), arguments.begin(), arguments.end());
        result.commands.push_back(std::move(command));
        return run_process(executable, arguments);
    };

    std::vector<std::string> runtime;
    if (options.target == "kr232") {
        // The startup is assembled here because the prefix ships its source.
        const std::filesystem::path crt_object =
            output_directory / (stem + "-crt0.kro");
        std::vector<std::string> crt = common;
        crt.push_back("-c");
        crt.push_back((paths_.sysroot / "kr232" / "lib" / "crt0.s").string());
        crt.push_back("-o");
        crt.push_back(crt_object.string());
        const ProcessResult crt_compiled = run(paths_.krc, crt);
        append(result.log, crt_compiled.output);
        if (crt_compiled.exit_code != 0) {
            result.error = "krc failed to assemble the kr232 startup";
            return result;
        }
        runtime.push_back(crt_object.string());
        // The packages the prefix installs beside the startup: a program that
        // includes <kr232/cons.h> and its neighbours needs these objects, and a
        // chain that linked only the startup reported every such program as an
        // undefined symbol. Every object in the directory is taken, so a package
        // added to the prefix needs no change here.
        const std::filesystem::path package_directory =
            paths_.sysroot / "kr232" / "lib";
        std::error_code ignored;
        std::vector<std::filesystem::path> packages;
        for (const auto& entry :
             std::filesystem::directory_iterator(package_directory, ignored)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".kro") {
                continue;
            }
            packages.push_back(entry.path());
        }
        std::sort(packages.begin(), packages.end());
        for (const std::filesystem::path& package : packages) {
            runtime.push_back(package.string());
        }
    }
    if (options.target == "kr216") {
        // The compiler tests' recipe: compile the five runtime sources, then link
        // the program object with krld and no explicit --target. The staging target
        // in krc/CMakeLists puts the sources beside the other staged runtimes.
        std::vector<std::string> objects;
        if (assembly) {
            objects.push_back(source.string());
        } else {
            std::vector<std::string> compile = common;
            compile.push_back("-c");
            compile.push_back(source.string());
            compile.push_back("-o");
            compile.push_back(object.string());
            const ProcessResult compiled = run(paths_.krc, compile);
            append(result.log, compiled.output);
            if (compiled.exit_code != 0) {
                result.error = "krc failed";
                return result;
            }
            objects.push_back(object.string());
        }
        std::vector<std::string> runtime_objects;
        for (const char* name : {"crt0.s", "syscalls.s", "eh.s", "libc.c", "display.c"}) {
            const std::filesystem::path runtime_source =
                paths_.sysroot / "kr216" / "lib" / name;
            if (!std::filesystem::exists(runtime_source)) {
                result.error = "the kr216 runtime is not staged under " +
                               runtime_source.string();
                return result;
            }
            std::filesystem::path runtime_object =
                output_directory / (stem + "-" + std::filesystem::path(name).stem().string() +
                                    ".kro");
            std::vector<std::string> compile = common;
            compile.push_back("-c");
            compile.push_back(runtime_source.string());
            compile.push_back("-o");
            compile.push_back(runtime_object.string());
            const ProcessResult compiled = run(paths_.krc, compile);
            append(result.log, compiled.output);
            if (compiled.exit_code != 0) {
                result.error = std::string("krc failed to compile the kr216 runtime ") + name;
                return result;
            }
            runtime_objects.push_back(runtime_object.string());
        }
        std::vector<std::string> link = objects;
        link.insert(link.end(), runtime_objects.begin(), runtime_objects.end());
        link.push_back("-o");
        link.push_back(image.string());
        // The runtime objects are compiled for kr216, but a raw `.s` program is
        // assembled by krld itself, which otherwise defaults to kr32. Name the
        // target so the assembly and the compiled runtime agree.
        if (assembly) {
            link.push_back("--target=" + options.target);
        }
        link.push_back("--entry=" + options.entry);
        if (gc_sections_enabled(options)) {
            link.push_back("--gc-sections");
        }
        if (options.map) {
            link.push_back("--map=" + image.string() + ".map");
        }
        if (!options.source_root.empty()) {
            link.push_back("--source-root=" + options.source_root);
        }
        const ProcessResult linked = run(paths_.krld, link);
        append(result.log, linked.output);
        if (linked.exit_code != 0) {
            result.error = "krld failed";
            return result;
        }
    } else if (options.target == "kr32") {
        runtime = {
            (paths_.sysroot / "kr32" / "lib" / "crt0.s").string(),
            (paths_.sysroot / "kr32" / "lib" / "fileio.s").string(),
            (paths_.sysroot / "kr32" / "lib" / "eh.s").string(),
        };
        // The shared display device: a guest that calls display_* links the
        // staged display object and its SYS 60 trampoline, the same way the
        // CMake runtime recipe does. Older prefixes carry neither file.
        for (const char* name : {"display.kro", "display_call.s"}) {
            const std::filesystem::path display =
                paths_.sysroot / "kr32" / "lib" / name;
            if (std::filesystem::exists(display)) {
                runtime.push_back(display.string());
            }
        }
        runtime.push_back(
            (paths_.sysroot / "kr32" / "lib" / "libkrcrt.kro").string());
    }

    if (options.target != "kr216") {
        // kr32 and kr232 link their object with the prefix's runtime objects;
        // kr216 took its own path above.
        std::vector<std::string> objects;
        if (assembly) {
            objects.push_back(source.string());
        } else {
            std::vector<std::string> compile = common;
            compile.push_back("-c");
            compile.push_back(source.string());
            compile.push_back("-o");
            compile.push_back(object.string());
            const ProcessResult compiled =
                run(paths_.krc, compile);
            append(result.log, compiled.output);
            if (compiled.exit_code != 0) {
                result.error = "krc failed";
                return result;
            }
            objects.push_back(object.string());
        }

        std::vector<std::string> link = objects;
        link.insert(link.end(), runtime.begin(), runtime.end());
        link.push_back("-o");
        link.push_back(image.string());
        // A raw `.s` program is assembled by krld, which defaults to kr32 when
        // no target is named; pass the build target so kr216/kr232 assembly is
        // parsed by its own assembler.
        if (assembly) {
            link.push_back("--target=" + options.target);
        }
        // A kr232 container records its base itself; a kernel image is based at 0.
        if (options.target != "kr232") {
            link.push_back("--base=" + options.base);
        }
        link.push_back("--entry=" + options.entry);
        if (gc_sections_enabled(options)) {
            link.push_back("--gc-sections");
        }
        if (options.map) {
            link.push_back("--map=" + image.string() + ".map");
        }
        if (!options.source_root.empty()) {
            link.push_back("--source-root=" + options.source_root);
        }
        const ProcessResult linked =
            run(paths_.krld, link);
        append(result.log, linked.output);
        bool link_ok = linked.exit_code == 0;
        if (!link_ok && options.target == "kr232" && !assembly) {
            // The default kr232 source image links the startup and the small
            // device packages. Programs that use malloc, printf, stdio or the
            // file API leave symbols unresolved; the prefix stages the full
            // runtime sources beside the packages. `putchar`/`exit` and the file
            // API live in fileio_full.s, not libc_full.c, so retry with fileio
            // alone first: a putchar-only program then loads ~238 B instead of
            // the full ~60 KB library. Only when that still leaves a symbol
            // unresolved does the chain link libc_full, fileio_full and eh and
            // recompile the program and large runtime with wide calls.
            const std::filesystem::path full_runtime =
                paths_.sysroot / "kr232" / "lib" / "debug-runtime";
            const auto compile_with = [&](const std::filesystem::path& runtime_source,
                                          const std::string& suffix,
                                          bool far_calls) {
                std::filesystem::path runtime_object =
                    output_directory / (stem + "-" + suffix + ".kro");
                std::vector<std::string> compile = common;
                if (far_calls) {
                    compile.push_back("--far-calls");
                }
                compile.push_back("-c");
                compile.push_back(runtime_source.string());
                compile.push_back("-o");
                compile.push_back(runtime_object.string());
                const ProcessResult compiled = run(paths_.krc, compile);
                append(result.log, compiled.output);
                if (compiled.exit_code != 0) {
                    return std::filesystem::path{};
                }
                return runtime_object;
            };
            const auto add_link_tail = [&](std::vector<std::string>& args) {
                args.push_back("-o");
                args.push_back(image.string());
                args.push_back("--entry=" + options.entry);
                if (gc_sections_enabled(options)) {
                    args.push_back("--gc-sections");
                }
                if (options.map) {
                    args.push_back("--map=" + image.string() + ".map");
                }
                if (!options.source_root.empty()) {
                    args.push_back("--source-root=" + options.source_root);
                }
            };
            std::filesystem::path fileio_object = compile_with(
                full_runtime / "fileio_full.s", "debug-fileio_full", true);
            if (!fileio_object.empty()) {
                std::vector<std::string> fileio_link = {object.string()};
                fileio_link.insert(fileio_link.end(), runtime.begin(), runtime.end());
                fileio_link.push_back(fileio_object.string());
                add_link_tail(fileio_link);
                const ProcessResult retried =
                    run(paths_.krld, fileio_link);
                append(result.log, retried.output);
                link_ok = retried.exit_code == 0;
            }
            if (!link_ok) {
                // Narrow prebuilt packages can overflow rel16 once the full
                // runtime is linked wide (cons_putc -> __kr232_syscall6). The
                // sysroot stages far-call package copies beside the runtime
                // sources; the full fallback requires them while the fileio-only
                // probe above keeps the narrow-first shape.
                const auto far_packages = kr232_far_packages(paths_);
                if (far_packages.empty()) {
                    result.error =
                        "the toolchain prefix is missing the staged KR232 far-call packages at " +
                        (full_runtime / "far").string() +
                        "; refresh the toolchain prefix for the full-runtime fallback";
                    return result;
                }
                std::vector<std::string> fallback_runtime;
                if (!runtime.empty()) {
                    fallback_runtime.push_back(runtime.front());
                }
                for (const auto& package : far_packages) {
                    fallback_runtime.push_back(package.string());
                }
                const auto libc_object = compile_with(
                    full_runtime / "libc_full.c", "debug-libc_full", true);
                if (fileio_object.empty()) {
                    fileio_object = compile_with(
                        full_runtime / "fileio_full.s", "debug-fileio_full", true);
                }
                if (!libc_object.empty() && !fileio_object.empty()) {
                    std::vector<std::string> far_program = common;
                    far_program.push_back("--far-calls");
                    far_program.push_back("-c");
                    far_program.push_back(source.string());
                    far_program.push_back("-o");
                    far_program.push_back(object.string());
                    const ProcessResult recompiled =
                        run(paths_.krc, far_program);
                    append(result.log, recompiled.output);
                    if (recompiled.exit_code == 0) {
                        std::vector<std::string> fallback = {object.string()};
                        fallback.insert(fallback.end(), fallback_runtime.begin(),
                                        fallback_runtime.end());
                        fallback.push_back(libc_object.string());
                        fallback.push_back(fileio_object.string());
                        const auto eh_object =
                            compile_with(full_runtime / "eh.s", "debug-eh", false);
                        if (!eh_object.empty()) {
                            fallback.push_back(eh_object.string());
                        }
                        add_link_tail(fallback);
                        const ProcessResult retried =
                            run(paths_.krld, fallback);
                        append(result.log, retried.output);
                        link_ok = retried.exit_code == 0;
                    }
                }
            }
        }
        if (!link_ok) {
            result.error = "krld failed";
            return result;
        }
    }

    if (!std::filesystem::exists(image)) {
        result.error = "the build did not write " + image.string();
        return result;
    }
    result.ok = true;
    result.image = image;
    return result;
}

} // namespace krdbg::host
