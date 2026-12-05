// A headless, repeatable micro-benchmark for the debugger's per-frame hot paths.
//
// The gate does not run this (there are no wall-clock assertions); it is the
// measurement tool behind docs/perf-baseline.md. It links the real krdbg_ui /
// krdbg_core libraries against the header-only TestScene harness so a number
// here tracks the code the windowed host runs.
//
// Usage: debugger_bench [--iterations N] [--warmup N] [--scenario NAME]
//                       [--work DIR] [--tsv FILE]
// Scenarios:
//   idle          loaded fake scene, PC static: render loop
//   source        loaded scene whose source is a large on-disk file
//   com           loaded scene with a full COM scrollback
//   display       loaded scene with the text DISPLAY tab open
//   tick          running scene: surface.tick() + render per frame
//
// The output is stable machine-readable lines: "name<TAB>ns_per_frame<TAB>frames".

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fake_debug_info.h"
#include "fake_target.h"
#include "krdbg/canvas.h"
#include "krdbg/debug_info.h"
#include "krdbg/session.h"
#include "krdbg/surface.h"
#include "test_scene.h"

namespace {

namespace fs = std::filesystem;
using krdbg::Canvas;
using krdbg::DebugInfo;
using krdbg::DebugSession;
using krdbg::DebuggerSurface;
using krdbg::FakeTarget;
using krdbg::ProgramInfo;

// A scene built directly so a benchmark can replace the debug payload (the
// shipped TestScene always pairs FakeTarget with make_fake_debug_info).
struct BenchScene {
    krdbg::test::FakeHost host;
    std::unique_ptr<DebugSession> session;
    std::unique_ptr<DebuggerSurface> surface;
    FakeTarget* target = nullptr;

