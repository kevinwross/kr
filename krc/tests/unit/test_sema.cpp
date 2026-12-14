#include <string>
#include <utility>

#include "doctest.h"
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
using krc::frontend::TypeKind;

namespace {

struct Analyzed {
    bool had_errors = false;
    std::size_t warnings = 0;
};

Analyzed analyze(std::string source, krc::target::TargetId target = krc::target::TargetId::Kr32) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.c", std::move(source));
    const auto& profile = krc::target::get_target(target);
    Preprocessor preprocessor(sources, diagnostics, profile);
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources);
    auto ast = parser.parse_translation_unit();
    if (ast && !parser.had_error()) {
        Sema sema(diagnostics, profile);
        sema.analyze(*ast);
    }
    return Analyzed{diagnostics.has_errors(), diagnostics.warning_count()};
}

}  // namespace

namespace {

Analyzed analyze_cpp(std::string source) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.cpp", std::move(source));
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    Preprocessor preprocessor(sources, diagnostics, profile);
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources, true);
    auto ast = parser.parse_translation_unit();
    if (ast && !parser.had_error()) {
        Sema sema(diagnostics, profile, true);
        sema.analyze(*ast);
    }
    return Analyzed{diagnostics.has_errors(), diagnostics.warning_count()};
}

}  // namespace

