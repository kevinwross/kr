#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "asm/kr232_assembler.h"
#include "asm/kr32_assembler.h"
#include "backend/kr216_backend.h"
#include "backend/kr232_backend.h"
#include "backend/kr32_backend.h"
#include "doctest.h"
#include "ir/ir.h"
#include "ir/passes.h"
#include "irgen/c_irgen.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/parser.h"
#include "krc/frontend/preprocessor.h"
#include "krc/frontend/sema.h"
#include "krc/frontend/source_manager.h"
#include "krc/target/target.h"

using krc::frontend::DiagnosticEngine;
using krc::frontend::Parser;
using krc::frontend::Preprocessor;
using krc::frontend::Sema;
using krc::frontend::SourceManager;

#ifndef KRC_SOURCE_DIR
#define KRC_SOURCE_DIR "."
#endif

namespace {

struct Generated {
    std::unique_ptr<krc::ir::Module> module;
    bool had_errors = false;
    std::string verifier_error;
    std::string diagnostic_text;
};

std::string join_diagnostics(const DiagnosticEngine& diagnostics) {
    std::string text;
    for (const auto& diagnostic : diagnostics.diagnostics()) {
        text += diagnostic.message;
        text += '\n';
    }
    return text;
}

// The language comes from the declaration site rather than a bool at each call,
// because the front end selects it from the input extension: `generate` is the C
// path, `generate_cxx` the C++ one. `options` lets a case add include roots, so
// the shipped headers can be compiled by the unit suite rather than only
// through the CLI.
Generated generate_for(std::string source, krc::target::TargetId target, bool cxx,
                       Preprocessor::Options options = {}) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer(cxx ? "test.cpp" : "test.c", std::move(source));
    const auto& profile = krc::target::get_target(target);
    Preprocessor preprocessor(sources, diagnostics, profile, std::move(options));
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources, cxx);
    auto ast = parser.parse_translation_unit();
    if (!ast || parser.had_error()) {
        return Generated{nullptr, diagnostics.has_errors(), {},
                         join_diagnostics(diagnostics)};
    }
    Sema sema(diagnostics, profile, cxx);
    sema.analyze(*ast);
    if (diagnostics.has_errors()) {
        return Generated{nullptr, true, {}, join_diagnostics(diagnostics)};
    }
    krc::irgen::CIRGen irgen(sema, *ast, profile, diagnostics);
    auto module = irgen.generate();
    std::string verifier_error;
    if (module) {
        krc::ir::Verifier verifier;
        if (!verifier.verify(*module, verifier_error)) {
            return Generated{std::move(module), true, std::move(verifier_error),
                             join_diagnostics(diagnostics)};
        }
    }
    return Generated{std::move(module), diagnostics.has_errors(),
                     std::move(verifier_error), join_diagnostics(diagnostics)};
}

Generated generate_in(std::string source, bool cxx) {
    return generate_for(std::move(source), krc::target::TargetId::Kr32, cxx);
}

Generated generate(std::string source) {
    return generate_in(std::move(source), false);
}

Generated generate_cxx(std::string source) {
    return generate_in(std::move(source), true);
}

// A C++ source that includes a shipped header. The include roots are the ones
// the CLI's `--sysroot` builds: the common headers, then the target's own bits.
// The source tree's sysroot is the checked-in copy, so a header that stops
// parsing fails here as well as through the CLI.
Generated generate_cxx_with_sysroot(std::string source, krc::target::TargetId target) {
    Preprocessor::Options options;
    const std::filesystem::path root = std::filesystem::path(KRC_SOURCE_DIR) / "sysroot";
    options.include_paths.emplace_back(root / "include");
    options.include_paths.emplace_back(
        root / std::string(krc::target::to_string(target)) / "include");
    return generate_for(std::move(source), target, true, std::move(options));
}

// The C counterpart of generate_cxx_with_sysroot: `stdarg.h` and the target's
// own bits headers come from the checked-in sysroot, as they do through the CLI.
Generated generate_c_with_sysroot(std::string source, krc::target::TargetId target) {
    Preprocessor::Options options;
    const std::filesystem::path root = std::filesystem::path(KRC_SOURCE_DIR) / "sysroot";
    options.include_paths.emplace_back(root / "include");
    options.include_paths.emplace_back(
        root / std::string(krc::target::to_string(target)) / "include");
    return generate_for(std::move(source), target, false, std::move(options));
}

// Counts the calls and invokes of `callee` in every function named
// `function_name`. An overloaded member has one function per signature, so the
// caller names the exact symbol it expects rather than the plain spelling.
std::size_t count_calls(const krc::ir::Module& module, std::string_view function_name,
                        std::string_view callee) {
    std::size_t count = 0;
    for (const auto& function : module.functions()) {
        if (!function || function->name != std::string(function_name)) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != krc::ir::Opcode::Call &&
                     instruction->opcode != krc::ir::Opcode::Invoke) ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target_function =
                    dynamic_cast<const krc::ir::Function*>(instruction->operands.front());
                if (target_function && target_function->name == std::string(callee)) {
                    ++count;
                }
            }
        }
    }
    return count;
}

Generated generate_kr216(std::string source) {
    return generate_for(std::move(source), krc::target::TargetId::Kr216, false);
}

Generated generate_cxx_kr232(std::string source) {
    return generate_for(std::move(source), krc::target::TargetId::Kr232, true);
}

}  // namespace

TEST_CASE("KR216 IRGen types an unsuffixed integer literal by its value") {
    const auto generated = generate_kr216(R"SRC(
long f(void) {
    long x = 32768;
    return x;
}
)SRC");
    REQUIRE(generated.module);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto printed = out.str();
    CHECK(printed.find("store i32 32768") != std::string::npos);
    CHECK(printed.find("sext i16 32768") == std::string::npos);
}

