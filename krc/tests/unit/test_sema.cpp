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
    // 8-byte integers use the runtime lock path, and 4/8-byte floats are
    // represented as bit patterns on that path (4-byte float stays lock-free).
    CHECK_FALSE(analyze("_Atomic long long value;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic unsigned long long value;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic float value;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic double value;\n").had_errors);
    CHECK_FALSE(analyze("_Atomic long double value;\n").had_errors);

    // Atomics are a KR32 capability; the other profiles keep rejecting them.
    CHECK(analyze("_Atomic int value;\n", krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze("_Atomic int value;\n", krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze("int f(int *p) { return __atomic_load_n(p, 0); }\n",
                  krc::target::TargetId::Kr232)
              .had_errors);

    // A trivially copyable struct or union is an atomic byte image. A record
    // with a user-declared special member is not trivially copyable and is
    // rejected, as is an arithmetic fetch on an aggregate, and a bitwise fetch
    // on a floating type.
    CHECK_FALSE(analyze("struct S { int x; }; _Atomic struct S value;\n").had_errors);
    CHECK_FALSE(analyze("union U { int x; unsigned char b[4]; }; _Atomic union U value;\n")
                    .had_errors);
    CHECK_FALSE(analyze("struct Big { int a; int b; int c; }; _Atomic struct Big value;\n")
                    .had_errors);
    CHECK(analyze("struct S { int x; }; int f(struct S *p) { return __atomic_fetch_add(p, 1, 0); }\n")
              .had_errors);
    CHECK(analyze("struct S { int x; }; int f(struct S *p) { return __atomic_fetch_and(p, 1, 0); }\n")
              .had_errors);
    CHECK(analyze("int f(double *p) { return __atomic_fetch_and(p, 1, 0); }\n").had_errors);
    CHECK_FALSE(
        analyze("int f(long long *p) { return __atomic_load_n(p, 0); }\n").had_errors);
    // In C++ the trivial-copyability rules ignore converting members: a
    // constructor from another record and an `operator=(int)` leave the
    // implicit copy operations trivial. A user-provided same-record copy/move
    // constructor or assignment is non-trivial; a defaulted or deleted one is
    // not (a deleted copy constructor leaves the implicit copy assignment
    // trivial), and a defaulted destructor is trivial while a user-provided or
    // deleted one is not.
    CHECK_FALSE(analyze_cpp("struct Pair { int a; int b; }; _Atomic struct Pair value;\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("struct Other { int v; }; struct C { int v; C(const Other& o) : v(o.v) {} C& operator=(int x) { v = x; return *this; } }; _Atomic struct C value;\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("struct C { int v; C(const C&) = default; C& operator=(const C&) = default; }; _Atomic struct C value;\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("struct C { int v; C(const C&) = delete; }; _Atomic struct C value;\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("struct C { int v; ~C() = default; }; _Atomic struct C value;\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("struct C { int v; C& operator=(const C&) = delete; }; _Atomic struct C value;\n")
                    .had_errors);
    CHECK(analyze_cpp("struct C { int v; C(const C&) {} }; _Atomic struct C value;\n").had_errors);
    CHECK(analyze_cpp("struct C { int v; C(const C&, int = 0) {} }; _Atomic struct C value;\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int v; C(C&&) {} }; _Atomic struct C value;\n").had_errors);
    CHECK(analyze_cpp("struct C { int v; C& operator=(const C&) { return *this; } }; _Atomic struct C value;\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int v; C& operator=(C&&) { return *this; } }; _Atomic struct C value;\n")
              .had_errors);
    CHECK(analyze_cpp("struct N { int a; ~N() {} }; _Atomic struct N value;\n").had_errors);
    CHECK(analyze_cpp("struct N { int a; ~N() = delete; }; _Atomic struct N value;\n").had_errors);
    CHECK(analyze_cpp("struct N { int a; N(const N&) {} }; struct B : N {}; _Atomic struct B value;\n")
              .had_errors);
    CHECK(analyze_cpp("struct N { int a; ~N() {} }; struct W { N items[2][2]; }; _Atomic struct W value;\n")
              .had_errors);
    CHECK(analyze_cpp("template <typename T> struct Box { T value; Box(const Box&) {} }; _Atomic Box<int> value;\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("template <typename T> struct Box { T value; Box(const Box&) = delete; }; _Atomic Box<int> value;\n")
                    .had_errors);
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

TEST_CASE("Sema types wide and floating atomic builtins") {
    const auto result = analyze(R"SRC(
_Static_assert(!__atomic_always_lock_free(sizeof(long long), 0), "64-bit is locked");
_Static_assert(__atomic_always_lock_free(sizeof(int), 0), "int is lock-free");
int f(long long *p, double *dp, float *fp) {
    long long lr = __atomic_load_n(p, 0);
    __atomic_store_n(p, lr, 0);
    lr = __atomic_exchange_n(p, 7, 0);
    lr = __atomic_fetch_add(p, 1, 0);
    lr = __atomic_add_fetch(p, 1, 0);
    lr = __atomic_fetch_and(p, 3, 0);
    lr = __atomic_fetch_nand(p, 3, 0);
    long long lvalue = 0, lsource = 0, ldestination = 0;
    __atomic_load(p, &ldestination, 0);
    __atomic_store(p, &lsource, 0);
    __atomic_exchange(p, &lsource, &ldestination, 0);
    if (__atomic_compare_exchange_n(p, &lvalue, 2, 0, 0, 0)) lr = 1;
    if (__atomic_compare_exchange(p, &lvalue, &lsource, 0, 0, 0)) lr = 1;
    double dr = __atomic_load_n(dp, 0);
    __atomic_store_n(dp, dr, 0);
    dr = __atomic_exchange_n(dp, 2.5, 0);
    dr = __atomic_fetch_add(dp, 1.5, 0);
    dr = __atomic_sub_fetch(dp, 0.5, 0);
    double dvalue = 0.0, dsource = 0.0, ddestination = 0.0;
    __atomic_load(dp, &ddestination, 0);
    __atomic_store(dp, &dsource, 0);
    __atomic_exchange(dp, &dsource, &ddestination, 0);
    if (__atomic_compare_exchange_n(dp, &dvalue, 3.5, 0, 0, 0)) dr = 1.0;
    float fr = __atomic_load_n(fp, 0);
    __atomic_store_n(fp, fr, 0);
    fr = __atomic_exchange_n(fp, 1.5f, 0);
    fr = __atomic_fetch_add(fp, 0.5f, 0);
    float fvalue = 0.0f;
    if (__atomic_compare_exchange_n(fp, &fvalue, 2.5f, 0, 0, 0)) fr = 1.0f;
    return (int)(lr + dr + fr);
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Template arguments bind pointer types") {
    const auto result = analyze_cpp(R"SRC(
template <typename T> struct Box { T value; };
Box<int*> pointer_box;
Box<int> int_box;
template <typename T> struct Wrap { Box<T*> inner; };
Wrap<int> wrapped;
typedef int* intptr;
Box<intptr> typedef_box;
int use() {
    int value = 0;
    pointer_box.value = &value;
    wrapped.inner.value = &value;
    typedef_box.value = &value;
    return *pointer_box.value + *wrapped.inner.value + *typedef_box.value;
}
)SRC");
    CHECK_FALSE(result.had_errors);
    // If `int*` bound as `int`, dereferencing the member would not typecheck.
    CHECK(analyze_cpp("template <typename T> struct Box { T value; }; "
                      "Box<int> box; int use() { return *box.value; }\n")
              .had_errors);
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

TEST_CASE("Sema folds floating constants in C integer constant expressions") {
    const auto result = analyze(R"SRC(
_Static_assert((_Bool)0.0 == 0, "bool of +0.0");
_Static_assert((_Bool)-0.0 == 0, "bool of -0.0");
_Static_assert((_Bool)1.5 == 1, "bool of a nonzero");
_Static_assert((int)1.5 == 1, "truncate toward zero");
_Static_assert((int)-1.5 == -1, "truncate a negative value");
_Static_assert((int)(1.5 + 2.25) == 3, "int of a float sum");
_Static_assert(1.5 < 2.5 && 0.0 == -0.0, "float comparisons");
_Static_assert(0.1 + 0.2 != 0.3, "binary64 arithmetic");
_Static_assert((double)1 / 2 == 0.5, "a cast to double makes division floating");
_Static_assert((_Bool)1e400, "an out-of-range literal is an infinity");
_Static_assert(!(_Bool)(0.0 / 0.25), "a zero float quotient");
enum FloatConstants { FloatFalse = (_Bool)0.0, FloatTruncated = (int)2.5 };
_Static_assert(FloatFalse == 0 && FloatTruncated == 2, "enum constants");
char float_bound[(_Bool)0.0 == 0 ? 1 : 2];
_Static_assert(sizeof(float_bound) == 1, "array bound");
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema keeps non-integer and non-constant floating C assertions rejected") {
    CHECK(analyze("_Static_assert(0.5, \"not an integer\");\n").had_errors);
    CHECK(analyze("double runtime = 1.0;\n"
                  "_Static_assert((_Bool)runtime, \"not constant\");\n")
              .had_errors);
    CHECK(analyze("double runtime_call(void);\n"
                  "_Static_assert((_Bool)runtime_call(), \"not constant\");\n")
              .had_errors);
    CHECK(analyze("_Static_assert((_Bool)(1.0 / 0.0), \"division by zero\");\n")
              .had_errors);
    CHECK(analyze("_Static_assert((_Bool)(0.0 / 0.0), \"zero over zero\");\n")
              .had_errors);
    CHECK(analyze("_Static_assert((_Bool)(1e400 - 1e400), \"NaN arithmetic\");\n")
              .had_errors);
    CHECK(analyze("_Static_assert((int)1e400 == 0, \"out-of-range conversion\");\n")
              .had_errors);
    CHECK(analyze("_Static_assert((_Bool)1.5 == 0, \"failed assertion\");\n")
              .had_errors);
}

TEST_CASE("Sema folds floating constants in C++ constant expressions") {
    const auto result = analyze_cpp(R"SRC(
static_assert((bool)0.0 == false, "bool of +0.0");
static_assert((bool)1.5, "bool of a nonzero");
static_assert(0.5, "a nonzero floating condition is valid in C++");
static_assert(1.5 + 2.5 == 4.0, "float arithmetic");
static_assert(1e400 > 0, "an out-of-range literal is an infinity");
static_assert((bool)(1.0 / 0.25), "float division");
static_assert(!(bool)(0.0 / 0.25), "zero float quotient");
int choose() {
    if constexpr (0.5) { return 1; }
    if constexpr (0.0) { return 2; }
    return 3;
}
int discard_float_branch() {
    if constexpr (0.0) {
        static_assert(false, "a discarded float branch is not analysed");
    }
    return 1;
}
constexpr int constexpr_float_condition() {
    if (0.5) { return 7; }
    return 0;
}
static_assert(constexpr_float_condition() == 7, "constexpr body float condition");
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema keeps non-constant floating C++ assertions rejected") {
    CHECK(analyze_cpp("static_assert((bool)(1.0 / 0.0), \"division by zero\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert((bool)(0.0 / 0.0), \"zero over zero\");\n")
              .had_errors);
    CHECK(analyze_cpp(
              "static_assert((bool)(1e400 - 1e400), \"NaN arithmetic\");\n")
              .had_errors);
    CHECK(analyze_cpp("double runtime = 1.0;\n"
                      "static_assert((bool)runtime, \"not constant\");\n")
              .had_errors);
    CHECK(analyze_cpp("double runtime_call();\n"
                      "static_assert((bool)runtime_call(), \"not constant\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert((bool)1.5 == false, \"failed assertion\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert((int)1e400 == 0, \"out-of-range conversion\");\n")
              .had_errors);
}

TEST_CASE("Sema accepts C++ functional casts of scalar type names") {
    const auto result = analyze_cpp(R"SRC(
typedef unsigned long word_t;
typedef double real_t;
typedef bool truth_t;
using alias_word = unsigned long;
static_assert(word_t(3) == 3ul, "word typedef functional cast");
static_assert(real_t(2) == 2.0, "real typedef functional cast");
static_assert(truth_t(256), "bool typedef functional cast");
static_assert(alias_word(5) == 5ul, "using-alias functional cast");
static_assert(bool(256), "bool 256");
static_assert(!bool(0), "bool 0");
static_assert(bool(0.0) == false, "bool 0.0");
static_assert(bool(0.5), "bool fraction");
static_assert(bool((int *)0) == false, "bool null pointer");
static_assert(int(2.9) == 2, "int truncation");
static_assert(int(-2.9) == -2, "negative int truncation");
static_assert(double(1) == 1.0, "double");
static_assert(float(1.5f) == 1.5f, "float");
static_assert(char(65) == 'A', "char");
static_assert(short(3) == 3, "short");
static_assert(long(4) == 4, "long");
static_assert(signed(-1) == -1, "signed");
static_assert(unsigned(0) == 0u, "unsigned");
static_assert(bool() == false, "value-initialised bool");
static_assert(int() == 0, "value-initialised int");
static_assert(double() == 0.0, "value-initialised double");
static_assert(sizeof(bool(256)) == 1, "sizeof of a functional cast");
static_assert(sizeof(int(2.5)) == sizeof(int), "sizeof of an int functional cast");
int convert(int value) {
    int truncated = int(value);
    bool flag = bool(value);
    double real = double(value);
    return truncated + (flag ? 1 : 0) + int(real);
}
int main() {
    int value = 256;
    bool converted = bool(value);
    int truncated = int(3.9);
    double real = double(2);
    if (converted) { return truncated + int(real); }
    return 0;
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema parses a parenthesised functional cast in an expression") {
    const auto result = analyze_cpp(R"SRC(
static_assert(sizeof(char(*((int *)0))) == 1,
              "a dereference is a functional-cast operand, not a declarator");
static_assert(sizeof(int (*)(int)) == sizeof(void (*)(int)),
              "a function-pointer declarator is still a C-style cast");
int pick(int value) {
    return (bool(value) ? 5 : 6) + (int(value) == 0 ? 1 : 0);
}
int dereference_bool(int *value) {
    return (bool(*value) ? 1 : 0);
}
)SRC");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("Sema keeps invalid functional-cast syntax rejected") {
    // A scalar functional cast takes one expression, not a comma list.
    CHECK(analyze_cpp("int f(int a, int b) { return bool(a, b); }\n").had_errors);
    // Multi-word type spellings are not functional-cast syntax.
    CHECK(analyze_cpp("int f(int x) { return unsigned long(x); }\n").had_errors);
    CHECK(analyze_cpp("int f(int x) { return signed char(x); }\n").had_errors);
    // A cv-qualified type name does not head a simple-type-specifier.
    CHECK(analyze_cpp("int f(int x) { return const bool(x); }\n").had_errors);
    // C has no functional casts.
    CHECK(analyze("int f(int x) { return _Bool(x); }\n").had_errors);
    CHECK(analyze("int f(int x) { return int(x); }\n").had_errors);
}