    BenchScene(DebugInfo info, bool has_com, bool has_video, bool has_display) {
        host.values.values["vm.time_slice"] = std::int64_t{10000};
        auto fake = std::make_unique<FakeTarget>(has_com, has_video, has_display);
        target = fake.get();
        session = std::make_unique<DebugSession>(
            std::move(fake), std::optional<DebugInfo>{std::move(info)},
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        surface = std::make_unique<DebuggerSurface>(*session, host);
        surface->resize(1440, 900);
        surface->set_program_info(
            ProgramInfo{"examples/fake/main.c", "fake.kr32", 0x1000, true});
    }

    void render(Canvas& canvas) { surface->render(canvas); }
};

std::string make_large_source(const fs::path& directory, int lines) {
    const fs::path file = directory / "large_source.c";
    std::ofstream out(file, std::ios::binary);
    for (int index = 0; index < lines; ++index) {
        out << "line " << (index + 1) << ": a representative statement;\n";
    }
    out.close();
    return file.generic_string();
}

// The fake payload's first source is pointed at an on-disk file with `lines`
// lines so the SOURCE panel has a realistic (and large) text body. The line
// table keeps referring to that source id (1), so sync_source follows the PC.
DebugInfo large_source_info(const fs::path& directory, int lines) {
    DebugInfo info = krdbg::make_fake_debug_info();
    const std::string path = make_large_source(directory, lines);
    for (krdbg::SourceFile& source : info.sources) {
        if (source.id == 1) {
            source.path = path;
            source.name = "large_source.c";
            break;
        }
    }
    return info;
}

DebugInfo plain_info() { return krdbg::make_fake_debug_info(); }

struct Options {
    int iterations = 240;
    int warmup = 20;
    std::string scenario = "all";
    fs::path work = fs::current_path();
    std::string tsv;
};

double ns_per_frame(int iterations, const std::function<void()>& frame) {
    // One throwaway call so lazy allocations are not part of the sample.
    frame();
    const auto start = std::chrono::steady_clock::now();
    for (int index = 0; index < iterations; ++index) {
        frame();
    }
    const auto end = std::chrono::steady_clock::now();
    const double ns =
        std::chrono::duration<double, std::nano>(end - start).count();
    return ns / static_cast<double>(std::max(1, iterations));
}

bool wanted(const Options& options, std::string_view name) {
    return options.scenario == "all" || options.scenario == name;
}

struct Sample {
    std::string name;
    double ns_per_frame = 0.0;
    int frames = 0;
};

void report(std::vector<Sample>& samples, const std::string& tsv) {
    std::string text;
    for (const Sample& sample : samples) {
        char line[160] = {};
        std::snprintf(line, sizeof(line), "%s\t%.1f\t%d\n", sample.name.c_str(),
                      sample.ns_per_frame, sample.frames);
        text += line;
        std::printf("%s", line);
    }
    if (!tsv.empty()) {
        std::ofstream out(tsv, std::ios::binary);
        out << text;
    }
}

int run_benchmarks(const Options& options, std::vector<Sample>& samples) {
    std::error_code code;
    const fs::path work = fs::absolute(options.work, code);
    fs::create_directories(work, code);
    const int iterations = std::max(1, options.iterations);
    const int warmup = std::max(0, options.warmup);

    if (wanted(options, "idle")) {
        krdbg::test::TestScene scene(/*loaded=*/true);
        Canvas canvas(scene.surface->width(), scene.surface->height());
        for (int index = 0; index < warmup; ++index) {
            scene.surface->render(canvas);
        }
        const double ns = ns_per_frame(iterations, [&] { scene.surface->render(canvas); });
        samples.push_back({"render_idle", ns, iterations});
    }

    if (wanted(options, "source")) {
        BenchScene scene(large_source_info(work, 20000), /*has_com=*/true,
                         /*has_video=*/true, /*has_display=*/false);
        Canvas canvas(scene.surface->width(), scene.surface->height());
        for (int index = 0; index < warmup; ++index) {
            scene.surface->render(canvas);
        }
        const double ns = ns_per_frame(iterations, [&] { scene.surface->render(canvas); });
        samples.push_back({"render_large_source", ns, iterations});
    }

    if (wanted(options, "com")) {
        krdbg::test::TestScene scene(/*loaded=*/true);
        std::string output;
        for (int line = 0; line < 5000; ++line) {
            output += "guest console line ";
            output += std::to_string(line);
            output += '\n';
        }
        scene.fake_target->com().push_output(output);
        Canvas canvas(scene.surface->width(), scene.surface->height());
        // Drain the port (poll_com reads at most 4096 bytes per render).
        for (int index = 0; index < warmup; ++index) {
            scene.surface->render(canvas);
        }
        const double ns = ns_per_frame(iterations, [&] { scene.surface->render(canvas); });
        samples.push_back({"render_com_scrollback", ns, iterations});
    }

    if (wanted(options, "display")) {
        krdbg::test::TestScene scene(/*loaded=*/true, /*running=*/false,
                                     /*kernel_supported=*/false, /*has_com=*/true,
                                     /*has_video=*/true, /*has_display=*/true);
        const krdbg::Rect tab = scene.surface->layout().video_tab_display;
        scene.click(tab.x + tab.width / 2, tab.y + tab.height / 2);
        Canvas canvas(scene.surface->width(), scene.surface->height());
        for (int index = 0; index < warmup; ++index) {
            scene.surface->render(canvas);
        }
        const double ns = ns_per_frame(iterations, [&] {
            // Mutate one cell per frame so the DISPLAY dirty path does real work
            // (the common case: a guest rewrites a few terminal cells).
            scene.fake_target->display_source().set_char(
                3, 5, static_cast<std::uint16_t>('A' + (iterations & 1)));
            scene.surface->render(canvas);
        });
        samples.push_back({"render_display_dirty", ns, iterations});
    }

    if (wanted(options, "tick")) {
        krdbg::test::TestScene scene(/*loaded=*/true, /*running=*/true,
                                     /*kernel_supported=*/false, /*has_com=*/true,
                                     /*has_video=*/true, /*has_display=*/true);
        Canvas canvas(scene.surface->width(), scene.surface->height());
        for (int index = 0; index < warmup; ++index) {
            scene.surface->tick();
            scene.surface->render(canvas);
        }
        const double ns = ns_per_frame(iterations, [&] {
            scene.surface->tick();
            scene.surface->render(canvas);
        });
        samples.push_back({"tick_and_render", ns, iterations});
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        const auto next = [&](std::string& out) {
            if (index + 1 < argc) {
                out = argv[++index];
                return true;
            }
            return false;
        };
        std::string value;
        if (argument == "--iterations" && next(value)) {
            options.iterations = std::atoi(value.c_str());
        } else if (argument == "--warmup" && next(value)) {
            options.warmup = std::atoi(value.c_str());
        } else if (argument == "--scenario" && next(value)) {
            options.scenario = value;
        } else if (argument == "--work" && next(value)) {
            options.work = value;
        } else if (argument == "--tsv" && next(value)) {
            options.tsv = value;
        } else {
            std::fprintf(stderr,
                         "usage: debugger_bench [--iterations N] [--warmup N]\n"
                         "       [--scenario idle|source|com|display|tick|all]\n"
                         "       [--work DIR] [--tsv FILE]\n");
            return 2;
        }
    }
    std::vector<Sample> samples;
    const int result = run_benchmarks(options, samples);
    report(samples, options.tsv);
    return result;
}