TEST_CASE("sizeof an array member keeps the array type") {
    const auto generated = generate_cxx_kr232(R"SRC(
struct Person {
    char first[16];
    char last[16];
};
int main() {
    Person person = {};
    int first_size = (int)sizeof(person.first);
    int whole_size = (int)sizeof(person);
    return first_size * 100 + whole_size;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The sizes reach the signed locals as constants: a same-width conversion
    // of a constant is the same bits under the other signedness, so it stays a
    // constant rather than a `cast` bitcast instruction.
    CHECK(text.find("store i32 16") != std::string::npos);
    CHECK(text.find("store i32 32") != std::string::npos);

    const auto c_generated = generate(R"SRC(
struct Person {
    char first[16];
};
int main(void) {
    struct Person person = {};
    return (int)sizeof(person.first);
}
)SRC");
    REQUIRE(c_generated.module);
    CHECK_FALSE(c_generated.had_errors);
    std::ostringstream c_out;
    krc::ir::print_module(*c_generated.module, c_out);
    CHECK(c_out.str().find("ret i32 16") != std::string::npos);
}

TEST_CASE("C IRGen lowers a scalar function") {
    const auto generated = generate(R"SRC(
int add(int left, int right) {
    return left + right;
}
int main(void) {
    return add(1, 2);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    CHECK(generated.module->functions().size() == 2);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("define i32 @add(i32 %left, i32 %right)") != std::string::npos);
    CHECK(text.find("call i32 @add(i32 1, i32 2)") != std::string::npos);
}

TEST_CASE("C IRGen lowers the hello program to verified IR") {
    const auto generated = generate(R"SRC(
int putchar(int c);
void exit(int code);

int main(void) {
    char *message = "Hello, KR32!\n";
    while (*message) {
        putchar(*message);
        message = message + 1;
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    CHECK(generated.module->globals().size() == 1);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("declare i32 @putchar(i32)") != std::string::npos);
    CHECK(text.find("@.str.0 = constant") != std::string::npos);
    CHECK(text.find("define i32 @main()") != std::string::npos);
    CHECK(text.find("while.cond") != std::string::npos);
    CHECK(text.find("call i32 @putchar") != std::string::npos);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());
    CHECK(assembly->find("PUSH R7") != std::string::npos);
    CHECK(assembly->find("CALL putchar") != std::string::npos);
    CHECK(assembly->find(".global main") != std::string::npos);
    CHECK(assembly->find("HALT ; unsupported") == std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
    CHECK_FALSE(assembled.text_sections.empty());
    CHECK_FALSE(assembled.data.empty());
    // One fewer label reference than before the layout-aware conditional branch: the
    // branch pair's unconditional jump is no longer emitted. The symbol checks below
    // are the part of this assertion that matters.
    CHECK(assembled.relocations.size() >= 8);
    const auto has_symbol = [&](std::string_view symbol) {
        return std::any_of(assembled.relocations.begin(), assembled.relocations.end(),
                           [&](const krc::asmkr32::AssembledRelocation& relocation) {
                               return relocation.symbol == symbol;
                           });
    };
    CHECK(has_symbol(".str.0"));
    CHECK(has_symbol("putchar"));
}

TEST_CASE("KR32 emits a global's declared alignment") {
    const auto generated = generate(
        "char narrow = 1;\n"
        "double wide = 2.5;\n"
        "int word = 3;\n");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    // The `.align` value is the declaration's alignment, not a fixed four: a
    // `double` asks for eight, a `char` for one, an `int` for four.
    CHECK(assembly->find("        .align 1\nnarrow:") != std::string::npos);
    CHECK(assembly->find("        .align 8\nwide:") != std::string::npos);
    CHECK(assembly->find("        .align 4\nword:") != std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
    // The tracked maximum is what the KRO writer puts in the section record, so
    // the linker aligns the merged `.data` base to the same boundary.
    CHECK(assembled.data_alignment == 8);
}

TEST_CASE("KR232 uses the constant registers for zero and one") {
    const auto generated = generate_for(
        "int main(void) { int zero = 0; int one = 1; return zero + one; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The stores name the constant registers directly: no `mov r6, r0` or
    // `mov r6, r1` materialisation. The backend runs at -O0 in this unit module
    // (the slot offsets are the unoptimised layout).
    CHECK(assembly->find("st [r13-16], r0") != std::string::npos);
    CHECK(assembly->find("st [r13-20], r1") != std::string::npos);
    CHECK(assembly->find("mov r6, r0") == std::string::npos);
    CHECK(assembly->find("mov r6, r1") == std::string::npos);
    CHECK(assembly->find("ld r6, #0") == std::string::npos);
}

TEST_CASE("KR232 names a constant ALU operand directly") {
    const auto generated = generate_for(
        "int one(int a) { return a + 1; }\n"
        "int zero(int a) { return a & 0; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The second operand is R1/R0 directly, not a scratch copy of it.
    CHECK(assembly->find("add r6, r1") != std::string::npos);
    CHECK(assembly->find("and r6, r0") != std::string::npos);
    CHECK(assembly->find("mov r3, r1") == std::string::npos);
    CHECK(assembly->find("mov r3, r0") == std::string::npos);
}

TEST_CASE("KR232 folds a sole comparison into its conditional branch") {
    const auto generated = generate_for(
        "int f(int x) { if (x == 0) { return 1; } return 0; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly->find("cmp r6, r0\n  b") != std::string::npos);
}

TEST_CASE("KR232 folds frame address arithmetic into LEA") {
    const auto generated = generate_for(
        "int main(void) { int value = 3; int *p = &value; return *p; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly->find("lea r6, [r13-12]") != std::string::npos);
    CHECK(assembly->find("mov r6, r13\n  sub r6") == std::string::npos);
}

TEST_CASE("KR232 coalesces a store-only parameter alloca") {
    const auto generated = generate_for(
        "int passthrough(int *p) { return 0; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The parameter alloca is gone: one frame slot, parameter debug offset -4,
    // and no copy from the ABI home into a second slot.
    CHECK(assembly->find("enter #4, #0") != std::string::npos);
    CHECK(assembly->find(".debug_var passthrough p -4 ") != std::string::npos);
    CHECK(assembly->find("ld r6, [r13-4]\n  st [r13-") == std::string::npos);
}

TEST_CASE("KR232 coalesces a loaded parameter alloca") {
    const auto generated = generate_for(
        "int read(int *p) { return *p; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // A never-rewritten parameter alloca is the parameter's home: the ABI slot
    // serves the load, the alloca word and the initialising copy are gone, and
    // the debug record names the ABI slot. (The unit module goes straight from
    // CIRGen to the backend, so its SSA temporaries still hold frame slots the
    // CLI's IR passes would remove: ENTER is 12, not 8.)
    CHECK(assembly->find("enter #12, #0") != std::string::npos);
    CHECK(assembly->find(".debug_var read p -4 ") != std::string::npos);
    CHECK(assembly->find("ld r6, [r13-4]") != std::string::npos);
    CHECK(assembly->find("st [r13-8]") == std::string::npos);
}

TEST_CASE("KR232 keeps an address-taken parameter alloca") {
    const auto generated = generate_for(
        "int taken(int *p) { int **q = &p; return **q; }\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly->find("enter #20, #0") != std::string::npos);
    CHECK(assembly->find(".debug_var taken p -16 ") != std::string::npos);
    CHECK(assembly->find("ld r6, [r13-4]\n  st [r13-16], r6") !=
          std::string::npos);
}

TEST_CASE("KR216 coalesces a store-only parameter alloca") {
    const auto generated = generate_for(
        "int passthrough(int *p) { return 0; }\n",
        krc::target::TargetId::Kr216, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // One parameter home and no alloca word: ENTER #2; the parameter record
    // names its ABI home and the copy through a computed address is gone.
    CHECK(assembly->find("ENTER #2, #0") != std::string::npos);
    CHECK(assembly->find("MOV R3, SP") == std::string::npos);
    CHECK(backend.debug_info().find("V passthrough p 2 ptr<i16> 2") !=
          std::string::npos);
}

TEST_CASE("KR216 keeps a loaded parameter alloca") {
    const auto generated = generate_for(
        "int read(int *p) { return *p; }\n",
        krc::target::TargetId::Kr216, false);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The alloca keeps its word after the parameter home, the two loaded values
    // and the alloca's own word: ENTER #8, parameter record at offset 8.
    CHECK(assembly->find("ENTER #8, #0") != std::string::npos);
    CHECK(backend.debug_info().find("V read p 8 ptr<i16> 2") !=
          std::string::npos);
}

// The parameter home. Four parameters make the duplicate home visible in the
// frame: one word each is 24 bytes, while a second word per parameter plus the
// alloca's own pointer word is 56. A one-parameter function rounds to the same
// frame either way.
constexpr const char* kFourParameters =
    "int passthrough4(int a, int b, int c, int d) { return 0; }\n";

const krc::ir::Function* find_ir_function(const krc::ir::Module& module,
                                       std::string_view name) {
    for (const auto& function : module.functions()) {
        if (function && function->name == std::string(name)) {
            return function.get();
        }
    }
    return nullptr;
}

TEST_CASE("KR32 coalesces a store-only parameter alloca at every optimised level") {
    for (const auto level : {krc::backend::OptimizationLevel::O1,
                             krc::backend::OptimizationLevel::O2}) {
        const auto generated = generate(kFourParameters);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
        krc::backend::Kr32Backend backend(*generated.module, profile, level);
        std::string assembly_error;
        const auto assembly = backend.emit(assembly_error);
        REQUIRE_MESSAGE(assembly, assembly_error);
        const auto* function = find_ir_function(*generated.module, "passthrough4");
        REQUIRE(function != nullptr);
        // One object word per parameter and no alloca words at all.
        CHECK(backend.frame_bytes(*function) == 24u);
        CHECK(assembly->find("ADJSP #-24") != std::string::npos);
        CHECK(assembly->find("ADJSP #-56") == std::string::npos);
        // The parameter's own `V` record keeps naming the ABI home, so the debugger
        // sees the same slot with or without the duplicate copy.
        CHECK(backend.debug_info().find("V passthrough4 a 8 i32 4") !=
              std::string::npos);
        CHECK(backend.debug_info().find("V passthrough4 d 20 i32 4") !=
              std::string::npos);
        // The copy read the ABI home; with the alias it is the only read of that
        // home in this function, so it disappears too.
        CHECK(assembly->find("LOAD R0, [R7 + 8]") == std::string::npos);
    }
}

TEST_CASE("KR32 coalesces a loaded parameter alloca at -O1") {
    const auto generated = generate("int read_two(int *p, int *q) { return *p + *q; }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto* function = find_ir_function(*generated.module, "read_two");
    REQUIRE(function != nullptr);
    // Two parameter homes and no alloca object or pointer words: the loaded
    // pointers and the sum stay in caller-saved registers, and the two loads
    // through the allocas read the ABI homes directly.
    CHECK(backend.frame_bytes(*function) == 24u);
    CHECK(assembly->find("ADJSP #-24") != std::string::npos);
    CHECK(assembly->find("ADJSP #-40") == std::string::npos);
    // Both alloca sites and both copy stores are gone, so the entry body writes
    // no frame memory at all, and the loads read the parameter homes directly.
    const auto entry = assembly->find(".Lread_two.entry:");
    const auto exit = assembly->find(".Lread_two.ret:");
    REQUIRE(entry != std::string::npos);
    REQUIRE(exit != std::string::npos);
    CHECK(assembly->substr(entry, exit - entry).find("STORE") == std::string::npos);
    CHECK(assembly->find("[R7 + 8]") != std::string::npos);
    CHECK(assembly->find("[R7 + 12]") != std::string::npos);
    // The parameters' `V` records still name the ABI homes, so coalescing the
    // alloca does not move what the debugger reads.
    CHECK(backend.debug_info().find("V read_two p 8 ptr<i32> 4") !=
          std::string::npos);
    CHECK(backend.debug_info().find("V read_two q 12 ptr<i32> 4") !=
          std::string::npos);
}

TEST_CASE("KR32 keeps the duplicate parameter home at -O0") {
    // `-O0` is the frame-per-value level: neither the IR promotion nor the
    // backend alias runs, so the store-only alloca keeps its second home.
    const auto generated = generate(kFourParameters);
    REQUIRE(generated.module);
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O0);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto* function = find_ir_function(*generated.module, "passthrough4");
    REQUIRE(function != nullptr);
    CHECK(backend.frame_bytes(*function) == 56u);
    CHECK(assembly->find("ADJSP #-56") != std::string::npos);
    CHECK(assembly->find("ADJSP #-24") == std::string::npos);
}

TEST_CASE("KR32 refuses to alias a parameter home read after a write") {
    // The redundant-load pass forwards the two reads: `b.load` becomes the
    // incoming `%a` and `a.load.3` becomes `9`, so the promoted arithmetic reads
    // `%a` after the alloca has been written with 9. Aliasing the alloca onto the
    // parameter home would then make that read see 9; the duplicate home stays.
    auto generated = generate(
        "int reassign(int a) { int b = a; a = 9; b = b + a; return b; }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    static_cast<void>(krc::ir::eliminate_redundant_loads(
        *generated.module, krc::ir::LoadForwardingPolicy::RegisterLocalValues));
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto* function = find_ir_function(*generated.module, "reassign");
    REQUIRE(function != nullptr);
    CHECK(backend.frame_bytes(*function) == 40u);
    CHECK(assembly->find("ADJSP #-40") != std::string::npos);
    CHECK(assembly->find("ADJSP #-24") == std::string::npos);
}

TEST_CASE("KR32 keeps a cross-block value in a caller-saved home") {
    const auto generated = generate(
        "int cross(int a, int b, int c, int d) { return (a + b) + (c ? d : -d); }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto* function = find_ir_function(*generated.module, "cross");
    REQUIRE(function != nullptr);
    // `%arith = a + b` is defined before the ternary and used at the join with no
    // call on either path, so it lives in R12. The only frame store in the entry
    // block is the address of the temporary ternary slot; the parameter copy
    // stores are gone and `%arith` itself is never written to a home.
    CHECK(backend.frame_bytes(*function) == 40u);
    const auto entry = assembly->find(".Lcross.entry:");
    const auto then_block = assembly->find(".Lcross.cond.then:");
    REQUIRE(entry != std::string::npos);
    REQUIRE(then_block != std::string::npos);
    const auto entry_text = assembly->substr(entry, then_block - entry);
    std::size_t stores = 0;
    for (auto at = entry_text.find("STORE"); at != std::string::npos;
         at = entry_text.find("STORE", at + 1)) {
        ++stores;
    }
    CHECK(stores == 1);
    CHECK(assembly->find("ADD R12, R0, R1") != std::string::npos);
}

TEST_CASE("KR32 keeps a value live across a call in its frame slot") {
    const auto generated = generate(
        "int helper(int);\n"
        "int call_span(int a, int b, int c, int d) { return (a + b) + helper(c); }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto* function = find_ir_function(*generated.module, "call_span");
    REQUIRE(function != nullptr);
    // `%arith = a + b` is live across the call and used once: a caller-saved
    // home would not survive the call and one use does not pay for an R8
    // save/restore pair, so it keeps the frame slot at offset 24.
    CHECK(backend.frame_bytes(*function) == 40u);
    CHECK(assembly->find("STORE [R7 + 24], R0") != std::string::npos);
    CHECK(assembly->find("LOAD R0, [R7 + 24]") != std::string::npos);
}

TEST_CASE("KR32 does not keep a cross-block value across a call in a caller-saved home") {
    // `%arith = a + b` is defined before the call and used at the ternary join:
    // it crosses a call and the branch. Its single use does not pay for an R8
    // save/restore pair, so it keeps a frame slot instead of R12.
    const auto generated = generate(
        "int helper(int);\n"
        "int span_call(int a, int b, int c, int d) "
        "{ return (a + b) + (helper(a) ? c : d); }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    const auto entry = assembly->find(".Lspan_call.entry:");
    const auto then_block = assembly->find(".Lspan_call.cond.then:");
    REQUIRE(entry != std::string::npos);
    REQUIRE(then_block != std::string::npos);
    const auto entry_text = assembly->substr(entry, then_block - entry);
    CHECK(entry_text.find("CALL helper") != std::string::npos);
    CHECK(entry_text.find("ADD R0, R0, R1") != std::string::npos);
    CHECK(entry_text.find("ADD R12, R0, R1") == std::string::npos);
    CHECK(entry_text.find("STORE [R7 + 24], R0") != std::string::npos);
}

TEST_CASE("KR216 folds constant compare operands into R0 and R1") {
    const auto generated = generate_for(
        "int eq_zero(int x) { return x == 0; }\n"
        "int eq_one(int x) { return x == 1; }\n"
        "int eq_null(int *p) { return p == 0; }\n"
        "int eq_other(int a, int b) { return a == b; }\n",
        krc::target::TargetId::Kr216, false);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // A compare against zero or null names R0 and one names R1: the two-byte
    // compact form. The loaded copy into R3 before each compare is gone.
    CHECK(assembly->find("CMP R2, R0") != std::string::npos);
    CHECK(assembly->find("CMP R2, R1") != std::string::npos);
    CHECK(assembly->find("MOV R3, R0\n    CMP R2, R3") == std::string::npos);
    CHECK(assembly->find("MOV R3, R1\n    CMP R2, R3") == std::string::npos);
    // A real register operand still reaches the compare through the scratch.
    CHECK(assembly->find("CMP R2, R3") != std::string::npos);
}

TEST_CASE("KR216 tests a boolean branch against R0 and keeps its successors") {
    const auto generated = generate_for(
        "int pick(int x) { if (x) { return 1; } return 2; }\n",
        krc::target::TargetId::Kr216, false);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The lowered CondBr tests the materialized boolean against the architectural
    // zero register: no immediate `#0` compare remains.
    CHECK(assembly->find("CMP R2, #0") == std::string::npos);
    // The compare keeps its polarity and folds the two-branch diamond: R0-equal
    // branches to the false successor, which does not follow, and a non-zero
    // condition falls through to the true successor, which does.
    CHECK(assembly->find("CMP R2, R0\n    BEQ .Lpick.if.else") !=
          std::string::npos);
    CHECK(assembly->find(".Lcond.false.") == std::string::npos);
    CHECK(assembly->find(".Lpick.if.else:") != std::string::npos);
    // Both successors survive: the taken branch returns 1 and the false path 2.
    CHECK(assembly->find(".Lpick.if.then:") != std::string::npos);
    CHECK(assembly->find(".Lpick.if.end:") != std::string::npos);
    CHECK(assembly->find("MOV R2, R1") != std::string::npos);
    CHECK(assembly->find("LD R2, #2") != std::string::npos);
}

TEST_CASE("KR216 folds SP address arithmetic into LEA") {
    const auto generated = generate_for(
        "int sink(int *p);\n"
        "int local_address(void) { int value = 5; return sink(&value); }\n",
        krc::target::TargetId::Kr216, false);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O2);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    // The alloca address was MOV R2, SP; ADD R2, #N. The LEA form computes the
    // same address in one instruction and leaves the frame-address spelling
    // available to the disassembler's frame-variable labels.
    CHECK(assembly->find("LEA R2, [SP+") != std::string::npos);
    CHECK(assembly->find("MOV R2, SP") == std::string::npos);
}

TEST_CASE("KR232 emits a global's declared alignment") {
    const auto generated = generate_for(
        "char narrow = 1;\n"
        "double wide = 2.5;\n",
        krc::target::TargetId::Kr232, false);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    CHECK(assembly->find("  .align 8\nwide:") != std::string::npos);
    CHECK(assembly->find("  .align 1\nnarrow:") != std::string::npos);

    krc::asm_kr232::AssembledProgram program;
    std::string assemble_error;
    REQUIRE_MESSAGE(
        krc::asm_kr232::assemble(*assembly, "globals.c", program, assemble_error),
        assemble_error);
    // The assembler raises the section's recorded alignment to the strictest
    // directive, which the object writer carries to the linker.
    CHECK(program.program.sections[1].alignment == 8);
}

TEST_CASE("C IRGen lowers structs and recursive pointers") {
    const auto generated = generate(R"SRC(
struct Node {
    int value;
    struct Node *next;
};
int main(void) {
    struct Node node;
    node.value = 5;
    node.next = 0;
    return node.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());
    // `node.next` sits at byte offset 4: the member address is one
    // `LEA R0, [R7 + 12]`, with no separate ADD on the frame base. The remaining
    // `ADD R0, R0, #4` addresses through the decayed `node` pointer, whose base is
    // a computed value rather than the frame pointer, so that one keeps the
    // two-step form. The semantic property is that a constant offset needs no
    // stride arithmetic at all, which is what the absence of a multiply asserts;
    // the old check looked for `MOV R1, #4`, an incidental register assignment
    // that any unrelated change could move (docs/optimize.md §9 tier 2).
    CHECK(assembly->find("LEA R0, [R7 + 12]") != std::string::npos);
    CHECK(assembly->find("ADD R0, R0, #4") != std::string::npos);
    CHECK(assembly->find("MUL") == std::string::npos);
    CHECK(assembly->find("HALT ; unsupported") == std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
    CHECK_FALSE(assembled.text_sections.empty());
}

TEST_CASE("KR32 backend carries a constant operand in the instruction") {
    const auto generated = generate(R"SRC(
int add_seven(int value) { return 7 + value; }
int sub_five(int value) { return value - 5; }
int less_seven(int value) { return value < 7; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    CHECK(assembly->find("ADD R0, R0, #7") != std::string::npos);
    CHECK(assembly->find("SUB R0, R0, #5") != std::string::npos);
    CHECK(assembly->find("CMP R0, #7") != std::string::npos);
    // 7 + value puts the literal on the left; the op is commutative, so it
    // becomes the instruction's literal operand and never reaches a register.
    CHECK(assembly->find("MOV R0, #7") == std::string::npos);
    CHECK(assembly->find("MOV R1, #5") == std::string::npos);
}

TEST_CASE("KR32 backend keeps a register operand for a constant outside the inline field") {
    const auto generated = generate(R"SRC(
int at_limit(int value) { return value + 1023; }
int past_limit(int value) { return value + 1024; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // 1023 is the largest value the eleven-bit inline field holds.
    CHECK(assembly->find("ADD R0, R0, #1023") != std::string::npos);
    CHECK(assembly->find("MOV R1, #1024") != std::string::npos);
}

TEST_CASE("KR32 backend folds a constant element index into the address") {
    const auto generated = generate(R"SRC(
int third(int *values) { return values[3]; }
int member(struct Pair { int first; int second; } *pair) { return pair->second; }
int walk(int *values, int index) { return values[index]; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // values[3] is 3 * sizeof(int) bytes from the base, so the index never
    // reaches a register and no stride multiply is emitted for it.
    CHECK(assembly->find("ADD R0, R0, #12") != std::string::npos);
    CHECK(assembly->find("ADD R0, R0, #4") != std::string::npos);
    // A computed index still scales in a register; the fold is for literals.
    CHECK(assembly->find("MUL R1, R1, #4") != std::string::npos);
}

TEST_CASE("KR32 folds member addressing into base-plus-displacement") {
    const auto generated = generate(R"SRC(
struct Pair { int first; int second; };
struct Node { int value; struct Node *next; };
int second(struct Pair *pair) { return pair->second; }
void set_second(struct Pair *pair, int value) { pair->second = value; }
int next_value(struct Node *node) { return node->next->value; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // `pair->second` and `node->next` fold the constant member offset into the
    // load/store address; `node->next->value` folds both the 4-byte member
    // offset and the zero-offset value access, including the identity copy the
    // zero-offset GEP used to leave behind.
    CHECK(assembly->find("ADD ") == std::string::npos);
    CHECK(assembly->find("[R0 + 4]") != std::string::npos);
    CHECK(assembly->find("MOV R13, R12") == std::string::npos);
    CHECK(assembly->find("MOV R12, R13") == std::string::npos);
}

TEST_CASE("KR32 folds a nested member offset into one displacement") {
    const auto generated = generate(R"SRC(
struct Pair { int first; int second; };
struct Outer { int head; struct Pair inner; int tail; };
int inner_second(struct Outer *outer) { return outer->inner.second; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // `inner` starts at 4 and its `second` field at 4 more, so the two GEPs
    // collapse to one 8-byte displacement and no address arithmetic remains.
    CHECK(assembly->find("ADD ") == std::string::npos);
    CHECK(assembly->find(" + 8]") != std::string::npos);
}

TEST_CASE("KR32 leaves a member address materialised when it escapes") {
    const auto generated = generate(R"SRC(
struct Pair { int first; int second; };
int *second_address(struct Pair *pair) { return &pair->second; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile,
                                      krc::backend::OptimizationLevel::O1);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // The address is returned, not consumed by a load or store, so the GEP must
    // still build `pair + 4` in a register.
    CHECK(assembly->find("ADD ") != std::string::npos);
    CHECK(assembly->find(" + 4]") == std::string::npos);
}

TEST_CASE("KR32 backend compares a pointer against null with an inline zero") {
    const auto generated = generate(R"SRC(
int missing(int *pointer) { return pointer == 0; }
int present(int *pointer) { return pointer != 0; }
int check(int *pointer) { if (pointer == 0) return 1; return 2; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // A null pointer constant is the immediate zero: every null comparison names
    // it inline, and none builds the zero in a register first.
    std::size_t comparisons = 0;
    for (auto at = assembly->find("CMP R0, #0"); at != std::string::npos;
         at = assembly->find("CMP R0, #0", at + 1)) {
        ++comparisons;
    }
    CHECK(comparisons == 3);
    CHECK(assembly->find("MOV R1, #0") == std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
}

TEST_CASE("KR32 backend folds a constant frame offset into the address") {
    const auto generated = generate(R"SRC(
struct Pair { int first; int second; };
int pair_second(void) {
    struct Pair pair = {1, 2};
    return pair.second;
}
int array_third(void) {
    int values[4] = {1, 2, 3, 4};
    return values[2];
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // The frame object starts at offset 8, so `pair.second` initialises at 8 + 4
    // and `values[2]` at 8 + 8. Each is the LEA's own displacement rather than a
    // constant materialised into a register or added by a second instruction.
    CHECK(assembly->find("LEA R0, [R7 + 12]") != std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + 16]") != std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + 8]\n        ADD R0, R0, #4") ==
          std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + 8]\n        ADD R0, R0, #8") ==
          std::string::npos);
}

TEST_CASE("KR32 backend folds a frame displacement past the inline field") {
    const auto generated = generate(R"SRC(
int inline_displacement(void) {
    int values[2] = {1, 2};
    return values[1];
}
int extension_displacement(void) {
    int padding[300];
    int tail[2] = {0, 1};
    padding[0] = 0;
    return tail[1];
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // 12 fits the signed 11-bit inline field; 1216 does not, so the same folded
    // LEA reaches the assembler's extension word instead of losing range.
    CHECK(assembly->find("LEA R0, [R7 + 12]") != std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + 1216]") != std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
    CHECK_FALSE(assembled.text_sections.empty());
}

TEST_CASE("KR32 backend keeps a runtime index out of the frame displacement") {
    const auto generated = generate(R"SRC(
int pick(int index) {
    int values[4];
    values[0] = 7;
    return values[index];
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // The index scales in a register and the address adds through it, so the
    // constant fold cannot apply; the frame base is still loaded before the
    // register add uses it.
    CHECK(assembly->find("MUL R1, R1, #4") != std::string::npos);
    const auto add_at = assembly->find("ADD R0, R0, R1");
    REQUIRE(add_at != std::string::npos);
    CHECK(assembly->rfind("LOAD R0, [R7", add_at) != std::string::npos);
}

TEST_CASE("KR32 backend branches on a comparison without materialising a boolean") {
    const auto generated = generate(R"SRC(
int classify(int value) {
    if (value < 5) return 1;
    return 2;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // The comparison reaches the branch directly, so no boolean is built in R2
    // and stored to a slot.
    CHECK(assembly->find("CMP R0, #5") != std::string::npos);
    CHECK(assembly->find(".icmp.") == std::string::npos);
}

namespace {

// A two-way branch with no phis: `bisect` tests its argument and returns 1 or 2
// from the arms. `layout` is the order the blocks are added, which is the order the
// emitter prints them in, so it decides which arm, if any, the branch falls
// through into:
//   0 — the true arm (successors[0]) is next;
//   1 — the false arm (successors[1]) is next;
//   2 — a join block is next, so neither arm falls through.
// `from_icmp` picks the folded-compare shape (an `ICmp` whose only reader is the
// branch) over the materialised-boolean shape (a branch on an `i1` argument).
void build_two_way_branch(krc::ir::Module& module, int layout, bool from_icmp,
                          krc::ir::ICmpPredicate predicate = krc::ir::ICmpPredicate::Ne,
                          std::int64_t literal = 0) {
    const auto i1 = module.types().int_type(1);
    const auto i32 = module.types().int_type(32);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{from_icmp ? i32 : i1});
    auto* function = module.add_function("bisect", type, krc::ir::Linkage::External);
    auto* argument = function->add_parameter(from_icmp ? i32 : i1, "flag");
    auto* entry = function->add_block("entry");
    krc::ir::BasicBlock* take_left = nullptr;
    krc::ir::BasicBlock* take_right = nullptr;
    krc::ir::BasicBlock* join = nullptr;
    if (layout == 0) {
        take_left = function->add_block("take.left");
        take_right = function->add_block("take.right");
    } else if (layout == 1) {
        take_right = function->add_block("take.right");
        take_left = function->add_block("take.left");
    } else {
        join = function->add_block("join");
        take_left = function->add_block("take.left");
        take_right = function->add_block("take.right");
    }
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    krc::ir::Value* condition = argument;
    if (from_icmp) {
        condition = builder.create_icmp(predicate, argument,
                                        module.constant_int(i32, literal), "cond");
    }
    builder.create_cond_br(condition, take_left, take_right);
    builder.set_insert_point(take_left);
    if (join != nullptr) {
        builder.create_br(join);
    } else {
        builder.create_ret(module.constant_int(i32, 1));
    }
    builder.set_insert_point(take_right);
    if (join != nullptr) {
        builder.create_br(join);
    } else {
        builder.create_ret(module.constant_int(i32, 2));
    }
    if (join != nullptr) {
        builder.set_insert_point(join);
        builder.create_ret(module.constant_int(i32, 0));
    }
}

std::string emit_bisect(const krc::ir::Module& module,
                        krc::backend::OptimizationLevel level) {
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile, level);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly.has_value(), error);
    CHECK(error.empty());
    return *assembly;
}

// True when every branch target in `assembly` names a label printed in it. The
// branch targets are absolute labels, so a branch that names the wrong successor
// is the one way a layout selection can be visibly wrong in the text; a target
// with no label is also what the assembler would refuse. Labels are collected
// first because a branch may name a block printed after it.
bool every_branch_target_has_a_label(const std::string& assembly) {
    std::istringstream input(assembly);
    std::string line;
    std::set<std::string> labels;
    std::vector<std::string> targets;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == ':' && line.front() != ' ') {
            labels.insert(line.substr(0, line.size() - 1));
            continue;
        }
        if (line.rfind("        ", 0) != 0) {
            continue;
        }
        const auto mnemonic_end = line.find(' ', 9);
        if (mnemonic_end == std::string::npos) {
            continue;
        }
        const auto mnemonic = line.substr(8, mnemonic_end - 8);
        if (mnemonic.empty() || mnemonic.front() != 'J') {
            continue;
        }
        const auto target_end = line.find(' ', mnemonic_end + 1);
        targets.push_back(
            target_end == std::string::npos
                ? line.substr(mnemonic_end + 1)
                : line.substr(mnemonic_end + 1, target_end - mnemonic_end - 1));
    }
    for (const auto& target : targets) {
        if (labels.count(target) == 0) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("KR32 backend branches to the arm the layout does not fall into") {
    // The true arm is printed next, so the branch is inverted and names the false
    // arm: one conditional branch instead of a branch plus an unconditional jump.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_two_way_branch(module, 0, true);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find("JZ .Lbisect.take.right") != std::string::npos);
    CHECK(assembly.find("JNZ .Lbisect.take.left") == std::string::npos);
    CHECK(assembly.find("JMP .Lbisect.take.right") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend keeps the condition when the false arm is next") {
    // Both arms could fall through in principle; only the one printed next does.
    // Here that is the false arm, so the branch keeps its own polarity and names
    // the true arm — no inversion and no second branch.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_two_way_branch(module, 1, true);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find("JNZ .Lbisect.take.left") != std::string::npos);
    CHECK(assembly.find("JZ .Lbisect.take.left") == std::string::npos);
    CHECK(assembly.find("JMP .Lbisect.take.right") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend reorders the layout so a conditional branch falls through") {
    // In IR order a join block sits between the branch and both arms, so neither
    // successor is next and the two-instruction form was all the emitter could
    // write. `plan_block_layout` prints an arm next instead, so the branch selects
    // the other arm with one instruction. The `bisect` arms return, so no
    // unconditional jump between them is left in the text.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_two_way_branch(module, 2, true);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find("JMP .Lbisect.take.left") == std::string::npos);
    CHECK(assembly.find("JMP .Lbisect.take.right") == std::string::npos);
    CHECK(assembly.find("JZ .Lbisect.take.right") != std::string::npos);
    CHECK(assembly.find("JNZ .Lbisect.take.left") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend keeps both branches when the layout cannot make an arm next") {
    // Both successors are already printed earlier in the trace: the branch is a
    // back edge out of a loop body whose arms are above it, so no reordering can
    // give it a fall-through and the two-instruction form has to stay.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i1 = module.types().int_type(1);
    const auto i32 = module.types().int_type(32);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{i1});
    auto* function = module.add_function("spin", type, krc::ir::Linkage::External);
    auto* flag = function->add_parameter(i1, "flag");
    auto* entry = function->add_block("entry");
    auto* left = function->add_block("take.left");
    auto* right = function->add_block("take.right");
    auto* join = function->add_block("take.join");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_br(left);
    builder.set_insert_point(left);
    builder.create_br(right);
    builder.set_insert_point(right);
    builder.create_br(join);
    builder.set_insert_point(join);
    builder.create_cond_br(flag, left, right);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find("JNZ .Lspin.take.left\n        JMP .Lspin.take.right") !=
          std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend selects the arm for a materialised boolean") {
    // A branch on a boolean value tests it against zero; the same layout selection
    // applies, with zero/non-zero as the condition and its inverse.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_two_way_branch(module, 0, false);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find("JZ .Lbisect.take.right") != std::string::npos);
    CHECK(assembly.find("JNZ .Lbisect.take.left") == std::string::npos);
    CHECK(assembly.find("JMP .Lbisect.take.right") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend inverts every unsigned comparison into a named branch") {
    // Each unsigned predicate's inverse is a different family member: Ult inverts to
    // Uge (JCS), Ule to Ugt (JHI), Ugt to Ule (JLS), Uge to Ult (JCC). The machine
    // form names all four, so with the true arm printed next every one of them is a
    // single inverted branch: no unconditional jump is left behind.
    struct Case {
        krc::ir::ICmpPredicate predicate;
        const char* inverse_mnemonic;
    };
    for (const auto& probe : {Case{krc::ir::ICmpPredicate::Ult, "JCS"},
                              Case{krc::ir::ICmpPredicate::Ule, "JHI"},
                              Case{krc::ir::ICmpPredicate::Ugt, "JLS"},
                              Case{krc::ir::ICmpPredicate::Uge, "JCC"}}) {
        krc::ir::Module module(krc::target::TargetId::Kr32);
        build_two_way_branch(module, 0, true, probe.predicate, 5);
        const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
        INFO("predicate mnemonic " << probe.inverse_mnemonic);
        CHECK(assembly.find(std::string(probe.inverse_mnemonic) +
                            " .Lbisect.take.right") != std::string::npos);
        CHECK(assembly.find(" .Lbisect.take.left\n        JMP") == std::string::npos);
        CHECK(assembly.find("JMP .Lbisect.take.right") == std::string::npos);
        CHECK(every_branch_target_has_a_label(assembly));
    }
}

TEST_CASE("KR32 backend inverts an if condition when the true arm is next") {
    // The source shape behind the audit's 89 removable branches: the then-block is
    // printed directly after the test, so `value < 5` branches on its inverse and
    // names the block after the then-block. The module is the raw IRGen output, so
    // the else block still exists and is the false arm the branch has to name.
    const auto generated = generate(R"SRC(
int classify(int value) {
    if (value < 5) return 1;
    return 2;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto assembly = emit_bisect(*generated.module,
                                      krc::backend::OptimizationLevel::O2);
    CHECK(assembly.find("JGE .Lclassify.if.else") != std::string::npos);
    CHECK(assembly.find("JLT .Lclassify.if.then") == std::string::npos);
    CHECK(assembly.find("JMP .Lclassify.if.else") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend keeps landing-pad branch targets with layout selection") {
    // A function with an EH region is the layout the selection must not disturb:
    // the landing pad is a printed block and is entered by the unwinder directly,
    // so it is never a branch edge the selection could make the only entry. Every
    // branch that remains must name a label that is printed, at every level.
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
int guarded(int value) {
    try {
        if (value < 0) {
            Error raised;
            raised.code = value;
            throw raised;
        }
        return value;
    } catch (Error& caught) {
        return caught.code;
    }
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    for (const auto level : {krc::backend::OptimizationLevel::O0,
                             krc::backend::OptimizationLevel::O1,
                             krc::backend::OptimizationLevel::O2}) {
        const auto assembly = emit_bisect(*generated.module, level);
        CHECK(assembly.find("catch.pad") != std::string::npos);
        // The pad path's own `HALT ; _Unwind_Resume returned` is the runtime
        // fallback and is expected; the lowering-failure markers are what this
        // case is watching for.
        CHECK(assembly.find("HALT ; phi on a critical edge") == std::string::npos);
        CHECK(assembly.find("HALT ; unsupported") == std::string::npos);
        CHECK(every_branch_target_has_a_label(assembly));
    }
}

TEST_CASE("KR32 backend materialises a comparison that another use reads") {
    const auto generated = generate(R"SRC(
int reuse(int left, int right) {
    int compared = left < right;
    return compared + compared;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // Two uses: the value is needed beyond the branch, so the boolean survives.
    CHECK(assembly->find(".icmp.") != std::string::npos);
}

namespace {

// The shape the short-circuit lowering produces on optimised IR: a comparison whose
// 0/1 result is copied through a bool phi at the join, which is what branches on it.
// Returns the module's function so a test can name the labels.
void build_boolean_phi_diamond(krc::ir::Module& module) {
    const auto i32 = module.types().int_type(32);
    const auto i1 = module.types().int_type(1);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{i32, i32});
    auto* function = module.add_function("pick", type, krc::ir::Linkage::External);
    auto* left = function->add_parameter(i32, "left");
    auto* right = function->add_parameter(i32, "right");
    auto* entry = function->add_block("entry");
    auto* second = function->add_block("second");
    auto* critical = function->add_block("critical");
    auto* join = function->add_block("join");
    auto* when_true = function->add_block("when.true");
    auto* when_false = function->add_block("when.false");

    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* first = builder.create_icmp(krc::ir::ICmpPredicate::Ne, left,
                                      module.constant_int(i32, 0), "cmp");
    builder.create_cond_br(first, second, critical);
    builder.set_insert_point(second);
    auto* comparison = builder.create_icmp(krc::ir::ICmpPredicate::Ne, right,
                                           module.constant_int(i32, 0), "cmp.rhs");
    builder.create_br(join);
    builder.set_insert_point(critical);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* flag = builder.create_phi(i1, "flag");
    flag->incoming.push_back({comparison, second});
    flag->incoming.push_back({module.constant_int(i1, 1), critical});
    builder.create_cond_br(flag, when_true, when_false);
    builder.set_insert_point(when_true);
    builder.create_ret(module.constant_int(i32, 1));
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i32, 2));
}

// The slot form IRGen itself produces: the boolean is staged through an i1 alloca
// and reloaded at the join. With `extra_reader` the comparison is read a second time,
// which is the case the fusion has to leave materialised.
void build_boolean_slot_diamond(krc::ir::Module& module, bool extra_reader) {
    const auto i32 = module.types().int_type(32);
    const auto i1 = module.types().int_type(1);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{i32, i32});
    auto* function = module.add_function("guard", type, krc::ir::Linkage::External);
    auto* left = function->add_parameter(i32, "left");
    auto* right = function->add_parameter(i32, "right");
    auto* entry = function->add_block("entry");
    auto* second = function->add_block("second");
    auto* join = function->add_block("join");
    auto* when_true = function->add_block("when.true");
    auto* when_false = function->add_block("when.false");

    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i1, 0, "logic.slot");
    auto* first = builder.create_icmp(krc::ir::ICmpPredicate::Ne, left,
                                      module.constant_int(i32, 0), "cmp");
    builder.create_store(module.constant_int(i1, 1), slot);
    builder.create_cond_br(first, join, second);
    builder.set_insert_point(second);
    auto* comparison = builder.create_icmp(krc::ir::ICmpPredicate::Ne, right,
                                           module.constant_int(i32, 0), "cmp.rhs");
    if (extra_reader) {
        // A second value reader before the store. It makes the boolean a value the
        // program can observe, so the fusion must not swallow the comparison.
        builder.create(krc::ir::Opcode::ZExt, i32, {comparison}, "widened");
    }
    builder.create_store(comparison, slot);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* reloaded = builder.create_load(i1, slot, false, 0, "logic");
    builder.create_cond_br(reloaded, when_true, when_false);
    builder.set_insert_point(when_true);
    builder.create_ret(module.constant_int(i32, 1));
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i32, 2));
}

}  // namespace

TEST_CASE("KR32 backend threads a short-circuit boolean into its branches") {
    // The source shape behind the audit's remaining materialised comparisons: `&&` and
    // `||` stage the first operand's boolean through an i1 slot, branch to a join and
    // reload it. Both comparisons are read only by the boolean, so the join is threaded
    // into the predecessors and the slot, its 0/1 stores and its reload disappear.
    const auto generated = generate(R"SRC(
int choose(int a, int b) {
    if (a > 0 && b > 0) { return 1; }
    return 2;
}
int either(int a, int b) {
    if (a > 0 || b > 0) { return 3; }
    return 4;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    for (const auto level : {krc::backend::OptimizationLevel::O0,
                             krc::backend::OptimizationLevel::O2}) {
        const auto assembly = emit_bisect(*generated.module, level);
        INFO("level " << static_cast<int>(level));
        // No 0/1 materialisation diamond and no boolean slot traffic.
        CHECK(assembly.find(".icmp.") == std::string::npos);
        CHECK(assembly.find("STORE8") == std::string::npos);
        CHECK(assembly.find(".Lchoose.logic.end:") == std::string::npos);
        CHECK(assembly.find(".Leither.logic.end:") == std::string::npos);
        // Both operands are compared at their own branch: `a > 0` inverts to JLE for
        // `&&` and keeps JGT for `||`, and `b > 0` inverts to JLE for either.
        CHECK(assembly.find("JLE .Lchoose.if.else") != std::string::npos);
        CHECK(assembly.find("JGT .Leither.if.then") != std::string::npos);
        CHECK(assembly.find("JLE .Leither.if.else") != std::string::npos);
        CHECK(every_branch_target_has_a_label(assembly));
        CHECK(assembly.find("HALT") == std::string::npos);
    }
}

TEST_CASE("KR32 backend threads a comparison through a bool phi") {
    // The optimised shape: the join's value is a bool phi whose operands are a
    // comparison on one edge and a constant on the other. Each predecessor has to
    // decide its own edge, so the phi, the join and its branch disappear.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_boolean_phi_diamond(module);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find(".icmp.") == std::string::npos);
    CHECK(assembly.find(".Lpick.join:") == std::string::npos);
    CHECK(assembly.find("STORE8") == std::string::npos);
    CHECK(assembly.find("HALT") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
    // The comparison on the second edge branches directly, and the constant edge
    // falls through to the true arm (it stored 1).
    CHECK(assembly.find("JNZ .Lpick.when.true") != std::string::npos);
    CHECK(assembly.find("JMP .Lpick.when.false") != std::string::npos);
}

TEST_CASE("KR32 backend keeps a short-circuit boolean with a second reader") {
    // The comparison is read by the boolean slot and by a zext the true arm returns,
    // so its 0/1 value still has to exist: the diamond keeps its materialisation.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_boolean_slot_diamond(module, true);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find(".icmp.") != std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend threads a slot boolean that no other reader needs") {
    // The same shape with one reader per comparison: the slot, its stores, the reload
    // and the join all go away, and only the two comparisons remain as branches.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    build_boolean_slot_diamond(module, false);
    const auto assembly = emit_bisect(module, krc::backend::OptimizationLevel::O0);
    CHECK(assembly.find(".icmp.") == std::string::npos);
    CHECK(assembly.find(".Lguard.join:") == std::string::npos);
    CHECK(assembly.find("HALT") == std::string::npos);
    CHECK(every_branch_target_has_a_label(assembly));
}

TEST_CASE("KR32 backend collapses a chain of short-circuit links") {
    // Three operands make two links, so the first link's join also starts the
    // second: it allocates the next slot and seeds it with the constant the chain
    // takes when this link decides, then branches to the next join. Collapsing the
    // chain threads that constant through the next join, so neither join is
    // printed and none of the slot traffic remains.
    const auto generated = generate(R"SRC(
int either(int a, int b, int c) {
    if (a > 0 || b > 0 || c > 0) { return 1; }
    return 2;
}
int both(int a, int b, int c) {
    if (a > 0 && b > 0 && c > 0) { return 3; }
    return 4;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    for (const auto level : {krc::backend::OptimizationLevel::O0,
                             krc::backend::OptimizationLevel::O2}) {
        const auto assembly = emit_bisect(*generated.module, level);
        INFO("level " << static_cast<int>(level));
        // No 0/1 materialisation and no boolean slot traffic anywhere in either
        // chain: each comparison decides its own edge.
        CHECK(assembly.find(".icmp.") == std::string::npos);
        CHECK(assembly.find("STORE8") == std::string::npos);
        CHECK(assembly.find(".Leither.logic.end:") == std::string::npos);
        CHECK(assembly.find(".Lboth.logic.end:") == std::string::npos);
        // The comparisons decide their edges directly: a true `||` operand and a
        // false `&&` operand branch to the arms the chain resolves to.
        CHECK(assembly.find("JGT .Leither.") != std::string::npos);
        CHECK(assembly.find("JLE .Lboth.") != std::string::npos);
        CHECK(every_branch_target_has_a_label(assembly));
        CHECK(assembly.find("HALT") == std::string::npos);
    }
}

TEST_CASE("KR32 backend materialises a returned boolean with one branch") {
    // The comparison's value is the function's result, so it cannot be folded into
    // a branch; the materialisation keeps the predicate's own branch and falls
    // through into the 0, which is one branch where the two-branch diamond was two.
    const auto generated = generate(R"SRC(
int below(int value) { return value < 1023; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());
    CHECK(assembly->find("#1023") != std::string::npos);
    // The predicate's own branch names the done label and the 0 falls through; no
    // unconditional jump, and no second true label, is left.
    CHECK(assembly->find("JLT .Lbelow.icmp.0.done") != std::string::npos);
    CHECK(assembly->find("JMP .Lbelow.icmp.") == std::string::npos);
    CHECK(assembly->find(".Lbelow.icmp.0.true:") == std::string::npos);
    CHECK(assembly->find(".Lbelow.icmp.0.done:") != std::string::npos);
}

TEST_CASE("KR32 backend does not fold a 64-bit comparison into a branch") {
    const auto generated = generate(R"SRC(
int wide(long long left, long long right) {
    if (left < right) return 1;
    return 2;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // A 64-bit comparison is a sequence over the register pair, so its flags are
    // not the ones a conditional branch tests: the materialised form stays.
    CHECK(assembly->find(".icmp64.") != std::string::npos);
    // The high words decide unless they are equal, so both paths test the inverse of
    // the predicate, fall through to the 1 and jump over it to the 0: neither path
    // is a `Jcond` followed by a `JMP`, and the shared true label is gone.
    CHECK(assembly->find(".Lwide.icmp64.0.true:") == std::string::npos);
    CHECK(assembly->find("JGE .Lwide.icmp64.0.done\n        JMP") == std::string::npos);
    CHECK(assembly->find("JGE .Lwide.icmp64.0.done\n        MOV") != std::string::npos);
    CHECK(assembly->find(".Lwide.icmp64.0.high:") != std::string::npos);
    CHECK(assembly->find(".Lwide.icmp64.0.low:") != std::string::npos);
}

TEST_CASE("KR32 backend addresses a local without a LEA") {
    const auto generated = generate(R"SRC(
int local(int value) {
    int stored = value + 1;
    return stored;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());

    // The local's slot is addressed by the load and the store themselves, so no
    // LEA computes its address and no instruction loads it indirectly.
    CHECK(assembly->find("LOAD R0, [R7 + ") != std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + 8]\n        LOAD R0, [R0]") == std::string::npos);
}

TEST_CASE("C IRGen initialises a record from an overloaded operator result") {
    const auto generated = generate_cxx(R"SRC(
struct Value {
    int amount;
    Value operator+(const Value& other) const {
        Value result;
        result.amount = amount + other.amount;
        return result;
    }
};
int total(void) {
    Value left;
    Value right;
    left.amount = 2;
    right.amount = 3;
    Value sum = left + right;
    return sum.amount;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    // An operator call is a binary expression, not a call expression; before the
    // temporary was materialised this reported "expression is not an lvalue" and
    // left the module failing the verifier.
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("The shipped <vector> header lowers element insert and erase") {
    // This is a unit-level check of the header itself: the source includes the
    // real `<vector>` from the sysroot and the case asserts on the IR every
    // member body lowers to, without a VM or a linker. Both targets the header
    // ships for are compiled.
    for (const auto target : {krc::target::TargetId::Kr32, krc::target::TargetId::Kr232}) {
        const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <vector>

struct Item {
    int value;
    Item() : value(0) {}
    Item(const Item& other) : value(other.value) {}
    Item& operator=(const Item& other) { value = other.value; return *this; }
    ~Item() {}
};

int use(void) {
    std::vector<Item> items;
    items.push_back(Item());
    items.insert(items.begin(), Item());
    items.erase(items.begin());
    items.erase(items.begin(), items.end());
    return items.empty() ? 0 : 1;
}
)SRC",
                                                     target);
        CHECK_FALSE(generated.had_errors);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        // Insert constructs the new slot and shifts the elements after it with
        // the element's own assignment operator, not a raw field copy. The
        // member is now part of an overload set, so its symbol carries the
        // parameter signature (ADR 0071).
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_RItem",
                          "Item_ctor_0_value") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_RItem",
                          "Item_op_eq_lvalue") >= 2);
        // Erase shifts the survivors with the assignment operator and destroys
        // each removed element through the vector's helper.
        CHECK(count_calls(*generated.module, "vector__Item_erase", "Item_op_eq_lvalue") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_erase", "vector__Item_destroy") == 1);
    }
}

TEST_CASE("The shipped <vector> header lowers resize, emplace_back and the insert forms") {
    // The growth slice of the header: `emplace_back()` constructs through the
    // header's value-initialisation helper, `resize` grows through the same
    // helper and shrinks through the element destructor, and the fill and range
    // insert overloads are distinct symbols that construct their new slots and
    // shift by assignment. `at` lowers its bound check to the out_of_range
    // constructor. Both targets the header ships for are compiled.
    for (const auto target : {krc::target::TargetId::Kr32, krc::target::TargetId::Kr232}) {
        const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <vector>

struct Item {
    int value;
    Item() : value(0) {}
    Item(const Item& other) : value(other.value) {}
    Item& operator=(const Item& other) { value = other.value; return *this; }
    ~Item() {}
};

int use(void) {
    std::vector<Item> items;
    items.push_back(Item());
    Item extra[1];
    items.emplace_back();
    items.resize(4);
    items.resize(1);
    items.resize(3, Item());
    items.insert(items.begin(), 2, Item());
    items.insert(items.begin(), extra, extra + 1);
    const std::vector<Item>& view = items;
    return items.at(0).value + view.at(0).value;
}
)SRC",
                                                     target);
        CHECK_FALSE(generated.had_errors);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        // Value-initialisation zeroes the slot and then default-constructs the
        // element; emplace_back and both resizes reach it.
        CHECK(count_calls(*generated.module, "vector__Item_value_construct", "memset") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_value_construct",
                          "Item_ctor_0_value") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_emplace_back",
                          "vector__Item_value_construct") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_resize__ul",
                          "vector__Item_value_construct") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_resize__ul",
                          "vector__Item_destroy") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_resize__ul_RItem",
                          "vector__Item_value_construct") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_resize__ul_RItem",
                          "Item_op_eq_lvalue") == 1);
        // The fill insert default-constructs its new slots and runs the
        // element's assignment for the shift and for each filled slot.
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_ul_RItem",
                          "Item_ctor_0_value") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_ul_RItem",
                          "Item_op_eq_lvalue") == 2);
        // The range insert does the same from the source range.
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_pRItem_pRItem",
                          "Item_ctor_0_value") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_insert__pRItem_pRItem_pRItem",
                          "Item_op_eq_lvalue") == 2);
        // `at` on both receivers builds the out_of_range it throws.
        CHECK(count_calls(*generated.module, "vector__Item_at",
                          "out_of_range_ctor_1_value") == 1);
        CHECK(count_calls(*generated.module, "vector__Item_at__const",
                          "out_of_range_ctor_1_value") == 1);
    }
}

TEST_CASE("-O1 removes a branch to the label that follows it") {
    // The shape every function tail has: a jump to the epilogue label, which is
    // the next thing emitted. The jump is dead and the label stays.
    const std::string tail =
        "        JMP .Lmain.ret\n"
        ".Ldbg.main.7:\n"
        ".Lmain.ret:\n"
        "        RET\n";
    const auto optimized = krc::backend::remove_redundant_jumps(tail);
    CHECK(optimized.find("JMP") == std::string::npos);
    CHECK(optimized.find(".Lmain.ret:") != std::string::npos);
    CHECK(optimized.find("RET") != std::string::npos);

    // A jump to a label that is not next is live, and so is a conditional one.
    const std::string live =
        "        JMP .Lmain.ret\n"
        "        MOV R0, #1\n"
        ".Lmain.ret:\n"
        "        RET\n";
    CHECK(krc::backend::remove_redundant_jumps(live).find("JMP .Lmain.ret") !=
          std::string::npos);
    const std::string conditional =
        "        JNZ .Lcond\n"
        ".Lcond:\n"
        "        RET\n";
    CHECK(krc::backend::remove_redundant_jumps(conditional).find("JNZ") !=
          std::string::npos);

    CHECK(krc::backend::remove_redundant_jumps("    JMP R3\n").find("JMP R3") !=
          std::string::npos);
}

namespace {

// A diamond whose join reads a `phi`. IRGen never builds one — it stages such
// values through an alloca — so this is hand-built to exercise the lowering the
// pass layer will depend on (docs/optimize.md E6).
void build_phi_diamond(krc::ir::Module& module) {
    const auto i32 = module.types().int_type(32);
    const auto i1 = module.types().int_type(1);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{i32, i32, i32});
    auto* function = module.add_function("pick", type, krc::ir::Linkage::External);
    auto* flag = function->add_parameter(i32, "flag");
    auto* left = function->add_parameter(i32, "left");
    auto* right = function->add_parameter(i32, "right");
    auto* entry = function->add_block("entry");
    auto* take_left = function->add_block("take.left");
    auto* take_right = function->add_block("take.right");
    auto* join = function->add_block("join");

    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* condition =
        builder.create_icmp(krc::ir::ICmpPredicate::Ne, flag, module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);

    builder.set_insert_point(take_left);
    builder.create_br(join);

    builder.set_insert_point(take_right);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* result = builder.create_phi(i32, "result");
    result->type = i32;
    result->incoming.push_back({left, take_left});
    result->incoming.push_back({right, take_right});
    builder.create_ret(result);
    static_cast<void>(i1);
}

}  // namespace

TEST_CASE("A phi's value is written on the incoming edges") {
    // A phi has no code of its own. Each predecessor must store its incoming
    // value before branching, and the join must read the slot the edges wrote.
    for (const auto target : {krc::target::TargetId::Kr32}) {
        krc::ir::Module module(target);
        build_phi_diamond(module);
        const auto& profile = krc::target::get_target(target);

        std::string assembly_error;
        std::optional<std::string> assembly;
        krc::backend::Kr32Backend backend(module, profile);
        assembly = backend.emit(assembly_error);
        REQUIRE_MESSAGE(assembly, assembly_error);
        CHECK(assembly_error.empty());
        CHECK(assembly->find("phi on a critical edge") == std::string::npos);
        CHECK(assembly->find("HALT") == std::string::npos);
        // Both arms carry a store into the phi's slot before their branch. The
        // two targets spell a store differently, so the check accepts either.
        for (const std::string arm : {".Lpick.take.left:", ".Lpick.take.right:"}) {
            const auto start = assembly->find(arm);
            REQUIRE(start != std::string::npos);
            const auto end = assembly->find("\n.L", start + arm.size());
            const auto body = assembly->substr(start, end - start);
            const bool stored = body.find("STORE [") != std::string::npos ||
                                body.find("ST [SP+") != std::string::npos;
            CHECK(stored);
        }
    }
}

TEST_CASE("Empty-block elimination removes an empty arm and keeps an EH block") {
    const auto generated = generate(R"SRC(
int choose(int a, int b) {
    int result = 0;
    if (a > b) { result = 1; }
    return result;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto blocks_before = [&] {
        std::size_t total = 0;
        for (const auto& function : generated.module->functions()) {
            if (function) {
                total += function->blocks.size();
            }
        }
        return total;
    }();
    const auto change = krc::ir::empty_block_elimination(*generated.module);
    const auto blocks_after = [&] {
        std::size_t total = 0;
        for (const auto& function : generated.module->functions()) {
            if (function) {
                total += function->blocks.size();
            }
        }
        return total;
    }();
    // The empty else arm is a block whose only instruction is the branch.
    CHECK(blocks_after < blocks_before);
    CHECK(change.instructions_removed == blocks_before - blocks_after);

    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));

    // A landing pad is never a jump to a jump. The count is unchanged by the
    // pass, and the module still verifies.
    const auto guarded = generate_cxx(R"SRC(
struct Error {
    int code;
};
int guarded(int value) {
    try {
        if (value < 0) {
            Error raised;
            raised.code = value;
            throw raised;
        }
        return value;
    } catch (Error& caught) {
        return caught.code;
    }
}
)SRC");
    CHECK_FALSE(guarded.had_errors);
    REQUIRE(guarded.module);
    const auto count_pads = [&] {
        std::size_t total = 0;
        for (const auto& function : guarded.module->functions()) {
            if (!function) {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (instruction && instruction->opcode == krc::ir::Opcode::LandingPad) {
                        ++total;
                    }
                }
            }
        }
        return total;
    }();
    static_cast<void>(krc::ir::empty_block_elimination(*guarded.module));
    std::size_t pads_after = 0;
    for (const auto& function : guarded.module->functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction && instruction->opcode == krc::ir::Opcode::LandingPad) {
                    ++pads_after;
                }
            }
        }
    }
    CHECK(pads_after == count_pads);
    CHECK(verifier.verify(*guarded.module, verify_error));
}

TEST_CASE("A by-value catch copies through the copy constructor and destroys the copy") {
    const auto generated = generate_cxx(R"SRC(
struct Tracked {
    int value;
    Tracked() { value = 1; }
    Tracked(const Tracked& other) { value = other.value; }
    ~Tracked() { value = 0; }
};
static void raise() {
    Tracked tracked;
    throw tracked;
}
int main() {
    try {
        raise();
    } catch (Tracked caught) {
        return caught.value;
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // Callees reached from `main`, by symbol name. The copy constructor call is
    // the handler's copy-initialisation, and the destructor call is the same
    // copy's end-of-handler destruction. The copy runs as an invoke into the
    // handler's copy pad, so its call and the code after it live in the
    // invoke's continuation block rather than in `catch.handler` itself; the
    // thrown local's own destructor is in `raise`, which is why this counts
    // only main.
    const auto handler_calls = [&](std::string_view callee) {
        std::size_t count = 0;
        for (const auto& function : generated.module->functions()) {
            if (!function || function->name != "main") {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction ||
                        (instruction->opcode != krc::ir::Opcode::Call &&
                         instruction->opcode != krc::ir::Opcode::Invoke) ||
                        instruction->operands.empty() ||
                        !instruction->operands.front()) {
                        continue;
                    }
                    const auto* target = dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                    if (target && target->name == callee) {
                        ++count;
                    }
                }
            }
        }
        return count;
    };
    CHECK(handler_calls("Tracked_ctor_1_lvalue") == 1);
    // The one copy is destroyed on the path the handler takes and again in the
    // cleanup pad that protects a throw out of the handler body; both are call
    // sites for the same object, so the test asks that destruction is emitted,
    // not how many blocks emit it. `exceptions.cpp` asserts the runtime count.
    CHECK(handler_calls("__krc_member_dtor_Tracked") >= 1);
}

TEST_CASE("An unnamed by-value catch copy-initialises its temporary") {
    const auto generated = generate_cxx(R"SRC(
struct Tracked {
    int value;
    Tracked() { value = 1; }
    Tracked(const Tracked& other) { value = other.value; }
    ~Tracked() { value = 0; }
};
static void raise() {
    Tracked tracked;
    throw tracked;
}
int main() {
    try {
        raise();
    } catch (Tracked) {
        return 0;
    }
    return 1;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // `catch (T)` is a by-value handler with no name to bind; the parameter
    // object still exists, so its copy constructor and destructor run. The copy
    // is an invoke into the handler's copy pad, so the destruction after it is
    // in the invoke's continuation block; main is counted so the thrown local's
    // destructor in `raise` is not.
    const auto handler_calls = [&](std::string_view callee) {
        std::size_t count = 0;
        for (const auto& function : generated.module->functions()) {
            if (!function || function->name != "main") {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction ||
                        (instruction->opcode != krc::ir::Opcode::Call &&
                         instruction->opcode != krc::ir::Opcode::Invoke) ||
                        instruction->operands.empty() ||
                        !instruction->operands.front()) {
                        continue;
                    }
                    const auto* target = dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                    if (target && target->name == callee) {
                        ++count;
                    }
                }
            }
        }
        return count;
    };
    CHECK(handler_calls("Tracked_ctor_1_lvalue") == 1);
    // The one copy is destroyed on the path the handler takes and again in the
    // cleanup pad that protects a throw out of the handler body; both are call
    // sites for the same object, so the test asks that destruction is emitted,
    // not how many blocks emit it. `exceptions.cpp` asserts the runtime count.
    CHECK(handler_calls("__krc_member_dtor_Tracked") >= 1);
}

TEST_CASE("A by-value catch slices a polymorphic exception to the handler type") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    virtual int kind() const { return 1; }
    int code;
};
struct Derived : Base {
    int kind() const override { return 2; }
};
static void raise() {
    Derived derived;
    derived.code = 3;
    throw derived;
}
int main() {
    try {
        raise();
    } catch (Base base) {
        Base& reference = base;
        return reference.kind();
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // A field-wise copy of the thrown Derived would carry Derived's vptr across;
    // the handler's copy installs the handler's static type's table. The copy is
    // an invoke into the handler's copy pad, so the install follows it in the
    // invoke's continuation block; main is counted to exclude the thrown local's
    // own construction in `raise`.
    const auto handler_references = [&](std::string_view global_name) {
        std::size_t count = 0;
        for (const auto& function : generated.module->functions()) {
            if (!function || function->name != "main") {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction || instruction->opcode != krc::ir::Opcode::BitCast ||
                        instruction->operands.empty() ||
                        !instruction->operands.front()) {
                        continue;
                    }
                    const auto* global =
                        dynamic_cast<const krc::ir::GlobalVariable*>(
                            instruction->operands.front());
                    if (global && global->name == global_name) {
                        ++count;
                    }
                }
            }
        }
        return count;
    };
    CHECK(handler_references("_ZTVBase") == 1);
    CHECK(handler_references("_ZTVDerived") == 0);
}

TEST_CASE("A by-value catch copy runs a nested member's copy constructor") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner() { value = 0; }
    Inner(const Inner& other) { value = other.value; }
};
struct Outer {
    Inner inner;
    int code;
};
static void raise(int code) {
    Outer outer;
    outer.inner.value = code;
    outer.code = code;
    throw outer;
}
int main() {
    try {
        raise(5);
    } catch (Outer caught) {
        return caught.inner.value + caught.code;
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // Outer declares no copy constructor, so the handler's implicit copy must
    // recurse: the nested `Inner` member's copy constructor is the one call.
    const krc::ir::Instruction* member_copy = nullptr;
    const auto calls = [&](std::string_view callee) {
        std::size_t count = 0;
        for (const auto& function : generated.module->functions()) {
            if (!function) {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction ||
                        (instruction->opcode != krc::ir::Opcode::Call &&
                         instruction->opcode != krc::ir::Opcode::Invoke) ||
                        instruction->operands.empty() ||
                        !instruction->operands.front()) {
                        continue;
                    }
                    const auto* target = dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                    if (target && target->name == callee) {
                        ++count;
                        member_copy = instruction.get();
                    }
                }
            }
        }
        return count;
    };
    CHECK(calls("Inner_ctor_1_lvalue") == 1);
    // The nested copy is an invoke into the handler's copy pad as well, so a
    // throw from the member's copy constructor is what terminates the program.
    REQUIRE(member_copy != nullptr);
    CHECK(member_copy->opcode == krc::ir::Opcode::Invoke);
    CHECK(member_copy->successors.size() == 2);
    REQUIRE(member_copy->successors.size() == 2);
    REQUIRE(member_copy->successors[1] != nullptr);
    CHECK(member_copy->successors[1]->name.rfind("catch.copy.pad", 0) == 0);
}

TEST_CASE("A throwing handler-parameter copy constructor terminates the catch") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Bomb {
    int value;
    Bomb() { value = 1; }
    Bomb(const Bomb& other) {
        Error error;
        error.code = other.value;
        throw error;
    }
};
static void raise() {
    Bomb bomb;
    throw bomb;
}
int main() {
    try {
        try {
            raise();
        } catch (Bomb caught) {
            return caught.value;
        }
    } catch (...) {
        return 99;
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The copy construction is an invoke, and its landing pad ends the catch the
    // handler had begun (`__cxa_end_catch`) and then terminates through the
    // runtime's uncaught path instead of resuming the new exception outward.
    const krc::ir::Instruction* copy_invoke = nullptr;
    const krc::ir::BasicBlock* copy_pad = nullptr;
    for (const auto& function : generated.module->functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    instruction->opcode != krc::ir::Opcode::Invoke ||
                    instruction->operands.empty() ||
                    !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == "Bomb_ctor_1_lvalue") {
                    copy_invoke = instruction.get();
                    for (const auto* successor : instruction->successors) {
                        if (successor) {
                            copy_pad = successor;
                        }
                    }
                }
            }
        }
    }
    REQUIRE(copy_invoke != nullptr);
    REQUIRE(copy_pad != nullptr);
    CHECK(copy_pad->name.rfind("catch.copy.pad", 0) == 0);
    CHECK(copy_invoke->successors.size() == 2);

    // Walk the pad's chain (an invoke's normal edge adds one block per call) and
    // record what it reaches. The chain is linear and ends in `unreachable`.
    std::vector<std::string> callees;
    std::size_t resumes = 0;
    const krc::ir::BasicBlock* block = copy_pad;
    for (std::size_t step = 0; block && step < 16; ++step) {
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            if (instruction->opcode == krc::ir::Opcode::Resume) {
                ++resumes;
            }
            if ((instruction->opcode == krc::ir::Opcode::Call ||
                 instruction->opcode == krc::ir::Opcode::Invoke) &&
                !instruction->operands.empty() && instruction->operands.front()) {
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target) {
                    callees.push_back(target->name);
                }
            }
        }
        const auto* terminator = block->terminator();
        if (!terminator || terminator->opcode == krc::ir::Opcode::Unreachable ||
            terminator->successors.empty()) {
            break;
        }
        block = terminator->successors.front();
    }
    CHECK(std::find(callees.begin(), callees.end(), "__cxa_end_catch") !=
          callees.end());
    CHECK(std::find(callees.begin(), callees.end(), "__krc_eh_terminate") !=
          callees.end());
    CHECK(std::find(callees.begin(), callees.end(), "_Unwind_Resume") ==
          callees.end());
    CHECK(resumes == 0);
}

TEST_CASE("A try body's cleanup pad leaves an enclosing scope's objects alone") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Outer {
    int value;
    ~Outer() { value = 0; }
};
int main() {
    Outer outer;
    outer.value = 5;
    int code = 0;
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (Error& error) {
        code = error.code + outer.value;
    }
    return code;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The try body owns nothing of its own, so its `throw` unwinds straight
    // into the catch pad: the object declared before the `try` belongs to the
    // enclosing chain, not to a body pad. A pad that started its snapshot at
    // zero destroyed that object before the handler ran and again at scope exit.
    const krc::ir::Instruction* throw_invoke = nullptr;
    for (const auto& function : generated.module->functions()) {
        if (!function || function->name != "main") {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    instruction->opcode != krc::ir::Opcode::Invoke ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == "__cxa_throw") {
                    throw_invoke = instruction.get();
                }
            }
        }
    }
    REQUIRE(throw_invoke != nullptr);
    REQUIRE(throw_invoke->successors.size() == 2);
    REQUIRE(throw_invoke->successors[1] != nullptr);
    CHECK(throw_invoke->successors[1]->name == "catch.pad");
}

TEST_CASE("A nested try body's cleanup pad leaves a by-value handler parameter alone") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Tracked {
    int value;
    ~Tracked() { value = 0; }
};
struct Other {
    int code;
    ~Other() { code = 0; }
};
static void raise_tracked(int value) {
    Tracked tracked;
    tracked.value = value;
    throw tracked;
}
int main() {
    int sum = 0;
    try {
        raise_tracked(7);
    } catch (Tracked caught) {
        sum = caught.value;
        try {
            Other other;
            other.code = 2;
            throw other;
        } catch (Other& nested) {
            sum = sum + caught.value + nested.code;
        }
    }
    return sum;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The pad the nested `throw` unwinds into protects only the nested try
    // body, so it destroys `other` and not the handler's parameter. A pad that
    // started at zero carried both, destroying the parameter before the nested
    // handler ran and again when the outer handler exited.
    const krc::ir::Instruction* throw_invoke = nullptr;
    for (const auto& function : generated.module->functions()) {
        if (!function || function->name != "main") {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    instruction->opcode != krc::ir::Opcode::Invoke ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == "__cxa_throw") {
                    throw_invoke = instruction.get();
                }
            }
        }
    }
    REQUIRE(throw_invoke != nullptr);
    REQUIRE(throw_invoke->successors.size() == 2);
    const krc::ir::BasicBlock* body_pad = throw_invoke->successors[1];
    REQUIRE(body_pad != nullptr);
    CHECK(body_pad->name.rfind("cleanup.pad", 0) == 0);
    bool destroys_body_object = false;
    bool destroys_handler_copy = false;
    for (const auto& instruction : body_pad->instructions) {
        if (!instruction ||
            (instruction->opcode != krc::ir::Opcode::Call &&
             instruction->opcode != krc::ir::Opcode::Invoke) ||
            instruction->operands.empty() || !instruction->operands.front()) {
            continue;
        }
        const auto* target =
            dynamic_cast<const krc::ir::Function*>(instruction->operands.front());
        if (!target) {
            continue;
        }
        if (target->name == "__krc_member_dtor_Other") {
            destroys_body_object = true;
        }
        if (target->name == "__krc_member_dtor_Tracked") {
            destroys_handler_copy = true;
        }
    }
    CHECK(destroys_body_object);
    CHECK_FALSE(destroys_handler_copy);
}

namespace {

// The invoke whose callee has `name`, and the pad it unwinds into. Searches
// every function, which is enough for the single-function fixtures below.
const krc::ir::Instruction* invoke_to(const krc::ir::Module& module,
                                      std::string_view name) {
    for (const auto& function : module.functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    instruction->opcode != krc::ir::Opcode::Invoke ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == name) {
                    return instruction.get();
                }
            }
        }
    }
    return nullptr;
}

// The plain (non-unwinding) call whose callee has `name`, or null.
const krc::ir::Instruction* call_to(const krc::ir::Module& module,
                                    std::string_view name) {
    for (const auto& function : module.functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    instruction->opcode != krc::ir::Opcode::Call ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == name) {
                    return instruction.get();
                }
            }
        }
    }
    return nullptr;
}

// Whether the block calls (or invokes) the function `name`.
bool block_calls(const krc::ir::BasicBlock& block, std::string_view name) {
    for (const auto& instruction : block.instructions) {
        if (!instruction ||
            (instruction->opcode != krc::ir::Opcode::Call &&
             instruction->opcode != krc::ir::Opcode::Invoke) ||
            instruction->operands.empty() || !instruction->operands.front()) {
            continue;
        }
        const auto* target =
            dynamic_cast<const krc::ir::Function*>(instruction->operands.front());
        if (target && target->name == name) {
            return true;
        }
    }
    return false;
}

// The block called `block_name` in `function_name`, or null.
const krc::ir::BasicBlock* block_named(const krc::ir::Module& module,
                                       std::string_view function_name,
                                       std::string_view block_name) {
    for (const auto& function : module.functions()) {
        if (!function || function->name != function_name) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (block && block->name == block_name) {
                return block.get();
            }
        }
    }
    return nullptr;
}

// Whether the block's terminator branches to the block called `target_name`.
bool block_branches_to(const krc::ir::BasicBlock& block, std::string_view target_name) {
    const auto* terminator = block.terminator();
    if (!terminator) {
        return false;
    }
    for (const auto* successor : terminator->successors) {
        if (successor && successor->name == target_name) {
            return true;
        }
    }
    return terminator->default_successor != nullptr &&
           terminator->default_successor->name == target_name;
}

}  // namespace

TEST_CASE("A destructor call unwinds into the terminate pad") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Bomb {
    int value;
    ~Bomb() {
        Error error;
        error.code = 1;
        throw error;
    }
};
int main() {
    Bomb bomb;
    bomb.value = 2;
    return bomb.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // A destructor is implicitly non-throwing (ADR 0068): the scope-exit call is
    // an invoke whose landing pad calls __krc_eh_terminate, not an unwind.
    const auto* destroy = invoke_to(*generated.module, "__krc_member_dtor_Bomb");
    REQUIRE(destroy != nullptr);
    REQUIRE(destroy->successors.size() == 2);
    REQUIRE(destroy->successors[1] != nullptr);
    CHECK(destroy->successors[1]->name == "noexcept.pad");
    CHECK(block_calls(*destroy->successors[1], "__krc_eh_terminate"));
    CHECK_FALSE(block_calls(*destroy->successors[1], "_Unwind_Resume"));
}

TEST_CASE("A by-value parameter copy constructor call unwinds into the terminate pad") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Bomb {
    int value;
    Bomb() { value = 0; }
    Bomb(const Bomb& other) {
        Error error;
        error.code = other.value;
        throw error;
    }
};
static void take(Bomb bomb) {
    bomb.value = 100;
}
int main() {
    Bomb bomb;
    bomb.value = 3;
    take(bomb);
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The in-class copy constructor makes the record non-trivial for a call
    // (ADR 0066), so the caller copy-constructs the parameter object; the copy
    // constructor is implicitly non-throwing, so that call terminates.
    const auto* copy = invoke_to(*generated.module, "Bomb_ctor_1_lvalue");
    REQUIRE(copy != nullptr);
    REQUIRE(copy->successors.size() == 2);
    REQUIRE(copy->successors[1] != nullptr);
    CHECK(copy->successors[1]->name == "noexcept.pad");
    CHECK(block_calls(*copy->successors[1], "__krc_eh_terminate"));
}

TEST_CASE("A noexcept(false) copy constructor propagates instead of terminating") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct Bomb {
    int value;
    Bomb() { value = 0; }
    Bomb(const Bomb& other) noexcept(false) {
        Error error;
        error.code = other.value;
        throw error;
    }
};
static void take(Bomb bomb) {
    bomb.value = 100;
}
int main() {
    Bomb bomb;
    bomb.value = 3;
    take(bomb);
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The opt-out is what `noexcept(false)` asks for: the copy constructor is
    // still a copy constructor (so the caller copies, ADR 0066), but it is
    // potentially throwing, so its call is not routed to a terminate pad. The
    // caller has no pad of its own, so the call stays a plain call.
    CHECK(invoke_to(*generated.module, "Bomb_ctor_1_lvalue") == nullptr);
    const auto* copy = call_to(*generated.module, "Bomb_ctor_1_lvalue");
    REQUIRE(copy != nullptr);
    CHECK(copy->opcode == krc::ir::Opcode::Call);
}

TEST_CASE("An in-class copy constructor is a non-trivial copy for a call") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner(int v) : value(v) {}
    Inner(const Inner& other) : value(other.value) {}
};
struct Payload {
    Inner inner;
    int tail;
};
static int take_inner(Inner value) {
    value.value = value.value + 1;
    return value.value;
}
static int take_payload(Payload value) {
    value.tail = value.tail + 1;
    return value.inner.value;
}
int main() {
    Inner inner(1);
    Payload payload{Inner(2), 0};
    return take_inner(inner) + take_payload(payload);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // A copy constructor defined in the class is a special member the record
    // declares, so the record is non-trivial for a call: it travels as a hidden
    // pointer and the caller copy-constructs the parameter object. The implicit
    // copy of Payload recurses into the member's copy constructor, so the two
    // call sites produce two copy-constructor calls.
    const auto* function_names = &generated.module->functions();
    const auto parameters_of = [&](std::string_view name) -> krc::ir::TypePtr {
        for (const auto& function : *function_names) {
            if (function && function->name == name && function->type &&
                function->type->kind == krc::ir::TypeKind::Function &&
                !function->type->parameters.empty()) {
                return function->type->parameters.front();
            }
        }
        return nullptr;
    };
    const auto hidden_pointer = [](krc::ir::TypePtr parameter) {
        return parameter && parameter->kind == krc::ir::TypeKind::Pointer &&
               parameter->element &&
               parameter->element->kind == krc::ir::TypeKind::Struct;
    };
    CHECK(hidden_pointer(parameters_of("take_inner")));
    CHECK(hidden_pointer(parameters_of("take_payload")));

    std::size_t copies = 0;
    for (const auto& function : *function_names) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != krc::ir::Opcode::Call &&
                     instruction->opcode != krc::ir::Opcode::Invoke) ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (target && target->name == "Inner_ctor_1_lvalue") {
                    ++copies;
                }
            }
        }
    }
    CHECK(copies == 2);
}

TEST_CASE("A goto out of a block runs the block's destructor before the jump") {
    const auto generated = generate_cxx(R"SRC(
struct Guard {
    int value;
    ~Guard() { value = 0; }
};
int f() {
    int skipped = 0;
    {
        Guard guard;
        goto after;
    }
    skipped = 1;
after:
    return skipped;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The jump leaves the block, so its object's destructor runs on the way out:
    // the forward jump branches through a block that runs it before reaching the
    // label.
    const auto* cleanup = block_named(*generated.module, "f", "goto.cleanup");
    REQUIRE(cleanup != nullptr);
    CHECK(block_calls(*cleanup, "__krc_member_dtor_Guard"));
    // The cleanup block ends in the destructor's invoke (a throwing destructor
    // terminates); its continuation branches to the label.
    const auto* terminator = cleanup->terminator();
    REQUIRE(terminator != nullptr);
    REQUIRE_FALSE(terminator->successors.empty());
    const auto* continuation = terminator->successors.front();
    REQUIRE(continuation != nullptr);
    CHECK(block_branches_to(*continuation, "label.after"));
}

TEST_CASE("A goto out of a catch handler ends the catch before the jump") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
struct HandlerGuard {
    int value;
    ~HandlerGuard() { value = 0; }
};
int f() {
    int seen = 0;
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (Error& error) {
        HandlerGuard guard;
        seen = error.code;
        goto done;
    }
done:
    return seen;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The handler is left, so its object is destroyed and `__cxa_end_catch`
    // ends the catch (destroying the exception object) before the branch. Both
    // happen on a path that reaches the label; the destructor is its own block
    // and the end-catch follows in the next one.
    bool destroys_handler_object = false;
    bool ends_catch = false;
    for (const auto& function : generated.module->functions()) {
        if (!function || function->name != "f") {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            if (block_calls(*block, "__krc_member_dtor_HandlerGuard")) {
                destroys_handler_object = true;
            }
            if (block_branches_to(*block, "label.done") &&
                block_calls(*block, "__cxa_end_catch")) {
                ends_catch = true;
            }
        }
    }
    CHECK(destroys_handler_object);
    CHECK(ends_catch);
}

TEST_CASE("A backward goto within a scope does not destroy the object it includes") {
    const auto generated = generate_cxx(R"SRC(
struct Guard {
    int value;
    ~Guard() { value = 0; }
};
int f() {
    int i = 0;
    Guard guard;
again:
    i = i + 1;
    if (i < 3) {
        goto again;
    }
    return guard.value + i;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // The label is inside the guard's scope, so the backward jump leaves no
    // scope: the object is destroyed once, on the return path. The block that
    // branches back to the label is not one of the destroyers.
    std::size_t destroys = 0;
    bool backward_jump_destroys = false;
    for (const auto& function : generated.module->functions()) {
        if (!function || function->name != "f") {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            if (block_calls(*block, "__krc_member_dtor_Guard")) {
                ++destroys;
                if (block_branches_to(*block, "label.again")) {
                    backward_jump_destroys = true;
                }
            }
        }
    }
    CHECK(destroys == 1);
    CHECK_FALSE(backward_jump_destroys);
}

TEST_CASE("An ordinary implicit copy runs a nested member's and a base's copy constructor") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    int base_value;
    Base() { base_value = 1; }
    Base(const Base& other) { base_value = other.base_value; }
};
struct Inner {
    int value;
    Inner() { value = 0; }
    Inner(const Inner& other) { value = other.value; }
};
struct Outer : Base {
    Inner inner;
    int code;
};
int main() {
    Outer original;
    original.base_value = 3;
    original.inner.value = 7;
    original.code = 8;
    Outer copy = original;
    return copy.base_value + copy.inner.value + copy.code;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // `Outer copy = original;` has no copy constructor of its own, so the
    // implicit copy must recurse into `Inner` and copy the `Base` subobject
    // through Base's copy constructor, exactly as the catch copy does.
    const auto calls = [&](std::string_view callee) {
        std::size_t count = 0;
        for (const auto& function : generated.module->functions()) {
            if (!function) {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction ||
                        (instruction->opcode != krc::ir::Opcode::Call &&
                         instruction->opcode != krc::ir::Opcode::Invoke) ||
                        instruction->operands.empty() ||
                        !instruction->operands.front()) {
                        continue;
                    }
                    const auto* target = dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                    if (target && target->name == callee) {
                        ++count;
                    }
                }
            }
        }
        return count;
    };
    CHECK(calls("Inner_ctor_1_lvalue") == 1);
    CHECK(calls("Base_ctor_1_lvalue") == 1);
}

namespace {

// How many calls to `callee` one function emits. Call and invoke count alike: an
// argument built inside a try is an invoke, and the question is whether the call
// exists, not which terminator carries it.
std::size_t calls_in(const krc::ir::Module& module, std::string_view function_name,
                     std::string_view callee) {
    std::size_t count = 0;
    for (const auto& function : module.functions()) {
        if (!function || function->name != function_name) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != krc::ir::Opcode::Call &&
                     instruction->opcode != krc::ir::Opcode::Invoke) ||
                    instruction->operands.empty() || !instruction->operands.front()) {
                    continue;
                }
                const auto* target =
                    dynamic_cast<const krc::ir::Function*>(instruction->operands.front());
                if (target && target->name == callee) {
                    ++count;
                }
            }
        }
    }
    return count;
}

}  // namespace