TEST_CASE("Sema accepts function calls and local variables") {
    const auto result = analyze(R"SRC(
int add(int a, int b) { return a + b; }
int main(void) {
    int value = add(1, 2);
    return value;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema rejects an undeclared identifier") {
    const auto result = analyze("int main(void) { return missing; }\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema rejects a duplicate local declaration") {
    const auto result = analyze("int main(void) { int value; int value; return 0; }\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema resolves struct members") {
    const auto result = analyze(R"SRC(
struct Point { int x; int y; };
int main(void) {
    struct Point point;
    point.x = 1;
    return point.y;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema rejects an unknown struct member") {
    const auto result = analyze(R"SRC(
struct Point { int x; };
int main(void) {
    struct Point point;
    return point.z;
}
)SRC");
    CHECK(result.had_errors);
}

TEST_CASE("Sema checks function argument counts") {
    const auto too_few = analyze("int f(int value); int main(void) { return f(); }\n");
    CHECK(too_few.had_errors);

    const auto too_many = analyze("int f(int value); int main(void) { return f(1, 2); }\n");
    CHECK(too_many.had_errors);
}

TEST_CASE("Sema accepts arrays and pointer arithmetic") {
    const auto result = analyze(R"SRC(
int main(void) {
    int values[3];
    int *pointer = values;
    pointer[0] = 1;
    return *pointer;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema resolves enum constants and sizeof types") {
    const auto result = analyze(R"SRC(
struct Pair { char tag; int value; };
_Static_assert(sizeof(struct Pair) == 8, "pair layout");
enum Color { Red, Green = 3 };
int main(void) {
    return Green;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema accepts __func__, __builtin_offsetof, and _Generic") {
    const auto result = analyze(R"SRC(
struct Aligned { char tag; int value; };
int main(void) {
    int value = _Generic(1, int: 4, default: 0);
    (void)__func__;
    return value + (int)__builtin_offsetof(struct Aligned, value);
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema computes struct layout, bit-fields, and offsetof") {
    const auto result = analyze(R"SRC(
struct Pair { char tag; int value; };
struct Bits { unsigned a : 1; unsigned b : 3; unsigned c : 28; };
_Static_assert(sizeof(struct Pair) == 8, "pair layout");
_Static_assert(__builtin_offsetof(struct Pair, value) == 4, "pair offset");
_Static_assert(sizeof(struct Bits) == 4, "bits layout");
_Static_assert(sizeof(int) == 4);
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema honors _Alignas in member layout") {
    const auto result = analyze(R"SRC(
struct Aligned { char tag; _Alignas(16) int value; };
_Static_assert(sizeof(struct Aligned) == 32, "aligned size");
_Static_assert(__builtin_offsetof(struct Aligned, value) == 16, "aligned offset");
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema rejects a failing static assertion") {
    const auto result = analyze("_Static_assert(sizeof(int) == 2, \"wrong width\");\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema rejects K&R function definitions") {
    const auto result = analyze("int f(a) { return a; }\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema rejects unsupported C11 features") {
    CHECK(analyze("_Complex double value;\n").had_errors);
    CHECK(analyze("_Imaginary double value;\n").had_errors);
    CHECK(analyze("int f(int n) { int values[n]; return 0; }\n").had_errors);
    CHECK(analyze("void main(void) { }\n").had_errors);
    CHECK(analyze("int main(void) { typeof(1) value; return 0; }\n").had_errors);
}

TEST_CASE("Sema accepts _Atomic on KR32 and rejects it where atomics are unavailable") {
    CHECK_FALSE(analyze("_Atomic int value;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic(int) value;\n").had_errors);
    CHECK_FALSE(analyze("int * _Atomic pointer;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic int *pointer;\n").had_errors);
    CHECK_FALSE(analyze("struct Cell { _Atomic int value; };\n").had_errors);

    // Atomics are a KR32 capability; the other profiles keep rejecting them.
    CHECK(analyze("_Atomic int value;\n", krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze("_Atomic int value;\n", krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze("int f(int *p) { return __atomic_load_n(p, 0); }\n",
                  krc::target::TargetId::Kr232)
              .had_errors);

    // Only a 1-, 2- or 4-byte integer or pointer pointee is representable.
    CHECK(analyze("_Atomic long long value;\n").had_errors);
    CHECK(analyze("_Atomic double value;\n").had_errors);
    CHECK(analyze("struct S { int x; }; _Atomic struct S value;\n").had_errors);
    CHECK(analyze("int f(long long *p) { return __atomic_load_n(p, 0); }\n").had_errors);
}

TEST_CASE("Sema types the atomic and target builtins") {
    const auto result = analyze(R"SRC(
_Static_assert(__atomic_always_lock_free(sizeof(int), 0), "int atomic is lock-free");
_Static_assert(!__atomic_always_lock_free(sizeof(long long), 0), "64-bit is not");
int f(int *p, int *q) {
    int value = 0;
    int expected = 0;
    int result = __atomic_load_n(p, 0);
    __atomic_store_n(p, result, 0);
    result = __atomic_exchange_n(p, 1, 0);
    result = __atomic_fetch_add(p, 1, 0);
    result = __atomic_add_fetch(p, 1, 0);
    result = __atomic_fetch_sub(p, 1, 0);
    result = __atomic_sub_fetch(p, 1, 0);
    result = __atomic_fetch_and(p, 3, 0);
    result = __atomic_fetch_or(p, 3, 0);
    result = __atomic_fetch_xor(p, 3, 0);
    result = __atomic_fetch_nand(p, 3, 0);
    result = __atomic_nand_fetch(p, 3, 0);
    if (__atomic_compare_exchange_n(p, &expected, 2, 0, 0, 0)) result = 1;
    __atomic_load(p, &value, 0);
    __atomic_store(p, &value, 0);
    __atomic_exchange(p, &value, &expected, 0);
    if (__atomic_compare_exchange(p, &expected, &value, 0, 0, 0)) result = 1;
    __atomic_thread_fence(0);
    __atomic_signal_fence(0);
    __atomic_clear((unsigned char *)p, 0);
    if (__atomic_test_and_set((unsigned char *)p, 0)) result = 1;
    if (__atomic_is_lock_free(sizeof(int), p)) result = 1;
    int old = __builtin_ll(p);
    if (__builtin_sc(p, old + 1)) __builtin_fence();
    result = __builtin_kr32_syscall(44, 0, 0, 0);
    return result + *q;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema rejects malformed atomic and syscall builtins") {
    // The syscall vector must be a compile-time constant in range.
    CHECK(analyze("int f(int v) { return __builtin_kr32_syscall(v, 0, 0, 0); }\n").had_errors);
    CHECK(analyze("int f(void) { return __builtin_kr32_syscall(256, 0, 0, 0); }\n").had_errors);
    // LL/SC are word operations.
    CHECK(analyze("int f(char *p) { return __builtin_ll(p); }\n").had_errors);
    // A value argument must be convertible to the atomic object.
    CHECK(analyze("int f(int *p) { __atomic_store_n(p, p, 0); return 0; }\n").had_errors);
}

TEST_CASE("Sema rejects implicit function declarations on KR32") {
    const auto result = analyze("int main(void) { return puts(\"hello\"); }\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema rejects a goto that enters an unentered scope") {
    // In C++ a jump into the scope of a variable skips its initialisation (and,
    // for a class type, its construction), so the transfer is ill-formed and
    // IRGen cannot model it.
    const auto result = analyze_cpp(R"SRC(
struct Guard { ~Guard() {} };
int main() {
    goto inside;
    {
        Guard guard;
    inside:
        return 1;
    }
}
)SRC");
    CHECK(result.had_errors);
}

TEST_CASE("Sema accepts a goto that leaves a scope") {
    // Leaving a scope is the modelled transfer: the jump is legal and IRGen
    // runs the destructors of the scopes it exits.
    const auto result = analyze_cpp(R"SRC(
struct Guard { ~Guard() {} };
int main() {
    int value = 0;
    {
        Guard guard;
        goto after;
    }
after:
    return value;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema rejects a goto into a catch handler") {
    const auto result = analyze_cpp(R"SRC(
struct Error { int code; };
int main() {
    goto handler;
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (Error& caught) {
    handler:
        return caught.code;
    }
}
)SRC");
    CHECK(result.had_errors);
}

TEST_CASE("A declared noexcept function type carries the contract") {
    // The exception specification belongs to the function type, so a pointer
    // whose element is a `noexcept` function declares a non-throwing contract
    // (ADR 0068 amendment 2026-12-01). `noexcept(false)` and an unannotated
    // declaration are potentially throwing.
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.cpp", R"SRC(
typedef void (*Hook)();
typedef void (*NoThrowHook)() noexcept;
typedef void (*OptOutHook)() noexcept(false);
typedef int (*ReturningHook)() noexcept;
void plain() noexcept;
struct Handler {
    void throwing();
    void quiet() const noexcept;
};
)SRC");
    const auto& profile = krc::target::get_target(krc::target::TargetId::Kr32);
    Preprocessor preprocessor(sources, diagnostics, profile);
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources, true);
    auto ast = parser.parse_translation_unit();
    REQUIRE(ast);
    REQUIRE_FALSE(parser.had_error());
    Sema sema(diagnostics, profile, true);
    sema.analyze(*ast);
    REQUIRE_FALSE(diagnostics.has_errors());

    const auto function_pointer_flag = [&](std::string_view name) {
        const auto symbol = sema.global_symbol(name);
        REQUIRE(symbol.has_value());
        REQUIRE(symbol->type);
        REQUIRE(symbol->type->kind == TypeKind::Pointer);
        REQUIRE(symbol->type->element);
        REQUIRE(symbol->type->element->kind == TypeKind::Function);
        return symbol->type->element->is_noexcept;
    };
    CHECK_FALSE(function_pointer_flag("Hook"));
    CHECK(function_pointer_flag("NoThrowHook"));
    CHECK_FALSE(function_pointer_flag("OptOutHook"));
    CHECK(function_pointer_flag("ReturningHook"));

    // A function declaration's own type carries it too, which is what a cast
    // call reads when it converts the function's address to a pointer type.
    const auto plain = sema.global_symbol("plain");
    REQUIRE(plain.has_value());
    REQUIRE(plain->type);
    REQUIRE(plain->type->kind == TypeKind::Function);
    CHECK(plain->type->is_noexcept);

    // A member function's declared type is part of the record's metadata.
    const auto handler = sema.type_named("Handler");
    REQUIRE(handler);
    REQUIRE(handler->kind == TypeKind::Record);
    REQUIRE(handler->record);
    for (const auto& method : handler->record->methods) {
        REQUIRE(method.type);
        REQUIRE(method.type->kind == TypeKind::Function);
        CHECK(method.type->is_noexcept == (method.name == "quiet"));
    }
}