TEST_CASE("A by-value aggregate argument copy-constructs the parameter exactly once") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner() { value = 1; }
    Inner(const Inner& other) { value = other.value; }
    ~Inner() { value = 0; }
};
struct Outer {
    Inner inner;
    int tail;
};
static int take(Outer value) {
    value.tail = 7;
    return value.tail;
}
int main() {
    Outer original;
    return take(original);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // `Outer` declares neither a copy constructor nor a destructor, but its
    // `Inner` member does, so the record is non-trivial for a call: the parameter
    // is a hidden pointer to the caller-built object rather than a value.
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("@take(ptr<%Outer>") != std::string::npos);
    // Exactly one copy construction of the parameter object, in the caller, and
    // none in the callee: the callee works on the object it was handed.
    CHECK(calls_in(*generated.module, "main", "Inner_ctor_1_lvalue") == 1);
    CHECK(calls_in(*generated.module, "take", "Inner_ctor_1_lvalue") == 0);
    // The callee owns the parameter object, so it is the one that destroys it.
    CHECK(calls_in(*generated.module, "main", "__krc_member_dtor_Outer") >= 1);
    CHECK(calls_in(*generated.module, "take", "__krc_member_dtor_Outer") >= 1);
}

TEST_CASE("A constructor and a method taking a record by value copy-construct it once each") {
    const auto generated = generate_cxx(R"SRC(
struct Tracker {
    int value;
    Tracker() { value = 1; }
    Tracker(const Tracker& other) { value = other.value; }
    ~Tracker() { value = 0; }
};
struct Consumer {
    int total;
    Consumer(Tracker value) { total = value.value; }
    int add(Tracker value) const { return total + value.value; }
};
int main() {
    Tracker source;
    Consumer consumer(source);
    return consumer.add(source);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // Both the constructor call and the method call take the record by value, so
    // each builds one parameter object at the call site in `main`; the callee
    // bodies only use and destroy the object they were handed.
    CHECK(calls_in(*generated.module, "main", "Tracker_ctor_1_lvalue") == 2);
    CHECK(calls_in(*generated.module, "Consumer_ctor_1_value",
                   "Tracker_ctor_1_lvalue") == 0);
    CHECK(calls_in(*generated.module, "Consumer_add", "Tracker_ctor_1_lvalue") == 0);
    CHECK(calls_in(*generated.module, "Consumer_ctor_1_value",
                   "__krc_member_dtor_Tracker") >= 1);
    CHECK(calls_in(*generated.module, "Consumer_add", "__krc_member_dtor_Tracker") >= 1);
}

TEST_CASE("A prvalue aggregate argument is materialised into the parameter object") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner() { value = 1; }
    Inner(const Inner& other) { value = other.value; }
    ~Inner() { value = 0; }
};
struct Outer {
    Inner inner;
    int tail;
};
static Outer make() {
    Outer result;
    result.tail = 2;
    return result;
}
static int take(Outer value) {
    return value.tail;
}
int main() {
    return take(make());
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // C++17 requires a parameter initialised from a prvalue to be elided, so the
    // object `make` returns is the parameter object: its copy constructor must
    // not run anywhere in the module.
    for (const auto& function : generated.module->functions()) {
        if (!function) {
            continue;
        }
        CHECK(calls_in(*generated.module, function->name, "Inner_ctor_1_lvalue") == 0);
    }
    // It is still the callee's object, destroyed when `take` returns.
    CHECK(calls_in(*generated.module, "take", "__krc_member_dtor_Outer") >= 1);
}

TEST_CASE("A small non-trivial record is passed by hidden pointer on KR32") {
    const auto generated = generate_cxx(R"SRC(
struct Small {
    int value;
    Small() { value = 1; }
    Small(const Small& other) { value = other.value; }
    ~Small() { value = 0; }
};
static int take(Small value) {
    value.value = 7;
    return value.value;
}
int main() {
    Small original;
    return take(original);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    // Four bytes would be the KR32 integer register class for a trivial record;
    // a copy constructor and a destructor make it memory class instead, so the
    // constructor and destructor can run (ADR 0066).
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("@take(ptr<%Small>") != std::string::npos);
    CHECK(calls_in(*generated.module, "main", "Small_ctor_1_lvalue") == 1);
    CHECK(calls_in(*generated.module, "take", "__krc_member_dtor_Small") >= 1);
}

TEST_CASE("A catch parameter that is not a class is diagnosed") {
    const auto generated = generate_cxx(R"SRC(
struct Error {
    int code;
};
int main() {
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (int value) {
        return value;
    }
    return 0;
}
)SRC");
    CHECK(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("Alloca promotion refuses a named variable and an escaping temporary") {
    // `named` is a source variable: its alloca is `<name>.addr` and carries a V
    // record, so promoting it would leave the debugger pointing at a dead slot.
    // `&named` also makes the address escape, which is refused independently —
    // this asserts the count is zero rather than which of the two rules fired.
    const auto generated = generate(R"SRC(
int named_local(int a) {
    int named = a + 1;
    int *taken = &named;
    return *taken;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto change = krc::ir::alloca_promotion(*generated.module);
    CHECK(change.instructions_removed == 0);

    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));
}

TEST_CASE("Copy propagation never merges two loads of one address") {
    // `*p + *p` reads the same address twice. Two loads are two reads — a store
    // could sit between them — so this pass must leave both, and the adds that
    // consume them are not shareable either because their operands differ.
    const auto generated = generate(R"SRC(
int twice(int *pointer) { return *pointer + *pointer; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto change = krc::ir::copy_propagation(*generated.module);
    CHECK(change.instructions_removed == 0);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Both reads survive: count the i32 loads rather than a generated name.
    std::size_t loads = 0;
    for (std::size_t at = text.find("= load i32"); at != std::string::npos;
         at = text.find("= load i32", at + 1)) {
        ++loads;
    }
    CHECK(loads == 2);

    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));
}

TEST_CASE("Dead code elimination removes an unused pure value and keeps effects") {
    const auto generated = generate(R"SRC(
int unused_then_used(int value) {
    value + 1;
    value * 2;
    return value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto before = [&] {
        std::size_t total = 0;
        for (const auto& function : generated.module->functions()) {
            for (const auto& block : function->blocks) {
                total += block->instructions.size();
            }
        }
        return total;
    }();
    const auto change = krc::ir::dead_code_elimination(*generated.module);
    // Two discarded expressions, and whatever fed them.
    CHECK(change.instructions_removed >= 2);
    std::size_t after = 0;
    for (const auto& function : generated.module->functions()) {
        for (const auto& block : function->blocks) {
            after += block->instructions.size();
        }
    }
    CHECK(after == before - change.instructions_removed);
    // The store of the parameter and the return are effects, not dead values.
    std::ostringstream printed;
    krc::ir::print_module(*generated.module, printed);
    CHECK(printed.str().find("ret i32") != std::string::npos);

    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));
}

TEST_CASE("A dereference through a volatile pointer is a volatile access") {
    // The qualifier is on the declared pointee type, and the IR type carries none,
    // so IRGen has to read it from the binding. The negative control in the same
    // test is what makes the assertion mean something: an ordinary pointer's
    // dereference must stay ordinary.
    const auto volatile_case = generate(R"SRC(
int through_volatile(volatile int *counter) {
    int observed = *counter;
    *counter = observed + 1;
    return observed;
}
)SRC");
    CHECK_FALSE(volatile_case.had_errors);
    REQUIRE(volatile_case.module);
    CHECK(volatile_case.verifier_error.empty());
    std::ostringstream volatile_ir;
    krc::ir::print_module(*volatile_case.module, volatile_ir);
    const auto text = volatile_ir.str();
    CHECK(text.find(", volatile") != std::string::npos);

    const auto plain_case = generate(R"SRC(
int through_plain(int *counter) {
    int observed = *counter;
    *counter = observed + 1;
    return observed;
}
)SRC");
    CHECK_FALSE(plain_case.had_errors);
    REQUIRE(plain_case.module);
    CHECK(plain_case.verifier_error.empty());
    std::ostringstream plain_ir;
    krc::ir::print_module(*plain_case.module, plain_ir);
    CHECK(plain_ir.str().find(", volatile") == std::string::npos);
}

TEST_CASE("Dead code elimination keeps a volatile access") {
    // The negative test docs/optimize.md §9 tier 1 names: a `volatile` access is
    // an observable effect, so DCE must not remove it even when nothing reads the
    // result. It is built by hand rather than from a source string: IRGen does set
    // the flag for a declared volatile object, a volatile global and a member
    // reached through a volatile-qualified struct pointer, but **not** for a plain
    // `*p` through a volatile-qualified pointer, which is the case a source
    // string would most naturally exercise. That gap is recorded in
    // implementation.md (2026-11-19T00:55); this test covers the pass's rule.
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto pointer = module.types().pointer_type(i32);
    const auto type = module.types().function_type(i32, std::vector<krc::ir::TypePtr>{pointer});
    auto* function = module.add_function("touched", type, krc::ir::Linkage::External);
    auto* counter = function->add_parameter(pointer, "counter");
    auto* entry = function->add_block("entry");

    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* loaded = builder.create_load(i32, counter, true, 0, "observed");
    auto* incremented = builder.create_add(loaded, module.constant_int(i32, 1), "incremented");
    builder.create_store(incremented, counter, true);
    builder.create_ret(module.constant_int(i32, 0));

    krc::ir::Verifier verifier;
    std::string verify_error;
    REQUIRE(verifier.verify(module, verify_error));

    const auto change = krc::ir::dead_code_elimination(module);
    // Nothing to remove: both accesses are volatile and the add feeds a store.
    CHECK(change.instructions_removed == 0);
    CHECK(verifier.verify(module, verify_error));

    std::ostringstream printed;
    krc::ir::print_module(module, printed);
    CHECK(printed.str().find("volatile") != std::string::npos);
}

TEST_CASE("Bool conversion tests truthiness and keeps constant folding") {
    const auto generated = generate(R"SRC(
_Bool take(_Bool);
_Bool yes(void) { return take(1); }
_Bool no(void) { return take(0); }
_Bool even(void) { return take(256); }
_Bool truth(int value) { return value; }
_Bool folded(void) { return (2 + 3) * 4; }
 )SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream before;
    krc::ir::print_module(*generated.module, before);
    const auto text = before.str();
    // A literal converted to bool is already a boolean constant; the low bit
    // of the source is not used, so 256 is true and 0 is false.
    CHECK(text.find("trunc") == std::string::npos);
    CHECK(text.find("call i1 @take(i1 1)") != std::string::npos);
    CHECK(text.find("call i1 @take(i1 0)") != std::string::npos);
    // A runtime integer converts through a comparison against zero.
    CHECK(text.find("icmp ne i32 %value.load, 0") != std::string::npos);

    // Constant folding still folds the arithmetic that reaches a bool test;
    // the conversion itself is a comparison, not a truncation.
    const auto change = krc::ir::constant_folding(*generated.module);
    CHECK(change.instructions_folded >= 2);

    std::ostringstream after;
    krc::ir::print_module(*generated.module, after);
    const auto folded = after.str();
    CHECK(folded.find("trunc") == std::string::npos);
    CHECK(folded.find("call i1 @take(i1 1)") != std::string::npos);
    CHECK(folded.find("call i1 @take(i1 0)") != std::string::npos);
}

TEST_CASE("Constant folding replaces a folded operation with its value") {
    const auto generated = generate(R"SRC(
int folded(int *values) { return (2 + 3) * 4 + values[-1]; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto change = krc::ir::constant_folding(*generated.module);
    CHECK(change.instructions_folded >= 2);
    CHECK(change.instructions_removed >= 2);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The folded add is gone, and the un-folded `sub i32 0, 1` that used to feed
    // the index became the literal the backend carries in the GEP.
    CHECK(text.find("add i32 2, 3") == std::string::npos);
    CHECK(text.find("getelementptr i32, %values.load, -1") != std::string::npos);

    // Rewriting operands is what makes a fold dangerous, so the pass's output is
    // verified rather than assumed.
    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));
}

TEST_CASE("C IRGen lowers mainentry arguments and a for loop") {
    const auto generated = generate(R"SRC(
int printf(const char *format, ...);

int main(int argc, char *argv[]) {
    printf("argc = %d\n", argc);
    for (int index = 0; index < argc; ++index) {
        printf("argv[%d] = %s\n", index, argv[index]);
    }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("declare i32 @printf(ptr<i8>, ...)") != std::string::npos);
    CHECK(text.find("define i32 @main(i32 %argc, ptr<ptr<i8>> %argv)") != std::string::npos);
    CHECK(text.find("for.cond") != std::string::npos);
    CHECK(text.find("getelementptr ptr<i8>") != std::string::npos);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE(assembly);
    CHECK(assembly_error.empty());
    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    REQUIRE_MESSAGE(krc::asmkr32::assemble(*assembly, assembled, assemble_error),
                    assemble_error);
    CHECK_FALSE(assembled.text_sections.empty());
    CHECK(assembled.relocations.size() >= 11);
    const auto has_symbol = [&](std::string_view symbol) {
        return std::any_of(assembled.relocations.begin(), assembled.relocations.end(),
                           [&](const krc::asmkr32::AssembledRelocation& relocation) {
                               return relocation.symbol == symbol;
                           });
    };
    CHECK(has_symbol("printf"));
}

TEST_CASE("A constructor does not address every scalar member") {
    const auto generated = generate_cxx(R"SRC(
class S {
public:
    int a;
    int b;
    int c;
    int d;
    int e;
    int f;
    int g;
    int h;
    S() { a = 1; }
};
int main() { S s; return s.a; }
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto begin = text.find("define weak void @S_ctor_0_value");
    REQUIRE(begin != std::string::npos);
    const auto end = text.find("\n}", begin);
    REQUIRE(end != std::string::npos);
    const auto body = text.substr(begin, end - begin);
    std::size_t geps = 0;
    for (auto at = body.find("getelementptr i8"); at != std::string::npos;
         at = body.find("getelementptr i8", at + 1)) {
        ++geps;
    }
    // One address for `a = 1`; the other seven scalar members need none.
    CHECK(geps <= 2);
}

TEST_CASE("A method loads this once for all member assignments") {
    const auto generated = generate_cxx(R"SRC(
class S {
public:
    int a;
    int b;
    int c;
    int d;
    void clear() { a = 0; b = 0; c = 0; d = 0; }
};
int main() { S s; s.clear(); return s.a; }
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto begin = text.find("define weak void @S_clear");
    REQUIRE(begin != std::string::npos);
    const auto end = text.find("\n}", begin);
    REQUIRE(end != std::string::npos);
    const auto body = text.substr(begin, end - begin);
    std::size_t loads = 0;
    for (auto at = body.find("load ptr<%S>, %this.addr"); at != std::string::npos;
         at = body.find("load ptr<%S>, %this.addr", at + 1)) {
        ++loads;
    }
    CHECK(loads == 1);
    std::size_t bitcasts = 0;
    for (auto at = body.find("bitcast ptr<%S>"); at != std::string::npos;
         at = body.find("bitcast ptr<%S>", at + 1)) {
        ++bitcasts;
    }
    CHECK(bitcasts == 1);
}

TEST_CASE("alloca load forwarding removes the this slot round trip") {
    const auto generated = generate_cxx(R"SRC(
class S {
public:
    int a;
    void clear() { a = 0; }
};
int main() { S s; s.clear(); return s.a; }
)SRC");
    REQUIRE(generated.module);
    const auto forwarded = krc::ir::eliminate_redundant_loads(*generated.module);
    CHECK(forwarded.instructions_removed > 0);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto begin = text.find("define weak void @S_clear");
    REQUIRE(begin != std::string::npos);
    const auto end = text.find("\n}", begin);
    REQUIRE(end != std::string::npos);
    const auto body = text.substr(begin, end - begin);
    CHECK(body.find("load ptr<%S>, %this.addr") == std::string::npos);
    CHECK(body.find("store ptr<%S> %this, %this.addr") != std::string::npos);
}

TEST_CASE("Redundant load elimination removes the unused reads IRGen emits") {
    // `while (*pointer == ' ')` lowers the dereference through two loads of the
    // pointer slot — one the comparison uses and one nothing does. The pass is the
    // reader that deletes the unused ones while keeping the used reads.
    const auto generated = generate(R"SRC(
int first_non_space(const char *pointer) {
    while (*pointer == ' ') {
        ++pointer;
    }
    return *pointer;
}
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto count_loads = [&] {
        std::ostringstream printed;
        krc::ir::print_module(*generated.module, printed);
        std::size_t loads = 0;
        for (auto at = printed.str().find("= load"); at != std::string::npos;
             at = printed.str().find("= load", at + 1)) {
            ++loads;
        }
        return loads;
    };
    const auto before = count_loads();
    const auto change = krc::ir::eliminate_redundant_loads(*generated.module);
    CHECK(change.instructions_removed > 0);
    CHECK(count_loads() < before);
    CHECK(count_loads() > 0);

    krc::ir::Verifier verifier;
    std::string verify_error;
    CHECK(verifier.verify(*generated.module, verify_error));
    CHECK(krc::ir::eliminate_redundant_loads(*generated.module).instructions_removed == 0);
}

TEST_CASE("a static const char pointer holds the literal's address") {
    // The address used to be written by a run-time store in this translation
    // unit's __krc_init_globals, which only runs for the file that defines main;
    // a pointer in any other file stayed null and the first strcpy faulted.
    const auto generated = generate_for(
        "static const char* kEnt = \"<*>\";\n"
        "const char* entity(void) { return kEnt; }\n",
        krc::target::TargetId::Kr32, false);
    REQUIRE(generated.module);
    const krc::ir::GlobalVariable* pointer = nullptr;
    for (const auto& global : generated.module->globals()) {
        if (global->name == "kEnt") {
            pointer = global.get();
        }
    }
    REQUIRE(pointer != nullptr);
    REQUIRE(pointer->initializer != nullptr);
    CHECK(pointer->initializer->kind == krc::ir::ValueKind::ConstantAddressArray);
    const auto* addresses =
        static_cast<const krc::ir::ConstantAddressArray*>(pointer->initializer);
    REQUIRE(addresses->elements.size() == 1);
    REQUIRE(addresses->elements.front() != nullptr);
    CHECK(addresses->elements.front()->kind == krc::ir::ValueKind::Global);
}

TEST_CASE("A class-template body placement-constructs its bound element type") {
    // `new (storage) T` in a member body is analysed while the instance's `T` is
    // bound. Lowering the body re-resolves the type-name node, so the type must
    // come from that analysis: the pattern's `int` stub made the placement new a
    // pointer bitcast with no constructor call, and a container then destroyed
    // elements that were never constructed (cpp_vector_objects' `live` counter).
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
};
template <typename T>
struct Box {
    void set(void* storage) { new (storage) T; }
};
int main() {
    char storage[16];
    Box<Item> box;
    box.set(storage);
    return 0;
}
)SRC");
    REQUIRE(generated.module);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("call void @Item_ctor_0_value") != std::string::npos);
    CHECK(text.find("to ptr<i16>") == std::string::npos);
}

TEST_CASE("An out-of-line assignment operator is called for a record assignment") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(0) {}
    S& operator=(const S& other);
};
S& S::operator=(const S& other) {
    value = other.value + 1;
    return *this;
}
int main() {
    S first;
    S second;
    first = second;
    return first.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The out-of-line definition used to be invisible to the assignment path,
    // which copied the record field by field instead of calling the operator.
    // The symbol carries the operand's value category, so a copy and a move
    // assignment are two functions rather than one redefined name.
    CHECK(call_to(*generated.module, "S_op_eq_lvalue") != nullptr);
}

TEST_CASE("The implicit assignment recurses into a member's assignment operator") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner() : value(0) {}
    Inner& operator=(const Inner& other) {
        value = other.value + 1;
        return *this;
    }
};
struct Outer {
    Inner inner;
};
int main() {
    Outer first;
    Outer second;
    first = second;
    return first.inner.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // Outer declares no operator= of its own: the implicit member-wise
    // assignment must call the member's user operator, not copy its fields.
    CHECK(call_to(*generated.module, "Inner_op_eq_lvalue") != nullptr);
}

TEST_CASE("A by-value assignment operator takes a caller-built parameter object") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(0) {}
    S(const S& other) : value(other.value) {}
    S& operator=(S other) {
        value = other.value;
        return *this;
    }
};
int main() {
    S first;
    S second;
    first = second;
    return first.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The by-value record operand travels as a caller-built parameter object
    // through the ADR 0066 hidden-pointer boundary.
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("S_op_eq_value") != std::string::npos);
}

TEST_CASE("A deleted copy assignment is diagnosed") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(0) {}
    S& operator=(const S& other) = delete;
};
int main() {
    S first;
    S second;
    first = second;
    return 0;
}
)SRC");
    // The deleted operator is the one assignment selects, so the assignment is
    // ill-formed instead of silently copying the record's fields.
    CHECK(generated.had_errors);
}

TEST_CASE("An explicit member copy-initialiser calls the copy constructor through the hidden pointer") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner() : value(1) {}
    Inner(const Inner& other) : value(other.value + 100) {}
};
struct Outer {
    Inner inner;
    Outer() {}
    Outer(const Outer& other) : inner(other.inner) {}
};
int main() {
    Outer source;
    Outer copy(source);
    return copy.inner.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The member initialiser is copy-initialisation of `inner` from
    // `other.inner`, so the copy constructor receives the source object's
    // address. It used to receive a record value where the hidden pointer
    // belonged, which the verifier rejected.
    CHECK(invoke_to(*generated.module, "Inner_ctor_1_lvalue") != nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("argument.copy") == std::string::npos);
}

TEST_CASE("A member-initialiser's prvalue constructs the member in place") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner(int start) : value(start) {}
    Inner(const Inner& other) : value(other.value) {}
};
struct Outer {
    Inner inner;
    Outer() : inner(Inner(5)) {}
};
int main() {
    Outer outer;
    return outer.inner.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // C++17 elides the prvalue into the member: the one-argument constructor is
    // called with the member's address, and the copy constructor never runs.
    CHECK(call_to(*generated.module, "Inner_ctor_1_value") != nullptr);
    CHECK(invoke_to(*generated.module, "Inner_ctor_1_lvalue") == nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("temporary.record") == std::string::npos);
    CHECK(text.find("call.temp") == std::string::npos);
}

TEST_CASE("A member-initialiser's returned prvalue initialises the member in place") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    Inner(int start) : value(start) {}
    Inner(const Inner& other) : value(other.value) {}
};
Inner make_inner(int start) { return Inner(start); }
struct Outer {
    Inner inner;
    Outer() : inner(make_inner(5)) {}
};
int main() {
    Outer outer;
    return outer.inner.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // C++17 elides the returned prvalue into the member: the call's result is
    // written into `inner` and the copy constructor never runs. The lowering
    // used to probe the call through a temporary and copy-construct from it.
    CHECK(call_to(*generated.module, "make_inner") != nullptr);
    CHECK(invoke_to(*generated.module, "Inner_ctor_1_lvalue") == nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("store %Inner %call, %this.member") != std::string::npos);
    CHECK(text.find("call.temp") == std::string::npos);
}

TEST_CASE("Member access on a call-returned record reads the value's temporary") {
    const auto generated = generate_cxx(R"SRC(
struct Pair { int first; int second; };
struct Inner { int x; int y; };
struct Outer { Inner inner; Pair pair; };
struct Big { int a; int b; int c; };
struct Box { Pair get(); int value(); };
typedef Pair (*Maker)();
typedef Pair& (*RefMaker)();
Pair make_pair() { Pair p; p.first = 5; p.second = 6; return p; }
Big make_big();
Box make_box();
Pair& pair_ref();
Outer make_outer();
int use_direct() { return make_pair().second; }
int use_member() { return make_box().get().second; }
int use_scalar() { return make_box().value(); }
int use_ref() { return pair_ref().second; }
int use_ref_assign() { pair_ref().second = 9; return pair_ref().second; }
int use_nested() { return make_outer().pair.second; }
int use_big() { return make_big().c; }
int use_fp() { Maker maker = make_pair; return maker().second; }
int use_fp_ref() { RefMaker maker = pair_ref; return maker().second; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto body_of = [&text](std::string_view name) {
        const auto begin = text.find("define " + std::string(name));
        REQUIRE(begin != std::string::npos);
        const auto end = text.find("\ndefine ", begin + 1);
        return text.substr(begin, end == std::string::npos ? end : end - begin);
    };
    // A direct call returning a record by value materialises the result in a
    // frame slot and addresses the member inside that slot. Treating the
    // returned struct value as an address cast its first word to a pointer and
    // read the member through that word (G-227).
    const auto direct = body_of("i32 @use_direct()");
    CHECK(direct.find("call %Pair @make_pair()") != std::string::npos);
    CHECK(direct.find("call.temp = alloca %Pair") != std::string::npos);
    CHECK(direct.find("store %Pair %call, %call.temp") != std::string::npos);
    CHECK(direct.find("bitcast ptr<%Pair> %call.temp to ptr<i8>") != std::string::npos);
    CHECK(direct.find("getelementptr i8, %member.byte, 4") != std::string::npos);
    CHECK(direct.find("bitcast %Pair") == std::string::npos);
    // A member call returning a record, on a call-result base: the base is
    // materialised for the receiver and the returned record is materialised
    // again for its member address.
    const auto member = body_of("i32 @use_member()");
    CHECK(member.find("temporary.this = alloca %Box") != std::string::npos);
    CHECK(member.find("call %Pair @Box_get(ptr<%Box> %temporary.this)") !=
          std::string::npos);
    CHECK(member.find("store %Pair %method.call, %call.temp") != std::string::npos);
    CHECK(member.find("bitcast ptr<%Pair> %call.temp to ptr<i8>") != std::string::npos);
    CHECK(member.find("bitcast %Pair") == std::string::npos);
    // A member call returning a scalar on a call-result base still works.
    const auto scalar = body_of("i32 @use_scalar()");
    CHECK(scalar.find("call i32 @Box_value(ptr<%Box> %temporary.this)") !=
          std::string::npos);
    CHECK(scalar.find("bitcast %Box") == std::string::npos);
    // A reference-returning call names its referent: reading and writing a
    // member go through the returned pointer, with no temporary copy.
    const auto ref = body_of("i32 @use_ref()");
    CHECK(ref.find("call ptr<%Pair> @pair_ref()") != std::string::npos);
    CHECK(ref.find("bitcast ptr<%Pair> %call to ptr<i8>") != std::string::npos);
    CHECK(ref.find("call.temp") == std::string::npos);
    const auto ref_assign = body_of("i32 @use_ref_assign()");
    CHECK(ref_assign.find("store i32 9, %member") != std::string::npos);
    CHECK(ref_assign.find("call.temp") == std::string::npos);
    // A nested record member of a call-returned aggregate addresses the outer
    // temporary and then the inner member's offset.
    const auto nested = body_of("i32 @use_nested()");
    CHECK(nested.find("call %Outer @make_outer()") != std::string::npos);
    CHECK(nested.find("call.temp = alloca %Outer") != std::string::npos);
    CHECK(nested.find("store %Outer %call, %call.temp") != std::string::npos);
    CHECK(nested.find("getelementptr i8, %member.byte, 8") != std::string::npos);
    CHECK(nested.find("bitcast %Outer") == std::string::npos);
    // A record wider than eight bytes is returned through the memory-class
    // path; its member still reads from the materialised temporary.
    const auto big = body_of("i32 @use_big()");
    CHECK(big.find("call %Big @make_big()") != std::string::npos);
    CHECK(big.find("call.temp = alloca %Big") != std::string::npos);
    CHECK(big.find("store %Big %call, %call.temp") != std::string::npos);
    CHECK(big.find("bitcast ptr<%Big> %call.temp to ptr<i8>") != std::string::npos);
    CHECK(big.find("getelementptr i8, %member.byte, 8") != std::string::npos);
    CHECK(big.find("bitcast %Big") == std::string::npos);
    // A call through a function pointer returning a record by value uses the
    // same materialised temporary as a direct call. A function-pointer call
    // returning a record reference names the referent, so its result is the
    // returned pointer and no pointer-valued temporary is materialised.
    const auto fp = body_of("i32 @use_fp()");
    CHECK(fp.find("call %Pair %maker.load()") != std::string::npos);
    CHECK(fp.find("call.temp = alloca %Pair") != std::string::npos);
    CHECK(fp.find("store %Pair %call, %call.temp") != std::string::npos);
    CHECK(fp.find("bitcast ptr<%Pair> %call.temp to ptr<i8>") != std::string::npos);
    CHECK(fp.find("bitcast %Pair") == std::string::npos);
    const auto fp_ref = body_of("i32 @use_fp_ref()");
    CHECK(fp_ref.find("call ptr<%Pair> %maker.load()") != std::string::npos);
    CHECK(fp_ref.find("bitcast ptr<%Pair> %call to ptr<i8>") != std::string::npos);
    CHECK(fp_ref.find("call.temp") == std::string::npos);
}

TEST_CASE("An out-of-line move assignment is selected for an rvalue") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(0) {}
    S& operator=(const S& other);
    S& operator=(S&& other);
};
S& S::operator=(const S& other) { value = other.value + 1; return *this; }
S& S::operator=(S&& other) { value = other.value + 2; return *this; }
int main() {
    S first;
    S second;
    first = std::move(second);
    return first.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The copy and the move assignment are two overloads with their own
    // symbols, and the rvalue selects the move one.
    CHECK(call_to(*generated.module, "S_op_eq_rvalue") != nullptr);
    CHECK(call_to(*generated.module, "S_op_eq_lvalue") == nullptr);
}

TEST_CASE("A user-declared move constructor deletes the implicit copy assignment") {
    const auto generated = generate_cxx(R"SRC(
struct MoveOnly {
    int value;
    MoveOnly() : value(0) {}
    MoveOnly(MoveOnly&& other) : value(other.value) {}
};
int main() {
    MoveOnly first;
    MoveOnly second;
    first = second;
    return 0;
}
)SRC");
    // [class.copy.assign]: a move constructor suppresses the implicit copy
    // assignment, so the assignment is ill-formed rather than a field copy.
    CHECK(generated.had_errors);
}

TEST_CASE("A defaulted copy assignment is deleted beside a move constructor") {
    const auto generated = generate_cxx(R"SRC(
struct DefaultedMove {
    int value;
    DefaultedMove() : value(0) {}
    DefaultedMove(DefaultedMove&& other) : value(other.value) {}
    DefaultedMove& operator=(const DefaultedMove& other) = default;
};
int main() {
    DefaultedMove first;
    DefaultedMove second;
    first = second;
    return 0;
}
)SRC");
    // A copy assignment defaulted on its first declaration is defined as deleted
    // when the class declares a move constructor ([class.copy.assign]), so it is
    // diagnosed instead of being lowered member-wise.
    CHECK(generated.had_errors);
}

TEST_CASE("A member call selects a same-name overload by argument type") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int f(int value) { return 3; }
    int f(const char* text) { return 7; }
};
int main() {
    S s;
    return s.f("x");
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // Both overloads are emitted under their own symbols, and the call reaches
    // the one whose parameter is the argument's type.
    CHECK(call_to(*generated.module, "S_f__pCc") != nullptr);
    CHECK(call_to(*generated.module, "S_f__i") == nullptr);
}

TEST_CASE("A member call selects a same-name overload by argument count") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int f(int value) { return 3; }
    int f(int first, int second) { return first + second; }
};
int main() {
    S s;
    return s.f(20, 22);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    CHECK(call_to(*generated.module, "S_f__i_i") != nullptr);
    CHECK(call_to(*generated.module, "S_f__i") == nullptr);
}

TEST_CASE("A member call with two equally good overloads is ambiguous") {
    const auto generated = generate_cxx(R"SRC(
struct Pick {
    int choose(long value) { return 1; }
    int choose(unsigned value) { return 2; }
};
int main() {
    Pick pick;
    return pick.choose(0);
}
)SRC");
    // [over.match.best]: neither conversion sequence is better, so the call is
    // ill-formed rather than silently selecting the first declaration.
    CHECK(generated.had_errors);
}

TEST_CASE("A class-template instance keeps a same-arity overload's own signature") {
    const auto generated = generate_cxx(R"SRC(
template <typename T>
struct Picker {
    T stored;
    int choose(int value) { return value + 1; }
    int choose(double value) { return static_cast<int>(value * 2); }
    int forward(double value) { return choose(value); }
};
int main() {
    Picker<int> picker;
    picker.stored = 0;
    return picker.choose(1) + picker.choose(21.0) + picker.forward(21.0);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // Both overloads keep the instance's own parameter types and are emitted
    // under their own symbols. Before the substitution matched on the recorded
    // declaration type, both took the first overload's type, so the second was
    // never emitted and a call to it lowered to nothing.
    CHECK(call_to(*generated.module, "Picker__int_choose__i") != nullptr);
    CHECK(call_to(*generated.module, "Picker__int_choose__d") != nullptr);
}

TEST_CASE("A virtual overload set has one vtable slot per signature") {
    const auto generated = generate_cxx(R"SRC(
struct Dispatch {
    virtual int select(int value) { return value + 1; }
    virtual int select(double value) { return static_cast<int>(value * 2); }
};
int main() {
    Dispatch object;
    Dispatch* pointer = &object;
    return pointer->select(1) + pointer->select(2.0);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Keying slots by name alone made one null slot for both overloads, and the
    // call through the vtable jumped to address zero. Each signature owns a slot.
    CHECK(text.find("@_ZTVDispatch = weak constant [3 x i32] [@_ZTIDispatch, "
                    "@Dispatch_select__i, @Dispatch_select__d]") != std::string::npos);
    CHECK(text.find("vfn.ptr") != std::string::npos);
}

TEST_CASE("A derived same-name non-override does not take the base virtual's slot") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    virtual int select(int value) { return value + 1; }
};
struct Derived : Base {
    int select(double value) { return static_cast<int>(value) * 2; }
};
int main() {
    Derived derived;
    Base* base = &derived;
    return base->select(41);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Derived::select(double) hides Base::select(int) for name lookup but is not
    // an override, so the inherited slot keeps the base body. The name-only slot
    // finder put Derived's function in the base slot and dispatched with the
    // wrong signature.
    CHECK(text.find("@_ZTVDerived = weak constant [2 x i32] [@_ZTIDerived, "
                    "@Base_select]") != std::string::npos);
    CHECK(text.find("@_ZTVDerived = weak constant [2 x i32] [@_ZTIDerived, "
                    "@Derived_select]") == std::string::npos);
}

TEST_CASE("Overloaded member operators are ranked by argument type") {
    const auto generated = generate_cxx(R"SRC(
struct Number {
    int value;
    Number() : value(0) {}
    Number(int start) : value(start) {}
    Number operator+(const Number& other) const { return Number(value + other.value); }
    Number operator+(int other) const { return Number(value + other); }
    int operator-() const { return -value; }
};
int main() {
    Number first(20);
    Number other(22);
    return (first + other).value + (first + 1).value + (-first);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The overload a binary or unary expression names is reached by argument
    // conversion; name-only lookup found no entry for an overload set and fell
    // through to arithmetic on the record.
    CHECK(call_to(*generated.module, "Number_op_add__const__rCRNumber") != nullptr);
    CHECK(call_to(*generated.module, "Number_op_add__const__i") != nullptr);
    CHECK(call_to(*generated.module, "Number_op_sub") != nullptr);
}

TEST_CASE("A user-declared move assignment deletes the implicit copy assignment") {
    const auto generated = generate_cxx(R"SRC(
struct MoveAssignOnly {
    int value;
    MoveAssignOnly() : value(0) {}
    MoveAssignOnly& operator=(MoveAssignOnly&& other) {
        value = other.value + 1;
        return *this;
    }
};
int main() {
    MoveAssignOnly first;
    MoveAssignOnly second;
    first = second;
    return 0;
}
)SRC");
    // [class.copy.assign]: a move assignment suppresses the implicit copy
    // assignment, so the assignment is ill-formed rather than a field copy.
    CHECK(generated.had_errors);
}

TEST_CASE("A defaulted copy assignment is deleted beside a move assignment") {
    const auto generated = generate_cxx(R"SRC(
struct DefaultedCopyMoveAssign {
    int value;
    DefaultedCopyMoveAssign() : value(0) {}
    DefaultedCopyMoveAssign& operator=(DefaultedCopyMoveAssign&& other) {
        value = other.value + 1;
        return *this;
    }
    DefaultedCopyMoveAssign& operator=(const DefaultedCopyMoveAssign& other) = default;
};
int main() {
    DefaultedCopyMoveAssign first;
    DefaultedCopyMoveAssign second;
    first = second;
    return 0;
}
)SRC");
    // A copy assignment defaulted on its first declaration is defined as deleted
    // beside a user-declared move assignment, as it is beside a move constructor.
    CHECK(generated.had_errors);
}

TEST_CASE("A string assignment from a literal calls operator=(const char*)") {
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <string>
int use() {
    std::string text;
    text = "hello";
    return static_cast<int>(text.size());
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // Assignment selects copy and move by value category, so the declared
    // operator=(const char*) used to be unreachable: a literal operand was
    // handed to the copy assignment's parameter. The ranked operator= names the
    // const char* overload and the literal is passed to it.
    std::size_t value_calls = 0;
    std::size_t lvalue_calls = 0;
    for (const auto& function : generated.module->functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != krc::ir::Opcode::Call &&
                     instruction->opcode != krc::ir::Opcode::Invoke) ||
                    instruction->operands.empty() ||
                    !instruction->operands.front()) {
                    continue;
                }
                const auto* callee = dynamic_cast<const krc::ir::Function*>(
                    instruction->operands.front());
                if (callee == nullptr) {
                    continue;
                }
                if (callee->name == "string_op_eq_value") {
                    ++value_calls;
                } else if (callee->name == "string_op_eq_lvalue") {
                    ++lvalue_calls;
                }
            }
        }
    }
    CHECK(value_calls == 1);
    CHECK(lvalue_calls == 0);
}

TEST_CASE("A virtual call through an inherited member dispatches dynamically") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    virtual int pick(int value) { return value + 1; }
};
struct Derived : Base {};
struct Grand : Derived {
    int pick(int value) override { return value + 2; }
};
int call(Derived& object) { return object.pick(40); }
int main() {
    Grand grand;
    return call(grand);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // `Derived` inherits `pick` rather than declaring it, so the call's selected
    // function is the inherited clone. The clone carries the declaration type, so
    // the call names the inherited slot and dispatches to Grand's override; a
    // clone without it fell back to a static call to the base body.
    CHECK(text.find("vfn.ptr") != std::string::npos);
    CHECK(text.find("@_ZTVGrand = weak constant [2 x i32] [@_ZTIGrand, "
                    "@Grand_pick]") != std::string::npos);
}

TEST_CASE("The shipped <string> header's overloaded members are reachable") {
    // The header declares three append forms and two operator+= forms with one
    // name each. Member overload resolution makes every one of them callable, and
    // an unqualified call inside operator+= reaches the right append.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <string>
int use() {
    std::string a("ab");
    std::string b("cd");
    a.append(b);
    a.append("ef", 2);
    a += b;
    return static_cast<int>(a.size());
}
)SRC",
                                                     krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The two operator+= bodies call different append overloads; the names are
    // the signature-qualified symbols of the header's append family.
    std::vector<std::string> appends;
    for (const auto& function : generated.module->functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != krc::ir::Opcode::Call &&
                     instruction->opcode != krc::ir::Opcode::Invoke) ||
                    instruction->operands.empty() ||
                    !instruction->operands.front()) {
                    continue;
                }
                const auto* callee =
                    dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                if (callee == nullptr ||
                    !callee->name.starts_with("string_append__")) {
                    continue;
                }
                if (std::find(appends.begin(), appends.end(), callee->name) ==
                    appends.end()) {
                    appends.push_back(callee->name);
                }
            }
        }
    }
    CHECK(appends.size() >= 2);
}

TEST_CASE("An array member's implicit assignment calls each element's assignment") {
    const auto generated = generate_cxx(R"SRC(
struct Element {
    int value;
    Element& operator=(const Element& other) {
        value = other.value + 1;
        return *this;
    }
};
struct Boxed {
    Element items[2];
};
int main() {
    Boxed first;
    Boxed second;
    first = second;
    return first.items[0].value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::size_t element_calls = 0;
    for (const auto& function : generated.module->functions()) {
        if (!function) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction &&
                    (instruction->opcode == krc::ir::Opcode::Call ||
                     instruction->opcode == krc::ir::Opcode::Invoke) &&
                    !instruction->operands.empty() &&
                    instruction->operands.front()) {
                    const auto* target = dynamic_cast<const krc::ir::Function*>(
                        instruction->operands.front());
                    if (target && target->name == "Element_op_eq_lvalue") {
                        ++element_calls;
                    }
                }
            }
        }
    }
    CHECK(element_calls == 2);
}

TEST_CASE("A synthesized member destructor owns a noexcept pad") {
    const auto generated = generate_cxx(R"SRC(
struct Inner { ~Inner() {} };
struct Outer { Inner inner; };
int main() {
    Outer outer;
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The member destructor is synthesized while main is being lowered, but it
    // is a destructor: its own destructor calls terminate in its own pad rather
    // than unwinding into whatever function happened to be current (ADR 0068
    // amendment).
    const auto* pad =
        block_named(*generated.module, "__krc_member_dtor_Outer", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
}

TEST_CASE("An indirect call to a statically known noexcept function terminates") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void refuse() noexcept {
    Error error;
    error.code = 1;
    throw error;
}
typedef void (*Hook)();
int main() {
    try {
        ((Hook)refuse)();
    } catch (...) {
        return 1;
    }
    return 9;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The callee value is a bitcast of one function, and that function is
    // declared noexcept, so the indirect call is an invoke into the terminate
    // pad (ADR 0068 dated amendment).
    const auto* pad = block_named(*generated.module, "main", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    // `refuse` carries the `noexcept` specification in its function type, so the
    // cast to the unannotated `Hook` is a real type-changing bitcast and the call
    // names that cast value (ADR 0068 amendment 2026-12-01).
    CHECK(out.str().find("invoke void %cast()") != std::string::npos);
}

TEST_CASE("A file-scope copy initialiser runs the copy constructor") {
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(1) {}
    S(const S& other) : value(other.value + 100) {}
};
S source;
S copy(source);
int main() {
    return copy.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // `S copy(source);` is direct-initialisation from a same-type lvalue: the
    // copy constructor runs with the source object's address. It used to be
    // lowered as a default construction because the implicit-initialisation
    // branch claimed the declaration before the initialiser's arguments were
    // read.
    CHECK(invoke_to(*generated.module, "S_ctor_1_lvalue") != nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("S_ctor_0_value(ptr<%S> @copy)") == std::string::npos);
    CHECK(text.find("S_ctor_1_lvalue(ptr<%S> @copy, ptr<%S> @source)") !=
          std::string::npos);
}

TEST_CASE("An indirect call whose target is not statically known is not terminated") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void refuses() noexcept { Error error; error.code = 1; throw error; }
void accepts() { Error error; error.code = 2; throw error; }
typedef void (*Hook)();
Hook pick(Hook first, Hook second, int which) { return which ? first : second; }
Hook choose() { return accepts; }
Hook runtime_initialized = choose();
int main() {
    Hook dynamic = pick(refuses, accepts, 1);
    try { dynamic(); } catch (Error& error) { return error.code; }
    Hook stored = accepts;
    try { stored(); } catch (Error& error) { return error.code; }
    try { ((Hook)accepts)(); } catch (Error& error) { return error.code; }
    try { runtime_initialized(); } catch (Error& error) { return error.code; }
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // Neither a dynamic target nor a statically known target that is not
    // declared noexcept may terminate: terminating every indirect call would
    // override the target's declared `noexcept(false)`. A file-scope pointer
    // whose initialiser is not a constant address is a run-time store and is
    // dynamic for the same reason.
    CHECK(block_named(*generated.module, "main", "noexcept.pad") == nullptr);
}

TEST_CASE("A file-scope function pointer with a constant address initialiser is statically known") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void refuses() noexcept { Error error; error.code = 2; throw error; }
typedef void (*Hook)();
Hook handler = refuses;
Hook direct = &refuses;
Hook casted = (Hook)refuses;
int main() {
    try { handler(); } catch (...) { return 1; }
    return 9;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // A constant function address is link-time data, represented as the
    // one-element address array a scalar pointer with one constant address
    // already uses, so each load names `refuses`. The target is implicitly
    // non-throwing, so the call through `handler` unwinds into the pad that
    // terminates.
    for (const auto* name : {"handler", "direct", "casted"}) {
        const krc::ir::GlobalVariable* global = nullptr;
        for (const auto& candidate : generated.module->globals()) {
            if (candidate && candidate->name == name) {
                global = candidate.get();
            }
        }
        REQUIRE(global != nullptr);
        CHECK(global->constant);
        REQUIRE(global->initializer != nullptr);
        REQUIRE(global->initializer->kind ==
                krc::ir::ValueKind::ConstantAddressArray);
        const auto* words = static_cast<const krc::ir::ConstantAddressArray*>(
            global->initializer);
        REQUIRE(words->elements.size() == 1);
        REQUIRE(words->elements.front() != nullptr);
        CHECK(words->elements.front()->kind == krc::ir::ValueKind::Function);
        CHECK(words->elements.front()->name == "refuses");
    }
    const auto* pad = block_named(*generated.module, "main", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("invoke void %handler.load()") != std::string::npos);
}

TEST_CASE("An indirect call through a declared noexcept pointer type terminates") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void spare() noexcept {}
void refuse() noexcept {
    Error error;
    error.code = 1;
    throw error;
}
typedef void (*Hook)() noexcept;
typedef void (*LooseHook)();

void via_variable() {
    Hook hook = spare;
    hook = refuse;
    hook();
}
void via_parameter(Hook hook) {
    hook();
}
struct Holder { Hook hook; };
void via_record() {
    Holder holder;
    holder.hook = refuse;
    holder.hook();
}
void via_array() {
    Hook hooks[1];
    hooks[0] = refuse;
    hooks[0]();
}
void plain() {
    LooseHook hook = refuse;
    hook();
}
int main() { return 0; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The declared type says the call cannot throw, so the callee value does not
    // have to be known: every indirect call through this pointer type unwinds
    // into the function's terminate pad (ADR 0068 amendment 2026-12-01). The
    // pointer is reassigned first, assigned into a record member and into an
    // array element, and passed as a parameter; the contract is the type's.
    for (const auto* function :
         {"via_variable", "via_parameter", "via_record", "via_array"}) {
        const auto* pad = block_named(*generated.module, function, "noexcept.pad");
        REQUIRE(pad != nullptr);
        CHECK(block_calls(*pad, "__krc_eh_terminate"));
    }
    // A pointer whose declared type is unannotated still propagates: terminating
    // every indirect call would turn a legal `noexcept(false)` target into exit
    // 134.
    CHECK(block_named(*generated.module, "plain", "noexcept.pad") == nullptr);
    // The specification survives the mapping into the pointer-to-function type
    // and into a record field.
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    // C++ `()` is a prototype with no parameters; the pointer type carries the
    // noexcept contract without an unprototyped `...` parameter list.
    CHECK(out.str().find("%Holder = type {ptr<fn() noexcept -> void>}") !=
          std::string::npos);
}

TEST_CASE("A noexcept(false) pointer type keeps the potentially-throwing rule") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void refuse() noexcept {
    Error error;
    error.code = 1;
    throw error;
}
typedef void (*OptOutHook)() noexcept(false);
typedef void (*LooseHook)();
void via_opt_out() {
    OptOutHook hook = refuse;
    hook();
}
void via_loose() {
    LooseHook hook = refuse;
    hook();
}
int main() { return 0; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // `noexcept(false)` and an unannotated function type are potentially
    // throwing, so an escaping exception propagates to the enclosing handler.
    CHECK(block_named(*generated.module, "via_opt_out", "noexcept.pad") == nullptr);
    CHECK(block_named(*generated.module, "via_loose", "noexcept.pad") == nullptr);
}

TEST_CASE("A virtual call to a declared noexcept virtual function terminates") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    virtual void run() noexcept {}
    virtual ~Base() {}
};
struct Derived : Base {
    void run() noexcept override {}
};
int main() {
    Base* object = new Derived();
    try {
        object->run();
    } catch (...) {
        return 1;
    }
    return 9;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The dispatch bitcast names the statically selected declaration's function
    // type, which carries the specification, so the dynamic call routes into the
    // terminate pad (ADR 0068 amendment 2026-12-01). [except.spec] requires every
    // override of a non-throwing virtual to be non-throwing, so a valid program
    // cannot reach this pad.
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("invoke void %vfn.ptr(") != std::string::npos);
    const auto* pad = block_named(*generated.module, "main", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
}

TEST_CASE("A direct call to an explicitly noexcept function terminates") {
    const auto generated = generate_cxx(R"SRC(
struct Error { int code; };
void refuse() noexcept { Error error; error.code = 1; throw error; }
int main() {
    try { refuse(); } catch (...) { return 1; }
    return 9;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // An explicit noexcept specification is a contract wherever the call is
    // written; the direct call is an invoke into the terminate pad.
    const auto* pad = block_named(*generated.module, "main", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
}

TEST_CASE("A virtual destructor call through its slot invokes the terminate pad") {
    const auto generated = generate_cxx(R"SRC(
struct Base {
    virtual ~Base() {}
};
struct Derived : Base {
    ~Derived() {}
};
int main() {
    Base* object = new Derived();
    delete object;
    return 0;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The deleting-destructor slot's target is the static type's destructor,
    // which is implicitly non-throwing, so the indirect call gets a terminate
    // landing pad (ADR 0068 dated amendment).
    const auto* pad = block_named(*generated.module, "main", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("delete.dtor.ptr") != std::string::npos);
}

TEST_CASE("A copy construction inside a lambda body called through a function pointer terminates") {
    const auto generated = generate_cxx(R"SRC(
struct Bomb {
    int value;
    Bomb() : value(1) {}
    Bomb(const Bomb& other) : value(other.value) {}
};
int main() {
    auto build = []() {
        Bomb source;
        Bomb copy(source);
        return copy.value;
    };
    return build();
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    // The lambda body is its own IR function: its copy-constructor call must
    // route into that function's terminate pad, not stay a plain call because
    // the wrapping function owns the noexcept state (ADR 0068 amendment).
    const auto* pad = block_named(*generated.module, "__lambda_0", "noexcept.pad");
    REQUIRE(pad != nullptr);
    CHECK(block_calls(*pad, "__krc_eh_terminate"));
    CHECK(invoke_to(*generated.module, "Bomb_ctor_1_lvalue") != nullptr);
}

TEST_CASE("A virtual destructor is emitted once and delete names the derived member destructor") {
    // A derived class that declares its own destructor must not also receive a
    // clone of the base destructor: both are mangled `Derived_dtor`, and a target
    // whose linker keeps the last weak definition made `delete` run the empty
    // clone instead of the derived body.
    const auto generated = generate_cxx_kr232(R"SRC(
struct Base {
    virtual ~Base() {}
};
static int status = 2;
struct Derived : Base {
    ~Derived() override { status = 11; }
};
int main() {
    Base *object = new Derived();
    delete object;
    return status;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Exactly one definition of the derived destructor, and its body is the one
    // the class declared.
    const auto first = text.find("define weak void @Derived_dtor");
    REQUIRE(first != std::string::npos);
    CHECK(text.find("define weak void @Derived_dtor", first + 1) == std::string::npos);
    const auto body_start = text.find('{', first);
    const auto body_end = text.find("\n}", body_start);
    REQUIRE(body_end != std::string::npos);
    CHECK(text.substr(body_start, body_end - body_start).find("@status") !=
          std::string::npos);
    // The vtable's destructor slot names the derived member destructor, which
    // runs the derived body and then the base body.
    CHECK(text.find("[@_ZTIDerived, @__krc_member_dtor_Derived]") !=
          std::string::npos);
}

TEST_CASE("KR232 materialises a lambda function pointer as the function's address") {
    const auto generated = generate_cxx_kr232(R"SRC(
int main() {
    auto f = [] { return 1; };
    int (*p)() = f;
    return p() == 1 ? 42 : 1;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto ir = out.str();
    // The IR names the lambda function as the pointer's value.
    CHECK(ir.find("define internal i32 @__lambda_0()") != std::string::npos);
    CHECK(ir.find("bitcast fn() -> i32 @__lambda_0 to ptr<fn() -> i32>") !=
          std::string::npos);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    // The pointer store must carry the lambda's symbol. The backend used to fall
    // through to a slot lookup, find none, and emit `ld r6, #0`, so the indirect
    // call jumped to address zero.
    CHECK(assembly->find("#__lambda_0") != std::string::npos);
    CHECK(assembly->find("__lambda_0:") != std::string::npos);
}

namespace {

const krc::ir::GlobalVariable* global_named(const krc::ir::Module& module,
                                            std::string_view name) {
    for (const auto& global : module.globals()) {
        if (global->name == name) {
            return global.get();
        }
    }
    return nullptr;
}

krc::ir::TypePtr named_type(const krc::ir::Module& module,
                                  std::string_view name) {
    for (const auto& type : module.types().named_types()) {
        if (type && type->name == name) {
            return type;
        }
    }
    return nullptr;
}

std::vector<std::uint8_t> global_image(const krc::ir::GlobalVariable& global) {
    const auto* data =
        dynamic_cast<const krc::ir::ConstantDataArray*>(global.initializer);
    if (data == nullptr) {
        return {};
    }
    return data->bytes;
}

}  // namespace

TEST_CASE("An integer global converts a constant initialiser of another arithmetic type") {
    // C11 6.3.1.4 truncates a floating constant toward zero and C11 6.3.1.3 takes
    // the low bits of an out-of-range integer in the target's signedness. The
    // converted value is the object's data, so a translation unit that never runs
    // a global initialiser still reads it.
    const auto generated = generate(
        "int positive = 1.5;\n"
        "int negative = -2.75;\n"
        "char character = 65.9;\n"
        "char narrowed = 300;\n"
        "short narrow_short = 1.9;\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto value_of = [&](std::string_view name) {
        const auto* global = global_named(*generated.module, name);
        REQUIRE(global != nullptr);
        const auto* constant =
            dynamic_cast<const krc::ir::ConstantInt*>(global->initializer);
        REQUIRE(constant != nullptr);
        return constant->value;
    };
    CHECK(value_of("positive") == 1);
    CHECK(value_of("negative") == -2);
    CHECK(value_of("character") == 65);
    // `char` is signed on KR32, so 300 keeps its low eight bits as 44.
    CHECK(value_of("narrowed") == 44);
    CHECK(value_of("narrow_short") == 1);
}

TEST_CASE("A floating-point global carries the target-width bit pattern") {
    // 4.5 is 0x4012000000000000 as binary64 and 2.5 is 0x40200000 as binary32;
    // -2.5 is the same magnitude with the sign bit set. The object's data must
    // hold those bytes instead of a zero fill (ADR 0072).
    const std::string source =
        "double d = 4.5;\n"
        "float f = -2.5f;\n"
        "double z = 0;\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        const auto* d = global_named(*generated.module, "d");
        REQUIRE(d != nullptr);
        CHECK(global_image(*d) ==
              std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0x12, 0x40});

        const auto* f = global_named(*generated.module, "f");
        REQUIRE(f != nullptr);
        CHECK(global_image(*f) ==
              std::vector<std::uint8_t>{0, 0, 0x20, 0xC0});

        const auto* z = global_named(*generated.module, "z");
        REQUIRE(z != nullptr);
        CHECK(global_image(*z) == std::vector<std::uint8_t>(8, 0));
    }

    // KR232 has one floating format: `float` is stored as binary64, so 2.5f is
    // eight bytes and -2.5 the same value with the sign bit set.
    const auto kr232 = generate_for(
        "float f = 2.5f;\n"
        "double d = -2.5;\n",
        krc::target::TargetId::Kr232, false);
    REQUIRE(kr232.module);
    CHECK(kr232.verifier_error.empty());
    const auto* f = global_named(*kr232.module, "f");
    REQUIRE(f != nullptr);
    CHECK(global_image(*f) ==
          std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0x04, 0x40});
    const auto* d = global_named(*kr232.module, "d");
    REQUIRE(d != nullptr);
    CHECK(global_image(*d) ==
          std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0x04, 0xC0});
}

TEST_CASE("A floating aggregate and array are byte images with their padding") {
    // `struct { float a; double b; }` lays `b` out at offset 8 on KR32, so the
    // image's four padding bytes stay zero. `{-1.5f, 2.5f}` is two binary32
    // words.
    const auto generated = generate(
        "struct Pair { float a; double b; };\n"
        "struct Pair pair = { 2.5f, 4.5 };\n"
        "float arr[2] = { -1.5f, 2.5f };\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto* pair = global_named(*generated.module, "pair");
    REQUIRE(pair != nullptr);
    CHECK(global_image(*pair) ==
          std::vector<std::uint8_t>{0, 0, 0x20, 0x40, 0, 0, 0, 0,
                                    0, 0, 0, 0, 0, 0, 0x12, 0x40});

    const auto* arr = global_named(*generated.module, "arr");
    REQUIRE(arr != nullptr);
    CHECK(global_image(*arr) ==
          std::vector<std::uint8_t>{0, 0, 0xC0, 0xBF, 0, 0, 0x20, 0x40});
}

TEST_CASE("A block-scope static floating initialiser is data, not a guarded store") {
    const auto generated = generate(
        "int f(void) {\n"
        "    static double d = 4.5;\n"
        "    return (int)d;\n"
        "}\n"
        "int main(void) { return f(); }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto* d = global_named(*generated.module, "__static_0_d");
    REQUIRE(d != nullptr);
    CHECK(global_image(*d) ==
          std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0x12, 0x40});
}

TEST_CASE("A non-constant floating global keeps the run-time store") {
    const auto generated = generate(
        "double get(void);\n"
        "double runtime_value = get();\n"
        "int main(void) { return 0; }\n");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto* value = global_named(*generated.module, "runtime_value");
    REQUIRE(value != nullptr);
    CHECK(value->initializer == nullptr);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto begin = text.find("define internal void @__krc_init_globals");
    REQUIRE(begin != std::string::npos);
    const auto end = text.find("\n}", begin);
    REQUIRE(end != std::string::npos);
    CHECK(text.substr(begin, end - begin).find("store f64") != std::string::npos);
}

TEST_CASE("A bool array and record are one-byte data images with truth values") {
    // i1 is one storage byte (ADR 0082), so a constant bool array, record or
    // mixed float/bool aggregate is an ordinary byte image: the bool bytes are
    // 0 or 1 from C's truth conversion, never the low bit of 256 or -1, and a
    // record's padding stays zero.
    const std::string source =
        "struct Pair { _Bool first; _Bool second; unsigned char tail; };\n"
        "struct Mix { double value; _Bool flag; unsigned char tail; };\n"
        "static _Bool flags[6] = { 256, 0, -1, 0.5, 0.0, -0.0 };\n"
        "static struct Pair pair = { 256, 0, 0xA5 };\n"
        "static struct Mix mixed = { 1.5, 256, 0x5A };\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        const auto* flags = global_named(*generated.module, "flags");
        REQUIRE(flags != nullptr);
        CHECK(global_image(*flags) ==
              std::vector<std::uint8_t>{1, 0, 1, 1, 0, 0});

        const auto* pair = global_named(*generated.module, "pair");
        REQUIRE(pair != nullptr);
        CHECK(global_image(*pair) == std::vector<std::uint8_t>{1, 0, 0xA5});

        const auto* mixed = global_named(*generated.module, "mixed");
        REQUIRE(mixed != nullptr);
        CHECK(global_image(*mixed) ==
              std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0xF8, 0x3F,
                                        1, 0x5A, 0, 0, 0, 0, 0, 0});
    }
}

TEST_CASE("A bool union and designated aggregates are data images") {
    // A C union's IR type is one byte-coverage field, so the bool member is
    // only visible through the record mapping; the initializer still folds to
    // its one-byte truth value. Designated initialisers select the named field
    // or element at its own offset, and the rest of the image stays zero.
    const std::string source =
        "union U { _Bool b; unsigned char bytes[4]; };\n"
        "struct Pair { _Bool first; _Bool second; unsigned char tail; };\n"
        "struct Mix { _Bool flag; double value; unsigned char tail; };\n"
        "union U u_bool = { .b = 256 };\n"
        "_Bool designated[5] = { [3] = 1, [0] = -1 };\n"
        "struct Pair pair = { .second = 1, .tail = 0x3C };\n"
        "struct Mix mixed = { .tail = 0x3C, .value = 4.5, .flag = 0.5 };\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        const auto* u_bool = global_named(*generated.module, "u_bool");
        REQUIRE(u_bool != nullptr);
        CHECK(global_image(*u_bool) ==
              std::vector<std::uint8_t>{1, 0, 0, 0});

        const auto* designated =
            global_named(*generated.module, "designated");
        REQUIRE(designated != nullptr);
        CHECK(global_image(*designated) ==
              std::vector<std::uint8_t>{1, 0, 0, 1, 0});

        const auto* pair = global_named(*generated.module, "pair");
        REQUIRE(pair != nullptr);
        CHECK(global_image(*pair) == std::vector<std::uint8_t>{0, 1, 0x3C});

        const auto* mixed = global_named(*generated.module, "mixed");
        REQUIRE(mixed != nullptr);
        CHECK(global_image(*mixed) ==
              std::vector<std::uint8_t>{1, 0, 0, 0, 0, 0, 0, 0,
                                        0, 0, 0, 0, 0, 0, 0x12, 0x40,
                                        0x3C, 0, 0, 0, 0, 0, 0, 0});
    }
}

TEST_CASE("A bool scalar from a constant conversion folds to its truth value") {
    // C11 6.3.1.2: a scalar converted to _Bool is 0 when it equals zero and 1
    // otherwise. A fractional float is true, not truncated to an integer first;
    // either sign of zero is false; and a narrowing integer cast happens before
    // the bool conversion (so (unsigned char)256 is 0).
    const std::string source =
        "_Bool g_int = 256;\n"
        "_Bool g_frac = 0.5;\n"
        "_Bool g_negative_frac = -0.5;\n"
        "_Bool g_float_zero = 0.0;\n"
        "_Bool g_negative_zero = -0.0;\n"
        "_Bool g_cast = (_Bool)0.5;\n"
        "_Bool g_from_int_cast = (int)256;\n"
        "_Bool g_from_narrow = (unsigned char)256;\n";
    const std::pair<const char*, std::int64_t> expected[] = {
        {"g_int", 1},          {"g_frac", 1},
        {"g_negative_frac", 1}, {"g_float_zero", 0},
        {"g_negative_zero", 0}, {"g_cast", 1},
        {"g_from_int_cast", 1}, {"g_from_narrow", 0},
    };
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        for (const auto& [name, value] : expected) {
            const auto* global = global_named(*generated.module, name);
            REQUIRE(global != nullptr);
            const auto* constant =
                dynamic_cast<const krc::ir::ConstantInt*>(global->initializer);
            // The macro wraps its message in a lambda; Clang 14 rejects a
            // structured binding referenced from that lambda, so copy the name
            // to an ordinary local first.
            const std::string label = name;
            REQUIRE_MESSAGE(constant != nullptr, label);
            CHECK(constant->type != nullptr);
            CHECK(constant->type->bits == 1);
            CHECK(constant->value == value);
        }

        // Every scalar is data; no run-time initializer is generated.
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        CHECK(out.str().find("define internal void @__krc_init_globals") ==
              std::string::npos);
    }
}

TEST_CASE("Integer aggregates are constant images on every target") {
    // A strided/plain integer aggregate in a data-only translation unit has no
    // `main`, so its initializer cannot wait for __krc_init_globals. The byte
    // image carries the target-width integers and the padding the layout needs.
    const std::string source =
        "struct Pair { int x; int y; };\n"
        "struct Nested { struct Pair pair; int arr[2]; };\n"
        "struct Pair pair = { 11, 22 };\n"
        "int numbers[3] = { 1, -2, 300 };\n"
        "struct Nested nested = { { 3, 4 }, { 5, 6 } };\n"
        "union Bits { int value; unsigned char bytes[4]; };\n"
        "union Bits bits = { .value = 0x01020304 };\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const std::size_t int_bytes =
            target == krc::target::TargetId::Kr216 ? 2 : 4;
        const auto append_int = [&](std::vector<std::uint8_t>& bytes,
                                    int value) {
            const auto bits = static_cast<std::uint32_t>(value);
            for (std::size_t index = 0; index < int_bytes; ++index) {
                bytes.push_back(
                    static_cast<std::uint8_t>((bits >> (8 * index)) & 0xFF));
            }
        };
        const auto expected = [&](std::initializer_list<int> values) {
            std::vector<std::uint8_t> bytes;
            for (const auto value : values) {
                append_int(bytes, value);
            }
            return bytes;
        };

        const auto* pair = global_named(*generated.module, "pair");
        REQUIRE(pair != nullptr);
        CHECK(dynamic_cast<const krc::ir::ConstantDataArray*>(
                  pair->initializer) != nullptr);
        CHECK(global_image(*pair) == expected({11, 22}));

        const auto* numbers = global_named(*generated.module, "numbers");
        REQUIRE(numbers != nullptr);
        CHECK(global_image(*numbers) == expected({1, -2, 300}));

        const auto* nested = global_named(*generated.module, "nested");
        REQUIRE(nested != nullptr);
        CHECK(global_image(*nested) == expected({3, 4, 5, 6}));

        const auto* bits = global_named(*generated.module, "bits");
        REQUIRE(bits != nullptr);
        // The union is four bytes on every target; KR216's 16-bit int fills
        // only the first two, leaving the rest zero.
        std::vector<std::uint8_t> expected_bits(4, 0);
        for (std::size_t index = 0; index < int_bytes; ++index) {
            expected_bits[index] = static_cast<std::uint8_t>(
                (0x01020304u >> (8 * index)) & 0xFF);
        }
        CHECK(global_image(*bits) == expected_bits);
    }
}

TEST_CASE("C++ brace and default-member-initialized record globals are data images") {
    // A C++ brace initializer without `=` reaches IRGen as an ExpressionStatement,
    // and a record with default member initializers used to take the
    // constructor path (or report "global initializer is not supported yet").
    // Pointer-free constant records are now byte images, so a non-main
    // translation unit initializes them without __krc_init_globals.
    const std::string source = R"SRC(
struct Brace { int x; int y; };
struct WithDefault { int x = 5; int y; };
struct Outer { WithDefault w; int z = 3; };
struct Nested { Brace b; WithDefault w; int tail; };
Brace g_brace{2, 3};
constexpr Brace g_braced{4, 5};
WithDefault g_defaulted;
WithDefault g_empty{};
WithDefault g_one{7};
WithDefault g_eq = {9};
constexpr WithDefault g_constexpr;
Brace g_array[2]{{1, 2}, {3, 4}};
Nested g_nested{{6, 7}, {8}, 10};
WithDefault g_dmi_array[2]{{11}, {}};
WithDefault g_dmi_bare[2];
Outer g_outer;
Outer g_outer_brace{{7}, 9};
int plain[2]{12, 13};
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const std::size_t int_bytes =
            target == krc::target::TargetId::Kr216 ? 2 : 4;
        const auto image = [&](std::initializer_list<int> values) {
            std::vector<std::uint8_t> bytes;
            for (const auto value : values) {
                const auto bits = static_cast<std::uint32_t>(value);
                for (std::size_t index = 0; index < int_bytes; ++index) {
                    bytes.push_back(
                        static_cast<std::uint8_t>((bits >> (8 * index)) & 0xFF));
                }
            }
            return bytes;
        };
        const auto require_image = [&](std::string_view name,
                                       std::initializer_list<int> values) {
            const auto* global = global_named(*generated.module, name);
            REQUIRE_MESSAGE(global != nullptr, name);
            CHECK_MESSAGE(dynamic_cast<const krc::ir::ConstantDataArray*>(
                              global->initializer) != nullptr,
                          name);
            CHECK_MESSAGE(global_image(*global) == image(values), name);
        };

        require_image("g_brace", {2, 3});
        require_image("g_braced", {4, 5});
        require_image("g_defaulted", {5, 0});
        require_image("g_empty", {5, 0});
        require_image("g_one", {7, 0});
        require_image("g_eq", {9, 0});
        require_image("g_constexpr", {5, 0});
        require_image("g_array", {1, 2, 3, 4});
        require_image("g_nested", {6, 7, 8, 0, 10});
        require_image("g_dmi_array", {11, 0, 5, 0});
        require_image("g_dmi_bare", {5, 0, 5, 0});
        require_image("g_outer", {5, 0, 3});
        require_image("g_outer_brace", {7, 0, 9});
        require_image("plain", {12, 13});

        // The data images need no run-time store; any generated initializer
        // for this object is empty (the marker that keeps the main wrapper does
        // not emit one).
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        const auto init = out.str().find("define internal void @__krc_init_globals");
        if (init != std::string::npos) {
            const auto end = out.str().find("\n}", init);
            REQUIRE(end != std::string::npos);
            CHECK(out.str().substr(init, end - init).find("store ") ==
                  std::string::npos);
        }
    }
}

TEST_CASE("A user-constructor record global keeps its constructor path") {
    // A record with a user-declared constructor must run that constructor, so
    // its default-initialized global stays on the per-TU constructor path rather
    // than becoming a static image. Cross-TU ordering for such dynamic
    // initializers remains the D-042 residual.
    const auto generated = generate_cxx(R"SRC(
struct S { int value; constexpr S() : value(9) {} };
S dynamic_global;
constexpr S constexpr_global;
int main() { return dynamic_global.value + constexpr_global.value; }
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    const auto* dynamic = global_named(*generated.module, "dynamic_global");
    REQUIRE(dynamic != nullptr);
    CHECK(dynamic->initializer == nullptr);
    const auto* constant = global_named(*generated.module, "constexpr_global");
    REQUIRE(constant != nullptr);
    CHECK(constant->initializer == nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("define internal void @__krc_init_globals") !=
          std::string::npos);
}

TEST_CASE("A non-main unit registers constructor globals in init_array") {
    const std::string source = R"SRC(
struct S { int value; S() : value(7) {} ~S() {} };
S global;
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK_FALSE(generated.had_errors);
        CHECK(generated.verifier_error.empty());

        const auto* init_entry =
            global_named(*generated.module, "__krc_init_array_entry");
        REQUIRE(init_entry != nullptr);
        CHECK(init_entry->section == krc::ir::GlobalSection::InitArray);
        const auto* init_addresses =
            dynamic_cast<const krc::ir::ConstantAddressArray*>(
                init_entry->initializer);
        REQUIRE(init_addresses != nullptr);
        REQUIRE_EQ(init_addresses->elements.size(), 1u);
        const auto* init_target = dynamic_cast<const krc::ir::Function*>(
            init_addresses->elements.front());
        REQUIRE(init_target != nullptr);
        CHECK_EQ(init_target->name, std::string("__krc_init_globals"));
        CHECK(count_calls(*generated.module, "__krc_init_globals",
                          "__krc_global_ctor_0") == 1u);

        const auto* fini_entry =
            global_named(*generated.module, "__krc_fini_array_entry");
        REQUIRE(fini_entry != nullptr);
        CHECK(fini_entry->section == krc::ir::GlobalSection::FiniArray);
        const auto* fini_addresses =
            dynamic_cast<const krc::ir::ConstantAddressArray*>(
                fini_entry->initializer);
        REQUIRE(fini_addresses != nullptr);
        REQUIRE_EQ(fini_addresses->elements.size(), 1u);
        const auto* fini_target = dynamic_cast<const krc::ir::Function*>(
            fini_addresses->elements.front());
        REQUIRE(fini_target != nullptr);
        CHECK_EQ(fini_target->name, std::string("__krc_destroy_globals"));
    }
}

TEST_CASE("The main unit keeps the wrapper and adds no init_array entry") {
    const auto generated = generate_cxx(R"SRC(
struct S { int value; S() : value(7) {} ~S() {} };
S global;
int main() { return global.value; }
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    CHECK(global_named(*generated.module, "__krc_init_array_entry") == nullptr);
    CHECK(global_named(*generated.module, "__krc_fini_array_entry") == nullptr);
    bool user_main = false;
    for (const auto& function : generated.module->functions()) {
        if (function && function->name == "__krc_user_main") {
            user_main = true;
        }
    }
    CHECK(user_main);
    CHECK(count_calls(*generated.module, "main", "__krc_init_globals") == 1u);
    CHECK(count_calls(*generated.module, "main", "__krc_destroy_globals") == 1u);
}

TEST_CASE("A non-constructor-only unit does not register an init_array entry") {
    const auto generated = generate_cxx(R"SRC(
int compute();
int dynamic_value = compute();
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    CHECK(global_named(*generated.module, "__krc_init_array_entry") == nullptr);
    CHECK(global_named(*generated.module, "__krc_fini_array_entry") == nullptr);
}

TEST_CASE("A non-constant DMI record global keeps its explicit brace value") {
    const auto generated = generate_cxx(R"SRC(
int make_value(int value);
struct WithDefault { int x = 5; int y = 6; };
WithDefault global{make_value(9)};
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto* global = global_named(*generated.module, "global");
    REQUIRE(global != nullptr);
    CHECK(global->initializer == nullptr);
    // The explicit element is evaluated in the global constructor rather than
    // discarded in favour of the default-construct path.
    CHECK(count_calls(*generated.module, "__krc_global_ctor_0",
                      "make_value") == 1u);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("define internal void @__krc_global_ctor_0") !=
          std::string::npos);
}

TEST_CASE("A direct-list DMI local aggregate keeps its explicit element") {
    const auto generated = generate_cxx(R"SRC(
int make_value(int value);
struct WithDefault { int x = 5; int y = 6; };
int main() {
    WithDefault local{make_value(1)};
    return local.x + local.y;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "main", "make_value") == 1u);
    // A one-element brace list is aggregate initialization, not a copy of a
    // temporary through the synthesized/declared default constructor.
    CHECK(count_calls(*generated.module, "main", "WithDefault_ctor_0") == 0u);
}

TEST_CASE("A base-subobject aggregate global is initialized at run time") {
    const auto generated = generate_cxx(R"SRC(
struct Base { int a; int b; };
struct Derived : Base { int c; };
Derived global{1, 2, 3};
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto* global = global_named(*generated.module, "global");
    REQUIRE(global != nullptr);
    CHECK(global->initializer == nullptr);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    CHECK(out.str().find("define internal void @__krc_init_globals") !=
          std::string::npos);
}

TEST_CASE("A direct-list local aggregate initializes its base subobject") {
    const auto generated = generate_cxx(R"SRC(
struct Base { int a; int b; };
struct Derived : Base { int c; };
int main() {
    Derived local{1, 2, 3};
    return local.a + local.b + local.c;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("A braced base initializer feeds the derived aggregate elements") {
    const auto generated = generate_cxx(R"SRC(
struct Base { int a; int b; };
struct Derived : Base { int c; };
int main() {
    Derived local{{1, 2}, 3};
    return local.a + local.b + local.c;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("A coverage-layout bit-field base accepts aggregate initialization") {
    const auto generated = generate_cxx(R"SRC(
struct Base { int a : 4; int b : 4; };
struct Derived : Base { int c; };
int main() {
    Derived local{1, 2, 3};
    return local.a + local.b + local.c;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("Empty and single-element braces initialize scalars and pointers") {
    // `T x{}` / `T x = {}` value-initialize a scalar or pointer to zero, and
    // `T x{v}` / `T x = {v}` initialize from the single element. The parser uses
    // ExpressionStatement for the no-`=` form and InitializerList for `={...}`.
    const std::string source = R"SRC(
int g_zero{};
int g_zero_eq = {};
int g_one{7};
int g_one_eq = {8};
int *g_pointer{};
int *g_pointer_eq = {};
static int g_target;
int *g_address{&g_target};
int main() {
    int local_zero{};
    int local_zero_eq = {};
    int local_one{9};
    int *local_pointer{};
    return local_zero + local_zero_eq + local_one + (local_pointer != 0);
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        const auto require_integer = [&](std::string_view name,
                                         std::int64_t expected) {
            const auto* global = global_named(*generated.module, name);
            REQUIRE_MESSAGE(global != nullptr, name);
            if (expected == 0 && global->initializer == nullptr) {
                return;  // zeroinitializer is already zero
            }
            const auto* constant =
                dynamic_cast<const krc::ir::ConstantInt*>(global->initializer);
            REQUIRE_MESSAGE(constant != nullptr, name);
            CHECK_MESSAGE(constant->value == expected, name);
        };
        require_integer("g_zero", 0);
        require_integer("g_zero_eq", 0);
        require_integer("g_one", 7);
        require_integer("g_one_eq", 8);
        for (const auto name : {"g_pointer", "g_pointer_eq"}) {
            const auto* global = global_named(*generated.module, name);
            REQUIRE_MESSAGE(global != nullptr, name);
            if (global->initializer != nullptr) {
                CHECK_MESSAGE(
                    dynamic_cast<const krc::ir::ConstantNull*>(
                        global->initializer) != nullptr,
                    name);
            }
        }
        // An address initializer still needs a run-time store.
        const auto* address = global_named(*generated.module, "g_address");
        REQUIRE(address != nullptr);
        CHECK(address->initializer == nullptr);
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        CHECK(out.str().find("define internal void @__krc_init_globals") !=
              std::string::npos);
    }
}

TEST_CASE("Same-arity constructor overloads emit distinct symbols and select by type") {
    // Two constructors of the same arity must not share a symbol (KR216 rejects
    // the duplicate label), and a call must reach the overload matching the
    // argument type. A lone constructor keeps its historical symbol.
    const std::string source = R"SRC(
struct SameArity {
    int tag;
    constexpr SameArity(int) : tag(1) {}
    constexpr SameArity(double) : tag(2) {}
};
struct OutOfLine {
    int tag;
    constexpr OutOfLine(int);
    constexpr OutOfLine(double);
};
constexpr OutOfLine::OutOfLine(int) : tag(1) {}
constexpr OutOfLine::OutOfLine(double) : tag(2) {}
struct One {
    int value;
    constexpr One(int v) : value(v) {}
};
SameArity g_int(1);
SameArity g_double(1.0);
OutOfLine go_int(1);
OutOfLine go_double(1.0);
One single(5);
int main() {
    SameArity a(1);
    SameArity b(1.0);
    OutOfLine c(2);
    OutOfLine d(2.0);
    return a.tag + b.tag + c.tag + d.tag + single.value;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        const auto text = out.str();
        for (const std::string_view prefix : {"SameArity_ctor_1_value__i",
                                              "SameArity_ctor_1_value__d",
                                              "OutOfLine_ctor_1_value__i",
                                              "OutOfLine_ctor_1_value__d"}) {
            const std::string call = "call void @" + std::string(prefix);
            CHECK_MESSAGE(text.find("@" + std::string(prefix) + "(") !=
                              std::string::npos,
                          prefix);
            CHECK_MESSAGE(text.find(call) != std::string::npos, prefix);
        }
        CHECK(text.find("define weak void @One_ctor_1_value(") !=
              std::string::npos);
        CHECK(text.find("One_ctor_1_value__") == std::string::npos);
    }
}

TEST_CASE("C++ integer aggregates are constant images on every target") {
    const std::string source =
        "struct Leaf { int value; };\n"
        "struct Node { Leaf leaf; int values[2]; };\n"
        "Node node = { { 7 }, { 8, 9 } };\n"
        "Leaf leaves[2] = { { 10 }, { 11 } };\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const std::size_t int_bytes =
            target == krc::target::TargetId::Kr216 ? 2 : 4;
        const auto expected = [&](std::initializer_list<int> values) {
            std::vector<std::uint8_t> bytes;
            for (const auto value : values) {
                const auto bits = static_cast<std::uint32_t>(value);
                for (std::size_t index = 0; index < int_bytes; ++index) {
                    bytes.push_back(static_cast<std::uint8_t>(
                        (bits >> (8 * index)) & 0xFF));
                }
            }
            return bytes;
        };
        const auto* node = global_named(*generated.module, "node");
        REQUIRE(node != nullptr);
        CHECK(global_image(*node) == expected({7, 8, 9}));
        const auto* leaves = global_named(*generated.module, "leaves");
        REQUIRE(leaves != nullptr);
        CHECK(global_image(*leaves) == expected({10, 11}));
    }
}

TEST_CASE("A pointer hidden by a union keeps an aggregate global on the run-time path") {
    // The union's IR type is a byte coverage array, so an IR-only pointer walk
    // misses its pointer member. The frontend-aware check must keep the whole
    // object out of a data image, which cannot carry a relocation.
    const std::string source =
        "static int target = 3;\n"
        "union U { int *pointer; int value; };\n"
        "struct Wrap { union U u; int tail; };\n"
        "struct BitsPtr { unsigned a : 3; int *pointer; };\n"
        "struct Wrap wrap = { { .value = 5 }, 7 };\n"
        "struct BitsPtr bits = { 1, &target };\n"
        "int main(void) { return 0; }\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const auto* wrap = global_named(*generated.module, "wrap");
        REQUIRE(wrap != nullptr);
        CHECK(dynamic_cast<const krc::ir::ConstantDataArray*>(
                  wrap->initializer) == nullptr);
        const auto* bits = global_named(*generated.module, "bits");
        REQUIRE(bits != nullptr);
        CHECK(dynamic_cast<const krc::ir::ConstantDataArray*>(
                  bits->initializer) == nullptr);
    }
}

TEST_CASE("A static integer aggregate is a data image without a guard") {
    const std::string source =
        "struct Pair { int x; int y; };\n"
        "int sum(void) {\n"
        "    static struct Pair pair = { 7, 8 };\n"
        "    static int values[2] = { 9, 10 };\n"
        "    return pair.x + pair.y + values[0] + values[1];\n"
        "}\n"
        "int main(void) { return sum(); }\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const auto* pair = global_named(*generated.module, "__static_0_pair");
        REQUIRE(pair != nullptr);
        CHECK(dynamic_cast<const krc::ir::ConstantDataArray*>(
                  pair->initializer) != nullptr);
        const auto* values = global_named(*generated.module, "__static_1_values");
        REQUIRE(values != nullptr);
        CHECK(dynamic_cast<const krc::ir::ConstantDataArray*>(
                  values->initializer) != nullptr);
        for (const auto& global : generated.module->globals()) {
            CHECK(global->name.find("__static_guard_") == std::string::npos);
        }
    }
}

TEST_CASE("Legacy bit-field records carry explicit Sema layout and visible pointers") {
    const std::string source = R"SRC(
struct PtrBits { unsigned a : 3; unsigned b : 5; int *p; int x; };
struct BaseBits { unsigned a : 3; unsigned b : 5; int x; };
struct DerivedBits : BaseBits { unsigned c : 4; int y; };
struct AlignBits { char c; alignas(8) int x; unsigned b : 3; };
struct DefaultBits { unsigned a : 3 = 5; unsigned b : 5 = 17; int x = 42; };
struct VBase { virtual int ping() { return 1; } unsigned a : 3; int x; };
struct VDerived : VBase { unsigned b : 5; int y; int ping() override { return 2; } };
struct CtorBits {
    unsigned a : 3;
    unsigned b : 5;
    int x;
    CtorBits(unsigned aa, unsigned bb, int xx) : a(aa), b(bb), x(xx) {}
    ~CtorBits() {}
};
PtrBits *ptr_bits_global;
DerivedBits *derived_bits_global;
AlignBits *align_bits_global;
DefaultBits *default_bits_global;
VBase *vbase_global;
VDerived *vderived_global;
CtorBits *ctor_bits_global;
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());
        const std::size_t int_size =
            target == krc::target::TargetId::Kr216 ? 2 : 4;
        const auto require_layout = [&](std::string_view name,
                                        std::vector<std::uint32_t> offsets,
                                        std::uint32_t size,
                                        std::uint32_t alignment) {
            const auto type = named_type(*generated.module, name);
            REQUIRE_MESSAGE(type != nullptr, name);
            REQUIRE_MESSAGE(type->has_explicit_layout(), name);
            CHECK(type->field_offsets == offsets);
            CHECK(type->explicit_size == size);
            CHECK(type->explicit_alignment == alignment);
        };

        // Bit-fields overlap their allocation unit, the pointer stays an actual
        // field, and x lands after it.
        require_layout("PtrBits", {0, 0, static_cast<std::uint32_t>(int_size),
                                   static_cast<std::uint32_t>(2 * int_size)},
                       static_cast<std::uint32_t>(3 * int_size),
                       static_cast<std::uint32_t>(int_size));
        const auto ptr_bits = named_type(*generated.module, "PtrBits");
        REQUIRE(ptr_bits != nullptr);
        REQUIRE(ptr_bits->fields.size() == 4);
        CHECK(ptr_bits->fields[2]->kind == krc::ir::TypeKind::Pointer);

        // A derived record inherits its base's explicit offsets; c and y follow
        // the base's Sema size.
        require_layout("DerivedBits", {0, static_cast<std::uint32_t>(2 * int_size),
                                       static_cast<std::uint32_t>(3 * int_size)},
                       static_cast<std::uint32_t>(4 * int_size),
                       static_cast<std::uint32_t>(int_size));

        // Explicit member alignment shifts x to 8 and the bit-field unit after
        // it; the record's size and alignment are Sema's.
        const std::uint32_t bitfield_offset = static_cast<std::uint32_t>(
            target == krc::target::TargetId::Kr216 ? 10 : 12);
        require_layout("AlignBits",
                       {0, 8, bitfield_offset}, 16, 8);

        // Default member initializers stay packed: a and b share the unit at 0.
        require_layout("DefaultBits",
                       {0, 0, static_cast<std::uint32_t>(int_size)},
                       static_cast<std::uint32_t>(2 * int_size),
                       static_cast<std::uint32_t>(int_size));

        // The virtual base's vptr is field 0 and remains a pointer field.
        require_layout("VBase",
                       {0, static_cast<std::uint32_t>(int_size),
                        static_cast<std::uint32_t>(2 * int_size)},
                       static_cast<std::uint32_t>(3 * int_size),
                       static_cast<std::uint32_t>(int_size));
        const auto vbase = named_type(*generated.module, "VBase");
        REQUIRE(vbase != nullptr);
        REQUIRE(vbase->fields.size() == 3);
        CHECK(vbase->fields[0]->kind == krc::ir::TypeKind::Pointer);

        require_layout("VDerived",
                       {0, static_cast<std::uint32_t>(int_size),
                        static_cast<std::uint32_t>(2 * int_size),
                        static_cast<std::uint32_t>(3 * int_size),
                        static_cast<std::uint32_t>(4 * int_size)},
                       static_cast<std::uint32_t>(5 * int_size),
                       static_cast<std::uint32_t>(int_size));

        require_layout("CtorBits",
                       {0, 0, static_cast<std::uint32_t>(int_size)},
                       static_cast<std::uint32_t>(2 * int_size),
                       static_cast<std::uint32_t>(int_size));
    }
}

TEST_CASE("A block-scope static bool aggregate is a data image") {
    // The block-scope form takes the same byte-image path as the file-scope
    // one, so no __static_guard_ and no guarded run-time store are emitted for
    // a constant bool array, record, or scalar from a fractional float.
    const std::string source =
        "struct Pair { _Bool first; _Bool second; unsigned char tail; };\n"
        "int f(void) {\n"
        "    static _Bool flags[3] = { 256, 0, -1 };\n"
        "    static struct Pair pair = { 1, 0, 0xA5 };\n"
        "    static _Bool frac = 0.5;\n"
        "    return (int)flags[0] + (int)pair.first + (int)frac;\n"
        "}\n"
        "int main(void) { return f(); }\n";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, false);
        REQUIRE(generated.module);
        CHECK(generated.verifier_error.empty());

        const auto* flags = global_named(*generated.module, "__static_0_flags");
        REQUIRE(flags != nullptr);
        CHECK(global_image(*flags) == std::vector<std::uint8_t>{1, 0, 1});

        const auto* pair = global_named(*generated.module, "__static_1_pair");
        REQUIRE(pair != nullptr);
        CHECK(global_image(*pair) ==
              std::vector<std::uint8_t>{1, 0, 0xA5});

        const auto* frac = global_named(*generated.module, "__static_2_frac");
        REQUIRE(frac != nullptr);
        const auto* constant =
            dynamic_cast<const krc::ir::ConstantInt*>(frac->initializer);
        REQUIRE(constant != nullptr);
        CHECK(constant->type != nullptr);
        CHECK(constant->type->bits == 1);
        CHECK(constant->value == 1);

        for (const auto& global : generated.module->globals()) {
            CHECK(global->name.find("__static_guard_") == std::string::npos);
        }
    }
}

TEST_CASE("A file-scope direct-initialisation calls the matching constructor") {
    // A class with both a default and a value constructor: `S by_value(5);` and
    // `S braced{7};` must call the value constructor, while a bare declaration
    // still calls the default one. Selecting by argument count is what the
    // default-construction path used to skip.
    const auto generated = generate_cxx(R"SRC(
struct S {
    int value;
    S() : value(1) {}
    S(int v) : value(v) {}
};
S by_default;
S by_value(5);
S braced{ 7 };
int main() { return by_value.value; }
)SRC");
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("call void @S_ctor_1_value(ptr<%S> @by_value, i32 5)") !=
          std::string::npos);
    CHECK(text.find("call void @S_ctor_1_value(ptr<%S> @braced, i32 7)") !=
          std::string::npos);
    CHECK(text.find("call void @S_ctor_0_value(ptr<%S> @by_default)") !=
          std::string::npos);
    CHECK(text.find("call void @S_ctor_0_value(ptr<%S> @by_value") ==
          std::string::npos);
}

TEST_CASE("KR32 lowers atomic intrinsics to LL/SC loops, fences and syscall") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    const auto word_pointer = types.pointer_type(i32);
    const auto function_type =
        types.function_type(i32, std::vector<krc::ir::TypePtr>{word_pointer});
    auto* probe =
        module.add_function("atomic_probe", function_type, krc::ir::Linkage::External);
    auto* pointer = probe->add_parameter(word_pointer, "p");
    auto* entry = probe->add_block("entry");
    krc::ir::IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* expected = builder.create_alloca(i32, 0, "expected");
    builder.create_store(module.constant_int(i32, 0), expected);
    auto* loaded = builder.create_intrinsic(
        krc::ir::Intrinsic::AtomicLoad, i32, {pointer}, "loaded");
    auto* next = builder.create_add(loaded, module.constant_int(i32, 1), "next");
    auto* old = builder.create_intrinsic(
        krc::ir::Intrinsic::AtomicFetchAdd, i32, {pointer, next}, "old");
    auto* cas = builder.create_intrinsic(
        krc::ir::Intrinsic::AtomicCompareExchange, i32,
        {pointer, expected, old}, "cas");
    auto* ll = builder.create_intrinsic(
        krc::ir::Intrinsic::LoadLinked, i32, {pointer}, "ll");
    auto* sc = builder.create_intrinsic(
        krc::ir::Intrinsic::StoreConditional, i32, {pointer, ll}, "sc");
    builder.create_intrinsic(krc::ir::Intrinsic::Fence, types.void_type(), {}, "fence");
    auto* sys = builder.create_intrinsic(
        krc::ir::Intrinsic::Syscall, i32,
        {module.constant_int(i32, 44), module.constant_int(i32, 0),
         module.constant_int(i32, 0), module.constant_int(i32, 0)},
        "sys");
    builder.create_intrinsic(krc::ir::Intrinsic::AtomicLock, types.void_type(),
                             {pointer}, "lock");
    builder.create_intrinsic(krc::ir::Intrinsic::AtomicUnlock, types.void_type(),
                             {pointer}, "unlock");
    auto* sum = builder.create_add(old, cas, "sum");
    auto* sum2 = builder.create_add(ll, sc, "sum2");
    auto* sum3 = builder.create_add(sum, sum2, "sum3");
    auto* sum4 = builder.create_add(sum3, sys, "sum4");
    builder.create_ret(sum4);

    krc::ir::Verifier verifier;
    std::string verifier_error;
    REQUIRE(verifier.verify(module, verifier_error));
    CHECK(verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile,
                                      krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const std::string& text = *assembly;
    CHECK(text.find("LOAD R2, [R0]") != std::string::npos);
    CHECK(text.find("LL R2, [R0]") != std::string::npos);
    CHECK(text.find("ADD R3, R2, R1") != std::string::npos);
    CHECK(text.find("SC [R0], R3") != std::string::npos);
    CHECK(text.find("CMP R3, R4") != std::string::npos);
    CHECK(text.find("JNZ .Latomic_probe.atomic.") != std::string::npos);
    CHECK(text.find("LL R1, [R0]") != std::string::npos);
    CHECK(text.find("SC [R0], R1") != std::string::npos);
    CHECK(text.find("FENCE") != std::string::npos);
    CHECK(text.find("SYSCALL #44") != std::string::npos);
    CHECK(text.find("CALL __krc_atomic_lock") != std::string::npos);
    CHECK(text.find("CALL __krc_atomic_unlock") != std::string::npos);
    CHECK(text.find("HALT ;") == std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    INFO(text);
    INFO(assemble_error);
    REQUIRE_MESSAGE(krc::asmkr32::assemble(text, assembled, assemble_error),
                    assemble_error);
    CHECK_FALSE(assembled.text_sections.empty());
    CHECK(every_branch_target_has_a_label(text));
}

TEST_CASE("_Atomic reads, writes, compound assignments and increments lower to atomic IR") {
    const auto generated = generate(R"SRC(
_Atomic int global_counter = 0;

struct Cell {
    _Atomic int value;
};

int atomic_access(_Atomic int *pointer, struct Cell *cell, int *plain) {
    _Atomic int local = 0;
    local = local + 1;
    local += 2;
    int before = local++;
    int after = ++local;
    local -= 1;
    local *= 2;
    global_counter = global_counter + 1;
    cell->value = cell->value + 2;
    *pointer = *pointer + 3;
    pointer[0] += 4;
    plain[0] = 5;
    return before + after + (int)local + (int)global_counter +
           (int)cell->value + (int)*pointer + (int)plain[0];
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.fetch_sub") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
}

TEST_CASE("Atomic members, dereferences and atomic pointer objects are accessed atomically") {
    const auto generated = generate(R"SRC(
struct Cell {
    _Atomic int value;
};

int * _Atomic slot = 0;

int use(struct Cell *cell, _Atomic int *pointer, int *value) {
    cell->value = 1;
    int a = cell->value;
    *pointer = 2;
    int b = pointer[0];
    slot = value;
    return a + b + (slot != 0);
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto count = [&](std::string_view needle) {
        std::size_t occurrences = 0;
        for (auto at = text.find(needle); at != std::string::npos;
             at = text.find(needle, at + needle.size())) {
            ++occurrences;
        }
        return occurrences;
    };
    CHECK(count("atomic.store(") == 3);
    CHECK(count("atomic.load(") == 3);
}

TEST_CASE("The GCC __atomic_* surface lowers to atomic IR intrinsics") {
    const auto generated = generate(R"SRC(
int builtins(int *p, int *generic) {
    int expected = 0;
    int old = 0;
    int value = 0;
    int out = 0;
    old = __atomic_load_n(p, 0);
    __atomic_store_n(p, old + 1, 0);
    old = __atomic_exchange_n(p, 2, 0);
    old = __atomic_fetch_add(p, 1, 0);
    old = __atomic_add_fetch(p, 1, 0);
    old = __atomic_fetch_sub(p, 1, 0);
    old = __atomic_sub_fetch(p, 1, 0);
    old = __atomic_fetch_and(p, 3, 0);
    old = __atomic_fetch_or(p, 3, 0);
    old = __atomic_fetch_xor(p, 3, 0);
    old = __atomic_fetch_nand(p, 3, 0);
    old = __atomic_nand_fetch(p, 3, 0);
    if (__atomic_compare_exchange_n(p, &expected, 4, 0, 0, 0)) old = 5;
    __atomic_thread_fence(0);
    __atomic_signal_fence(0);
    __atomic_load(generic, &value, 0);
    __atomic_store(generic, &value, 0);
    __atomic_exchange(generic, &value, &out, 0);
    if (__atomic_compare_exchange(generic, &expected, &value, 0, 0, 0)) out = 1;
    return old + out;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    CHECK(text.find("atomic.exchange") != std::string::npos);
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.fetch_sub") != std::string::npos);
    CHECK(text.find("atomic.fetch_and") != std::string::npos);
    CHECK(text.find("atomic.fetch_or") != std::string::npos);
    CHECK(text.find("atomic.fetch_xor") != std::string::npos);
    // nand has no IR intrinsic; it is lowered as and + xor around a CAS loop.
    CHECK(text.find("xor i32") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
    CHECK(text.find("atomic.fence") != std::string::npos);
}

TEST_CASE("Raw LL/SC/FENCE and the KR32 syscall builtin lower to target intrinsics") {
    const auto generated = generate(R"SRC(
int raw(int *p) {
    int old = __builtin_ll(p);
    if (__builtin_sc(p, old + 1)) {
        __builtin_fence();
    }
    return __builtin_kr32_syscall(44, old, 0, 0) + old;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load_linked") != std::string::npos);
    CHECK(text.find("atomic.store_conditional") != std::string::npos);
    CHECK(text.find("atomic.fence") != std::string::npos);
    CHECK(text.find("kr32.syscall") != std::string::npos);
}

TEST_CASE("The shipped C11 <stdatomic.h> lowers its macros over the atomic builtins") {
    Preprocessor::Options options;
    const std::filesystem::path root = std::filesystem::path(KRC_SOURCE_DIR) / "sysroot";
    options.include_paths.emplace_back(root / "include");
    options.include_paths.emplace_back(root / "kr32" / "include");
    const auto generated = generate_for(R"SRC(
#include <stdatomic.h>

_Static_assert(__atomic_always_lock_free(sizeof(int), 0), "int is lock-free");

atomic_int counter;
atomic_flag flag = ATOMIC_FLAG_INIT;

int bump(void) {
    int expected = 1;
    atomic_store(&counter, 1);
    if (atomic_flag_test_and_set(&flag)) {
        return 0;
    }
    atomic_flag_clear(&flag);
    if (!atomic_compare_exchange_strong(&counter, &expected, 7)) {
        return 1;
    }
    return atomic_fetch_add(&counter, 2);
}
)SRC",
                                                 krc::target::TargetId::Kr32, false,
                                                 std::move(options));
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
    CHECK(text.find("atomic.exchange") != std::string::npos);
}

TEST_CASE("_Atomic long long lowers through the runtime lock with 64-bit operations") {
    const auto generated = generate(R"SRC(
_Atomic long long wide;
long long use(void) {
    wide = 0x100000000LL;
    wide += 0x100000001LL;
    long long old = __atomic_fetch_add(&wide, 2, 0);
    long long expected = 0x200000002LL;
    if (!__atomic_compare_exchange_n(&wide, &expected, 7, 0, 5, 5)) return 1;
    return old + wide;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.lock") != std::string::npos);
    CHECK(text.find("atomic.unlock") != std::string::npos);
    CHECK(text.find("load i64") != std::string::npos);
    CHECK(text.find("store i64") != std::string::npos);
    // The wide compare-exchange compares under the lock and writes the observed
    // value through `expected` on the different branch; it does not use the
    // word-sized atomic.compare_exchange intrinsic.
    CHECK(text.find("atomic.wide.equal") != std::string::npos);
    CHECK(text.find("atomic.wide.cas.different") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") == std::string::npos);
    CHECK(text.find("atomic.fetch_add") == std::string::npos);
}

TEST_CASE("_Atomic float stays on the LL/SC path while double uses the runtime lock") {
    const auto floating = generate(R"SRC(
_Atomic float value;
float use(void) {
    value = 1.5f;
    value += 0.5f;
    float expected = 1.0f;
    if (__atomic_compare_exchange_n(&value, &expected, 3.0f, 0, 0, 0)) return expected;
    return value;
}
)SRC");
    CHECK_FALSE(floating.had_errors);
    REQUIRE(floating.module);
    CHECK(floating.verifier_error.empty());
    std::ostringstream float_text;
    krc::ir::print_module(*floating.module, float_text);
    const auto float_ir = float_text.str();
    CHECK(float_ir.find("atomic.f32") != std::string::npos);
    CHECK(float_ir.find("atomic.compare_exchange") != std::string::npos);
    CHECK(float_ir.find("atomic.lock") == std::string::npos);
    CHECK(float_ir.find("atomic.unlock") == std::string::npos);

    const auto wide = generate(R"SRC(
_Atomic double value;
double use(void) {
    value = 2.5;
    value += 1.25;
    double expected = 1.0;
    if (__atomic_compare_exchange_n(&value, &expected, 3.0, 0, 0, 0)) return expected;
    return value;
}
)SRC");
    CHECK_FALSE(wide.had_errors);
    REQUIRE(wide.module);
    CHECK(wide.verifier_error.empty());
    std::ostringstream double_text;
    krc::ir::print_module(*wide.module, double_text);
    const auto double_ir = double_text.str();
    CHECK(double_ir.find("atomic.lock") != std::string::npos);
    CHECK(double_ir.find("atomic.unlock") != std::string::npos);
    CHECK(double_ir.find("load f64") != std::string::npos);
    CHECK(double_ir.find("store f64") != std::string::npos);
    CHECK(double_ir.find("atomic.f64.equal") != std::string::npos);
    CHECK(double_ir.find("atomic.compare_exchange") == std::string::npos);
}

TEST_CASE("A template-id pointer argument binds the pointer type") {
    const auto generated = generate_cxx(R"SRC(
template <typename T> struct Box { T value; };
Box<int*> pointer_box;
Box<int> int_box;
template <typename T> struct Wrap { Box<T*> inner; };
Wrap<int> wrapped;
typedef int* intptr;
Box<intptr> typedef_box;
int main() {
    int value = 0;
    pointer_box.value = &value;
    wrapped.inner.value = &value;
    typedef_box.value = &value;
    return *pointer_box.value + *wrapped.inner.value + *typedef_box.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("%Box__ptr_int = type {ptr<i32>}") != std::string::npos);
    CHECK(text.find("%Box__int = type {i32}") != std::string::npos);
    CHECK(text.find("pointer_box = global %Box__ptr_int") != std::string::npos);
    CHECK(text.find("int_box = global %Box__int") != std::string::npos);
    CHECK(text.find("wrapped = global %Wrap__int") != std::string::npos);
    CHECK(text.find("typedef_box = global %Box__ptr_int") != std::string::npos);
}

TEST_CASE("Atomic access follows call and reference results") {
    const auto generated = generate_cxx(R"SRC(
_Atomic int global_value = 0;
_Atomic int *global_pointer(void) { return &global_value; }
_Atomic int &global_reference(void) { return global_value; }
struct Holder {
    _Atomic int value;
    _Atomic int &ref(void) { return value; }
    _Atomic int *ptr(void) { return &value; }
};
int main() {
    global_reference() = 1;
    global_reference()++;
    *global_pointer() = 2;
    Holder holder;
    holder.value = 0;
    holder.ref() = 3;
    holder.ref()++;
    *holder.ptr() = 4;
    int result = holder.ref();
    return result + global_reference();
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    // The pointer returned by a call is dereferenced atomically, and the
    // reference-returning calls read their referent atomically.
    CHECK(text.find("atomic.load") != std::string::npos);
}

TEST_CASE("Atomic access follows function pointers, call-result bases and overloaded returns") {
    // G-223: the pointee type of a call result, not the callee's spelling,
    // decides atomicity. Each case below returns from a different shape:
    // a function-pointer variable, a member call on a call-result base, an
    // overloaded member whose constness changes the return type, and a
    // reference-to-pointer return. The plain pointer functions are the
    // negative control: their dereferences stay ordinary loads and stores.
    const auto generated = generate_cxx(R"SRC(
_Atomic int *(*fp)(void);
int use_fp() { return *fp(); }
void set_fp() { *fp() = 5; }
struct Cell { _Atomic int *get(); };
Cell make_cell();
int use_call_base() { return *make_cell().get(); }
struct Box {
    _Atomic int *get();
    int *get() const;
};
int use_overload(Box *box) { return *box->get(); }
int use_overload_const(const Box *box) { return *box->get(); }
_Atomic int *& ref_pointer(_Atomic int *&slot);
int use_ref(_Atomic int *&slot) { return *ref_pointer(slot); }
struct Functor {
    _Atomic int *operator()();
};
int use_functor() { Functor functor; return *functor(); }
void set_functor() { Functor functor; *functor() = 5; }
int *plain_pointer();
int use_plain() { return *plain_pointer(); }
void set_plain() { *plain_pointer() = 5; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto body_of = [&text](std::string_view name) {
        const auto begin = text.find("define " + std::string(name));
        REQUIRE(begin != std::string::npos);
        const auto end = text.find("\ndefine ", begin + 1);
        return text.substr(begin, end == std::string::npos ? end : end - begin);
    };
    // A call through a function pointer: the loaded callee's call result is an
    // atomic pointer, so both the read and the write are atomic.
    const auto fp_body = body_of("i32 @use_fp()");
    CHECK(fp_body.find("call ptr<i32> %fp.load()") != std::string::npos);
    CHECK(fp_body.find("atomic.load(ptr<i32> %call)") != std::string::npos);
    const auto set_fp_body = body_of("void @set_fp()");
    CHECK(set_fp_body.find("atomic.store(ptr<i32> %call, i32 5)") != std::string::npos);
    // A member call on a call-result base: the temporary object is the receiver
    // and the returned atomic pointer is still recognised.
    const auto call_base_body = body_of("i32 @use_call_base()");
    CHECK(call_base_body.find("call ptr<i32> @Cell_get") != std::string::npos);
    CHECK(call_base_body.find("atomic.load(ptr<i32> %method.call)") != std::string::npos);
    // Overloaded members with differing return types: the non-const overload
    // returns an atomic pointer, the const overload a plain one.
    CHECK(text.find("declare ptr<i32> @Box_get(ptr<%Box>)") != std::string::npos);
    CHECK(text.find("declare ptr<i32> @Box_get__const(ptr<%Box>)") != std::string::npos);
    const auto overload_body = body_of("i32 @use_overload(ptr<%Box> %box)");
    CHECK(overload_body.find("call ptr<i32> @Box_get(ptr<%Box> %box.load)") !=
          std::string::npos);
    CHECK(overload_body.find("atomic.load(ptr<i32> %method.call)") != std::string::npos);
    const auto const_overload_body =
        body_of("i32 @use_overload_const(ptr<%Box> %box)");
    CHECK(const_overload_body.find("call ptr<i32> @Box_get__const(ptr<%Box> %box.load)") !=
          std::string::npos);
    CHECK(const_overload_body.find("deref = load i32, %method.call") != std::string::npos);
    CHECK(const_overload_body.find("atomic.load") == std::string::npos);
    // A reference-to-pointer return: the reference result is an atomic pointer
    // object, so its referent is accessed atomically.
    const auto ref_body = body_of("i32 @use_ref(ptr<ptr<i32>> %slot)");
    CHECK(ref_body.find("call ptr<ptr<i32>> @ref_pointer") != std::string::npos);
    CHECK(ref_body.find("atomic.load(ptr<i32> %reference.result)") != std::string::npos);
    // A call through a local functor's operator(): the callee is a record
    // object rather than a function name or a function pointer, and the result
    // type comes from the call type Sema cached. Without that cache the read
    // fell back to a plain load.
    const auto functor_body = body_of("i32 @use_functor()");
    CHECK(functor_body.find("call ptr<i32> @Functor_op_call") != std::string::npos);
    CHECK(functor_body.find("atomic.load(ptr<i32> %call.operator)") != std::string::npos);
    CHECK(functor_body.find("deref = load i32") == std::string::npos);
    const auto set_functor_body = body_of("void @set_functor()");
    CHECK(set_functor_body.find("atomic.store(ptr<i32> %call.operator, i32 5)") !=
          std::string::npos);
    // Negative control: a plain pointer call result stays an ordinary load and
    // an ordinary store, with no atomic intrinsic in either function.
    const auto plain_body = body_of("i32 @use_plain()");
    CHECK(plain_body.find("call ptr<i32> @plain_pointer()") != std::string::npos);
    CHECK(plain_body.find("deref = load i32, %call") != std::string::npos);
    CHECK(plain_body.find("atomic.") == std::string::npos);
    const auto set_plain_body = body_of("void @set_plain()");
    CHECK(set_plain_body.find("store i32 5, %call") != std::string::npos);
    CHECK(set_plain_body.find("atomic.") == std::string::npos);
}

TEST_CASE("A lock-free query on a local atomic object folds from the emitted size") {
    const auto generated = generate(R"SRC(
int use(void) {
    _Atomic long long wide = 0;
    _Atomic int narrow = 0;
    if (__atomic_is_lock_free(sizeof(wide), 0)) return 1;
    if (__atomic_is_lock_free(sizeof(*(&wide)), &wide)) return 2;
    if (__atomic_is_lock_free(sizeof(narrow), 0)) return 3;
    return __atomic_always_lock_free(sizeof(narrow), 0) ? 42 : 4;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // 64-bit is lock-based (false), 32-bit is lock-free (true); the final
    // always-lock-free query selects 42 for the 4-byte int.
    CHECK(text.find("br i1 0, label %if.then") != std::string::npos);
    CHECK(text.find("br i1 1, label %if.then.2") != std::string::npos);
    CHECK(text.find("i32 42") != std::string::npos);
}

TEST_CASE("A repeated template parameter deduces to the same structural type") {
    const auto generated = generate_cxx(R"SRC(
template <typename T> struct Box { T value; };
template <typename T> void fill(Box<T>* box, T value) { box->value = value; }
long long use() {
    Box<long long> box;
    long long value = 0x100000001LL;
    fill(&box, value);
    return box.value;
}
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Both T occurrences are long long, reached through separately built Type
    // objects; the call must target the llong instance, not the int stub.
    CHECK(text.find("define void @fill__llong") != std::string::npos);
    CHECK(text.find("call void @fill__llong(ptr<%Box__llong>") != std::string::npos);
    CHECK(text.find("bitcast ptr<%Box__llong> to ptr<%Box__int>") == std::string::npos);
    CHECK(text.find("trunc i64") == std::string::npos);
}

TEST_CASE("A full specialization records its argument types for deduction") {
    const auto generated = generate_cxx(R"SRC(
template <typename T> struct Box { T value; };
template <> struct Box<bool> { bool value; };
template <> struct Box<float> { float value; };
template <typename T> void fill(Box<T>* box, T value) { box->value = value; }
bool use_bool() { Box<bool> box; fill(&box, true); return box.value; }
float use_float() { Box<float> box; fill(&box, 1.5f); return box.value; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // A full specialization has no parameter list to record arguments from;
    // deduction from Box<bool>* and Box<float>* must still bind T correctly.
    CHECK(text.find("define void @fill__bool") != std::string::npos);
    CHECK(text.find("define void @fill__float") != std::string::npos);
    CHECK(text.find("call void @fill__bool(ptr<%Box__bool>") != std::string::npos);
    CHECK(text.find("call void @fill__float(ptr<%Box__float>") != std::string::npos);
    CHECK(text.find("bitcast ptr<%Box__bool> to ptr<%Box__int>") == std::string::npos);
    CHECK(text.find("bitcast ptr<%Box__float> to ptr<%Box__int>") == std::string::npos);
}

TEST_CASE("The shipped <atomic> header lowers std::atomic operations to atomic IR") {
    // The header defines the standard aliases as typedefs and the one bool
    // specialization; every operation must lower to the atomic intrinsics, and
    // the memory_order arguments must be accepted even though KR32 is seq_cst.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
int use() {
    std::atomic<int> counter(0);
    int converted = counter;
    counter = 1;
    counter.store(2, std::memory_order_release);
    int old = counter.load(std::memory_order_acquire);
    int exchanged = counter.exchange(3, std::memory_order_acq_rel);
    int expected = 3;
    bool strong = counter.compare_exchange_strong(expected, 4);
    bool weak = counter.compare_exchange_weak(expected, 5,
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire);
    int added = counter.fetch_add(1);
    int subtracted = counter.fetch_sub(1, std::memory_order_relaxed);
    int anded = counter.fetch_and(15);
    int ored = counter.fetch_or(16);
    int xored = counter.fetch_xor(3);
    std::atomic_flag flag = ATOMIC_FLAG_INIT;
    bool was_set = flag.test_and_set();
    flag.clear();
    bool still_set = flag.test();
    std::atomic<int> late;
    std::atomic_init(&late, 9);
    std::atomic_bool open;
    open = true;
    bool open_value = open;
    atomic_thread_fence(std::memory_order_seq_cst);
    atomic_signal_fence(std::memory_order_acquire);
    return converted + old + exchanged + added + subtracted + anded + ored +
           xored + (strong ? 1 : 0) + (weak ? 1 : 0) + (was_set ? 1 : 0) +
           (still_set ? 1 : 0) + (int)late.load() + (open_value ? 1 : 0);
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    CHECK(text.find("atomic.exchange") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.fetch_sub") != std::string::npos);
    CHECK(text.find("atomic.fetch_and") != std::string::npos);
    CHECK(text.find("atomic.fetch_or") != std::string::npos);
    CHECK(text.find("atomic.fetch_xor") != std::string::npos);
    CHECK(text.find("atomic.fence") != std::string::npos);
}

TEST_CASE("An atomic pointer typedef instance lowers load, store, exchange, CAS and fetch_add") {
    // A pointer typedef names the same pointer instance as the direct
    // std::atomic<int*> spelling: the primary template instantiates with a
    // pointer value type, which the builtins accept; fetch_add's integer delta
    // is scaled as a pointer step.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
typedef int* intptr;
int use(int* value, int** observed) {
    std::atomic<intptr> slot;
    slot.store(value);
    int* previous = slot.exchange(value);
    int* expected = 0;
    bool exchanged = slot.compare_exchange_strong(expected, value);
    int* advanced = slot.fetch_add(1);
    int* loaded = slot.load();
    if (exchanged) {
        *observed = previous;
    }
    return (loaded == 0 ? 1 : 0) + (advanced == 0 ? 2 : 0);
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    CHECK(text.find("atomic.exchange") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
}

TEST_CASE("The shipped <kr32/thread.hpp> header compiles and lowers its syscalls and atomics") {
    // krc flattens namespaces, so std::mutex, std::atomic_int,
    // std::this_thread::{yield,get_id} and the top-level sleep_for/until all
    // resolve without a duplicate std block in the header.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <kr32/thread.hpp>
int use() {
    std::atomic_int counter(0);
    counter.store(1);
    counter.fetch_add(2);
    int expected = 3;
    if (!counter.compare_exchange(&expected, 4)) {
        return 1;
    }
    std::mutex guard;
    if (guard.try_lock()) {
        guard.unlock();
    }
    std::recursive_mutex reentrant;
    reentrant.lock();
    reentrant.unlock();
    std::condition_variable changed;
    changed.notify_one();
    std::this_thread::yield();
    int id = std::this_thread::get_id();
    std::this_thread::sleep_for(0);
    std::this_thread::sleep_until(0);
    kr32::thread worker(0, 0);
    if (worker.joinable()) {
        worker.join();
    }
    return id + counter.load() + thread::hardware_concurrency();
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("atomic.load") != std::string::npos);
    CHECK(text.find("atomic.store") != std::string::npos);
    CHECK(text.find("atomic.fetch_add") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange") != std::string::npos);
    CHECK(text.find("kr32.syscall") != std::string::npos);
    // Thread creation is vector 44 and this_thread::yield is vector 46.
    CHECK(text.find("i32 44") != std::string::npos);
    CHECK(text.find("i32 46") != std::string::npos);
}

TEST_CASE("The shipped <atomic> and <kr32/thread.hpp> headers include in either order") {
    // Both define a flattened atomic_int. The second header skips its own
    // definition when the first has already taken the name, so either include
    // order compiles; the standard atomic<int> stays available either way.
    const auto atomic_first = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
#include <kr32/thread.hpp>
int use() {
    std::atomic<int> counter(1);
    std::atomic_int named(2);
    std::mutex guard;
    if (guard.try_lock()) {
        guard.unlock();
    }
    return counter.load() + named.load();
}
)SRC",
                                                          krc::target::TargetId::Kr32);
    CHECK_FALSE(atomic_first.had_errors);
    REQUIRE(atomic_first.module);
    CHECK(atomic_first.verifier_error.empty());

    const auto thread_first = generate_cxx_with_sysroot(R"SRC(
#include <kr32/thread.hpp>
#include <atomic>
int use() {
    std::atomic<int> counter(1);
    atomic_int named(2);
    std::mutex guard;
    if (guard.try_lock()) {
        guard.unlock();
    }
    return counter.load() + named.load();
}
)SRC",
                                                          krc::target::TargetId::Kr32);
    CHECK_FALSE(thread_first.had_errors);
    REQUIRE(thread_first.module);
    CHECK(thread_first.verifier_error.empty());
}

TEST_CASE("KR32 supports aggregate atomic value types and rejects non-trivial ones") {
    // A trivially copyable aggregate is an atomic byte image: `_Atomic struct`,
    // `_Atomic union` and C++ `std::atomic<aggregate>` load, store, exchange and
    // compare-exchange through the runtime byte helpers under the hash lock.
    const auto c = generate(R"SRC(
struct Pair { int first; int second; };
struct Big { int a; int b; int c; };
union Bits { unsigned int word; unsigned char bytes[4]; };
_Atomic struct Pair gp;
_Atomic union Bits gb;
int use(struct Pair *out, struct Big *big_out) {
    struct Pair value = {1, 2};
    _Atomic struct Pair object;
    __atomic_store_n(&object, value, 0);
    struct Pair loaded = __atomic_load_n(&object, 0);
    struct Pair next = {3, 4};
    struct Pair old = __atomic_exchange_n(&object, next, 0);
    struct Pair expected = {3, 4};
    struct Pair desired = {5, 6};
    if (__atomic_compare_exchange_n(&object, &expected, desired, 0, 0, 0)) {
        *out = loaded;
    }
    struct Big big = {7, 8, 9};
    _Atomic struct Big blob;
    __atomic_store(&blob, &big, 0);
    struct Big back;
    __atomic_load(&blob, &back, 0);
    *big_out = back;
    return old.first;
}
)SRC");
    CHECK_FALSE(c.had_errors);
    REQUIRE(c.module);
    CHECK(c.verifier_error.empty());
    std::ostringstream c_out;
    krc::ir::print_module(*c.module, c_out);
    const auto c_text = c_out.str();
    CHECK(c_text.find("__krc_atomic_load_bytes") != std::string::npos);
    CHECK(c_text.find("__krc_atomic_store_bytes") != std::string::npos);
    CHECK(c_text.find("__krc_atomic_exchange_bytes") != std::string::npos);
    CHECK(c_text.find("__krc_atomic_compare_exchange_bytes") != std::string::npos);
    // The scalar atomic intrinsics are not used for the aggregate image; the
    // runtime helpers hold the hash lock themselves.
    CHECK(c_text.find("atomic.load(") == std::string::npos);
    CHECK(c_text.find("intrinsic void atomic.lock") == std::string::npos);

    // C++: std::atomic<Pair> and std::atomic<Big> instantiate the aggregate
    // primary, and a conversion reads the value. This is the compile test the
    // failed-instantiation leak (G-224) had to keep out of the suite.
    const auto cxx = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
struct Pair { int first; int second; };
struct Big { int a; int b; int c; };
Pair use_pair(Pair initial) {
    std::atomic<Pair> slot(initial);
    if (slot.is_lock_free()) {
        initial.first = -1;
    }
    // Member access on the record returned by the atomic load: the call result
    // is a value in a temporary, not a pointer (G-227).
    if (slot.load().first != initial.first ||
        slot.load().second != initial.second) {
        return initial;
    }
    Pair loaded = slot.load();
    Pair next;
    next.first = loaded.first + 1;
    next.second = loaded.second + 2;
    slot.store(next);
    Pair expected = next;
    Pair desired;
    desired.first = 9;
    desired.second = 10;
    if (!slot.compare_exchange_strong(expected, desired)) {
        return expected;
    }
    Pair old = slot.exchange(initial);
    Pair converted = slot;
    return old.first == 9 ? converted : old;
}
Big use_big(Big initial) {
    std::atomic<Big> slot(initial);
    Big loaded = slot.load();
    slot.store(loaded);
    return slot.exchange(initial);
}
int main() {
    Pair pair;
    pair.first = 1;
    pair.second = 2;
    Pair out = use_pair(pair);
    Big big;
    big.a = 3;
    big.b = 4;
    big.c = 5;
    Big big_out = use_big(big);
    return (out.first == 1 && out.second == 2 && big_out.a == 3) ? 42 : 1;
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(cxx.had_errors);
    REQUIRE(cxx.module);
    CHECK(cxx.verifier_error.empty());
    std::ostringstream cxx_out;
    krc::ir::print_module(*cxx.module, cxx_out);
    const auto cxx_text = cxx_out.str();
    CHECK(cxx_text.find("%atomic__Pair = type {%Pair}") != std::string::npos);
    CHECK(cxx_text.find("%atomic__Big = type {%Big}") != std::string::npos);
    CHECK(cxx_text.find("call %Pair @atomic__Pair_load") != std::string::npos);
    CHECK(cxx_text.find("call void @atomic__Pair_store") != std::string::npos);
    CHECK(cxx_text.find("call %Pair @atomic__Pair_exchange") != std::string::npos);
    CHECK(cxx_text.find("call i1 @atomic__Pair_compare_exchange_strong") !=
          std::string::npos);
    CHECK(cxx_text.find("call %Pair @atomic__Pair_op_Pair") != std::string::npos);
    CHECK(cxx_text.find("define weak i1 @atomic__Pair_is_lock_free") != std::string::npos);
    CHECK(cxx_text.find("__krc_atomic_load_bytes") != std::string::npos);
    CHECK(cxx_text.find("__krc_atomic_store_bytes") != std::string::npos);
    CHECK(cxx_text.find("__krc_atomic_exchange_bytes") != std::string::npos);
    CHECK(cxx_text.find("__krc_atomic_compare_exchange_bytes") != std::string::npos);
    // G-227 regression: after `slot.load()` the member read goes through the
    // returned Pair's temporary, not through a pointer cast of the struct value.
    CHECK(cxx_text.find("store %Pair %method.call") != std::string::npos);
    CHECK(cxx_text.find("bitcast ptr<%Pair> %call.temp") != std::string::npos);
    CHECK(cxx_text.find("bitcast %Pair") == std::string::npos);

    // A record that is not trivially copyable is rejected by `_Atomic`, and a
    // fetch operation has no meaning for an aggregate.
    const auto nontrivial = generate_cxx(R"SRC(
struct Owned { int value; ~Owned() {} };
_Atomic struct Owned value;
)SRC");
    CHECK(nontrivial.had_errors);
    // G-224: a class-template instantiation that fails inside a function scope
    // (here std::atomic<Owned> rejects the non-trivially-copyable member's
    // builtin) leaves a partially built record whose tag lives in a popped
    // scope. The failed instantiation must still be diagnosed and release its
    // Type/RecordInfo graph at teardown (the sanitize run checks the leak).
    const auto failed_template = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
struct Owned { int value; ~Owned() {} };
int use() {
    std::atomic<Owned>* pointer = 0;
    return pointer == 0 ? 0 : 1;
}
)SRC",
                                                         krc::target::TargetId::Kr32);
    CHECK(failed_template.had_errors);
    const auto fetch = generate(R"SRC(
struct Pair { int first; int second; };
int use(struct Pair *pointer) {
    return __atomic_fetch_add(pointer, 1, 0);
}
)SRC");
    CHECK(fetch.had_errors);
}

TEST_CASE("Aggregate compare-exchange compares value bits and ignores padding bits") {
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
struct Padded { char c; int i; };
struct Inner { char c; int i; };
struct Outer { char tag; Inner inner; };
struct Flags { unsigned a : 3; unsigned b : 2; };
union Wide { long long word; unsigned char bytes[12]; };
Padded padded_a = {1, 2};
Padded padded_b = {3, 4};
Outer outer_a = {7, {8, 9}};
Outer outer_b = {10, {11, 12}};
Flags flags_a = {5, 2};
Flags flags_b = {1, 3};
Wide wide_a = {0x0102030405060708LL};
Wide wide_b = {0x1112131415161718LL};
int use_padded() { std::atomic<Padded> s(padded_a); Padded e = padded_a; return s.compare_exchange_strong(e, padded_b) ? 1 : 0; }
int use_outer() { std::atomic<Outer> s(outer_a); Outer e = outer_a; return s.compare_exchange_strong(e, outer_b) ? 1 : 0; }
int use_flags() { std::atomic<Flags> s(flags_a); Flags e = flags_a; return s.compare_exchange_strong(e, flags_b) ? 1 : 0; }
int use_wide() { std::atomic<Wide> s(wide_a); Wide e = wide_a; return s.compare_exchange_strong(e, wide_b) ? 1 : 0; }
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Padded: bytes 1..3 are padding; the other five bytes carry value bits.
    CHECK(text.find("@.atomic.mask.0 = constant [8 x i8] "
                    "c\"\\ff\\00\\00\\00\\ff\\ff\\ff\\ff\"") != std::string::npos);
    // Outer: padding after tag (bytes 1..3) and after inner.c (bytes 5..7);
    // Inner's own padding is padding of Outer too.
    CHECK(text.find("@.atomic.mask.1 = constant [12 x i8] "
                    "c\"\\ff\\00\\00\\00\\ff\\00\\00\\00\\ff\\ff\\ff\\ff\"") !=
          std::string::npos);
    // Flags: five value bits (a:3, b:2) in the first byte of one 32-bit
    // allocation unit; the remaining three bits of that byte and the other
    // three bytes of the unit are padding. The record's IR layout is Sema's
    // packed layout (four bytes), not two four-byte fields (eight bytes).
    CHECK(text.find("@.atomic.mask.2 = constant [4 x i8] "
                    "c\"\\1f\\00\\00\\00\"") != std::string::npos);
    // Wide: twelve value bytes, four trailing alignment-padding bytes.
    CHECK(text.find("@.atomic.mask.3 = constant [16 x i8] "
                    "c\"\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\ff\\00\\00\\00\\00\"") !=
          std::string::npos);
    // The helper receives the mask as a fourth pointer argument, before size.
    CHECK(text.find("call i32 @__krc_atomic_compare_exchange_bytes(ptr<i8>") !=
          std::string::npos);
    CHECK(text.find("declare i32 @__krc_atomic_compare_exchange_bytes(ptr<i8>, "
                    "ptr<i8>, ptr<i8>, ptr<i8>, i32)") != std::string::npos);
    CHECK(text.find("bitcast ptr<[8 x i8]> @.atomic.mask.0 to ptr<i8>") !=
          std::string::npos);
    CHECK(text.find("bitcast ptr<[12 x i8]> @.atomic.mask.1 to ptr<i8>") !=
          std::string::npos);
    CHECK(text.find("bitcast ptr<[4 x i8]> @.atomic.mask.2 to ptr<i8>") !=
          std::string::npos);
    CHECK(text.find("bitcast ptr<[16 x i8]> @.atomic.mask.3 to ptr<i8>") !=
          std::string::npos);
}

TEST_CASE("64-bit std::atomic values lower through the runtime lock and 64-bit operations") {
    // An 8-byte integer has no KR32 word LL/SC pair: every operation is
    // bracketed by the runtime lock around ordinary i64 loads, stores and
    // arithmetic, and the compare-exchange writes the observed value back
    // through expected on mismatch.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
long long use_wide() {
    std::atomic<long long> wide(0xFFFFFFFFLL);
    long long old = wide.load();
    wide.store(0x100000000LL);
    old += wide.exchange(0x200000001LL);
    long long expected = 0x200000001LL;
    if (!wide.compare_exchange_strong(expected, 0x300000002LL)) {
        expected = 0;
    }
    old += wide.fetch_add(1LL);
    old += wide.fetch_sub(1LL);
    old += wide.fetch_and(15LL);
    old += wide.fetch_or(16LL);
    old += wide.fetch_xor(3LL);
    old += wide.is_lock_free() ? 1 : 0;
    return old + expected;
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The instance is a distinct 64-bit record.
    CHECK(text.find("%atomic__llong = type {i64}") != std::string::npos);
    // Every wide operation is bracketed by the runtime lock around ordinary i64
    // instructions; the exchange/CAS/fetch family is not an atomic intrinsic.
    CHECK(text.find("intrinsic void atomic.lock(ptr<i64>") != std::string::npos);
    CHECK(text.find("intrinsic void atomic.unlock(ptr<i64>") != std::string::npos);
    CHECK(text.find("load i64") != std::string::npos);
    CHECK(text.find("store i64") != std::string::npos);
    CHECK(text.find("add i64") != std::string::npos);
    CHECK(text.find("sub i64") != std::string::npos);
    CHECK(text.find("and i64") != std::string::npos);
    CHECK(text.find("or i64") != std::string::npos);
    CHECK(text.find("xor i64") != std::string::npos);
    // The compare-exchange compares two i64 values and writes the observed one
    // back through expected on the different path.
    CHECK(text.find("icmp eq i64") != std::string::npos);
    CHECK(text.find("store i64 %atomic.wide.old, %expected") != std::string::npos);
    // The user function reaches the 64-bit instance's members.
    CHECK(text.find("call i64 @atomic__llong_load") != std::string::npos);
    CHECK(text.find("call void @atomic__llong_store") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_exchange") != std::string::npos);
    CHECK(text.find("call i1 @atomic__llong_compare_exchange_strong") !=
          std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_fetch_add") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_fetch_sub") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_fetch_and") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_fetch_or") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_fetch_xor") != std::string::npos);
    // An 8-byte atomic is lock-based, not lock-free.
    const auto lock_free = text.find("define weak i1 @atomic__llong_is_lock_free");
    REQUIRE(lock_free != std::string::npos);
    const auto lock_free_end = text.find("\n}", lock_free);
    REQUIRE(lock_free_end != std::string::npos);
    CHECK(text.substr(lock_free, lock_free_end - lock_free).find("ret i1 0") !=
          std::string::npos);
}

TEST_CASE("The standard 64-bit atomic aliases name the 64-bit instances") {
    // int64_t and intmax_t are long long on KR32, and uint64_t and uintmax_t
    // are unsigned long long, so each pair shares the llong or ullong instance.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
long long aliases() {
    std::atomic_llong a(5LL);
    std::atomic_ullong b(6ULL);
    std::atomic_int64_t c(7LL);
    std::atomic_uint64_t d(8ULL);
    std::atomic_intmax_t e(9LL);
    std::atomic_uintmax_t f(10ULL);
    return a.load() + (long long)b.load() + c.load() + (long long)d.load() +
           e.load() + (long long)f.load();
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("%atomic__llong = type {i64}") != std::string::npos);
    CHECK(text.find("%atomic__ullong = type {i64}") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_load") != std::string::npos);
    CHECK(text.find("call i64 @atomic__ullong_load") != std::string::npos);
    // No separately named fixed-width instance was created.
    CHECK(text.find("atomic__int64") == std::string::npos);
    CHECK(text.find("atomic__uint64") == std::string::npos);
    CHECK(text.find("atomic__intmax") == std::string::npos);
    CHECK(text.find("atomic__uintmax") == std::string::npos);
}

TEST_CASE("Direct std::atomic<int*> instances lower to pointer atomics") {
    // The parser keeps the pointer indirection in the template argument:
    // atomic<int*> is a distinct instance from atomic<int>, and no pointer
    // typedef is needed. fetch_add scales its integer delta by sizeof(int).
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
int* use_pointer(int* value, int** observed) {
    std::atomic<int*> slot(value);
    int* old = slot.exchange(value);
    int* expected = 0;
    bool exchanged = slot.compare_exchange_strong(expected, value);
    if (exchanged) {
        *observed = old;
    }
    int* advanced = slot.fetch_add(1);
    int* loaded = slot.load();
    slot.store(loaded);
    return loaded == 0 ? expected : advanced;
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("%atomic__ptr_int = type {ptr<i32>}") != std::string::npos);
    CHECK(text.find("%atomic__int = type {i32}") != std::string::npos);
    CHECK(text.find("define ptr<i32> @use_pointer(ptr<i32> %value, ptr<ptr<i32>> %observed)") !=
          std::string::npos);
    CHECK(text.find("atomic.load(ptr<ptr<i32>>") != std::string::npos);
    CHECK(text.find("atomic.store(ptr<ptr<i32>>") != std::string::npos);
    CHECK(text.find("atomic.exchange(ptr<ptr<i32>>") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange(ptr<ptr<i32>>") != std::string::npos);
    CHECK(text.find("atomic.fetch_add(ptr<ptr<i32>>") != std::string::npos);
}

TEST_CASE("std::atomic<float> and std::atomic<double> use the floating specializations") {
    // float stays on the lock-free word path via an i32 bitcast; double uses
    // the runtime lock around f64 operations. Both convert to and from their
    // own type and carry a floating fetch_add/fetch_sub; bitwise fetch is not
    // part of the specialization.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
float use_small() {
    std::atomic<float> small(0.5f);
    float a = small;
    float loaded = small.load();
    small.store(1.25f);
    float old = small.exchange(2.5f);
    float expected = 1.0f;
    if (!small.compare_exchange_strong(expected, 3.5f)) {
        expected = 0.5f;
    }
    old += small.fetch_add(0.25f);
    old += small.fetch_sub(0.125f);
    old += small.is_lock_free() ? 1.0f : 0.0f;
    return old + expected + a + loaded;
}
double use_wide() {
    std::atomic<double> wide(1.5);
    double a = wide;
    double loaded = wide.load();
    wide.store(2.25);
    double old = wide.exchange(3.75);
    double expected = 1.0;
    if (!wide.compare_exchange_strong(expected, 4.5)) {
        expected = 0.5;
    }
    old += wide.fetch_add(0.5);
    old += wide.fetch_sub(0.25);
    old += wide.is_lock_free() ? 1.0 : 0.0;
    return old + expected + a + loaded;
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("%atomic__float = type {f32}") != std::string::npos);
    CHECK(text.find("%atomic__double = type {f64}") != std::string::npos);
    // float: an i32 bitcast load/store and a CAS loop for exchange/fetch, with
    // f32 arithmetic.
    CHECK(text.find("atomic.load(ptr<i32>") != std::string::npos);
    CHECK(text.find("atomic.store(ptr<i32>") != std::string::npos);
    CHECK(text.find("atomic.compare_exchange(ptr<i32>") != std::string::npos);
    CHECK(text.find("fadd f32") != std::string::npos);
    CHECK(text.find("fsub f32") != std::string::npos);
    // double: the runtime lock around f64 load/store/arithmetic, and a CAS that
    // compares the 64-bit patterns.
    CHECK(text.find("intrinsic void atomic.lock(ptr<f64>") != std::string::npos);
    CHECK(text.find("intrinsic void atomic.unlock(ptr<f64>") != std::string::npos);
    CHECK(text.find("load f64") != std::string::npos);
    CHECK(text.find("store f64") != std::string::npos);
    CHECK(text.find("fadd f64") != std::string::npos);
    CHECK(text.find("fsub f64") != std::string::npos);
    CHECK(text.find("icmp eq i64") != std::string::npos);
    // The user functions reach the specialization members and their conversion
    // operators.
    CHECK(text.find("call f32 @atomic__float_load") != std::string::npos);
    CHECK(text.find("call f64 @atomic__double_load") != std::string::npos);
    CHECK(text.find("call f32 @atomic__float_fetch_add") != std::string::npos);
    CHECK(text.find("call f64 @atomic__double_fetch_add") != std::string::npos);
    CHECK(text.find("call f32 @atomic__float_op_float") != std::string::npos);
    CHECK(text.find("call f64 @atomic__double_op_double") != std::string::npos);
    // is_lock_free: the 4-byte float is lock-free, the 8-byte double is not.
    const auto float_lock_free =
        text.find("define weak i1 @atomic__float_is_lock_free");
    REQUIRE(float_lock_free != std::string::npos);
    const auto float_lock_free_end = text.find("\n}", float_lock_free);
    REQUIRE(float_lock_free_end != std::string::npos);
    CHECK(text.substr(float_lock_free, float_lock_free_end - float_lock_free)
              .find("ret i1 1") != std::string::npos);
    const auto double_lock_free =
        text.find("define weak i1 @atomic__double_is_lock_free");
    REQUIRE(double_lock_free != std::string::npos);
    const auto double_lock_free_end = text.find("\n}", double_lock_free);
    REQUIRE(double_lock_free_end != std::string::npos);
    CHECK(text.substr(double_lock_free, double_lock_free_end - double_lock_free)
              .find("ret i1 0") != std::string::npos);
}
TEST_CASE("atomic_init initializes each atomic instance through its own type") {
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
long long initialize() {
    std::atomic<bool> flag;
    std::atomic_init(&flag, true);
    std::atomic<short> small;
    std::atomic_init(&small, (short)5);
    std::atomic<int> plain;
    std::atomic_init(&plain, 7);
    std::atomic<long long> wide;
    std::atomic_init(&wide, 0x100000001LL);
    std::atomic<unsigned long long> uwide;
    std::atomic_init(&uwide, 0xFFFFFFFF00000000ULL);
    std::atomic<float> f;
    std::atomic_init(&f, 1.5f);
    std::atomic<double> d;
    std::atomic_init(&d, 2.5);
    int target = 0;
    std::atomic<int*> pointer;
    std::atomic_init(&pointer, &target);
    return (flag.load() ? 1LL : 0LL) + (long long)small.load() +
           (long long)plain.load() + wide.load() + (long long)uwide.load() +
           (long long)f.load() + (long long)d.load() +
           (pointer.load() == &target ? 1LL : 0LL);
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // atomic_init takes the value as its own template parameter (T, D): the
    // object's type picks the instance and the value converts in the member
    // call. Every instantiation carries its object's pointer type and value
    // type, and nothing is bitcast to atomic<int>.
    CHECK(text.find("call void @atomic_init__bool__bool(ptr<%atomic__bool> %flag.addr, i1 1)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__short__short(ptr<%atomic__short> %small.addr") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__int__int(ptr<%atomic__int> %plain.addr, i32 7)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__llong__llong(ptr<%atomic__llong> %wide.addr, i64 ") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__ullong__ullong(ptr<%atomic__ullong> %uwide.addr, i64 ") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__float__float(ptr<%atomic__float> %f.addr, f32 1.5)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__double__double(ptr<%atomic__double> %d.addr, f64 2.5)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_init__ptr_int__ptr_int(ptr<%atomic__ptr_int> %pointer.addr, ptr<i32> %target.addr)") !=
          std::string::npos);
    CHECK(text.find("to ptr<%atomic__int>") == std::string::npos);
    // The instantiations carry the pointer and value types of their own T.
    CHECK(text.find("define void @atomic_init__bool__bool(ptr<%atomic__bool> %object, i1 %desired)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_init__llong__llong(ptr<%atomic__llong> %object, i64 %desired)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_init__float__float(ptr<%atomic__float> %object, f32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_init__ptr_int__ptr_int(ptr<%atomic__ptr_int> %object, ptr<i32> %desired)") !=
          std::string::npos);
}

TEST_CASE("The non-member atomic operations delegate to the member functions") {
    // Every free operation delegates to the matching member, and the value-taking
    // forms take the value as a separate template parameter so a convertible
    // value is converted in the member call rather than falling back to the
    // all-int instance. _explicit forms pass the order through.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
long long use_free() {
    std::atomic<int> a(1);
    std::atomic_store(&a, 2);
    int v = std::atomic_load(&a);
    int old = std::atomic_exchange(&a, 3);
    int expected = 3;
    bool strong = std::atomic_compare_exchange_strong(&a, &expected, 4);
    bool weak = std::atomic_compare_exchange_weak(&a, &expected, 5);
    std::atomic_compare_exchange_strong_explicit(&a, &expected, 6,
                                                 std::memory_order_acq_rel,
                                                 std::memory_order_acquire);
    std::atomic_compare_exchange_weak_explicit(&a, &expected, 7,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire);
    int added = std::atomic_fetch_add(&a, 2);
    int subbed = std::atomic_fetch_sub(&a, 1);
    int anded = std::atomic_fetch_and(&a, 15);
    int ored = std::atomic_fetch_or(&a, 16);
    int xored = std::atomic_fetch_xor(&a, 3);
    std::atomic_fetch_add_explicit(&a, 1, std::memory_order_relaxed);
    std::atomic_fetch_sub_explicit(&a, 1, std::memory_order_relaxed);
    std::atomic_fetch_and_explicit(&a, 7, std::memory_order_relaxed);
    std::atomic_fetch_or_explicit(&a, 8, std::memory_order_relaxed);
    std::atomic_fetch_xor_explicit(&a, 1, std::memory_order_relaxed);
    bool lock_free = std::atomic_is_lock_free(&a);
    std::atomic<short> small;
    std::atomic_init(&small, 5);
    std::atomic_store(&small, 7);
    short expected_short = 7;
    bool converted = std::atomic_compare_exchange_strong(&small, &expected_short, 9);
    std::atomic<long long> wide(1LL);
    std::atomic_store(&wide, 0x100000001LL);
    long long wide_old = std::atomic_fetch_add(&wide, 0x100000000LL);
    bool wide_lock_free = std::atomic_is_lock_free(&wide);
    std::atomic<int*> pointer;
    std::atomic_init(&pointer, 0);
    int* pointer_added = std::atomic_fetch_add(&pointer, 1);
    int* pointer_loaded = std::atomic_load(&pointer);
    std::atomic<float> f(1.5f);
    float float_old = std::atomic_fetch_add(&f, 0.5f);
    float float_loaded = std::atomic_load(&f);
    std::atomic<double> d(1.5);
    double double_old = std::atomic_fetch_sub(&d, 0.25);
    double double_loaded = std::atomic_load(&d);
    std::atomic<bool> b;
    std::atomic_store(&b, true);
    bool bool_loaded = std::atomic_load(&b);
    return (long long)v + old + (strong ? 1 : 0) + (weak ? 1 : 0) + added +
           subbed + anded + ored + xored + (lock_free ? 1 : 0) +
           (long long)expected_short + (converted ? 1 : 0) + wide_old +
           (wide_lock_free ? 1 : 0) + (pointer_added == pointer_loaded ? 1 : 0) +
           (long long)float_old + (long long)float_loaded +
           (long long)double_old + (long long)double_loaded +
           (bool_loaded ? 1 : 0);
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The int instance keeps the all-int pattern names for the one-parameter
    // forms and the T__D names for the value-taking forms.
    CHECK(text.find("define weak i32 @atomic_load(ptr<%atomic__int> %object)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_store__int__int(ptr<%atomic__int> %object, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_exchange__int__int(ptr<%atomic__int> %object, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_compare_exchange_strong__int__int(ptr<%atomic__int> %object, ptr<i32> %expected, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_compare_exchange_weak__int__int(ptr<%atomic__int> %object, ptr<i32> %expected, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_compare_exchange_strong_explicit__int__int(ptr<%atomic__int> %object, ptr<i32> %expected, i32 %desired, i32 %success, i32 %failure)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_compare_exchange_weak_explicit__int__int(ptr<%atomic__int> %object, ptr<i32> %expected, i32 %desired, i32 %success, i32 %failure)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_add__int__int(ptr<%atomic__int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_sub__int__int(ptr<%atomic__int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_and__int__int(ptr<%atomic__int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_or__int__int(ptr<%atomic__int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_xor__int__int(ptr<%atomic__int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_add_explicit__int__int(ptr<%atomic__int> %object, i32 %arg, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define i32 @atomic_fetch_xor_explicit__int__int(ptr<%atomic__int> %object, i32 %arg, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define weak i1 @atomic_is_lock_free(ptr<%atomic__int> %object)") !=
          std::string::npos);
    // 64-bit, pointer, float, double and bool instances each get their own
    // free-function instance with their own value type.
    CHECK(text.find("define i64 @atomic_fetch_add__llong__llong(ptr<%atomic__llong> %object, i64 %arg)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_is_lock_free__llong(ptr<%atomic__llong> %object)") !=
          std::string::npos);
    CHECK(text.find("define ptr<i32> @atomic_fetch_add__ptr_int__int(ptr<%atomic__ptr_int> %object, i32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define ptr<i32> @atomic_load__ptr_int(ptr<%atomic__ptr_int> %object)") !=
          std::string::npos);
    CHECK(text.find("define f32 @atomic_fetch_add__float__float(ptr<%atomic__float> %object, f32 %arg)") !=
          std::string::npos);
    CHECK(text.find("define f64 @atomic_fetch_sub__double__double(ptr<%atomic__double> %object, f64 %arg)") !=
          std::string::npos);
    CHECK(text.find("define f64 @atomic_load__double(ptr<%atomic__double> %object)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_store__bool__bool(ptr<%atomic__bool> %object, i1 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_load__bool(ptr<%atomic__bool> %object)") !=
          std::string::npos);
    // A convertible value is converted in the member call: an int for
    // atomic<short> and a null int for a pointer atomic reach the right instance
    // with no bitcast to atomic<int>.
    CHECK(text.find("define void @atomic_init__short__int(ptr<%atomic__short> %object, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_store__short__int(ptr<%atomic__short> %object, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define i1 @atomic_compare_exchange_strong__short__int(ptr<%atomic__short> %object, ptr<i16> %expected, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("define void @atomic_init__ptr_int__int(ptr<%atomic__ptr_int> %object, i32 %desired)") !=
          std::string::npos);
    CHECK(text.find("to ptr<%atomic__int>") == std::string::npos);
    // The calls in the user function reach the free functions.
    CHECK(text.find("call i64 @atomic_fetch_add__llong__llong") != std::string::npos);
    CHECK(text.find("call ptr<i32> @atomic_fetch_add__ptr_int__int") != std::string::npos);
    CHECK(text.find("call f32 @atomic_fetch_add__float__float") != std::string::npos);
    CHECK(text.find("call i1 @atomic_is_lock_free(ptr<%atomic__int> %a.addr)") !=
          std::string::npos);
}

TEST_CASE("The free atomic_flag helpers and _explicit forms lower to flag operations") {
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
int use_flag() {
    std::atomic_flag flag = ATOMIC_FLAG_INIT;
    bool a = atomic_flag_test(&flag);
    bool b = atomic_flag_test_explicit(&flag, std::memory_order_acquire);
    bool c = atomic_flag_test_and_set(&flag);
    bool d = atomic_flag_test_and_set_explicit(&flag, std::memory_order_acq_rel);
    bool e = atomic_flag_test(&flag);
    atomic_flag_clear(&flag);
    atomic_flag_clear_explicit(&flag, std::memory_order_release);
    bool f = atomic_flag_test_explicit(&flag, std::memory_order_relaxed);
    return (a ? 1 : 0) + (b ? 2 : 0) + (c ? 4 : 0) + (d ? 8 : 0) +
           (e ? 16 : 0) + (f ? 32 : 0);
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The free helpers keep their one-argument object signatures; the members
    // carry class-qualified symbols (atomic_flag__test etc.), so the two sets
    // are distinct and neither definition's emission order decides a call.
    CHECK(text.find("define weak i1 @atomic_flag_test(ptr<%atomic_flag> %object)") !=
          std::string::npos);
    CHECK(text.find("define weak i1 @atomic_flag_test_explicit(ptr<%atomic_flag> %object, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define weak i1 @atomic_flag_test_and_set(ptr<%atomic_flag> %object)") !=
          std::string::npos);
    CHECK(text.find("define weak i1 @atomic_flag_test_and_set_explicit(ptr<%atomic_flag> %object, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define weak void @atomic_flag_clear(ptr<%atomic_flag> %object)") !=
          std::string::npos);
    CHECK(text.find("define weak void @atomic_flag_clear_explicit(ptr<%atomic_flag> %object, i32 %order)") !=
          std::string::npos);
    // The members are emitted under the class-qualified names, so a free helper
    // can call the member without aliasing it.
    CHECK(text.find("define weak i1 @atomic_flag__test(ptr<%atomic_flag> %this, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define weak i1 @atomic_flag__test_and_set(ptr<%atomic_flag> %this, i32 %order)") !=
          std::string::npos);
    CHECK(text.find("define weak void @atomic_flag__clear(ptr<%atomic_flag> %this, i32 %order)") !=
          std::string::npos);
    // The calls reach the free helpers, with the order argument where given;
    // the free bodies delegate to the members.
    CHECK(text.find("call i1 @atomic_flag_test(ptr<%atomic_flag> %flag.addr)") !=
          std::string::npos);
    CHECK(text.find("call i1 @atomic_flag_test_explicit(ptr<%atomic_flag> %flag.addr, i32 2)") !=
          std::string::npos);
    CHECK(text.find("call i1 @atomic_flag_test_and_set(ptr<%atomic_flag> %flag.addr)") !=
          std::string::npos);
    CHECK(text.find("call i1 @atomic_flag_test_and_set_explicit(ptr<%atomic_flag> %flag.addr, i32 4)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_flag_clear(ptr<%atomic_flag> %flag.addr)") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_flag_clear_explicit(ptr<%atomic_flag> %flag.addr, i32 3)") !=
          std::string::npos);
    CHECK(text.find("call i1 @atomic_flag__test(ptr<%atomic_flag>") != std::string::npos);
    CHECK(text.find("call i1 @atomic_flag__test_and_set(ptr<%atomic_flag>") !=
          std::string::npos);
    CHECK(text.find("call void @atomic_flag__clear(ptr<%atomic_flag>") !=
          std::string::npos);
    // Underneath, test is a 1-byte load, test_and_set a 1-byte exchange and
    // clear a 1-byte store.
    CHECK(text.find("atomic.load(ptr<i8>") != std::string::npos);
    CHECK(text.find("atomic.exchange(ptr<i8>") != std::string::npos);
    CHECK(text.find("atomic.store(ptr<i8>") != std::string::npos);
}

TEST_CASE("The lock-free macros and least/fast aliases describe the supported types") {
    // The macros are checked by the preprocessor, so a wrong value fails the
    // compile. The least/fast aliases mirror <stdatomic.h>: 64-bit names are
    // long long, the fast 8/16/32 names are int, and no separate instance is
    // created for any of them.
    const auto generated = generate_cxx_with_sysroot(R"SRC(
#include <atomic>
#if !defined(ATOMIC_BOOL_LOCK_FREE) || ATOMIC_BOOL_LOCK_FREE != 2
#error "ATOMIC_BOOL_LOCK_FREE"
#endif
#if !defined(ATOMIC_CHAR_LOCK_FREE) || ATOMIC_CHAR_LOCK_FREE != 2
#error "ATOMIC_CHAR_LOCK_FREE"
#endif
#if !defined(ATOMIC_WCHAR_T_LOCK_FREE) || ATOMIC_WCHAR_T_LOCK_FREE != 2
#error "ATOMIC_WCHAR_T_LOCK_FREE"
#endif
#if !defined(ATOMIC_SHORT_LOCK_FREE) || ATOMIC_SHORT_LOCK_FREE != 2
#error "ATOMIC_SHORT_LOCK_FREE"
#endif
#if !defined(ATOMIC_INT_LOCK_FREE) || ATOMIC_INT_LOCK_FREE != 2
#error "ATOMIC_INT_LOCK_FREE"
#endif
#if !defined(ATOMIC_LONG_LOCK_FREE) || ATOMIC_LONG_LOCK_FREE != 2
#error "ATOMIC_LONG_LOCK_FREE"
#endif
#if !defined(ATOMIC_LLONG_LOCK_FREE) || ATOMIC_LLONG_LOCK_FREE != 0
#error "ATOMIC_LLONG_LOCK_FREE"
#endif
#if !defined(ATOMIC_POINTER_LOCK_FREE) || ATOMIC_POINTER_LOCK_FREE != 2
#error "ATOMIC_POINTER_LOCK_FREE"
#endif
#if !defined(ATOMIC_FLOAT_LOCK_FREE) || ATOMIC_FLOAT_LOCK_FREE != 2
#error "ATOMIC_FLOAT_LOCK_FREE"
#endif
#if !defined(ATOMIC_DOUBLE_LOCK_FREE) || ATOMIC_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_DOUBLE_LOCK_FREE"
#endif
#if !defined(ATOMIC_LONG_DOUBLE_LOCK_FREE) || ATOMIC_LONG_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_LONG_DOUBLE_LOCK_FREE"
#endif
#if !defined(ATOMIC_CHAR8_T_LOCK_FREE) || ATOMIC_CHAR8_T_LOCK_FREE != 0
#error "ATOMIC_CHAR8_T_LOCK_FREE"
#endif
#if !defined(ATOMIC_CHAR16_T_LOCK_FREE) || ATOMIC_CHAR16_T_LOCK_FREE != 0
#error "ATOMIC_CHAR16_T_LOCK_FREE"
#endif
#if !defined(ATOMIC_CHAR32_T_LOCK_FREE) || ATOMIC_CHAR32_T_LOCK_FREE != 0
#error "ATOMIC_CHAR32_T_LOCK_FREE"
#endif
long long use_aliases() {
    std::atomic_int_least8_t a((signed char)1);
    std::atomic_uint_least8_t b((unsigned char)2);
    std::atomic_int_least16_t c((short)3);
    std::atomic_uint_least16_t d((unsigned short)4);
    std::atomic_int_least32_t e(5);
    std::atomic_uint_least32_t f(6U);
    std::atomic_int_least64_t g(7LL);
    std::atomic_uint_least64_t h(8ULL);
    std::atomic_int_fast8_t i(9);
    std::atomic_uint_fast8_t j(10U);
    std::atomic_int_fast16_t k(11);
    std::atomic_uint_fast16_t l(12U);
    std::atomic_int_fast32_t m(13);
    std::atomic_uint_fast32_t n(14U);
    std::atomic_int_fast64_t o(15LL);
    std::atomic_uint_fast64_t p(16ULL);
    return (long long)a.load() + (long long)b.load() + (long long)c.load() +
           (long long)d.load() + (long long)e.load() + (long long)f.load() +
           g.load() + (long long)h.load() + (long long)i.load() +
           (long long)j.load() + (long long)k.load() + (long long)l.load() +
           (long long)m.load() + (long long)n.load() + o.load() +
           (long long)p.load();
}
)SRC",
                                                    krc::target::TargetId::Kr32);
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("define i64 @use_aliases()") != std::string::npos);
    // Each alias reaches the instance of the fundamental type it names.
    CHECK(text.find("call i8 @atomic__char_load") != std::string::npos);
    CHECK(text.find("call i8 @atomic__uchar_load") != std::string::npos);
    CHECK(text.find("call i16 @atomic__short_load") != std::string::npos);
    CHECK(text.find("call i16 @atomic__ushort_load") != std::string::npos);
    CHECK(text.find("call i32 @atomic__int_load") != std::string::npos);
    CHECK(text.find("call i32 @atomic__uint_load") != std::string::npos);
    CHECK(text.find("call i64 @atomic__llong_load") != std::string::npos);
    CHECK(text.find("call i64 @atomic__ullong_load") != std::string::npos);
    // No separate least/fast/fixed-width instance was created.
    CHECK(text.find("atomic__int_least") == std::string::npos);
    CHECK(text.find("atomic__uint_least") == std::string::npos);
    CHECK(text.find("atomic__int_fast") == std::string::npos);
    CHECK(text.find("atomic__uint_fast") == std::string::npos);
    CHECK(text.find("atomic__int64") == std::string::npos);
    CHECK(text.find("atomic__uint64") == std::string::npos);
}

TEST_CASE("KR216 types a suffixed unsigned literal at the suffix width") {
    // `0xFFFEu` is unsigned int, which is 16 bits on kr216 even though the value
    // fits the 32-bit `long`. Typing it `long` widened the surrounding `&` into
    // zext/and i32/trunc around a 16-bit result.
    const auto generated = generate_kr216(R"SRC(
unsigned int round_size(unsigned int size) {
    return (size + 1) & 0xFFFEu;
}
unsigned long widened(void) {
    return 0xFFFEuL;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("add i16 ") != std::string::npos);
    CHECK(text.find("and i16 ") != std::string::npos);
    CHECK(text.find("65534") != std::string::npos);
    CHECK(text.find("zext") == std::string::npos);
    CHECK(text.find("trunc") == std::string::npos);
    CHECK(text.find("add i32 ") == std::string::npos);
    CHECK(text.find("and i32 ") == std::string::npos);
    // The `L` suffix still selects the target's 32-bit long; the `u` keeps it
    // unsigned, so the constant prints as the unsigned 65534.
    CHECK(text.find("ret i32 65534") != std::string::npos);
}

TEST_CASE("KR32 and KR232 keep a suffixed unsigned literal at 32 bits") {
    for (const auto target :
         {krc::target::TargetId::Kr32, krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(
            "unsigned int round_size(unsigned int size) {\n"
            "    return (size + 1) & 0xFFFEu;\n"
            "}\n"
            "unsigned int high(void) { return 0x80000000u; }\n",
            target, false);
        REQUIRE(generated.module);
        CHECK_FALSE(generated.had_errors);
        CHECK(generated.verifier_error.empty());
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        const auto text = out.str();
        CHECK(text.find("add i32 ") != std::string::npos);
        CHECK(text.find("and i32 ") != std::string::npos);
        CHECK(text.find("65534") != std::string::npos);
        CHECK(text.find("zext") == std::string::npos);
        CHECK(text.find("trunc") == std::string::npos);
        // The high-bit `u` literal is unsigned int (32 bits), not a 64-bit
        // `long long` or, on kr232 where long long does not exist, a zero-width
        // type from the old signed-first search.
        CHECK(text.find("ret i32 2147483648") != std::string::npos);
    }
}

TEST_CASE("a same-width constant integer cast stays a constant") {
    const auto generated = generate_kr216(R"SRC(
int explicit_cast(void) {
    return (int)0xFFFEu;
}
int implicit_cast(void) {
    int value = 1u;
    return value;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("bitcast") == std::string::npos);
    CHECK(text.find("ret i16 65534") != std::string::npos);
    CHECK(text.find("store i16 1") != std::string::npos);
}

TEST_CASE("A local record array past 16 elements destroys through a runtime index") {
    // The cleanup unrolls up to 16 constant-index element GEPs. Past that it
    // emits the loop whose element index is loaded at run time; KR216 lowers
    // that shape instead of rejecting it.
    const std::string source = R"SRC(
struct Item {
    int value;
    ~Item() {}
};
int small() {
    Item items[16];
    return items[15].value;
}
int large() {
    Item items[17];
    return items[16].value;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK_FALSE(generated.had_errors);
        CHECK(generated.verifier_error.empty());

        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        const auto text = out.str();
        const auto small_at = text.find("@small(");
        const auto large_at = text.find("@large(");
        REQUIRE(small_at != std::string::npos);
        REQUIRE(large_at != std::string::npos);
        const auto small_text =
            small_at < large_at
                ? text.substr(small_at, large_at - small_at)
                : text.substr(small_at);
        const auto large_text =
            large_at < small_at
                ? text.substr(large_at, small_at - large_at)
                : text.substr(large_at);
        CHECK(small_text.find("dtor.cond") == std::string::npos);
        CHECK(small_text.find("dtor.body") == std::string::npos);
        CHECK(large_text.find("dtor.cond") != std::string::npos);
        CHECK(large_text.find("dtor.body") != std::string::npos);
        CHECK(large_text.find("dtor.index.load") != std::string::npos);
    }
}

TEST_CASE("A bare global record array constructs and destroys its elements") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    ~Item() {}
};
Item items[17];
int main() { return items[16].value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "__krc_init_globals",
                      "__krc_global_array_ctor_0") == 1u);
    CHECK(count_calls(*generated.module, "__krc_destroy_globals",
                      "__krc_global_array_dtor_0") == 1u);
    CHECK(count_calls(*generated.module, "__krc_global_array_ctor_0",
                      "Item_ctor_0_value") == 1u);
    CHECK(count_calls(*generated.module, "__krc_global_array_dtor_0",
                      "__krc_member_dtor_Item") == 1u);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("global.array.ctor.element") != std::string::npos);
    CHECK(text.find("dtor.cond") != std::string::npos);
}

TEST_CASE("A global array with user constructors is not swallowed by a data image") {
    // An element's user ctor overrides its default member initializer, so the
    // array must be constructed at run time rather than folded to bytes.
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value = 7;
    Item() : value(9) {}
    ~Item() {}
};
Item items[2];
int main() { return items[1].value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto* global = global_named(*generated.module, "items");
    REQUIRE(global != nullptr);
    CHECK(global->initializer == nullptr);
    CHECK(count_calls(*generated.module, "__krc_init_globals",
                      "__krc_global_array_ctor_0") == 1u);
}

TEST_CASE("A default-member-initialized global array remains a data image") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value = 5;
};
Item items[17];
int main() { return items[16].value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto* global = global_named(*generated.module, "items");
    REQUIRE(global != nullptr);
    const auto image = global_image(*global);
    REQUIRE(image.size() == 68u);
    for (std::size_t offset = 0; offset < image.size(); offset += 4) {
        CHECK_EQ(image[offset], 5);
        CHECK_EQ(image[offset + 1], 0);
        CHECK_EQ(image[offset + 2], 0);
        CHECK_EQ(image[offset + 3], 0);
    }
    CHECK(count_calls(*generated.module, "__krc_init_globals",
                      "__krc_global_array_ctor_0") == 0u);
}

TEST_CASE("A static-local record array registers an exit-time destructor") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    ~Item() {}
};
int touch() {
    static Item items[17];
    return items[16].value;
}
int main() { return touch(); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "__krc_destroy_globals",
                      "__krc_static_array_dtor_0") == 0u);
    CHECK(count_calls(*generated.module, "__krc_static_array_dtor_0",
                      "__krc_member_dtor_Item") == 1u);

    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("dtor.cond") != std::string::npos);
    // The wrapper is registered from the declaration's guard; the exit path
    // walks the runtime list in reverse instead of calling it unconditionally.
    CHECK(text.find("static.cleanup.fn") != std::string::npos);
    CHECK(text.find("static.cleanup.cmp") != std::string::npos);
}

TEST_CASE("A static-local brace array is not default-constructed twice") {
    // The brace initializer constructs both elements with the value
    // constructor; the bare-declaration default-constructor loop must not also
    // run and overwrite them.
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    Item(int v) : value(v) {}
    ~Item() {}
};
int touch() {
    static Item items[2] = {Item(11), Item(12)};
    return items[0].value;
}
int main() { return touch(); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "touch", "Item_ctor_1_value") == 2u);
    CHECK(count_calls(*generated.module, "touch", "Item_ctor_0_value") == 0u);
}

TEST_CASE("Global initialization and destruction follow declaration order") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    ~Item() {}
};
Item first;
Item middle[2];
Item last;
int main() { return 0; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto section = [&](const std::string& marker) {
        const auto start = text.find("define internal void @" + marker);
        REQUIRE(start != std::string::npos);
        const auto end = text.find("\n}", start);
        return text.substr(start, end - start);
    };
    const auto init = section("__krc_init_globals");
    const auto first_ctor = init.find("__krc_global_ctor_0");
    const auto array_ctor = init.find("__krc_global_array_ctor_0");
    const auto last_ctor = init.find("__krc_global_ctor_1");
    REQUIRE(first_ctor != std::string::npos);
    REQUIRE(array_ctor != std::string::npos);
    REQUIRE(last_ctor != std::string::npos);
    CHECK(first_ctor < array_ctor);
    CHECK(array_ctor < last_ctor);

    const auto destroy = section("__krc_destroy_globals");
    const auto last_dtor = destroy.find("__krc_global_dtor_1");
    const auto array_dtor = destroy.find("__krc_global_array_dtor_");
    const auto first_dtor = destroy.find("__krc_global_dtor_0");
    REQUIRE(last_dtor != std::string::npos);
    REQUIRE(array_dtor != std::string::npos);
    REQUIRE(first_dtor != std::string::npos);
    CHECK(last_dtor < array_dtor);
    CHECK(array_dtor < first_dtor);
}

TEST_CASE("A static-local record destructor registers only from its guard") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    ~Item() {}
};
int touch() {
    static Item item;
    return item.value;
}
int main() { return touch(); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "__krc_destroy_globals",
                      "__krc_static_dtor_0") == 0u);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    const auto start = text.find("@touch(");
    REQUIRE(start != std::string::npos);
    const auto end = text.find("\n}", start);
    const auto touch = text.substr(start, end - start);
    CHECK(touch.find("static.cleanup.fn") != std::string::npos);
    CHECK(touch.find("__krc_static_dtor_0") != std::string::npos);
    CHECK(text.find("static.cleanup.cmp") != std::string::npos);
}

TEST_CASE("Nested record arrays flatten construction and reverse cleanup") {
    const std::string source = R"SRC(
struct Item {
    int value;
    Item() : value(7) {}
    ~Item() {}
};
int touch() {
    Item local[2][10];
    static Item saved[2][3];
    return local[1][9].value + saved[1][2].value;
}
int main() { return touch(); }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                              krc::target::TargetId::Kr216,
                              krc::target::TargetId::Kr232}) {
        const auto generated = generate_for(source, target, true);
        REQUIRE(generated.module);
        CHECK_FALSE(generated.had_errors);
        CHECK(generated.verifier_error.empty());
        std::ostringstream out;
        krc::ir::print_module(*generated.module, out);
        const auto text = out.str();
        CHECK(text.find("array.constructor.base") != std::string::npos);
        CHECK(text.find("static.array.ctor.base") != std::string::npos);
        CHECK(text.find("static.cleanup.fn") != std::string::npos);
    }
}

TEST_CASE("C++ aggregate assignment accepts a braced initializer list") {
    const auto generated = generate_cxx(R"SRC(
struct Cursor { unsigned row; unsigned col; unsigned visible; };
int probe(void) {
    Cursor cursor = {1, 2, 3};
    cursor = {4, 5, 6};
    return (int)(cursor.row + cursor.col + cursor.visible);
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("C++ nested aggregate assignment accepts a braced initializer list") {
    const auto generated = generate_cxx(R"SRC(
struct Pair { int x; int y; };
struct Box { Pair pair; int values[3]; };
int probe() {
    Box box = {{1, 2}, {3, 4, 5}};
    box = {{6, 7}, {8, 9, 10}};
    int scalar = 0;
    scalar = {11};
    return box.pair.x + box.pair.y + box.values[2] + scalar;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("KR32 wide signed compares use an unsigned predicate on the low word") {
    // When the high words are equal, a signed 64-bit comparison reduces to an
    // unsigned comparison of the low words: with a = 0x0000000080000000 and
    // b = 0x0000000000000001 the high words tie, and a > b is true, while a
    // signed low-word compare reads 0x80000000 as -2147483648 and answers false.
    const auto generated = generate(R"SRC(
int sgt64(long long a, long long b) { if (a > b) return 1; return 0; }
int sge64(long long a, long long b) { if (a >= b) return 1; return 0; }
int slt64(long long a, long long b) { if (a < b) return 1; return 0; }
int sle64(long long a, long long b) { if (a <= b) return 1; return 0; }
)SRC");
    CHECK_FALSE(generated.had_errors);
    REQUIRE(generated.module);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());

    struct WideCase {
        const char* name;
        const char* high_signed;  // the high-word predicate stays signed
        const char* low_unsigned; // the low-word predicate must be unsigned
        const char* low_signed;   // the old, wrong low-word predicate
    };
    for (const auto& item : {WideCase{"sgt64", "JLE", "JLS", "JLE"},
                             WideCase{"sge64", "JLT", "JCC", "JLT"},
                             WideCase{"slt64", "JGE", "JCS", "JGE"},
                             WideCase{"sle64", "JGT", "JHI", "JGT"}}) {
        const auto low_anchor = assembly->find("\n.L" + std::string(item.name) + ".icmp64.");
        REQUIRE(low_anchor != std::string::npos);
        const auto at = low_anchor + 1;
        const auto low_at = assembly->find(".low:", at);
        REQUIRE(low_at != std::string::npos);
        const std::string stem = assembly->substr(at, low_at - at);
        const auto high = stem + ".high:\n        " + item.high_signed + " " +
                          stem + ".done";
        CHECK(assembly->find(high) != std::string::npos);
        const auto low = stem + ".low:\n        CMP R0, R2\n        " +
                         item.low_unsigned + " " + stem + ".done";
        CHECK(assembly->find(low) != std::string::npos);
        CHECK(assembly->find("CMP R0, R2\n        " + std::string(item.low_signed)) ==
              std::string::npos);
    }
}

TEST_CASE("KR32 va_start skips fixed integer arguments passed on the stack") {
    const auto generated = generate_c_with_sysroot(R"SRC(
#include <stdarg.h>
int over(int a, int b, int c, int d, int e, ...) {
    va_list ap;
    va_start(ap, e);
    return (int)va_arg(ap, int);
}
int within(int a, ...) {
    va_list ap;
    va_start(ap, a);
    return (int)va_arg(ap, int);
}
)SRC", krc::target::TargetId::Kr32);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());

    const auto function_named = [&](const std::string& name)
        -> const krc::ir::Function* {
        for (const auto& function : generated.module->functions()) {
            if (function && function->name == name) return function.get();
        }
        return nullptr;
    };
    // a-d take R0-R3 and e is the fifth fixed integer word: on the caller's
    // outgoing stack area at frame_size + 8. The first variadic slot follows e.
    const auto* over = function_named("over");
    REQUIRE(over != nullptr);
    const auto over_frame = static_cast<std::uint64_t>(backend.frame_bytes(*over));
    CHECK(assembly->find("LEA R0, [R7 + " + std::to_string(over_frame + 12) + "]") !=
          std::string::npos);
    CHECK(assembly->find("LEA R0, [R7 + " + std::to_string(over_frame + 8) + "]") ==
          std::string::npos);
    // With no fixed word on the stack the first variadic slot is frame_size + 8.
    const auto* within = function_named("within");
    REQUIRE(within != nullptr);
    const auto within_frame = static_cast<std::uint64_t>(backend.frame_bytes(*within));
    CHECK(assembly->find("LEA R0, [R7 + " + std::to_string(within_frame + 8) + "]") !=
          std::string::npos);
}

TEST_CASE("KR216 va_start skips named parameters by their pushed slot widths") {
    // A variadic call places every argument on the stack: a pointer is one
    // two-byte word, a long two, a char one, and a floating-point argument a
    // four-word (eight-byte) zero-padded slot. The callee's va_start must point
    // past the named parameters measured the same way.
    const auto generated = generate_c_with_sysroot(R"SRC(
#include <stdarg.h>
int fmt_value(const char *fmt, double value, ...) {
    va_list ap;
    va_start(ap, value);
    return (int)va_arg(ap, int);
}
int mixed(const char *fmt, double value, long count, char tag, float f, ...) {
    va_list ap;
    va_start(ap, f);
    return (int)va_arg(ap, int);
}
)SRC", krc::target::TargetId::Kr216);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr216);
    krc::backend::Kr216Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());

    const auto count_of = [&](std::string_view needle) {
        std::size_t count = 0;
        for (auto at = assembly->find(needle); at != std::string::npos;
             at = assembly->find(needle, at + needle.size())) {
            ++count;
        }
        return count;
    };
    // fmt_value: pointer (2) + double (8) = 10, first variadic slot at FP + 4 + 10.
    CHECK(count_of("MOV R2, FP") == 2u);
    CHECK(count_of("MOV R2, FP\n    ADD R2, #14\n") == 1u);
    // mixed: pointer (2) + double (8) + long (4) + char (2) + float (8) = 24.
    CHECK(count_of("MOV R2, FP\n    ADD R2, #28\n") == 1u);
    CHECK(count_of("MOV R2, FP\n    ADD R2, #8\n") == 0u);
}

TEST_CASE("KR32 rejects more than eight fixed floating-point arguments") {
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);

    // A definition with a ninth fixed FP parameter has nowhere in the ABI to
    // receive it: the caller would load F8 and the prologue stores only F0-F7.
    const auto definition = generate(R"SRC(
double nine(double a, double b, double c, double d, double e, double f, double g, double h, double i) { return i; }
)SRC");
    REQUIRE(definition.module);
    CHECK_FALSE(definition.had_errors);
    krc::backend::Kr32Backend definition_backend(*definition.module, profile);
    std::string definition_error;
    const auto definition_assembly = definition_backend.emit(definition_error);
    CHECK_FALSE(definition_assembly.has_value());
    CHECK(definition_error.find("floating-point") != std::string::npos);
    CHECK(definition_error.find("eight") != std::string::npos);

    // A call to a declaration with nine fixed FP parameters is the caller half
    // of the same contract: it must be diagnosed before any instruction is
    // emitted that would write a callee-saved F8-F15.
    const auto call_site = generate(R"SRC(
double nine(double, double, double, double, double, double, double, double, double);
double caller(void) { return nine(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0); }
)SRC");
    REQUIRE(call_site.module);
    CHECK_FALSE(call_site.had_errors);
    krc::backend::Kr32Backend call_backend(*call_site.module, profile);
    std::string call_error;
    const auto call_assembly = call_backend.emit(call_error);
    CHECK_FALSE(call_assembly.has_value());
    CHECK(call_error.find("floating-point") != std::string::npos);
    CHECK(call_error.find("eight") != std::string::npos);
    CHECK(call_error.find("call") != std::string::npos);

    // Exactly eight fixed FP parameters still use F0-F7 and emit normally.
    const auto eight = generate(R"SRC(
double eight(double a, double b, double c, double d, double e, double f, double g, double h) { return h; }
)SRC");
    REQUIRE(eight.module);
    CHECK_FALSE(eight.had_errors);
    krc::backend::Kr32Backend eight_backend(*eight.module, profile);
    std::string eight_error;
    const auto eight_assembly = eight_backend.emit(eight_error);
    REQUIRE_MESSAGE(eight_assembly, eight_error);
    CHECK(eight_error.empty());
}

TEST_CASE("KR32 diagnoses a register-class struct that straddles the argument registers") {
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    // Callee side: 3 int words leave one register for a two-word (6-byte) record.
    // ADR 0014 leaves this unsupported and defers stack passing; the backend used
    // to emit only a comment and let the prologue leave the parameter unset.
    const auto definition = generate(R"SRC(
struct Six { short a; short b; short c; };
short f(int a, int b, int c, struct Six s) { return s.c; }
)SRC");
    REQUIRE(definition.module);
    CHECK_FALSE(definition.had_errors);
    krc::backend::Kr32Backend definition_backend(*definition.module, profile);
    std::string definition_error;
    const auto definition_assembly = definition_backend.emit(definition_error);
    CHECK_FALSE(definition_assembly.has_value());
    CHECK(definition_error.find("straddling") != std::string::npos);
    CHECK(definition_error.find("s") != std::string::npos);
    CHECK(definition_error.find("ADR 0014") != std::string::npos);

    // Caller side: a declaration allows the call to be emitted without the
    // callee prologue erroring first.
    const auto call_site = generate(R"SRC(
struct Six { short a; short b; short c; };
short ext(int a, int b, int c, struct Six s);
short call(int a, int b, int c, struct Six *ps) { return ext(a, b, c, *ps); }
)SRC");
    REQUIRE(call_site.module);
    CHECK_FALSE(call_site.had_errors);
    krc::backend::Kr32Backend call_backend(*call_site.module, profile);
    std::string call_error;
    const auto call_assembly = call_backend.emit(call_error);
    CHECK_FALSE(call_assembly.has_value());
    CHECK(call_error.find("straddling") != std::string::npos);
    CHECK(call_error.find("ext") != std::string::npos);
    CHECK(call_error.find("ADR 0014") != std::string::npos);
}

TEST_CASE("KR32 does not fold an overflowing constant GEP index into a displacement") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto pointer = module.types().pointer_type(i32);
    auto* function = module.add_function(
        "offset", module.types().function_type(pointer, {pointer}),
        krc::ir::Linkage::External);
    auto* parameter = function->add_parameter(pointer, "p");
    auto* entry = function->add_block("entry");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // 0x40000000 * sizeof(i32) is 2^32, outside the signed 32-bit displacement
    // range. Folding it with a host 64-bit product truncated the offset to zero;
    // the general path must materialise the index and use the machine multiply.
    auto* index = module.constant_int(i32, 0x40000000LL);
    auto* gep = builder.create_gep(i32, parameter, {index}, false, "addr");
    builder.create_ret(gep);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    CHECK(assembly->find("MUL R1, R1, #4") != std::string::npos);
    CHECK(assembly->find("MOV R1, #1073741824") != std::string::npos);
}

TEST_CASE("KR32 reports an unsupported IR opcode instead of emitting HALT") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "choose", module.types().function_type(i32, {i32}),
        krc::ir::Linkage::External);
    auto* parameter = function->add_parameter(i32, "x");
    auto* entry = function->add_block("entry");
    auto* fallback = function->add_block("fallback");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_switch(parameter, fallback);
    builder.set_insert_point(fallback);
    builder.create_ret(module.constant_int(i32, 0));

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile);
    std::string error;
    const auto assembly = backend.emit(error);
    CHECK_FALSE(assembly.has_value());
    CHECK(error.find("unsupported IR opcode 'switch'") != std::string::npos);
}

TEST_CASE("KR32 reports a phi on a critical edge instead of emitting HALT") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto i1 = module.types().int_type(1);
    auto* function = module.add_function(
        "choose", module.types().function_type(i32, {i1}),
        krc::ir::Linkage::External);
    auto* flag = function->add_parameter(i1, "flag");
    auto* entry = function->add_block("entry");
    auto* left = function->add_block("left");
    auto* right = function->add_block("right");
    auto* other = function->add_block("other");
    auto* join = function->add_block("join");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_cond_br(flag, left, right);
    builder.set_insert_point(left);
    auto* left_value = module.constant_int(i32, 1);
    builder.create_cond_br(flag, join, other);
    builder.set_insert_point(right);
    auto* right_value = module.constant_int(i32, 2);
    builder.create_br(join);
    builder.set_insert_point(other);
    builder.create_ret(module.constant_int(i32, 0));
    builder.set_insert_point(join);
    auto* result = builder.create_phi(i32, "result");
    result->incoming.push_back({left_value, left});
    result->incoming.push_back({right_value, right});
    builder.create_ret(result);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile);
    std::string error;
    const auto assembly = backend.emit(error);
    CHECK_FALSE(assembly.has_value());
    CHECK(error.find("phi on a critical edge") != std::string::npos);
}

TEST_CASE("KR32 reports an invalid aggregate member index instead of emitting HALT") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto record = module.types().struct_type("Pair", {i32, i32}, {"a", "b"});
    const auto pointer = module.types().pointer_type(record);
    auto* function = module.add_function(
        "bad", module.types().function_type(pointer, {pointer}),
        krc::ir::Linkage::External);
    auto* parameter = function->add_parameter(pointer, "p");
    auto* entry = function->add_block("entry");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* zero = module.constant_int(i32, 0);
    auto* out_of_range = module.constant_int(i32, 9);
    auto* gep = builder.create_gep(record, parameter, {zero, out_of_range}, false, "bad");
    builder.create_ret(gep);

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile);
    std::string error;
    const auto assembly = backend.emit(error);
    CHECK_FALSE(assembly.has_value());
    CHECK(error.find("invalid aggregate member index") != std::string::npos);
}

TEST_CASE("KR232 fixed calls with more than four parameters use the frozen ABI") {
    const auto generated = generate_for(R"SRC(
int sum6(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; }
int caller(void) { return sum6(1, 2, 3, 4, 5, 6); }
)SRC", krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const auto text = *assembly;

    // Callee: the first four integer arguments arrive in R2-R5; the fifth and
    // sixth are 4-byte stack slots at FP+8 and FP+12.
    CHECK(text.find("  st [r13-4], r2\n  st [r13-8], r3\n  st [r13-12], r4\n"
                    "  st [r13-16], r5\n  ld r5, [r13+8]\n  st [r13-20], r5\n"
                    "  ld r5, [r13+12]\n  st [r13-24], r5\n") != std::string::npos);
    // Caller: only arguments 5 and 6 occupy an 8-byte outgoing area (4 bytes
    // each); arguments 1-4 are loaded into R2-R5. The old all-8-byte stack form
    // pushed every argument and reserved 48 bytes.
    CHECK(text.find("  sub r15, #8\n  ld r6, #5\n  st [r15+0], r6\n"
                    "  ld r6, #6\n  st [r15+4], r6\n") != std::string::npos);
    CHECK(text.find("  mov r2, r1\n  ld r3, #2\n  ld r4, #3\n  ld r5, #4\n"
                    "  call sum6\n  add r15, #8\n") != std::string::npos);
    CHECK(text.find("  call sum6\n  add r15, #48\n") == std::string::npos);
}

TEST_CASE("KR232 mixed fixed arguments spill contiguously in declaration order") {
    const auto generated = generate_for(R"SRC(
double mixed(int a, int b, int c, int d, int e,
             double x1, double x2, double x3, double x4, double x5) { return x5; }
double callmix(void) {
    return mixed(1, 2, 3, 4, 5, 1.5, 2.5, 3.5, 4.5, 5.5);
}
)SRC", krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const auto text = *assembly;

    // e (the fifth integer) occupies the 4-byte slot at FP+8; x5 (the fifth
    // floating value) follows at FP+12 in an 8-byte slot, with no alignment gap.
    // x1-x4 arrive in F0-F3.
    CHECK(text.find("  st [r13-4], r2\n  st [r13-8], r3\n  st [r13-12], r4\n"
                    "  st [r13-16], r5\n  ld r5, [r13+8]\n  st [r13-20], r5\n"
                    "  fst f0, [r13-28]\n  fst f1, [r13-36]\n"
                    "  fst f2, [r13-44]\n  fst f3, [r13-52]\n"
                    "  fld f0, [r13+12]\n  fst f0, [r13-60]\n") !=
          std::string::npos);
    // Caller reserves 12 bytes: e at +0, x5 at +4; x1-x4 fill F0-F3 last.
    CHECK(text.find("  sub r15, #12\n  ld r6, #5\n  st [r15+0], r6\n") !=
          std::string::npos);
    CHECK(text.find("  fst f0, [r15+4]\n") != std::string::npos);
    CHECK(text.find("  ld r3, #2\n  ld r4, #3\n  ld r5, #4\n") !=
          std::string::npos);
    CHECK(text.find("  call mixed\n  add r15, #12\n") != std::string::npos);
    CHECK(text.find("  call mixed\n  add r15, #80\n") == std::string::npos);
}

TEST_CASE("KR232 variadic calls keep the all-eight-byte stack convention") {
    const auto generated = generate_for(R"SRC(
int vf(int a, int b, int c, int d, int e, ...) { return a + b + c + d + e; }
int vcall(void) { return vf(1, 2, 3, 4, 5, 6, 7); }
)SRC", krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const auto text = *assembly;

    // The variadic callee reads every named parameter from its 8-byte slot.
    for (const int offset : {8, 16, 24, 32, 40}) {
        CHECK(text.find("  ld r5, [r13+" + std::to_string(offset) + "]\n") !=
              std::string::npos);
    }
    // The caller still pushes all seven arguments in 8-byte slots and reserves
    // 56 bytes; it must not take the fixed register path.
    CHECK(text.find("  call vf\n  add r15, #56\n") != std::string::npos);
    CHECK(text.find("  call vf\n  add r15, #8\n") == std::string::npos);
}

TEST_CASE("KR232 fixed indirect calls with more than four parameters share the stack layout") {
    const auto generated = generate_for(R"SRC(
typedef int (*Fn)(int, int, int, int, int, int);
int icall(Fn f) { return f(1, 2, 3, 4, 5, 6); }
)SRC", krc::target::TargetId::Kr232, false);
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr232);
    krc::backend::Kr232Backend backend(*generated.module, profile,
                                       krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const auto text = *assembly;

    CHECK(text.find("  sub r15, #8\n  ld r6, #5\n  st [r15+0], r6\n"
                    "  ld r6, #6\n  st [r15+4], r6\n") != std::string::npos);
    CHECK(text.find("  mov r2, r1\n  ld r3, #2\n  ld r4, #3\n  ld r5, #4\n") !=
          std::string::npos);
    CHECK(text.find("  call r7\n  add r15, #8\n") != std::string::npos);
}

TEST_CASE("KR32 backend emits one definition when weak functions share a name") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto type = module.types().function_type(i32, {});
    const auto add_weak = [&](const char* name, int value) {
        auto* function = module.add_function(name, type, krc::ir::Linkage::Weak);
        auto* entry = function->add_block("entry");
        krc::ir::IRBuilder builder(module.types());
        builder.set_insert_point(entry);
        builder.create_ret(module.constant_int(i32, value));
        return function;
    };
    add_weak("dup", 1);
    add_weak("dup", 2);  // the first definition is the one the KRO symbol table used

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile,
                                      krc::backend::OptimizationLevel::O0);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    const auto text = *assembly;
    const auto first = text.find("dup:");
    REQUIRE(first != std::string::npos);
    CHECK(text.find("dup:", first + 4) == std::string::npos);
    CHECK(text.find("MOV R0, #1") != std::string::npos);

    krc::asmkr32::AssemblyResult assembled;
    std::string assemble_error;
    CHECK_MESSAGE(krc::asmkr32::assemble(text, assembled, assemble_error),
                  assemble_error);
}

TEST_CASE("A C++ record braced assignment constructs and assigns via operator=") {
    const auto generated = generate_cxx(R"SRC(
struct Item {
    int value;
    Item& operator=(const Item& other) { value = other.value + 1; return *this; }
};
int probe() {
    Item item;
    item.value = 3;
    item = {7};
    return item.value;
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
}

TEST_CASE("A record call converted to bool in a condition is evaluated once") {
    const auto generated = generate_cxx(R"SRC(
struct Flag {
    int value;
    operator bool() const { return value != 0; }
};
int calls = 0;
Flag make(int v) { calls = calls + 1; Flag f; f.value = v; return f; }
int in_if() { if (make(1)) return 1; return 0; }
int in_while() { while (make(1)) { return 2; } return 0; }
int negated() { return !make(1); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    // One evaluation of the call and one invocation of the conversion per
    // `make(...)` in the source; the old lowering emitted the call twice.
    CHECK(count_calls(*generated.module, "in_if", "make") == 1);
    CHECK(count_calls(*generated.module, "in_if", "Flag_op_bool") == 1);
    CHECK(count_calls(*generated.module, "in_while", "make") == 1);
    CHECK(count_calls(*generated.module, "in_while", "Flag_op_bool") == 1);
    CHECK(count_calls(*generated.module, "negated", "make") == 1);
    CHECK(count_calls(*generated.module, "negated", "Flag_op_bool") == 1);
}

TEST_CASE("Record calls in logical operators are evaluated once per operand") {
    const auto generated = generate_cxx(R"SRC(
struct Flag {
    int value;
    operator bool() const { return value != 0; }
};
int calls = 0;
Flag make(int v) { calls = calls + 1; Flag f; f.value = v; return f; }
int both() { return make(1) && make(2); }
int either() { return make(1) || make(2); }
int mixed() { return make(1) && 1; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "both", "make") == 2);
    CHECK(count_calls(*generated.module, "both", "Flag_op_bool") == 2);
    CHECK(count_calls(*generated.module, "either", "make") == 2);
    CHECK(count_calls(*generated.module, "either", "Flag_op_bool") == 2);
    CHECK(count_calls(*generated.module, "mixed", "make") == 1);
    CHECK(count_calls(*generated.module, "mixed", "Flag_op_bool") == 1);
}

TEST_CASE("A record call converting through an integer operator is evaluated once") {
    const auto generated = generate_cxx(R"SRC(
struct Truth {
    int value;
    operator int() const { return value; }
};
int calls = 0;
Truth make(int v) { calls = calls + 1; Truth t; t.value = v; return t; }
int in_if() { if (make(1)) return 1; return 0; }
int mixed() { return make(1) && 1; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "in_if", "make") == 1);
    CHECK(count_calls(*generated.module, "in_if", "Truth_op_int") == 1);
    CHECK(count_calls(*generated.module, "mixed", "make") == 1);
    CHECK(count_calls(*generated.module, "mixed", "Truth_op_int") == 1);
}

TEST_CASE("std::min and std::max with explicit floating template arguments compare as floating point") {
    const auto generated = generate_cxx(R"SRC(
double low() { return std::min<double>(1, 2.0); }
double high() { return std::max<double>(1, 2.0); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("define f64 @low()") != std::string::npos);
    CHECK(text.find("define f64 @high()") != std::string::npos);
    // Both operands are converted to the explicit double type and compared as
    // floating point; the old lowering compared int and double with icmp.
    CHECK(text.find("fcmp olt f64") != std::string::npos);
    CHECK(text.find("icmp") == std::string::npos);
    // min(a, b) is (b < a) ? b : a and max(a, b) is (a < b) ? b : a: both use
    // the less-than predicate, with the operands in opposite order. The second
    // operand of each function is the constant double 2.
    CHECK(text.find("fcmp olt f64 2, %") != std::string::npos);
}

TEST_CASE("std::min and std::max compare mixed signedness with the common type") {
    const auto generated = generate_cxx(R"SRC(
int signed_left(int a, unsigned int b) { return std::min(a, b); }
int unsigned_left(unsigned int a, int b) { return std::min(a, b); }
int max_mixed(int a, unsigned int b) { return std::max(a, b); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // int and unsigned int have the same rank, so the common type is unsigned
    // and both comparisons must use the unsigned predicate whichever side the
    // unsigned operand is written on.
    CHECK(text.find("icmp ult") != std::string::npos);
    CHECK(text.find("icmp slt") == std::string::npos);
    CHECK(text.find("icmp sgt") == std::string::npos);
}

TEST_CASE("std::min converts an integer and a floating operand to the common float type") {
    const auto generated = generate_cxx(R"SRC(
double mixed(int a, double b) { return std::min(a, b); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("define f64 @mixed") != std::string::npos);
    CHECK(text.find("fcmp olt f64") != std::string::npos);
    CHECK(text.find("sitofp i32") != std::string::npos);
    CHECK(text.find("icmp") == std::string::npos);
}

TEST_CASE("std::min with an explicit integer template argument converts floating operands") {
    const auto generated = generate_cxx(R"SRC(
int narrowed() { return std::min<int>(1.5, 2.9); }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("fptosi") != std::string::npos);
    CHECK(text.find("icmp") != std::string::npos);
    CHECK(text.find("icmp slt") != std::string::npos);
}

TEST_CASE("std::min and std::max diagnose non-arithmetic operands") {
    const auto pointers = generate_cxx(R"SRC(
int f(int* a, int* b) { return std::min(a, b) ? 1 : 0; }
)SRC");
    CHECK(pointers.had_errors);
    CHECK(pointers.verifier_error.empty());
    CHECK(pointers.diagnostic_text.find("std::min") != std::string::npos);

    const auto records = generate_cxx(R"SRC(
struct Item { int value; };
int f(Item a, Item b) { return std::max(a, b) ? 1 : 0; }
)SRC");
    CHECK(records.had_errors);
    CHECK(records.verifier_error.empty());
    CHECK(records.diagnostic_text.find("std::max") != std::string::npos);
}

TEST_CASE("std::move and std::forward of a record are usable as values") {
    const auto generated = generate_cxx(R"SRC(
struct Item { int value; };
struct Holder { Item inner; Holder(Item&& source) : inner(std::move(source)) { } };
int take(Item item) { return item.value; }
int through_reference(Item& item) { return item.value; }
int initialized() { Item source; source.value = 4; Item copy = std::move(source); return copy.value; }
int direct() { Item source; source.value = 5; Item copy(std::move(source)); return copy.value; }
Item returned_value() { Item source; source.value = 6; return std::move(source); }
int passed() { Item source; source.value = 7; return take(std::move(source)); }
int referenced() { Item source; source.value = 8; return through_reference(std::move(source)); }
int member_initialized() {
    Item source; source.value = 9; Holder holder(std::move(source));
    return holder.inner.value;
}
template <typename T> T forward_value(T value) { return std::forward<T>(value); }
int forwarded() { Item source; source.value = 10; return forward_value(source).value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // A moved record is a value where a value is wanted (a whole-record load
    // and store), but still the source object's address where one is wanted
    // (reference binding and a reference parameter).
    CHECK(text.find("store %Item %") != std::string::npos);
    CHECK(text.find("ret %Item %") != std::string::npos);
    CHECK(count_calls(*generated.module, "passed", "take") == 1);
    CHECK(count_calls(*generated.module, "referenced", "through_reference") == 1);
}

TEST_CASE("A record call reached through a member is evaluated once in a boolean context") {
    const auto generated = generate_cxx(R"SRC(
struct Inner {
    int value;
    operator bool() const { return value != 0; }
};
struct Outer { Inner inner; };
int calls = 0;
Outer make(int v) { calls = calls + 1; Outer o; o.inner.value = v; return o; }
int in_if() { if (make(1).inner) return 1; return 0; }
int in_logical() { return make(1).inner && 1; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "in_if", "make") == 1);
    CHECK(count_calls(*generated.module, "in_if", "Inner_op_bool") == 1);
    CHECK(count_calls(*generated.module, "in_logical", "make") == 1);
    CHECK(count_calls(*generated.module, "in_logical", "Inner_op_bool") == 1);
}

TEST_CASE("A record conversion in a boolean context still acts on the original object") {
    const auto generated = generate_cxx(R"SRC(
struct Counter {
    int value;
    operator bool() { value = value + 1; return value != 0; }
};
int in_if() { Counter c; c.value = 0; if (c) { } return c.value; }
int in_logical() { Counter c; c.value = 0; return (c && 1) + c.value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // Reusing the emitted record value must not copy it to a temporary: a
    // non-const conversion operator observes and mutates the original object.
    CHECK(text.find("call i1 @Counter_op_bool(ptr<%Counter> %c.addr)") !=
          std::string::npos);
    CHECK(text.find("tobool.temp") == std::string::npos);
    CHECK(text.find("logical.temp") == std::string::npos);
    CHECK(count_calls(*generated.module, "in_if", "Counter_op_bool") == 1);
    CHECK(count_calls(*generated.module, "in_logical", "Counter_op_bool") == 1);
}


namespace {

std::size_t occurrences_of(const std::string& text, std::string_view needle) {
    std::size_t count = 0;
    for (auto at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE("KR32 memory-class aggregate copies keep a 10-byte struct's tail inside the object") {
    // Ten is ten bytes: two full words plus a two-byte tail at offset 8. The
    // word loop used to write four bytes at offset 8 through R1, overrunning the
    // caller's object (sret / struct store) and over-reading the source on a
    // struct load. Every tail must now be a 16-bit move.
    const auto generated = generate(R"SRC(
struct Ten { short a; short b; short c; short d; short e; };
struct Ten make(struct Ten x) { return x; }
struct Ten load(struct Ten *p) { return *p; }
struct Ten copy(struct Ten *p) { struct Ten s = make(*p); return s; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    const auto text = *assembly;

    // The tail at offset 8 never moves as a whole word.
    CHECK(occurrences_of(text, "LOAD R0, [R1 + 8]") == 0u);
    CHECK(occurrences_of(text, "STORE [R1 + 8], R0") == 0u);
    // Struct loads and the sret/struct stores through R1 use the 16-bit tail.
    CHECK(occurrences_of(text, "LOAD16U R0, [R1 + 8]") >= 2u);
    CHECK(occurrences_of(text, "STORE16 [R1 + 8], R0") >= 2u);
    // A struct load/store to a frame slot writes the tail with STORE16 [R7 + ...].
    CHECK(occurrences_of(text, "LOAD16U R0, [R7 + 32]") == 1u);
    CHECK(occurrences_of(text, "STORE16 [R7 + 32], R0") == 1u);
}

TEST_CASE("KR32 register-class aggregate moves keep a 6-byte struct's tail inside its slot") {
    // Six is one full word plus a two-byte tail. The register-class sites are the
    // callee's parameter store, the caller's argument load, the callee's return
    // load and the caller's call-result store; a 4-byte final move over-read or
    // overwrote two bytes in each.
    const auto generated = generate(R"SRC(
struct Six { short a; short b; short c; };
struct Six make6(struct Six x) { return x; }
struct Six load6(struct Six *p) { return *p; }
short call6(struct Six *p) { struct Six s = make6(*p); return s.c; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    const auto text = *assembly;

    // Callee prologue: R0 holds word 0, R1 holds the 16-bit tail.
    CHECK(text.find("        STORE [R7 + 8], R0\n        STORE16 [R7 + 12], R1\n") !=
          std::string::npos);
    CHECK(text.find("        STORE [R7 + 12], R1\n") == std::string::npos);
    // Return load (make6 and load6) and caller argument load use LOAD16U.
    CHECK(occurrences_of(text, "        LOAD R0, [R7 + 24]\n        LOAD16U R1, [R7 + 28]\n") == 2u);
    CHECK(occurrences_of(text, "        LOAD R1, [R7 + 28]\n") == 0u);
    CHECK(text.find("        LOAD R0, [R7 + 36]\n        LOAD16U R1, [R7 + 40]\n        CALL make6\n") !=
          std::string::npos);
    CHECK(text.find("        LOAD R1, [R7 + 40]\n        CALL make6\n") == std::string::npos);
    // Caller result store: R0 word 0, R1 the 16-bit tail.
    CHECK(text.find("        CALL make6\n        STORE [R7 + 42], R0\n        STORE16 [R7 + 46], R1\n") !=
          std::string::npos);
    CHECK(text.find("        STORE [R7 + 46], R1\n") == std::string::npos);
}

TEST_CASE("KR32 register-class aggregate 3- and 7-byte tails compose through a scratch register") {
    // A 3-byte tail in one register needs its third byte at bits 16-23: the
    // low 16 bits come from LOAD16U and the high byte from LOAD8U shifted into
    // place; storing shifts the byte back. Both a 3-byte record and the tail of
    // a 7-byte record exercise the scratch register (R4 in the prologue/argument
    // slots, R2 in the return/result slots).
    const auto generated = generate(R"SRC(
struct Seven { char b[7]; };
struct Seven make7(struct Seven x) { return x; }
short call7(struct Seven *p) { struct Seven s = make7(*p); return s.b[6]; }
struct Three { char a; char b; char c; };
struct Three make3(struct Three x) { return x; }
short call3(struct Three *p) { struct Three s = make3(*p); return s.c; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(*generated.module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    const auto text = *assembly;

    // Seven prologue: R0 word, R1 tail (16 bits + high byte from R4).
    CHECK(text.find("        STORE [R7 + 8], R0\n        STORE16 [R7 + 12], R1\n"
                    "        MOV R4, R1\n        SHR R4, R4, #16\n"
                    "        STORE8 [R7 + 14], R4\n") != std::string::npos);
    // Seven return load composes R1 from a 16-bit and an 8-bit load.
    CHECK(text.find("        LOAD16U R1, [R7 + 32]\n        LOAD8U R2, [R7 + 34]\n"
                    "        SHL R2, R2, #16\n        OR R1, R1, R2\n") !=
          std::string::npos);
    // Seven call-result store splits R1 into a 16-bit store and byte 2 via R2.
    CHECK(text.find("        STORE [R7 + 43], R0\n        STORE16 [R7 + 47], R1\n"
                    "        MOV R2, R1\n        SHR R2, R2, #16\n"
                    "        STORE8 [R7 + 49], R2\n") != std::string::npos);
    // Three prologue and return load use the same composition in one register.
    CHECK(text.find("        STORE16 [R7 + 8], R0\n        MOV R4, R0\n"
                    "        SHR R4, R4, #16\n        STORE8 [R7 + 10], R4\n") !=
          std::string::npos);
    CHECK(text.find("        LOAD16U R0, [R7 + 20]\n        LOAD8U R2, [R7 + 22]\n"
                    "        SHL R2, R2, #16\n        OR R0, R0, R2\n") !=
          std::string::npos);
    // No 4-byte word reaches byte 4 of a Seven register-class move.
    CHECK(text.find("        STORE [R7 + 47], R1\n") == std::string::npos);
}

TEST_CASE("KR32 phi aggregate copies keep a 10-byte struct's tail inside the destination slot") {
    krc::ir::Module module(krc::target::TargetId::Kr32);
    const auto i16 = module.types().int_type(16);
    const auto record = module.types().struct_type(
        "Ten", {i16, i16, i16, i16, i16}, {"a", "b", "c", "d", "e"});
    const auto record_pointer = module.types().pointer_type(record);
    auto* function = module.add_function(
        "pick",
        module.types().function_type(
            module.types().void_type(),
            {i16, record_pointer, record_pointer, record_pointer}),
        krc::ir::Linkage::External);
    auto* flag = function->add_parameter(i16, "flag");
    auto* left = function->add_parameter(record_pointer, "left");
    auto* right = function->add_parameter(record_pointer, "right");
    auto* out = function->add_parameter(record_pointer, "out");
    auto* entry = function->add_block("entry");
    auto* take_left = function->add_block("take.left");
    auto* take_right = function->add_block("take.right");
    auto* join = function->add_block("join");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* condition =
        builder.create_icmp(krc::ir::ICmpPredicate::Ne, flag,
                            module.constant_int(i16, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);
    builder.set_insert_point(take_left);
    auto* left_value = builder.create_load(record, left, false, 0, "left.value");
    builder.create_br(join);
    builder.set_insert_point(take_right);
    auto* right_value = builder.create_load(record, right, false, 0, "right.value");
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* result = builder.create_phi(record, "result");
    result->incoming.push_back({left_value, take_left});
    result->incoming.push_back({right_value, take_right});
    builder.create_store(result, out);
    builder.create_ret();

    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    krc::backend::Kr32Backend backend(module, profile);
    std::string assembly_error;
    const auto assembly = backend.emit(assembly_error);
    REQUIRE_MESSAGE(assembly, assembly_error);
    CHECK(assembly_error.empty());
    const auto text = *assembly;

    // Each arm's struct load writes its 2-byte tail to a frame slot, and each
    // phi copy then moves that tail frame-to-frame: four 16-bit frame stores in
    // all. The old word copies wrote four bytes at offset 8 into both slots and
    // corrupted the slot after the phi destination.
    CHECK(occurrences_of(text, "STORE16 [R7 + ") == 4u);
    CHECK(occurrences_of(text, "LOAD16U R0, [R1 + 8]") == 2u);
    CHECK(occurrences_of(text, "STORE16 [R1 + 8], R0") == 1u);
    CHECK(occurrences_of(text, "LOAD R0, [R1 + 8]") == 0u);
    CHECK(occurrences_of(text, "STORE [R1 + 8], R0") == 0u);
}


TEST_CASE("sizeof does not emit or evaluate its operand") {
    const auto func = generate_cxx(R"SRC(
int g() { return 1; }
int f() { return (int)sizeof(g); }
)SRC");
    CHECK(func.had_errors);
    CHECK(func.verifier_error.empty());
    CHECK(func.diagnostic_text.find("sizeof") != std::string::npos);
    if (func.module) {
        std::ostringstream out;
        krc::ir::print_module(*func.module, out);
        const auto text = out.str();
        CHECK(text.find("function.ptr") == std::string::npos);
        CHECK(text.find("bitcast") == std::string::npos);
    }

    const auto side_effect = generate_cxx(R"SRC(
int side(int* counter) { *counter = *counter + 1; return *counter; }
int f() { int counter = 0; int measured = (int)sizeof(side(&counter)); return counter * 10 + measured; }
)SRC");
    REQUIRE(side_effect.module);
    CHECK_FALSE(side_effect.had_errors);
    CHECK(side_effect.verifier_error.empty());
    CHECK(count_calls(*side_effect.module, "f", "side") == 0);
    std::ostringstream out;
    krc::ir::print_module(*side_effect.module, out);
    CHECK(out.str().find("store i32 4") != std::string::npos);
}

TEST_CASE("alignof a global variable reports the pointee alignment, not one") {
    const auto generated = generate_cxx(R"SRC(
double global_double;
struct Aligned { double d; int x; };
Aligned global_record;
int f() {
    return (int)alignof(global_double) * 10 + (int)alignof(global_record);
}
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("mul i32 8, 10") != std::string::npos);
    CHECK(text.find("add i32 %arith, 8") != std::string::npos);
}

TEST_CASE("switch labels are collected through nested blocks and conditionals") {
    const auto nested_block = generate_cxx(R"SRC(
int f(int x) {
    switch (x) {
    {
    case 1:
        return 10;
    }
    case 2:
        return 20;
    }
    return 30;
}
)SRC");
    REQUIRE(nested_block.module);
    CHECK_FALSE(nested_block.had_errors);
    CHECK(nested_block.verifier_error.empty());
    {
        std::ostringstream out;
        krc::ir::print_module(*nested_block.module, out);
        const auto text = out.str();
        CHECK(text.find("ret i32 10") != std::string::npos);
        CHECK(text.find("ret i32 20") != std::string::npos);
        CHECK(text.find("switch.compare") != std::string::npos);
    }

    const auto nested_if = generate_cxx(R"SRC(
int f(int x) {
    switch (x) {
    case 1:
        if (x > 0) {
        case 2:
            return 22;
        }
        return 11;
    default:
        return 33;
    }
}
)SRC");
    REQUIRE(nested_if.module);
    CHECK_FALSE(nested_if.had_errors);
    CHECK(nested_if.verifier_error.empty());
    {
        std::ostringstream out;
        krc::ir::print_module(*nested_if.module, out);
        const auto text = out.str();
        CHECK(text.find("ret i32 22") != std::string::npos);
        CHECK(text.find("ret i32 11") != std::string::npos);
        CHECK(text.find("ret i32 33") != std::string::npos);
        CHECK(text.find("switch.compare") != std::string::npos);
    }

    const auto dead_conditional = generate_cxx(R"SRC(
int f(int x) {
    switch (x) {
    case 1:
        return 1;
    if (x > 5) {
    case 2:
        return 2;
    }
    }
    return 3;
}
)SRC");
    REQUIRE(dead_conditional.module);
    CHECK_FALSE(dead_conditional.had_errors);
    CHECK(dead_conditional.verifier_error.empty());
    {
        std::ostringstream out;
        krc::ir::print_module(*dead_conditional.module, out);
        const auto text = out.str();
        CHECK(text.find("ret i32 2") != std::string::npos);
        CHECK(text.find("ret i32 3") != std::string::npos);
    }
}

TEST_CASE("std::swap uses record move operations and skips a self swap") {
    const auto generated = generate_cxx(R"SRC(
struct Tracked {
    int value;
    Tracked() : value(0) {}
    Tracked(Tracked&& other) : value(other.value + 10) { other.value = 0; }
    Tracked& operator=(Tracked&& other) { value = other.value + 1; other.value = 0; return *this; }
};
struct Pair { int a; int b; };
int destroyed = 0;
struct WithDtor {
    int value;
    WithDtor() : value(0) {}
    ~WithDtor() { destroyed = destroyed + 1; }
};
int dtor_swap() { WithDtor a; a.value = 1; WithDtor b; b.value = 2; std::swap(a, b); return destroyed * 100 + a.value; }
int moved() { Tracked a; a.value = 1; Tracked b; b.value = 2; std::swap(a, b); return a.value * 100 + b.value; }
int tracked_self() { Tracked a; a.value = 5; std::swap(a, a); return a.value; }
int pair_swap() { Pair x; x.a = 1; x.b = 2; Pair y; y.a = 3; y.b = 4; std::swap(x, y); return x.a * 10 + x.b; }
int pair_self() { Pair x; x.a = 1; x.b = 2; std::swap(x, x); return x.a * 10 + x.b; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    // The tracked swap must go through the move constructor and move
    // assignment, not copy the record's bytes; the self swap must not run them.
    CHECK(text.find("swap.temp") != std::string::npos);
    CHECK(text.find("Tracked_ctor_1_rvalue") != std::string::npos);
    CHECK(text.find("Tracked_op_eq_rvalue") != std::string::npos);
    CHECK(count_calls(*generated.module, "moved", "Tracked_op_eq_rvalue") >= 2);
    CHECK(count_calls(*generated.module, "tracked_self", "Tracked_op_eq_rvalue") == 0);
    CHECK(count_calls(*generated.module, "tracked_self", "Tracked_ctor_1_rvalue") == 0);
    CHECK(text.find("pair_swap") != std::string::npos);
    // The swap temporary is destroyed on the path that constructed it.
    CHECK(text.find("__krc_member_dtor_WithDtor(ptr<%WithDtor> %swap.temp)") !=
          std::string::npos);
    // Two distinct expressions naming the same object are guarded at run time.
    CHECK(text.find("swap.same = icmp eq ptr<%Pair>") != std::string::npos);
}

TEST_CASE("std::swap diagnoses operands of different types") {
    const auto generated = generate_cxx(R"SRC(
int f() { int x = 1; double y = 2.0; std::swap(x, y); return x; }
)SRC");
    CHECK(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(generated.diagnostic_text.find("std::swap") != std::string::npos);
}

TEST_CASE("untraceable global initializers are diagnosed instead of silently zeroed") {
    const auto record = generate_cxx(R"SRC(
struct S { int x; };
S s = 5;
int f() { return s.x; }
)SRC");
    CHECK(record.had_errors);
    CHECK(record.verifier_error.empty());
    CHECK(record.diagnostic_text.find("global initializer") != std::string::npos);
    CHECK(record.diagnostic_text.find("IntegerLiteral") != std::string::npos);

    const auto pointer = generate_cxx(R"SRC(
int* p = 5;
int f() { return p != 0; }
)SRC");
    REQUIRE(pointer.module);
    CHECK_FALSE(pointer.had_errors);
    CHECK(pointer.verifier_error.empty());
    std::ostringstream out;
    krc::ir::print_module(*pointer.module, out);
    CHECK(out.str().find("inttoptr") != std::string::npos);
}

TEST_CASE("A reference cast to a record is a record value in value contexts") {
    const auto generated = generate_cxx(R"SRC(
struct Flag { int value; operator bool() const { return value != 0; } };
struct Item { int value; };
int take(Item item) { return item.value; }
int cond() { Flag flag; flag.value = 1; return static_cast<Flag&>(flag) ? 1 : 0; }
int logical() { Flag flag; flag.value = 0; return static_cast<Flag&>(flag) && 1; }
int passed() { Item item; item.value = 7; return take(static_cast<Item&>(item)); }
Item returned() { Item item; item.value = 5; return static_cast<Item&&>(item); }
int assigned() { Item item; item.value = 1; static_cast<Item&>(item).value = 9; return item.value; }
)SRC");
    REQUIRE(generated.module);
    CHECK_FALSE(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(count_calls(*generated.module, "cond", "Flag_op_bool") == 1);
    CHECK(count_calls(*generated.module, "logical", "Flag_op_bool") == 1);
    CHECK(count_calls(*generated.module, "passed", "take") == 1);
    std::ostringstream out;
    krc::ir::print_module(*generated.module, out);
    const auto text = out.str();
    CHECK(text.find("icmp ne ptr<%Flag>") == std::string::npos);
    CHECK(text.find("ret %Item %") != std::string::npos);
}

TEST_CASE("switch diagnoses duplicate case values and multiple default labels") {
    const auto duplicate = generate_cxx(R"SRC(
int f(int x) {
    switch (x) {
    case 1: return 1;
    case 1: return 2;
    }
    return 0;
}
)SRC");
    CHECK(duplicate.had_errors);
    CHECK(duplicate.verifier_error.empty());
    CHECK(duplicate.diagnostic_text.find("duplicate case") != std::string::npos);

    const auto multiple_default = generate_cxx(R"SRC(
int f(int x) {
    switch (x) {
    default: return 1;
    case 2: return 2;
    default: return 3;
    }
    return 0;
}
)SRC");
    CHECK(multiple_default.had_errors);
    CHECK(multiple_default.verifier_error.empty());
    CHECK(multiple_default.diagnostic_text.find("multiple default") !=
          std::string::npos);
}

TEST_CASE("An unhandled promotion pair is diagnosed instead of silently stored") {
    const auto generated = generate_cxx(R"SRC(
struct S { int x; };
int f() { S s; s.x = 1; int x = s; return x; }
)SRC");
    CHECK(generated.had_errors);
    CHECK(generated.verifier_error.empty());
    CHECK(generated.diagnostic_text.find("cannot convert") != std::string::npos);
    CHECK(generated.diagnostic_text.find("%S") != std::string::npos);
    CHECK(generated.diagnostic_text.find("i32") != std::string::npos);
}
