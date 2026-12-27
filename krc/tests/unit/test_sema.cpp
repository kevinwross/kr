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

Analyzed analyze_cpp(std::string source,
                     krc::target::TargetId target = krc::target::TargetId::Kr32) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.cpp", std::move(source));
    const auto& profile = krc::target::get_target(target);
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

TEST_CASE("Nested template-ids with fused '>>' bind and typecheck") {
    // H-01/F3: once the parser splits the fused '>>', a nested template-id must
    // reach Sema as one type argument rather than as trailing garbage tokens.
    const auto result = analyze_cpp(R"SRC(
template <typename T> struct Box { T value; };
Box<Box<int>> nested;
int use() {
    nested.value.value = 7;
    Box<Box<int>> other;
    Box<Box<int>>* pointer = static_cast<Box<Box<int>>*>(&other);
    return pointer->value.value;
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

TEST_CASE("Sema folds sub-word, unsigned-long and bool unary promotions") {
    // Signed types, _Bool and unsigned char promote to int on every KR target;
    // unsigned long keeps its own 32-bit unsigned type.
    const auto source = R"SRC(
_Static_assert(~0 == -1, "int complement");
_Static_assert(~1 == -2, "int complement one");
_Static_assert(-1 == -1, "int negation");
_Static_assert(+1 == 1, "int plus");
_Static_assert(~(unsigned char)0xFF == -256, "unsigned char promotes to int");
_Static_assert(-(unsigned char)0x80 == -128, "unsigned char negation");
_Static_assert(+(unsigned char)0x80 == 128, "unsigned char plus");
_Static_assert(~(signed char)0x80 == 127, "signed char promotes to int");
_Static_assert(-(signed char)0x80 == 128, "signed char negation widens");
_Static_assert(~(_Bool)1 == -2, "bool promotes to int");
_Static_assert(-(_Bool)1 == -1, "bool negation");
_Static_assert(~(short)0 == -1, "short promotes to int");
_Static_assert(-(short)1 == -1, "short negation");
_Static_assert(~(signed short)0x7FFF == -32768, "signed short complement");
_Static_assert(~(unsigned long)0 == 4294967295ul, "unsigned long stays unsigned");
_Static_assert(-(unsigned long)1 == 4294967295ul, "unsigned long negation wraps");
_Static_assert((~(unsigned long)0) == -1L, "unsigned long compares as unsigned");
int main(void) { return 0; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze(source, target).had_errors);
    }
}

TEST_CASE("Sema folds target-dependent unsigned-short unary promotions") {
    // KR216 has a 16-bit int, so unsigned short (0..65535) promotes to
    // unsigned int: complement, negation and shifts wrap at 16 bits.
    const auto kr216 = analyze(R"SRC(
_Static_assert((~(unsigned short)0x8000) == 32767, "unsigned short is unsigned int");
_Static_assert((~(unsigned short)0) == 65535, "complement is unsigned 16-bit");
_Static_assert((~(unsigned short)0) == -1, "unsigned int compares as unsigned");
_Static_assert((~(unsigned short)0) > -1L, "signed long represents unsigned int");
_Static_assert((~(unsigned short)0) != -1L, "unsigned int differs from -1L");
_Static_assert((~(unsigned short)0x8000) >> 1 == 16383, "logical shift of unsigned");
_Static_assert((~(unsigned short)0x8000) + 1 == 32768, "unsigned 16-bit wrap");
_Static_assert((~(unsigned short)0x8000) * 2 == 65534, "unsigned multiply");
_Static_assert((~(unsigned int)0) == 65535, "unsigned int wraps at 16 bits");
_Static_assert(-(unsigned int)1 == 65535, "unsigned int negation wraps");
_Static_assert(-(unsigned short)0x8000 == 32768, "negated unsigned short");
_Static_assert(~0u == 65535u, "unsigned literal");
_Static_assert(~0x8000 == 32767, "hex literal takes unsigned int");
_Static_assert((~sizeof(int)) == 65533, "sizeof promotes from unsigned short");
_Static_assert(((unsigned short)0x8000 + (unsigned short)0x8000) == 0,
               "paired unsigned short add wraps");
int main(void) { return 0; }
)SRC", krc::target::TargetId::Kr216);
    CHECK_FALSE(kr216.had_errors);

    // The 32-bit-int result does not hold on KR216.
    CHECK(analyze(R"SRC(
_Static_assert((~(unsigned short)0x8000) == -32769, "32-bit int result");
int main(void) { return 0; }
)SRC", krc::target::TargetId::Kr216).had_errors);

    // KR32 and KR232 have a 32-bit int, which represents every unsigned short
    // value, so unsigned short promotes to signed int there.
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr232}) {
        const auto wide = analyze(R"SRC(
_Static_assert((~(unsigned short)0x8000) == -32769, "unsigned short promotes to int");
_Static_assert((~(unsigned short)0) == -1, "signed int result");
_Static_assert((~(unsigned short)0) == -1L, "int converts to long");
_Static_assert(!((~(unsigned short)0) > -1L), "not greater than -1");
_Static_assert((~(unsigned short)0x8000) >> 1 == -16385, "arithmetic shift of signed");
_Static_assert((~(unsigned short)0x8000) + 1 == -32768, "signed add");
_Static_assert((~(unsigned short)0x8000) * 2 == -65538, "signed multiply");
_Static_assert(~(unsigned int)0 == 4294967295u, "unsigned int wraps at 32 bits");
_Static_assert(-(unsigned int)1 == 4294967295u, "unsigned int negation wraps");
_Static_assert(-(unsigned short)0x8000 == -32768, "signed int negation");
_Static_assert(~0u == 4294967295u, "unsigned literal");
_Static_assert(~0x8000 == -32769, "hex literal takes int");
_Static_assert((~sizeof(int)) == 4294967291u, "sizeof is unsigned int");
_Static_assert(((unsigned short)0x8000 + (unsigned short)0x8000) == 65536,
               "paired add is signed int");
int main(void) { return 0; }
)SRC", target);
        CHECK_FALSE(wide.had_errors);
    }

    // The 16-bit unsigned result does not hold on the 32-bit-int targets.
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze(R"SRC(
_Static_assert((~(unsigned short)0x8000) == 32767, "16-bit unsigned result");
int main(void) { return 0; }
)SRC", target).had_errors);
    }
}

TEST_CASE("Sema folds 64-bit unsigned unary promotions where long long exists") {
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216}) {
        const auto result = analyze(R"SRC(
_Static_assert(~(unsigned long long)0 == 18446744073709551615ull,
               "unsigned long long complement");
_Static_assert(-(unsigned long long)1 == 18446744073709551615ull,
               "unsigned long long negation wraps");
_Static_assert((~(unsigned long long)0) == -1LL,
               "unsigned long long compares as unsigned");
int main(void) { return 0; }
)SRC", target);
        CHECK_FALSE(result.had_errors);
    }
    CHECK(analyze(R"SRC(
_Static_assert(~(unsigned long long)0 == 0, "all ones is not zero");
int main(void) { return 0; }
)SRC", krc::target::TargetId::Kr32).had_errors);
}

TEST_CASE("Sema promotes unary argument types for constructor overload ranking") {
    // Pick(int) wins on the 32-bit-int targets; Pick(unsigned int) wins on
    // KR216, where unsigned short and the 16-bit unsigned ints are unsigned.
    const auto pick_source = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};
enum E { EOne = 1 };
int main() {
    unsigned short us = 0x8000;
    enum E e = EOne;
    Pick a(~us);
    Pick b(~0);
    Pick c(~(unsigned char)0xFF);
    Pick d(~EOne);
    Pick f(~e);
    return a.which + b.which + c.which + d.which + f.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(pick_source, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(pick_source, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(pick_source, krc::target::TargetId::Kr216).had_errors);

    const auto pick_wide_source = R"SRC(
struct PickWide {
    int which;
    PickWide(int) : which(1) {}
    PickWide(unsigned int) = delete;
};
int main() {
    unsigned short us = 0x8000;
    PickWide a(~us);
    PickWide b(~0x8000);
    return a.which + b.which;
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(pick_wide_source, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(
        analyze_cpp(pick_wide_source, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(pick_wide_source, krc::target::TargetId::Kr216).had_errors);

    const auto pick2_source = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
int main() {
    unsigned short us = 0x8000;
    Pick2 a(~us);
    Pick2 b(~0u);
    Pick2 c(~(unsigned int)0);
    Pick2 d(~sizeof(int));
    return a.which + b.which + c.which + d.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(pick2_source, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(pick2_source, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(pick2_source, krc::target::TargetId::Kr232).had_errors);

    // `sizeof` has type size_t, an unsigned short on KR216 and unsigned int on
    // KR32/KR232; its unary complement is unsigned int on every target, so the
    // deleted Pick(unsigned int) is selected everywhere.
    const auto sizeof_pick = R"SRC(
struct PickSizeof {
    int which;
    PickSizeof(int) : which(1) {}
    PickSizeof(unsigned int) = delete;
};
int main() {
    PickSizeof a(~sizeof(int));
    return a.which;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(sizeof_pick, target).had_errors);
    }

    // A bit-field's promotion depends on its width, not only its declared type.
    const auto bitfield_pick = R"SRC(
struct PickB {
    int which;
    PickB(int) : which(1) {}
    PickB(unsigned int) = delete;
};
struct B3 { unsigned int ub : 3; };
struct B16 { unsigned int ub : 16; };
struct BS { signed int sb : 3; };
int main() {
    B3 b3; b3.ub = 5;
    B16 b16; b16.ub = 5;
    BS bs; bs.sb = -2;
    PickB a(~b3.ub);
    PickB b(~bs.sb);
    PickB c(~b16.ub);
    return a.which + b.which + c.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(bitfield_pick, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(bitfield_pick, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(bitfield_pick, krc::target::TargetId::Kr216).had_errors);

    const auto bitfield_pick2_int = R"SRC(
struct PickB2 {
    int which;
    PickB2(int) = delete;
    PickB2(unsigned int) : which(2) {}
};
struct B3 { unsigned int ub : 3; };
struct BS { signed int sb : 3; };
int main() {
    B3 b3; b3.ub = 5;
    BS bs; bs.sb = -2;
    PickB2 a(~b3.ub);
    PickB2 b(~bs.sb);
    return a.which + b.which;
}
)SRC";
    // A 3-bit unsigned field and a 3-bit signed field both promote to int on
    // every target, so the deleted PickB2(int) is selected.
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(bitfield_pick2_int, target).had_errors);
    }

    const auto bitfield_pick2_16 = R"SRC(
struct PickB2 {
    int which;
    PickB2(int) = delete;
    PickB2(unsigned int) : which(2) {}
};
struct B16 { unsigned int ub : 16; };
int main() {
    B16 b16; b16.ub = 5;
    PickB2 c(~b16.ub);
    B16 arr[2]; arr[0].ub = 5;
    PickB2 d(~arr[0].ub);
    B16 *ptr = arr;
    PickB2 e(~ptr->ub);
    return c.which + d.which + e.which;
}
)SRC";
    // A 16-bit unsigned field is unsigned int on KR216 and int on the
    // 32-bit-int targets, so only KR216 selects the live constructor. The
    // array-element and pointer forms resolve the same field width.
    CHECK_FALSE(
        analyze_cpp(bitfield_pick2_16, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(bitfield_pick2_16, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(bitfield_pick2_16, krc::target::TargetId::Kr232).had_errors);
}

TEST_CASE("Sema types mixed signed/unsigned binary expressions with exact conversions") {
    // KR216: unsigned int is 16 bits, so unsigned int + long is signed long.
    // On KR32/KR232 the same expression is unsigned long and selects the
    // deleted overload. `%`, `&`, `|` and `^` also use the common type; typing
    // them as promote(left) selected the deleted unsigned-int overload on KR32.
    const auto long_typed = R"SRC(
struct Probe {
    int pick(long) { return 1; }
    int pick(unsigned long) = delete;
};
struct Shift {
    int pick(unsigned int) { return 2; }
    int pick(long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long l = 1;
    Probe p;
    Shift s;
    int total = 0;
    total += p.pick(u + l);
    total += p.pick(u - l);
    total += p.pick(u * l);
    total += p.pick(u / l);
    total += p.pick(u % l);
    total += p.pick(u & l);
    total += p.pick(u | l);
    total += p.pick(u ^ l);
    total += p.pick(1 ? u : l);
    total += s.pick(u << l);
    total += s.pick(u >> l);
    return total;
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(long_typed, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(long_typed, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(long_typed, krc::target::TargetId::Kr232).had_errors);

    const auto ulong_typed = R"SRC(
struct Probe {
    int pick(unsigned long) { return 1; }
    int pick(long) = delete;
    int pick(unsigned int) = delete;
};
struct Shift {
    int pick(unsigned int) { return 2; }
    int pick(long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long l = 1;
    Probe p;
    Shift s;
    int total = 0;
    total += p.pick(u + l);
    total += p.pick(u - l);
    total += p.pick(u * l);
    total += p.pick(u / l);
    total += p.pick(u % l);
    total += p.pick(u & l);
    total += p.pick(u | l);
    total += p.pick(u ^ l);
    total += p.pick(1 ? u : l);
    total += s.pick(u << l);
    total += s.pick(u >> l);
    return total;
}
)SRC";
    CHECK_FALSE(analyze_cpp(ulong_typed, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(ulong_typed, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(ulong_typed, krc::target::TargetId::Kr216).had_errors);

    // KR32/KR216: long long represents every unsigned int value, so the same
    // operands produce signed long long, not unsigned long long.
    const auto llong_typed = R"SRC(
struct Probe {
    int pick(long long) { return 1; }
    int pick(unsigned long long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long long ll = 1;
    Probe p;
    return p.pick(u + ll) + p.pick(u - ll) + p.pick(u * ll) +
           p.pick(u / ll) + p.pick(u % ll) + p.pick(u & ll) +
           p.pick(u | ll) + p.pick(u ^ ll) + p.pick(1 ? u : ll);
}
)SRC";
    CHECK_FALSE(analyze_cpp(llong_typed, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(llong_typed, krc::target::TargetId::Kr216).had_errors);

    const auto ullong_probe = R"SRC(
struct Probe {
    int pick(unsigned long long) { return 1; }
    int pick(long long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long long ll = 1;
    Probe p;
    return p.pick(u + ll) + p.pick(1 ? u : ll);
}
)SRC";
    CHECK(analyze_cpp(ullong_probe, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(ullong_probe, krc::target::TargetId::Kr216).had_errors);

    // `decltype` observes the same exact result types: signed long on KR216,
    // unsigned long on KR32/KR232, for binary, conditional and unary-over-binary
    // expressions.
    const auto decltype_mixed = R"SRC(
struct Pick {
    int which;
    Pick(long) : which(1) {}
    Pick(unsigned long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long l = 1;
    decltype(u + l) sum = 0;
    decltype(1 ? u : l) choice = 0;
    decltype(~(u + l)) complement = 0;
    decltype(u & l) mask = 0;
    Pick a(sum);
    Pick b(choice);
    Pick c(complement);
    Pick d(mask);
    return a.which + b.which + c.which + d.which;
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(decltype_mixed, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(decltype_mixed, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(decltype_mixed, krc::target::TargetId::Kr232).had_errors);
}

TEST_CASE("Sema argument_type promotes unary over binary and conditional expressions") {
    // unsigned short promotes to int on KR32/KR232 and to unsigned int on KR216.
    // Every expression below has that target-dependent result type, whether it
    // is a binary or conditional expression under unary +, -, ~, or a direct
    // constructor argument.
    const auto pick_short = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};
struct B3 { unsigned int ub : 3; };
struct B16 { unsigned int ub : 16; };
int main() {
    unsigned short us = 0x8000;
    B3 b3; b3.ub = 5;
    B16 b16; b16.ub = 5;
    Pick a(~(us + 0));
    Pick b(+(us * 2));
    Pick c(-(1 ? us : (unsigned short)1));
    Pick d(us + 0);
    Pick e(1 ? us : (unsigned short)1);
    Pick f(~(us >> 1));
    Pick g(~(b3.ub + 1));
    Pick h(~(1 ? b3.ub : b3.ub));
    Pick i(~(b16.ub + 1));
    Pick j(b16.ub);
    return a.which + b.which + c.which + d.which + e.which + f.which +
           g.which + h.which + i.which + j.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(pick_short, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(pick_short, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(pick_short, krc::target::TargetId::Kr216).had_errors);

    const auto pick2_short = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
struct B16 { unsigned int ub : 16; };
int main() {
    unsigned short us = 0x8000;
    B16 b16; b16.ub = 5;
    Pick2 a(~(us + 0));
    Pick2 b(+(us * 2));
    Pick2 c(-(1 ? us : (unsigned short)1));
    Pick2 d(us + 0);
    Pick2 e(1 ? us : (unsigned short)1);
    Pick2 f(~(us >> 1));
    Pick2 g(~(b16.ub + 1));
    Pick2 h(b16.ub);
    return a.which + b.which + c.which + d.which + e.which + f.which +
           g.which + h.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(pick2_short, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(pick2_short, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(pick2_short, krc::target::TargetId::Kr232).had_errors);

    // A 3-bit unsigned field promotes to int on every target, even through a
    // binary or conditional expression, so Pick2's deleted int constructor is
    // always selected.
    const auto pick2_bits = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
struct B3 { unsigned int ub : 3; };
int main() {
    B3 b3; b3.ub = 5;
    Pick2 a(b3.ub);
    Pick2 b(~b3.ub);
    Pick2 c(~(b3.ub + 1));
    Pick2 d(~(1 ? b3.ub : b3.ub));
    return a.which + b.which + c.which + d.which;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(pick2_bits, target).had_errors);
    }

    // unsigned int + long is signed long on KR216 and unsigned long on
    // KR32/KR232; the same holds for a conditional and for unary over either.
    const auto wide_mixed = R"SRC(
struct PickWide {
    int which;
    PickWide(long) : which(1) {}
    PickWide(unsigned long) = delete;
    PickWide(long long) : which(3) {}
    PickWide(unsigned long long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long l = 1;
    long long ll = 1;
    PickWide a(~(u + l));
    PickWide b(~(1 ? u : l));
    PickWide c(+(u + l));
    PickWide d(-(1 ? u : l));
    PickWide e(u + l);
    PickWide f(1 ? u : l);
    PickWide g(~(u + ll));
    PickWide h(~(1 ? u : ll));
    PickWide i(u + ll);
    PickWide j(1 ? u : ll);
    PickWide k(u % l);
    PickWide band(u & l);
    PickWide m(u | l);
    PickWide n(u ^ l);
    PickWide o(u % ll);
    PickWide p(u & ll);
    return a.which + b.which + c.which + d.which + e.which + f.which +
           g.which + h.which + i.which + j.which + k.which + band.which +
           m.which + n.which + o.which + p.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(wide_mixed, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(wide_mixed, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(wide_mixed, krc::target::TargetId::Kr232).had_errors);

    const auto wide_unsigned = R"SRC(
struct PickULong {
    int which;
    PickULong(unsigned long) : which(1) {}
    PickULong(long) = delete;
};
int main() {
    unsigned int u = 0x8000;
    long l = 1;
    PickULong a(u + l);
    PickULong b(1 ? u : l);
    PickULong c(~(u + l));
    PickULong d(~(1 ? u : l));
    PickULong e(u % l);
    PickULong f(u & l);
    PickULong g(u | l);
    PickULong h(u ^ l);
    return a.which + b.which + c.which + d.which + e.which + f.which +
           g.which + h.which;
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(wide_unsigned, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(
        analyze_cpp(wide_unsigned, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(wide_unsigned, krc::target::TargetId::Kr216).had_errors);
}

TEST_CASE("Sema argument_type resolves direct non-unary member arguments") {
    const auto pick_members = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};
struct Fields {
    int i;
    unsigned int u;
    unsigned short us;
    unsigned int ub3 : 3;
    unsigned int ub16 : 16;
    signed int sb3 : 3;
};
int main() {
    Fields f;
    Pick a(f.i);
    Pick b(f.ub3);
    Pick c(f.sb3);
    Pick d(f.us);
    Pick e(f.ub16);
    return a.which + b.which + c.which + d.which + e.which;
}
)SRC";
    // unsigned short and a 16-bit unsigned field promote to int on KR32/KR232
    // but to unsigned int on KR216; a direct member argument uses that type.
    CHECK_FALSE(analyze_cpp(pick_members, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(pick_members, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(pick_members, krc::target::TargetId::Kr216).had_errors);

    const auto pick2_members = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
struct Fields {
    int i;
    unsigned int u;
    unsigned short us;
    unsigned int ub3 : 3;
    unsigned int ub16 : 16;
    signed int sb3 : 3;
};
struct B16 { unsigned int ub : 16; };
struct Outer { B16 inner; unsigned int ub16 : 16; };
struct Holder {
    unsigned int ub16 : 16;
    int pick() {
        Pick2 a(this->ub16);
        Pick2 b(~this->ub16);
        return a.which + b.which;
    }
};
int main() {
    Fields f;
    Pick2 a(f.u);
    Pick2 b(f.us);
    Pick2 c(f.ub16);
    B16 arr[2];
    B16 *ptr = arr;
    Pick2 d(arr[0].ub);
    Pick2 e(ptr->ub);
    Outer o;
    Pick2 g(o.inner.ub);
    Pick2 h(o.ub16);
    Holder holder;
    return a.which + b.which + c.which + d.which + e.which + g.which +
           h.which + holder.pick();
}
)SRC";
    // KR216: every direct member is unsigned int after promotion, so the live
    // Pick2(unsigned int) constructor is selected. On the 32-bit-int targets
    // the same members are int and select the deleted constructor.
    CHECK_FALSE(
        analyze_cpp(pick2_members, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(pick2_members, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(pick2_members, krc::target::TargetId::Kr232).had_errors);

    const auto direct_unsigned = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
struct Fields { unsigned int u; int i; };
int main() {
    Fields f;
    unsigned short us = 0x8000;
    Pick a(f.u);
    Pick2 b(f.u);
    Pick2 c(f.i);
    Pick d(us);
    Pick2 e(us);
    return a.which + b.which + c.which + d.which + e.which;
}
)SRC";
    // f.u is unsigned int (deleted Pick), f.i selects the deleted Pick2(int),
    // and a direct unsigned short identifier promotes by target like a member.
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(direct_unsigned, target).had_errors);
    }
}

TEST_CASE("Sema ranks integral promotions by the target's promoted type") {
    // unsigned short promotes to unsigned int on KR216 and to int on KR32/KR232;
    // a conversion to the other int type is a general conversion, not a
    // promotion. This matters for constructor ranking of direct arguments.
    const auto ushort_pick = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
};
int main() {
    unsigned short us = 0x8000;
    Pick a(us);
    Pick b((unsigned short)1);
    return a.which + b.which;
}
)SRC";
    CHECK_FALSE(analyze_cpp(ushort_pick, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(ushort_pick, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(ushort_pick, krc::target::TargetId::Kr216).had_errors);

    const auto ushort_pick2 = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
int main() {
    unsigned short us = 0x8000;
    Pick2 a(us);
    Pick2 b((unsigned short)1);
    return a.which + b.which;
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(ushort_pick2, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(ushort_pick2, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(ushort_pick2, krc::target::TargetId::Kr232).had_errors);

    // char and enum promote to int on every target, so the deleted int
    // constructor wins over the unsigned int one.
    const auto char_enum_pick2 = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(2) {}
};
enum E { EOne = 1 };
struct Fields { E e; };
int main() {
    char c = 'a';
    Fields f;
    Pick2 a(c);
    Pick2 b(f.e);
    Pick2 d(EOne);
    return a.which + b.which + d.which;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(char_enum_pick2, target).had_errors);
    }
}

TEST_CASE("Sema member-call ranking promotes direct bit-field members by width") {
    // Constructors and member calls must agree on the argument type of a direct
    // bit-field member: a 3-bit unsigned field promotes to int everywhere, while
    // a 16-bit unsigned field promotes to unsigned int only on KR216.
    const auto pick_calls = R"SRC(
struct Pick {
    int which;
    Pick(int) : which(1) {}
    Pick(unsigned int) = delete;
    int pick(int) { return 1; }
    int pick(unsigned int) = delete;
    unsigned int ub3 : 3;
    unsigned int ub16 : 16;
    int from_this(int bits) {
        return bits == 3 ? pick(this->ub3) : pick(this->ub16);
    }
};
int main() {
    Pick p(0);
    p.ub3 = 5;
    p.ub16 = 5;
    int total = p.pick(p.ub3);
    total += p.pick(p.ub16);
    total += p.from_this(3);
    total += p.from_this(16);
    return total;
}
)SRC";
    CHECK_FALSE(analyze_cpp(pick_calls, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(pick_calls, krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze_cpp(pick_calls, krc::target::TargetId::Kr216).had_errors);

    const auto pick2_16_calls = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(1) {}
    int pick(int) = delete;
    int pick(unsigned int) { return 1; }
    unsigned int ub16 : 16;
    int from_this() { return pick(this->ub16); }
};
int main() {
    Pick2 p(0u);
    p.ub16 = 5;
    return p.pick(p.ub16) + p.from_this();
}
)SRC";
    CHECK_FALSE(
        analyze_cpp(pick2_16_calls, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(pick2_16_calls, krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze_cpp(pick2_16_calls, krc::target::TargetId::Kr232).had_errors);

    const auto pick2_3_calls = R"SRC(
struct Pick2 {
    int which;
    Pick2(int) = delete;
    Pick2(unsigned int) : which(1) {}
    int pick(int) = delete;
    int pick(unsigned int) { return 1; }
    unsigned int ub3 : 3;
    int from_this() { return pick(this->ub3); }
};
int main() {
    Pick2 p(0u);
    p.ub3 = 5;
    return p.pick(p.ub3) + p.from_this();
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK(analyze_cpp(pick2_3_calls, target).had_errors);
    }
}

TEST_CASE("Sema types huge integer literals per target profile") {
    // Hex values above INT64_MAX but within UINT64_MAX take unsigned long long
    // where the profile has a 64-bit long long (KR32, KR216).
    const auto accepted_hex = R"SRC(
_Static_assert(0xFFFFFFFFFFFFFFFF == 18446744073709551615ull, "hex max is ULL");
_Static_assert(0x8000000000000000 > 0x7FFFFFFFFFFFFFFF, "signed boundary");
_Static_assert(0x7FFFFFFFFFFFFFFF == 9223372036854775807LL, "signed max");
_Static_assert(9223372036854775807 == 9223372036854775807LL, "decimal long long");
_Static_assert(0xFFFFFFFFFFFFFFFF > 0, "unsigned comparison");
_Static_assert((0xFFFFFFFFFFFFFFFF >> 63) == 1, "unsigned shift");
_Static_assert(~0xFFFFFFFFFFFFFFFF == 0, "unsigned complement");
_Static_assert(sizeof(0xFFFFFFFFFFFFFFFF) == sizeof(long long), "literal size");
_Static_assert(18446744073709551615ULL == 0xFFFFFFFFFFFFFFFFULL, "ULL suffix");
int main(void) { return 0; }
)SRC";
    CHECK_FALSE(analyze(accepted_hex, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze(accepted_hex, krc::target::TargetId::Kr216).had_errors);
    // KR232 has no 64-bit integer type, so those literals have no type there.
    CHECK(analyze(accepted_hex, krc::target::TargetId::Kr232).had_errors);

    const auto accepted_cpp = R"SRC(
static_assert(0xFFFFFFFFFFFFFFFF == 18446744073709551615ull, "cpp hex max");
static_assert(0x8000000000000000 > 0x7FFFFFFFFFFFFFFF, "cpp boundary");
int main() { return 0; }
)SRC";
    CHECK_FALSE(analyze_cpp(accepted_cpp, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(accepted_cpp, krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze_cpp(accepted_cpp, krc::target::TargetId::Kr232).had_errors);

    // KR232's largest integer type is 32-bit unsigned long; its accepted
    // unsuffixed hex values stop at 0xFFFFFFFF.
    const auto kr232_ok = R"SRC(
_Static_assert(0xFFFFFFFF == 4294967295u, "hex max unsigned int");
_Static_assert(0x80000000 == 2147483648u, "high bit");
_Static_assert(sizeof(0xFFFFFFFF) == sizeof(unsigned int), "unsigned int size");
int main(void) { return 0; }
)SRC";
    CHECK_FALSE(analyze(kr232_ok, krc::target::TargetId::Kr232).had_errors);
    CHECK_FALSE(analyze(kr232_ok, krc::target::TargetId::Kr32).had_errors);
    // 4294967295u names 16-bit unsigned int on KR216 and does not fit.
    CHECK(analyze(kr232_ok, krc::target::TargetId::Kr216).had_errors);

    // Unsuffixed decimal literals are signed-only: a value above INT64_MAX has
    // no type, even when an unsigned long long could hold it. Values above
    // UINT64_MAX overflow the parse on every target.
    for (const std::string& source : {
             std::string("_Static_assert(9223372036854775808 > 0, \"2^63\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(18446744073709551615 > 0, \"u64 max\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(18446744073709551616 > 0, \"2^64\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(0x10000000000000000 > 0, \"hex 2^64\"); int main(void) { return 0; }\n")}) {
        CHECK(analyze(source, krc::target::TargetId::Kr32).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr216).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr232).had_errors);
    }

    // Suffixed literals must fit the type the suffix names (ADR 0034).
    for (const std::string& source : {
             std::string("_Static_assert(0xFFFFFFFFFFFFFFFFu == 0, \"U\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(0xFFFFFFFFFFFFFFFFLL == 0, \"LL\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(0xFFFFFFFFFFFFFFFFUL == 0, \"UL\"); int main(void) { return 0; }\n")}) {
        CHECK(analyze(source, krc::target::TargetId::Kr32).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr216).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr232).had_errors);
    }

    // A profile without a 64-bit type diagnoses values its 32-bit long cannot
    // hold, even when the value would fit unsigned long long on KR32.
    for (const std::string& source : {
             std::string("_Static_assert(0x100000000 > 0, \"hex > 32 bits\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(2147483648 > 0, \"decimal > long\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert(4294967295 > 0, \"decimal > ulong\"); int main(void) { return 0; }\n")}) {
        CHECK(analyze(source, krc::target::TargetId::Kr232).had_errors);
    }

    // Constant evaluation paths that do not go through analyze_expression
    // (enumerator values and array bounds) diagnose the same overflow once.
    CHECK(analyze("enum E { Big = 0x10000000000000000 }; int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze("int values[0x10000000000000000]; int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr32).had_errors);
}

TEST_CASE("Sema constant-folds signed and unsigned shifts at target widths") {
    // 0xFEDCBA98ul is 32-bit unsigned long on every target. Unsigned right
    // shifts are logical; the cast to long happens after the shift. Signed
    // right shifts fill with the sign bit and stay arithmetic.
    const auto common = R"SRC(
_Static_assert((0xFEDCBA98ul >> 13) == 521957ul, "unsigned long >> 13");
_Static_assert((long)(0xFEDCBA98ul >> 13) == 521957L, "cast to long");
_Static_assert((0xFEDCBA98ul >> 19) == 8155ul, "unsigned long >> 19");
_Static_assert((long)(0xFEDCBA98ul >> 19) == 8155L, "cast to long 19");
_Static_assert((0xFEDCBA98LU >> 13) == 521957ul, "LU suffix");
_Static_assert((0xFEDCBA98ul >> 13ul) == 521957ul, "unsigned count");
_Static_assert((0xFEDCBA98ul >> 19ul) == 8155ul, "unsigned count 19");
_Static_assert((0xFEDCBA98ul >> 0ul) == 0xFEDCBA98ul, "count 0");
_Static_assert((0xFEDCBA98ul >> 1ul) == 0x7F6E5D4Cul, "count 1");
_Static_assert((0xFEDCBA98ul >> 7ul) == 0x01FDB975ul, "count 7");
_Static_assert((0xFEDCBA98ul >> 8ul) == 0x00FEDCBAul, "count 8");
_Static_assert((0xFEDCBA98ul >> 15ul) == 0x0001FDB9ul, "count 15");
_Static_assert((0xFEDCBA98ul >> 16ul) == 0x0000FEDCul, "count 16");
_Static_assert((0xFEDCBA98ul >> 17ul) == 0x00007F6Eul, "count 17");
_Static_assert((0xFEDCBA98ul >> 30ul) == 3ul, "count 30");
_Static_assert((0xFEDCBA98ul >> 31ul) == 1ul, "count 31");
_Static_assert((0xFFFFFFFFul >> 31ul) == 1ul, "all ones >> 31");
_Static_assert((0x80000000ul >> 31ul) == 1ul, "high bit >> 31");
_Static_assert((0x7FFFFFFFul >> 31ul) == 0ul, "positive >> 31");
_Static_assert((((long)0xFEDCBA98ul) >> 13) == -2331L, "signed cast >> 13");
_Static_assert((((long)0xFEDCBA98ul) >> 19) == -37L, "signed cast >> 19");
_Static_assert((-1985229329L >> 13) == -242338L, "signed >> 13");
_Static_assert((-1985229329L >> 13L) == -242338L, "signed >> 13L");
_Static_assert((-1985229329L >> 19) == -3787L, "signed >> 19");
_Static_assert((-1L >> 31) == -1L, "minus one >> 31");
_Static_assert((-8L >> 1L) == -4L, "minus eight >> 1");
_Static_assert(((-2147483647L - 1) >> 31) == -1L, "INT32_MIN >> 31");
_Static_assert((((long)0x80000000) >> 31) == -1L, "cast high bit >> 31");
_Static_assert(((signed char)0x80 >> 1) == -64, "signed char >> 1");
_Static_assert(((signed char)0x80 >> 7) == -1, "signed char >> 7");
_Static_assert(((signed char)0x7F >> 7) == 0, "positive char >> 7");
_Static_assert(((signed char)0x40 << 1) == 128, "signed char << 1");
_Static_assert(((unsigned char)0x80 >> 1) == 64, "unsigned char >> 1");
_Static_assert(((unsigned char)0x80 << 1) == 256, "unsigned char << 1");
_Static_assert(((signed short)0x8000 >> 1) == -16384, "signed short >> 1");
_Static_assert(((signed short)0x8000 >> 15) == -1, "signed short >> 15");
_Static_assert(((unsigned short)0x8000 >> 1) == 16384, "unsigned short >> 1");
_Static_assert(((unsigned short)0x4000 << 1) == 32768, "unsigned short << 1");
_Static_assert(((unsigned short)0x0001 << 15) == 32768, "unsigned short << 15");
int main(void) { return 0; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze(common, target).had_errors);
    }

    // KR216's 16-bit int: 0x8000 is unsigned int, so casting to int gives
    // -32768; a 32-bit value cast to unsigned int truncates to its low word.
    const auto kr216 = R"SRC(
_Static_assert(((int)0x8000 >> 1) == -16384, "16-bit signed shift");
_Static_assert(((unsigned int)0x80000000 >> 15) == 0, "16-bit width");
_Static_assert((1u << 15) == 32768u, "16-bit shift 15");
_Static_assert((0xFFFFu >> 15) == 1u, "16-bit all ones >> 15");
_Static_assert((0x8000u >> 15) == 1u, "16-bit high bit >> 15");
int main(void) { return 0; }
)SRC";
    CHECK_FALSE(analyze(kr216, krc::target::TargetId::Kr216).had_errors);

    const auto wide = R"SRC(
_Static_assert(((int)0x8000 >> 1) == 16384, "32-bit signed shift");
_Static_assert(((unsigned int)0x80000000 >> 15) == 65536, "32-bit width");
_Static_assert((1u << 31) == 0x80000000u, "32-bit shift 31");
_Static_assert((0x80000000u >> 31) == 1u, "32-bit high bit >> 31");
_Static_assert((0xFFFFu >> 15) == 1u, "32-bit all ones >> 15");
int main(void) { return 0; }
)SRC";
    CHECK_FALSE(analyze(wide, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze(wide, krc::target::TargetId::Kr232).had_errors);

    const auto long_long = R"SRC(
_Static_assert((0xFEDCBA9876543210ull >> 32ull) == 0xFEDCBA98ull, "64-bit >> 32");
_Static_assert((0xFEDCBA9876543210ull >> 32) == 0xFEDCBA98ull, "64-bit >> 32 int count");
_Static_assert((0xFEDCBA9876543210ull >> 63ull) == 1ull, "64-bit >> 63");
_Static_assert((1ull << 63) == 0x8000000000000000ull, "64-bit << 63");
int main(void) { return 0; }
)SRC";
    CHECK_FALSE(analyze(long_long, krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze(long_long, krc::target::TargetId::Kr216).had_errors);

    // A shift count at or beyond the promoted left width, or negative, is not
    // an integer constant expression at that target's width.
    for (const std::string& source : {
             std::string("_Static_assert((0xFEDCBA98ul >> 32ul) == 0, \"32-bit count\"); int main(void) { return 0; }\n"),
             std::string("_Static_assert((1u << -1) == 0, \"negative count\"); int main(void) { return 0; }\n")}) {
        CHECK(analyze(source, krc::target::TargetId::Kr32).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr216).had_errors);
        CHECK(analyze(source, krc::target::TargetId::Kr232).had_errors);
    }
    CHECK(analyze("_Static_assert((1u << 16) == 0, \"16-bit count\"); int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr216).had_errors);
    CHECK(analyze("_Static_assert((1u << 32) == 0, \"32-bit count\"); int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze("_Static_assert((1u << 32) == 0, \"32-bit count\"); int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr232).had_errors);
    CHECK(analyze("_Static_assert((1ull << 64) == 0, \"64-bit count\"); int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr32).had_errors);
    CHECK(analyze("_Static_assert((1ull << 64) == 0, \"64-bit count\"); int main(void) { return 0; }\n",
                  krc::target::TargetId::Kr216).had_errors);
}

TEST_CASE("Sema folds constexpr functions with floating parameters and returns") {
    const auto source = R"SRC(
constexpr double half(double x) { return x / 2.0; }
constexpr float addf(float a, float b) { return a + b; }
constexpr double absd(double x) { return x < 0.0 ? -x : x; }
constexpr int scale(int n, double factor) { return (int)(n * factor); }
constexpr double pick(bool flag, double when_true, double when_false) {
    return flag ? when_true : when_false;
}
constexpr double d = 2.5;
constexpr float f = 1.25f;
constexpr double local(double x) {
    double y = x * 2.0;
    constexpr double k = 0.25;
    return y + k;
}
constexpr double loop(int n) {
    double total = 0.0;
    for (int i = 0; i < n; ++i) {
        total = total + 1.25;
    }
    return total;
}
constexpr double sum(int n) {
    return n <= 0 ? 0.0 : (double)n + sum(n - 1);
}
constexpr double answer() { return 42.0; }
static_assert(half(4.0) == 2.0, "double parameters and return");
static_assert(addf(1.5f, 2.25f) == 3.75f, "float parameters and return");
static_assert(absd(-2.5) == 2.5, "floating conditional");
static_assert(scale(3, 2.5) == 7, "int and double parameters");
static_assert(scale(4, 1.5) == 6, "floating to int cast");
static_assert(pick(true, 1.25, 2.5) == 1.25, "conditional true branch");
static_assert(pick(false, 1.25, 2.5) == 2.5, "conditional false branch");
static_assert(d * 2.0 == 5.0, "constexpr double variable");
static_assert(f * 2.0f == 2.5f, "constexpr float variable");
static_assert(local(2.0) == 4.25, "constexpr local double");
static_assert(loop(4) == 5.0, "floating assignment in a constexpr loop");
static_assert(sum(4) == 10.0, "recursive floating constexpr call");
static_assert(answer() == 42.0, "zero-argument floating constexpr call");
int main() { return 0; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(source, target).had_errors);
    }

    CHECK(analyze_cpp("constexpr double half(double x) { return x / 2.0; }\n"
                      "static_assert(half(2.0) == 2.0, \"wrong value\");\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr double d = 2.5;\n"
                      "static_assert(d == 2.0, \"wrong constexpr variable\");\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr double d = 0.0;\n"
                      "static_assert(1.0 / d > 0.0, \"division by zero\");\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr double half(double x);\n"
                      "static_assert(half(2.0) == 1.0, \"no definition\");\n")
              .had_errors);
}

TEST_CASE("Sema resolves pointer, enum and cv typedef functional casts and shadows") {
    const auto valid = R"SRC(
typedef int* P;
typedef enum E { A = 1, B = 2 } E;
typedef const int CI;
typedef int (*Fn)(int);
typedef int (*PA)[3];
typedef int Arr[3];
typedef Arr* PArr;
typedef int F(int);
typedef F* PF;
using UP = int*;
typedef int T;
int global_array[3];
static_assert(P(0) == 0, "null pointer cast");
static_assert(P() == 0, "value-initialised pointer");
static_assert(UP(0) == 0, "using-alias pointer cast");
static_assert(PA(&global_array) != 0, "pointer-to-array cast");
static_assert(PArr(&global_array) != 0, "pointer-to-array typedef alias");
static_assert((int)E(2) == 2, "enum cast");
static_assert((int)E() == 0, "value-initialised enum");
static_assert(CI(3) == 3, "cv-qualified scalar typedef");
int add(int x) { return x; }
PF function_pointer_alias = PF(add);
struct Holder {
    int value;
    Holder(Fn Fn) : value(Fn(1)) {}
};
int use_member_shadow() {
    Holder holder(add);
    return holder.value;
}
int call_parameter(int (*T)(int)) { return T(1); }
int call_local() {
    int (*T)(int) = add;
    return T(1);
}
int use_parameter_name(int T) { return T + 1; }
int use_local_name() {
    int T = 2;
    return T + 1;
}
int restore_after_block() {
    { int T = 9; }
    return T(3);
}
int restore_after_for() {
    for (int T = 0; T < 1; ++T) { }
    return T(4);
}
int comma_cast(int a, int b) { return int((a, b)); }
int main() {
    int x = 1;
    int y = (void(x), 2);
    int z = (void(), 3);
    Fn call = Fn(&add);
    return y + z + call(1) + comma_cast(1, 2);
}
)SRC";
    CHECK_FALSE(analyze_cpp(valid).had_errors);

    // Array and function typedefs cannot head a functional cast; the cast
    // parses so analysis reports the reason instead of the IR verifier.
    CHECK(analyze_cpp("typedef int A[3]; int main() { A a = A(); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int A[3]; int main() { int x[3]; A a = A(x); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int F(int); int g(int); int main() { F* f = F(g); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int A[3]; typedef A B; int main() { B b = B(); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("using UA = int[3]; int main() { UA a = UA(); return 0; }\n")
              .had_errors);
    // A functional enum cast takes an arithmetic operand; a pointer functional
    // cast rejects a floating operand and a record.
    CHECK(analyze_cpp("typedef enum E { A = 1 } E; int main() { E e = E(\"x\"); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int* P; int main() { P p = P(2.5); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { int x; }; typedef int* P; int main() { S s = {1}; P p = P(s); return 0; }\n")
              .had_errors);
    // A comma list is not a non-class functional cast; `(a, b)` is.
    CHECK(analyze_cpp("typedef int* P; int main() { P p = P(0, 0); return 0; }\n")
              .had_errors);
    // Multi-word and cv-qualified spellings do not head a functional cast.
    CHECK(analyze_cpp("int f(int x) { return long long(x); }\n").had_errors);
    CHECK(analyze_cpp("int f(int x) { return long double(x); }\n").had_errors);
    CHECK(analyze_cpp("int f(int x) { return volatile int(x); }\n").had_errors);
    CHECK(analyze_cpp("int f(int a, int b) { return int(a, b); }\n").had_errors);
    // A variable named like the typedef is not a type: `T(0)` calls through it
    // and is rejected when it is not callable.
    CHECK(analyze_cpp("typedef int T; int f() { int T = 1; return T(0); }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int T; int f(int T) { return T(0); }\n")
              .had_errors);
}

TEST_CASE("Sema folds address constants in C++ constant expressions") {
    const auto valid = R"SRC(
static int global_value = 1;
static int global_array[2] = {2, 3};
int global_function() { return 4; }
static_assert(bool("abc"), "string literal truth");
static_assert("abc", "string literal condition");
static_assert(bool(""), "empty string address is non-null");
static_assert("" != nullptr, "empty string is not null");
static_assert("abc" != 0, "string compared with zero");
static_assert(bool(&global_value), "global address");
static_assert(&global_value != nullptr, "global address not null");
static_assert(bool(&global_array), "array address");
static_assert(&"abc"[0], "string element address");
static_assert(bool(&global_array[0]), "array element address");
static_assert(bool(&global_function), "function address");
static_assert(!bool((int*)0), "null pointer is false");
static_assert((int*)0 == nullptr, "null equals nullptr");
static_assert((bool)"abc", "C-style cast of a string to bool");
constexpr bool address_truth = bool("abc");
static_assert(address_truth, "constexpr bool from address");
constexpr int* null_pointer = (int*)0;
static_assert(!bool(null_pointer), "constexpr null pointer");
int main() { return 0; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    CHECK(analyze_cpp("static_assert(!bool(\"abc\"), \"string is non-null\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert(\"abc\" == 0, \"string is non-null\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert((int*)\"abc\" == nullptr, \"non-null\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert(bool((int*)0), \"null is false\");\n")
              .had_errors);
    CHECK(analyze_cpp("static_assert(\"abc\" == \"def\", \"distinct addresses\");\n")
              .had_errors);
}

TEST_CASE("Sema folds pointer identity and checks scalar functional casts") {
    const auto valid = R"SRC(
static int first = 1;
static int second = 2;
typedef int* P;
struct Convertible {
    int value;
    operator int() const { return value; }
};
typedef int (*Fn)(int);
int add_one(int x) { return x + 1; }
struct Functor {
    int operator()(int x) const { return x + 1; }
};
int call_with_default(Fn Fn, int y = Fn(1)) { return y; }
int catch_shadow() {
    Functor thrown;
    try {
        throw thrown;
    } catch (Functor T) {
        return T(1);
    }
    return 0;
}
int convert_runtime() {
    Convertible value = {7};
    int number = int(value);
    return number == 7 ? 0 : 1;
}
static_assert("abc" == "abc", "same string literal");
static_assert("abc" != "def", "distinct string literals");
static_assert(&first == &first, "same object");
static_assert(&first != &second, "distinct objects");
static_assert(&"abc"[0] == "abc", "string element address");
static_assert((int*)5 == (int*)5, "same integer pointer");
static_assert((int*)5 != (int*)6, "distinct integer pointers");
static_assert(P(5) != nullptr, "functional integer-to-pointer cast");
static_assert(P("x") != nullptr, "functional string-to-pointer cast");
static_assert(bool("abc"), "bool accepts a pointer");
void (*void_function_pointer)(int);
int main() {
    int x = 0;
    void(x = 3);
    void();
    void(x = 4), 0;
    return x == 4 ? 0 : 1;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }
    CHECK_FALSE(
        analyze_cpp("struct S { int x; operator int() const { return x; } };\n"
                    "int main() { S s = {3}; int x = int(s); return x == 3 ? 0 : 1; }\n")
            .had_errors);
    CHECK_FALSE(analyze_cpp("int main() { int* p = 0; bool b = bool(p); return b; }\n")
                    .had_errors);

    // Pointer-to-scalar and record-to-scalar functional casts are stricter than
    // C-style casts: only bool may take a pointer, and only a conversion
    // operator may take a record to a scalar.
    CHECK(analyze_cpp("int main() { int* p = 0; int x = int(p); return x; }\n")
              .had_errors);
    CHECK(analyze_cpp("int main() { int* p = 0; double d = double(p); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { int x; };\n"
                      "int main() { S s = {1}; int x = int(s); return x; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { int x; };\n"
                      "int main() { S s = {1}; bool b = bool(s); return b; }\n")
              .had_errors);
    CHECK(analyze_cpp("typedef int* P;\n"
                      "int main() { P p = P(2.5); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { int x; }; typedef int* P;\n"
                      "int main() { S s = {1}; P p = P(s); return 0; }\n")
              .had_errors);
    // Relational pointer comparisons are not constant expressions, and
    // distinct objects are not equal addresses.
    CHECK(analyze_cpp("static int a, b;\n"
                      "static_assert(&a < &b, \"not constant\");\n")
              .had_errors);
    CHECK(analyze_cpp("static int a, b;\n"
                      "static_assert(&a == &b, \"distinct objects\");\n")
              .had_errors);
}

TEST_CASE("Sema allows run-time array bounds only in new expressions") {
    const auto valid = R"SRC(
struct S { int x; };
int main() {
    int n = 4;
    int* p = new int[n];
    delete[] p;
    int* pz = new int[n]();
    delete[] pz;
    int* q = new int[4]();
    delete[] q;
    S* records = new S[n]();
    delete[] records;
    return 0;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }
    CHECK(analyze_cpp("int main() { int n = 4; int values[n]; return 0; }\n")
              .had_errors);
}

TEST_CASE("Sema folds constexpr class construction and methods") {
    const auto valid = R"SRC(
struct P {
    int x;
    int y;
    constexpr P(int a, int b) : x(a), y(b) {}
    constexpr P() : x(3), y(4) {}
    constexpr int sum() const { int total = x + y; return total; }
    constexpr int scaled(int k) const { return k * sum(); }
    constexpr int magnitude() const { if (x < 0) return -x; return x; }
    constexpr P twice() const { return P(x * 2, y * 2); }
    int plain() const { return x + y; }
};
struct Delegate {
    int x;
    constexpr Delegate(int a) : x(a) {}
    constexpr Delegate() : Delegate(7) {}
};
struct FromBody {
    int x;
    constexpr FromBody(int a) { x = a * 2; }
};
struct Aggregate {
    int x;
    int y;
};
struct WithDefault {
    int x = 5;
    int y;
};
struct Brace {
    int x;
    int y;
};
constexpr P p(1, 2);
constexpr P q = P(5, 6);
constexpr WithDefault defaulted;
constexpr WithDefault defaulted_braced{};
constexpr Brace braced{2, 3};
constexpr P braced_constructor{4, 5};
constexpr int local_sum() {
    P local(4, 5);
    return local.sum();
}
static_assert(p.sum() == 3, "constexpr object method");
static_assert(q.sum() == 11, "constexpr object from temporary");
static_assert(P().sum() == 7, "default constructor");
static_assert(P(2, 3).scaled(4) == 20, "method calling method");
static_assert(P(-4, 0).magnitude() == 4, "conditional method");
static_assert(P(1, 2).x == 1, "field access on temporary");
static_assert(FromBody(3).x == 6, "constructor body assignment");
static_assert(P(2, 3).twice().x == 4, "method returning a record");
static_assert(Delegate().x == 7, "delegating constructor");
static_assert(Aggregate().x == 0, "aggregate value-initialisation");
static_assert(Aggregate().y == 0, "aggregate value-init second field");
static_assert(WithDefault().x == 5, "default member initializer");
static_assert(WithDefault().y == 0, "default member initializer tail");
static_assert(defaulted.x == 5 && defaulted.y == 0,
              "constexpr default member initializers");
static_assert(defaulted_braced.x == 5, "braced default construction");
static_assert(braced.x == 2 && braced.y == 3, "aggregate list initialisation");
static_assert(braced_constructor.sum() == 9, "constructor list initialisation");
static_assert(local_sum() == 9, "local constexpr object");
int main() { P r(7, 8); return r.sum() == 15 ? 0 : 1; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    // A method or constructor that is not constexpr cannot be used in a
    // constant expression.
    CHECK(analyze_cpp("struct P { int x; P(int a) : x(a) {} int get() const { return x; } };\n"
                      "static_assert(P(1).get() == 1, \"not constexpr\");\n")
              .had_errors);
    CHECK(analyze_cpp("struct P { int x; P(int a) : x(a) {} };\n"
                      "static_assert(P(1).x == 1, \"not constexpr constructor\");\n")
              .had_errors);
}

TEST_CASE("Sema resolves member-function pointers and their calls") {
    const auto valid = R"SRC(
struct C {
    int add(int x) { return x + 1; }
    int twice(int x) { return x * 2; }
    static int helper(int x) { return x + 3; }
};
struct D : C {};
typedef int (C::*PMF)(int);
constexpr PMF constant_pointer = &C::add;
static_assert(&C::add == &C::add, "same member function address");
static_assert(&C::add != &C::twice, "distinct member function addresses");
static_assert(&C::add != nullptr, "member function address is non-null");
static_assert(constant_pointer != nullptr, "constexpr member pointer");
static_assert(&C::helper == &C::helper, "static member function address");
int main() {
    auto static_pointer = &C::helper;
    auto inherited_static_pointer = &D::helper;
    if (static_pointer(1) != 4 || inherited_static_pointer(2) != 5) return 5;
    C c;
    C* cp = &c;
    PMF p = &C::add;
    auto q = &C::add;
    int (C::*r)(int) = &C::add;
    PMF null_pointer = nullptr;
    if (p == nullptr || !q) return 1;
    if (p != r || null_pointer != nullptr) return 2;
    D d;
    auto base = &D::add;
    C* base_object = &d;
    return ((c.*p)(1) == 2 && (cp->*q)(2) == 3 &&
            (c.*r)(3) == 4 && (d.*base)(4) == 5 &&
            (base_object->*base)(5) == 6) ? 0 : 3;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    CHECK_FALSE(analyze_cpp("struct V { virtual int f(int x) { return x; } };\n"
                            "int main() { auto p = &V::f; return 0; }\n")
                    .had_errors);
    CHECK(analyze_cpp("struct C { int f(int x) { return x; } int f(double x) { return 0; } };\n"
                      "int main() { C c; auto p = &C::f; return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int f(int x) { return x; } };\n"
                      "int main() { C c; int* p = 0; return (c.*p)(1); }\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int f(int x) { return x; } };\n"
                      "struct X { int f(int x) { return x; } };\n"
                      "int main() { C c; X x; auto p = &C::f; return (x.*p)(1); }\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int f(int x) { return x; } };\n"
                      "int main() { C c; auto p = &C::f; return (c.*p)(); }\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int f(int x) { return x; } };\n"
                      "int main() { auto p = &C::missing; return 0; }\n")
              .had_errors);
}

TEST_CASE("Sema resolves overloaded constexpr free functions") {
    const auto valid = R"SRC(
constexpr int pick(int x) { return x; }
constexpr double pick(double x) { return x + 0.5; }
constexpr int pick(int x, int y) { return x + y; }
constexpr double choose(int x) { return x; }
constexpr int choose(double x) { return 7; }
static_assert(pick(2) == 2, "int overload");
static_assert(pick(2.0) == 2.5, "double overload");
static_assert(pick(2, 3) == 5, "two-argument overload");
static_assert(choose(1) == 1, "int chooses double return");
static_assert(choose(1.0) == 7, "double chooses int return");
int runtime_calls() {
    return pick(4) + pick(2, 3) + (pick(2.0) == 2.5 ? 0 : 1);
}
int main() { return runtime_calls() == 9 ? 0 : 1; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    CHECK(analyze_cpp("constexpr int dup(int x) { return x; }\n"
                      "constexpr int dup(int y) { return y; }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int one(int x) { return x; }\n"
                      "constexpr int one(long x) { return 0; }\n"
                      "int main() { return one(\"text\"); }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int amb(int x) { return x; }\n"
                      "constexpr int amb(long x) { return 0; }\n"
                      "int main() { return amb(1.0); }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int amb(int x) { return x; }\n"
                      "constexpr int amb(long x) { return 0; }\n"
                      "static_assert(amb(1.0) == 0, \"ambiguous constant call\");\n")
              .had_errors);
}

TEST_CASE("Sema keeps a bit-field width separate from its default initializer") {
    const auto source = [](int expected_size) {
        return std::string(
                   "struct D {\n"
                   "    unsigned a : 3 = 5;\n"
                   "    unsigned b : 5 = 17;\n"
                   "    int x = 42;\n"
                   "};\n"
                   "static_assert(sizeof(D) == ") +
               std::to_string(expected_size) +
               ", \"packed layout\");\n"
               "int main() { D d; return d.a == 5 && d.b == 17 && d.x == 42 ? 0 : 1; }\n";
    };
    CHECK_FALSE(analyze_cpp(source(8), krc::target::TargetId::Kr32).had_errors);
    CHECK_FALSE(analyze_cpp(source(8), krc::target::TargetId::Kr232).had_errors);
    CHECK_FALSE(analyze_cpp(source(4), krc::target::TargetId::Kr216).had_errors);
    // A wrong expected size must make the same assertion fail.
    CHECK(analyze_cpp(source(12), krc::target::TargetId::Kr32).had_errors);
}

TEST_CASE("Sema evaluates constexpr arrays, default arguments and out-of-line methods") {
    const auto valid = R"SRC(
constexpr int table[3] = {4, 5, 6};
constexpr int zeroed[3]{};
constexpr char letters[] = "ab";
constexpr int grid[2][2] = {{1, 2}, {3, 4}};
struct Point { int x; int y; };
constexpr Point points[2] = {{7, 8}, {9, 10}};
struct Holder {
    int values[3] = {11, 12, 13};
    constexpr int sum() const { return values[0] + values[1] + values[2]; }
};
constexpr int total(const int* values, int count) {
    int sum = 0;
    for (int i = 0; i < count; ++i) sum += values[i];
    return sum;
}
constexpr int local_mutation() {
    int values[4] = {1, 2, 3, 4};
    int sum = 0;
    for (int i = 0; i < 4; ++i) sum += values[i];
    values[0] = 10;
    ++values[1];
    return sum + values[0] + values[1];
}
static_assert(table[2] == 6, "array element");
static_assert(zeroed[0] == 0 && zeroed[2] == 0, "zeroed array");
static_assert(letters[1] == 98 && letters[2] == 0, "string array");
static_assert(grid[1][0] == 3, "nested array");
static_assert(points[1].y == 10, "array of records");
static_assert(Holder().sum() == 36, "array member");
static_assert(total(table, 3) == 15, "array decay argument");
static_assert(total(table + 1, 2) == 11, "array pointee argument");
static_assert(*table == 4 && (table + 2) - table == 2, "array pointer operations");
static_assert(local_mutation() == 23, "local array mutation");

constexpr int defaulted(int a, int b = a * 2) { return a + b; }
constexpr int declared_default(int a, int b = 3);
constexpr int declared_default(int a, int b) { return a * b; }
static_assert(defaulted(3) == 9, "default argument references an earlier parameter");
static_assert(declared_default(4) == 12, "default argument declared on a prototype");

struct Widget {
    int value;
    constexpr Widget(int a, int b = a + 1) : value(b) {}
    constexpr Widget(int a, int b, int c) : value(a + b + c) {}
    constexpr int scaled(int k = value) const { return value * k; }
};
static_assert(Widget(4).value == 5, "constructor default argument");
static_assert(Widget(4).scaled() == 25, "method default argument reads a member");
static_assert(Widget(1, 2, 3).value == 6, "constructor arity overload");

struct OutOfLine {
    int value;
    constexpr OutOfLine(int a, int b = 2);
    constexpr int get(int k = 3) const;
    constexpr int pick(int x) const;
    constexpr int pick(double x) const;
};
constexpr OutOfLine::OutOfLine(int a, int b) : value(a * b) {}
constexpr int OutOfLine::get(int k) const { return value * k; }
constexpr int OutOfLine::pick(int x) const { return x; }
constexpr int OutOfLine::pick(double x) const { return (int)x + 10; }
static_assert(OutOfLine(5).value == 10, "out-of-line constructor default");
static_assert(OutOfLine(5).get() == 30, "out-of-line method default");
static_assert(OutOfLine(0).pick(2) == 2, "out-of-line int overload");
static_assert(OutOfLine(0).pick(2.0) == 12, "out-of-line double overload");

struct Overloaded {
    int tag;
    constexpr Overloaded(int) : tag(1) {}
    constexpr Overloaded(double) : tag(2) {}
    constexpr int pick(int x) const { return x; }
    constexpr int pick(double x) const { return (int)x + 20; }
};
static_assert(Overloaded(1).tag == 1 && Overloaded(1.0).tag == 2,
              "same-arity constructor overload");
static_assert(Overloaded(0).pick(2) == 2 && Overloaded(0).pick(2.0) == 22,
              "same-arity method overload");
int main() { return 0; }
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    // An out-of-range array index is not a constant expression, and a missing
    // default argument still leaves the call under-supplied.
    CHECK(analyze_cpp("constexpr int a[2] = {1, 2};\n"
                      "static_assert(a[2] == 0, \"out of range\");\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int f(int a, int b = 2) { return a + b; }\n"
                      "static_assert(f() == 0, \"missing argument\");\n")
              .had_errors);
}

TEST_CASE("Sema resolves overloaded member addresses and data member pointers") {
    const auto valid = R"SRC(
struct C {
    int x;
    int y;
    int add(int v) { return v + x; }
    int add(double v) { return 0; }
    static int pick(int v) { return v; }
    static int pick(double v) { return 0; }
};
typedef int (C::*PMI)(int);
typedef int (C::*PMD)(double);
typedef int (*SFI)(int);
typedef int (*SFD)(double);
typedef int C::*DataMember;
int C::*global_member = &C::y;
struct Pair { int a; int b; };
struct Holder { Pair pair; };
template<class T> struct Box { T value; int get() { return value; } };
int main() {
    C c;
    c.x = 1;
    c.y = 2;
    PMI pi = &C::add;
    PMD pd = &C::add;
    pi = &C::add;
    pd = &C::add;
    SFI si = &C::pick;
    SFD sd = &C::pick;
    DataMember py = &C::y;
    DataMember px = &C::x;
    auto auto_member = &C::y;
    c.*py = 9;
    int total = (c.*pi)(10) + (c.*pd)(1.0) + si(3) + sd(2.0) +
                (c.*py) + (c.*px) + (c.*auto_member);
    DataMember none = nullptr;
    if (none != nullptr || none == py || !py || py == px) return 1;
    Holder h;
    Pair Holder::*pair_member = &Holder::pair;
    (h.*pair_member).a = 5;
    Box<int> box;
    box.value = 7;
    int Box<int>::*data_member = &Box<int>::value;
    int (Box<int>::*method_member)() = &Box<int>::get;
    return total + (h.*pair_member).a + (box.*data_member) + (box.*method_member) ==
                   52
               ? 0
               : 3;
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }

    CHECK(analyze_cpp("struct C { int x; int y; };\n"
                      "int main() { auto p = &C::x; double C::*q = &C::y; return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct C { int x; };\n"
                      "int main() { int (C::*p)(int) = &C::x; return 0; }\n")
              .had_errors);
    // A virtual member address is a member pointer whose call dispatches
    // through the dynamic object's vtable slot.
    CHECK_FALSE(analyze_cpp("struct V { virtual int f() { return 1; } };\n"
                            "typedef int (V::*M)();\n"
                            "int main() { M m = &V::f; return 0; }\n")
                    .had_errors);
}

TEST_CASE("Sema accepts virtual and dependent member-pointer addresses") {
    const auto valid = R"SRC(
struct B {
    virtual int f(int x) { return x + 1; }
    virtual int g(int x) const { return x + 2; }
    virtual ~B() {}
};
struct D : B {
    int f(int x) override { return x + 3; }
    int g(int x) const override { return x + 4; }
};
struct C { int x; int add(int y) { return x + y; } };
template <class T>
int read(T& object, int T::*member) { return object.*member; }
template <class T>
int call(T& object, int (T::*method)(int), int argument) {
    return (object.*method)(argument);
}
template <class T> struct Holder { int T::*data; int (T::*method)(int); };
int main() {
    int (B::*f)(int) = &B::f;
    int (D::*df)(int) = &D::f;
    int (B::*g)(int) const = &B::g;
    D d;
    B* base = &d;
    Holder<C> holder;
    holder.data = &C::x;
    holder.method = &C::add;
    C c;
    c.x = 30;
    return (base->*f)(1) + (d.*df)(1) + (d.*g)(1) +
           read(c, holder.data) + call(c, holder.method, 2);
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }
    CHECK(analyze_cpp("struct V { virtual int f(int); };\n"
                      "int main() { auto p = &V::f; return (p == 0); }\n")
              .had_errors == false);
    CHECK(analyze_cpp("struct V { virtual int f(int); };\n"
                      "int main() { int (V::*p)(double) = &V::f; return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("template <class T>\n"
                      "int read(T& object, int T::*member) { return object.*member; }\n"
                      "int main() { return 0; }\n")
              .had_errors == false);
}

TEST_CASE("Sema resolves overloaded free-function addresses") {
    const auto valid = R"SRC(
int pick(int x) { return x + 1; }
double pick(double x) { return x + 0.5; }
constexpr int choose(int x) { return x; }
constexpr double choose(double x) { return x + 0.25; }
int apply(int (*fn)(int), int x) { return fn(x); }
int main() {
    int (*pi)(int) = &pick;
    double (*pd)(double) = &pick;
    int (*ci)(int) = &choose;
    double (*cd)(double) = &choose;
    return apply(&pick, pi(1)) + apply(&choose, ci(2)) +
           (pd(2.0) == 2.5 ? 0 : 1) + (cd(1.0) == 1.25 ? 0 : 2);
}
)SRC";
    for (const auto target : {krc::target::TargetId::Kr32,
                             krc::target::TargetId::Kr216,
                             krc::target::TargetId::Kr232}) {
        CHECK_FALSE(analyze_cpp(valid, target).had_errors);
    }
    CHECK(analyze_cpp("int f(int);\ndouble f(double);\n"
                      "int main() { int (*p)(int) = &f; return 0; }\n")
              .had_errors == false);
    CHECK(analyze_cpp("int f(int);\ndouble f(double);\n"
                      "int main() { auto p = &f; return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("int f(int);\n"
                      "int main() { double (*p)(double) = &f; return 0; }\n")
              .had_errors);
    // Ordinary free-function overloads share one symbol family too.
    const auto ordinary = R"SRC(
int pick(int x) { return x + 1; }
double pick(double x) { return x + 0.5; }
int main() { return pick(1) == 2 && pick(2.0) == 2.5 ? 0 : 1; }
)SRC";
    CHECK_FALSE(analyze_cpp(ordinary,
                            krc::target::TargetId::Kr32)
                    .had_errors);
}

TEST_CASE("Sema diagnoses excessively deep expression nesting") {
    // F1: 56 nested unary operators are accepted by the parser's unary depth
    // budget but exceed Sema's own recursion limit, so Sema must diagnose them
    // instead of recursing until the stack overflows.
    const auto result = analyze_cpp("int f() { return " + std::string(56, '!') + "1; }\n");
    CHECK(result.had_errors);
}

TEST_CASE("Sema rejects incompatible ordinary call arguments") {
    // H-02/F4: arity was checked but argument types were not. Incompatible
    // arguments to free functions, function pointers, member functions and
    // qualified member functions must be diagnosed.
    CHECK(analyze("void take(int); int main(void) { take(\"text\"); return 0; }\n").had_errors);
    CHECK(analyze("void take(int); int main(void) { take((int*)0); return 0; }\n").had_errors);
    CHECK(analyze("void take(int*); int main(void) { take(5); return 0; }\n").had_errors);
    CHECK_FALSE(analyze("void take(int*); int main(void) { take(0); return 0; }\n").had_errors);
    CHECK_FALSE(analyze("void take(double); int main(void) { take(1); return 0; }\n").had_errors);
    CHECK_FALSE(analyze("void take(const char*); int main(void) { take(\"ok\"); return 0; }\n").had_errors);
    CHECK_FALSE(analyze("void take(const void*); int main(void) { char buffer[4]; take(buffer); return 0; }\n")
                    .had_errors);

    CHECK(analyze_cpp("void take(int); int main() { void (*fn)(int) = take; fn(\"text\"); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { void take(int); }; int main() { struct S s; s.take(\"text\"); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { static void take(int); }; int main() { S::take(\"text\"); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct S { void take(double); }; int main() { struct S s; s.take(1); return 0; }\n")
              .had_errors == false);
}

TEST_CASE("Sema rejects incompatible initializers and return values") {
    // H-02/F4: analyze_initializer and ReturnStatement never compared the
    // expression type with the destination type.
    CHECK(analyze("int main(void) { int value = (char*)0; return value; }\n").had_errors);
    CHECK(analyze_cpp("int main() { int value = (char*)0; return value; }\n").had_errors);
    CHECK(analyze("int f(void) { int* p = (int*)4; return p; }\n").had_errors);
    CHECK(analyze("int* f(void) { int* p = (int*)4; return 5; }\n").had_errors);
    CHECK_FALSE(analyze("int f(void) { return 1.5; }\n").had_errors);
    CHECK_FALSE(analyze("int* f(void) { return 0; }\n").had_errors);
    CHECK_FALSE(analyze("void* f(void) { int* p = (int*)4; return p; }\n").had_errors);
}

TEST_CASE("Sema checks pointer conversions") {
    // M-08: integer-to-pointer requires a null pointer constant, and void* to
    // T* is a C conversion only, not an implicit C++ one.
    CHECK(analyze("int main(void) { int* p = 5; return p != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; return p != 0; }\n").had_errors);
    CHECK(analyze("int main(void) { int* p = 0; double* q = p; return q != 0; }\n").had_errors);
    CHECK(analyze("int main(void) { const int* p = 0; int* q = p; return q != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; const int* q = p; return q != 0; }\n").had_errors);

    CHECK(analyze_cpp("int main() { void* raw = (void*)0; int* p = raw; return p != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { void* raw = (void*)0; int* p = raw; return p != 0; }\n")
                    .had_errors);
    // A conditional with one pointer branch and a null-pointer-constant branch
    // is a pointer, not an integer.
    CHECK_FALSE(analyze("char* f(int c, char* p) { char* q = c ? 0 : p; return q; }\n").had_errors);
    CHECK_FALSE(analyze_cpp("char* f(int c, char* p) { char* q = c ? p : 0; return q; }\n").had_errors);
    // Every pointer converts to _Bool/bool in C and C++ (C 6.3.1.2 / [conv.bool]).
    CHECK_FALSE(analyze("int main(void) { int* p = 0; _Bool b = p; return b; }\n").had_errors);
    CHECK_FALSE(analyze_cpp("int main() { int* p = nullptr; bool b = p; return b; }\n").had_errors);
}

TEST_CASE("Sema rejects unrelated record conversions") {
    // H-03: conversion_rank returned rank 4 for any record-to-record pair
    // without looking for a converting constructor or conversion operator.
    CHECK(analyze_cpp("struct A { int x; }; struct B { int y; }; "
                      "void take(struct B); int main() { struct A a; take(a); return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct A { int x; }; struct B { int y; }; "
                      "int main() { struct A a; struct B b; b = a; return 0; }\n")
              .had_errors);

    // A real user-defined conversion remains viable.
    CHECK_FALSE(analyze_cpp("struct A { int x; }; struct B { int y; B(const A& a); }; "
                            "void take(struct B); int main() { struct A a; take(a); return 0; }\n")
                    .had_errors);
    CHECK(analyze_cpp("struct A { int x; }; struct B { int y; explicit B(const A& a); }; "
                      "void take(struct B); int main() { struct A a; take(a); return 0; }\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("struct B { int y; }; "
                            "struct A { int x; operator B() { struct B b; return b; } }; "
                            "void take(struct B); int main() { struct A a; take(a); return 0; }\n")
                    .had_errors);
    // Derived-to-base is a standard conversion and must stay viable.
    CHECK_FALSE(analyze_cpp("struct A { int x; }; struct B : A { int y; }; "
                            "void take(struct A); int main() { struct B b; take(b); "
                            "struct A* p = &b; return p != 0; }\n")
                    .had_errors);
}

TEST_CASE("Sema requires modifiable arithmetic operands for increment and decrement") {
    // M-10: ++/-- on a non-record operand fell through to `return operand`
    // without checking the lvalue or the operand type.
    CHECK(analyze("int main(void) { 5++; return 0; }\n").had_errors);
    CHECK(analyze("int main(void) { ++5; return 0; }\n").had_errors);
    CHECK(analyze("int main(void) { const int x = 0; x++; return 0; }\n").had_errors);
    CHECK(analyze("int main(void) { int x = 0; (x + 1)++; return 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int x = 0; x++; ++x; return x; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; p++; ++p; return p != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { double d = 0; d++; return 0; }\n").had_errors);
    CHECK(analyze("int main(void) { int* p = 0; return (p + 1)++; }\n").had_errors);
}

TEST_CASE("Sema checks assignment conversions") {
    // M-11: only lvalue-ness and constness were checked; the assigned value's
    // type was never compared with the destination type.
    CHECK(analyze("int main(void) { int* p = 0; int x = 0; x = p; return x; }\n").had_errors);
    CHECK(analyze("int main(void) { int x = 0; int* p = 0; p = x; return p != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; p = 0; return p != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int x = 0; int* p = 0; x = 1; p = 0; return x; }\n")
                    .had_errors);
    CHECK(analyze("int main(void) { int x = 0; x += (int*)0; return x; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; p += 1; return p != 0; }\n").had_errors);
}

TEST_CASE("Sema rejects invalid binary operands and types comparisons as bool in C++") {
    // M-12: ptr + ptr and 5 - ptr silently produced a pointer, shifts accepted
    // floating operands, and C++ comparisons/logical operators returned int.
    CHECK(analyze("int main(void) { int a[2]; int* p = a; int* q = a; return (p + q) != 0; }\n")
              .had_errors);
    CHECK(analyze("int main(void) { int* p = 0; return (5 - p) != 0; }\n").had_errors);
    CHECK(analyze("int main(void) { int* p = 0; return p * 2; }\n").had_errors);
    CHECK(analyze("int main(void) { double d = 1.5; return (d << 1) != 0; }\n").had_errors);
    CHECK(analyze("int main(void) { double d = 1.5; return (1 << d) != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int a[2]; int* p = a; return (p + 1) != 0; }\n").had_errors);
    CHECK_FALSE(analyze("int main(void) { int* p = 0; int* q = 0; return (p - q) != 0; }\n")
                    .had_errors);

    CHECK_FALSE(analyze("_Static_assert(sizeof(1 == 1) == sizeof(int), \"C comparison\");\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("static_assert(sizeof(1 == 1) == sizeof(bool), \"C++ comparison\");\n"
                            "static_assert(sizeof(1 && 2) == sizeof(bool), \"C++ logical\");\n"
                            "static_assert(sizeof(!1) == sizeof(bool), \"C++ not\");\n")
                    .had_errors);
}

TEST_CASE("Sema types std::min and std::max by explicit or common type") {
    // H-10 sema half: the result type is the explicit template argument when
    // given, otherwise the usual arithmetic common type of the operands.
    CHECK_FALSE(analyze_cpp(R"SRC(
static_assert(sizeof(std::min(1, 2.0)) == sizeof(double), "min common type");
static_assert(sizeof(std::max(2.0, 1)) == sizeof(double), "max common type");
static_assert(sizeof(std::min<double>(1, 2.0)) == sizeof(double),
              "explicit min type");
static_assert(sizeof(std::max<long>(1, 2)) == sizeof(long),
              "explicit max type");
int use() {
    double small = std::min(1, 2.5);
    long large = std::max<long>(1, 2);
    return (int)small + (int)large;
}
)SRC").had_errors);
}

TEST_CASE("Sema decodes octal and standard character escapes") {
    // M-01: the leading-zero octal case was shadowed and some escapes missing.
    CHECK_FALSE(analyze(
                    "_Static_assert('\\012' == 10, \"octal newline\");\n"
                    "_Static_assert('\\a' == 7 && '\\b' == 8 && '\\f' == 12 && "
                    "'\\v' == 11 && '\\x1f' == 31, \"standard escapes\");\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp(
                    "static_assert('\\012' == 10, \"octal newline\");\n"
                    "static_assert('\\a' == 7 && '\\x1f' == 31, \"escapes\");\n")
                    .had_errors);
}

TEST_CASE("Sema range-checks bit-field widths") {
    // M-13: any non-negative width was accepted and negatives were dropped.
    CHECK(analyze("struct S { int x : 33; }; int main(void) { return 0; }\n").had_errors);
    CHECK(analyze("struct S { int x : 0; }; int main(void) { return 0; }\n").had_errors);
    CHECK(analyze("struct S { int x : -1; }; int main(void) { return 0; }\n").had_errors);
    CHECK(analyze("struct S { unsigned short x : 17; }; int main(void) { return 0; }\n").had_errors);
    CHECK_FALSE(analyze("struct S { int x : 3; unsigned short y : 16; };\n"
                        "int main(void) { return 0; }\n")
                    .had_errors);
}

TEST_CASE("template parameters do not leak into file scope") {
    // M-15: template parameter names were inserted into file-scope typedef_names_
    // and never removed. They must be visible only while parsing the template.
    CHECK_FALSE(analyze_cpp("template <typename T> T identity(T value) { return value; }\n"
                            "int main() { return identity(1); }\n")
                    .had_errors);
    CHECK(analyze_cpp("template <typename T> T identity(T value) { return value; }\n"
                      "int main() { T value = 0; return value; }\n")
              .had_errors);
}

TEST_CASE("Sema overload resolution uses per-argument dominance") {
    // M-09: summing ranks picked pick(int, double) for (int, int) even though
    // pick(bool, bool) is better on the second argument and worse on the first.
    CHECK(analyze_cpp("void pick(int, double); void pick(bool, bool);\n"
                      "int main() { pick(1, 1); return 0; }\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("void pick(int, double); void pick(long, double);\n"
                            "int main() { pick(1, 1.0); return 0; }\n")
                    .had_errors);
}

TEST_CASE("Sema diagnoses non-constant if constexpr and unknown bases") {
    CHECK(analyze_cpp("int f(int x) { if constexpr (x) { return 1; } return 0; }\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("int f() { if constexpr (1) { return 1; } return 0; }\n")
                    .had_errors);
    CHECK(analyze_cpp("struct D : Missing { int x; }; int main() { return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("struct D : int { int x; }; int main() { return 0; }\n").had_errors);
    CHECK_FALSE(analyze_cpp("struct B { int x; }; struct D : B { int y; };\n"
                            "int main() { struct D d; d.x = 1; return d.x; }\n")
                    .had_errors);
}

TEST_CASE("Sema accepts new expressions of class template instances") {
    // DGX Medium: `new Box<int>(1)` did not parse because the template-id was
    // not treated as a type name in the new-expression path.
    CHECK_FALSE(analyze_cpp("template <typename T> struct Box { T value; };\n"
                            "Box<int>* make() { return new Box<int>(1); }\n"
                            "int main() { return make() != 0; }\n")
                    .had_errors);
}

TEST_CASE("declarator pointer qualifiers and trailing return types are preserved") {
    // M-05: `int * const p` lost its const and `auto f() -> T` discarded T.
    CHECK(analyze_cpp("int main() { int x = 0; int * const p = &x; p = 0; return 0; }\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("int main() { int x = 0; int * const p = &x; *p = 1; return *p; }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("int main() { int x = 0; int * volatile p = &x; p = 0; return 0; }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("auto f() -> double { return 1.5; }\n"
                            "int main() { double d = f(); return d > 0 ? 0 : 1; }\n")
                    .had_errors);
    // The trailing type is the function's return type, not a discarded token:
    // returning an integer from an int* function must be diagnosed.
    CHECK(analyze_cpp("auto f() -> int* { return 1; }\n"
                      "int main() { return 0; }\n")
              .had_errors);
}

TEST_CASE("Sema supports unary left and binary fold expressions") {
    // M-06: only unary right folds were recognized; `(... + pack)` and
    // `(init + ... + pack)` misparsed into errors.
    const auto valid = R"SRC(
template <typename... Ts>
int left_sum(Ts... values) { return (... + values); }
template <typename... Ts>
int binary_sum(Ts... values) { return (0 + ... + values); }
template <typename... Ts>
int binary_right_sum(Ts... values) { return (values + ... + 0); }
int use() {
    return left_sum(1, 2, 3) + binary_sum(1, 2, 3) +
           binary_right_sum(1, 2, 3);
}
)SRC";
    CHECK_FALSE(analyze_cpp(valid).had_errors);
}

TEST_CASE("Sema diagnoses non-void functions that fall off the end") {
    // F4 residual: a non-void C++ function whose body can flow off the end is
    // ill-formed. Conservative: switches/loops/try stay accepted rather than
    // risking a false positive, and main keeps its implicit return 0.
    CHECK(analyze_cpp("int f(int c) { if (c) return 1; }\n").had_errors);
    CHECK(analyze_cpp("int f() { int x = 0; x++; }\n").had_errors);
    CHECK_FALSE(analyze_cpp("int f(int c) { if (c) return 1; else return 2; }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("int f() { switch (1) { default: return 1; } }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("int main() { }\n").had_errors);
    CHECK_FALSE(analyze_cpp("void f() { }\n").had_errors);
    // C permits falling off a non-void function; keep accepting it there.
    CHECK_FALSE(analyze("int f(void) { }\n").had_errors);
}

TEST_CASE("Sema types no-return lambdas void and honors lambda trailing returns") {
    // M-07 / DGX Medium: lambdas with no return were typed int, and a trailing
    // return type on a lambda was not parsed or applied.
    CHECK_FALSE(analyze_cpp("int main() { auto f = []() { }; f(); return 0; }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp("int main() { auto f = []() -> double { return 1.5; }; "
                            "double d = f(); return d > 0 ? 0 : 1; }\n")
                    .had_errors);
    CHECK(analyze_cpp("int main() { auto f = []() -> int* { return 1; }; return 0; }\n")
              .had_errors);
}

TEST_CASE("Sema rejects signed overflow and out-of-range shifts in constant expressions") {
    // M-14 / DGX Low: signed overflow folded silently and host UB was reachable
    // from constant expressions.
    CHECK(analyze_cpp("constexpr int x = 2147483647 + 1; int main() { return x; }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr long long x = 9223372036854775807LL + 1;\n"
                      "int main() { return 0; }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int x = 1 << 40; int main() { return x; }\n")
              .had_errors);
    CHECK(analyze_cpp("constexpr int x = 2147483647 * 2; int main() { return x; }\n")
              .had_errors);
    CHECK_FALSE(analyze_cpp("constexpr int x = 2147483646 + 1;\n"
                            "int main() { return x == 2147483647 ? 0 : 1; }\n")
                    .had_errors);
}

TEST_CASE("_Generic result type follows the selected association") {
    // DGX Low: the result type was always the first association's.
    CHECK_FALSE(analyze(
                    "_Static_assert(sizeof(_Generic(1.0, int: 1, double: 2.0)) == "
                    "sizeof(double), \"double association\");\n"
                    "_Static_assert(sizeof(_Generic(1.0, int: 1, default: 2.0)) == "
                    "sizeof(double), \"default association\");\n")
                    .had_errors);
    CHECK_FALSE(analyze(
                    "int main(void) { int *p = _Generic(1.0, int: (int*)0, "
                    "double: (int*)0); return p != 0; }\n")
                    .had_errors);
}

TEST_CASE("string literal array bounds count decoded escapes once") {
    // DGX Low: string_literal_length counted escape spellings rather than bytes.
    CHECK_FALSE(analyze("char a[] = \"\\x41\\101\";\n"
                        "_Static_assert(sizeof(a) == 3, \"escape length\");\n")
                    .had_errors);
    CHECK_FALSE(analyze("char b[] = \"a\\n\";\n"
                        "_Static_assert(sizeof(b) == 3, \"newline length\");\n")
                    .had_errors);
}

TEST_CASE("huge template value arguments do not throw from std::stoll") {
    // Basalt Low: unguarded std::stoll in template value deduction.
    const auto result = analyze_cpp(
        "template <int N> int value() { return N; }\n"
        "int main() { return value<999999999999999999999999999>(); }\n");
    CHECK(result.had_errors);
}

TEST_CASE("template return type with a parameter pack remains a function template") {
    // Regression: scoping template parameters (M-15) made `Box<T> make_box(...)`
    // look like a constructor-initialized declaration because the pack parameter
    // name was no longer in file-scope typedef_names_. paren_is_initializer must
    // ask is_typedef_name so active template parameters still count as types.
    const auto result = analyze_cpp(
        "template <typename T> struct Box { T value; };\n"
        "template <typename T, typename... Args> Box<T> make_box(Args... args) "
        "{ return Box<T>(); }\n"
        "int main() { return 0; }\n");
    CHECK_FALSE(result.had_errors);
}

TEST_CASE("conversion checks accept converting constructors with defaulted trailing parameters") {
    // V-05 regression: Conv(int, int = 2) accepts `Conv x = 3` and `return 3`.
    CHECK_FALSE(analyze_cpp(
                    "struct Conv { int v; Conv(int a, int b = 2) : v(a * 10 + b) {} };\n"
                    "Conv return_conv() { return 3; }\n"
                    "int main() { Conv converted = 3; return converted.v == 32 ? 0 : 1; }\n")
                    .had_errors);
    // A constructor still needs at most one required parameter.
    CHECK(analyze_cpp(
              "struct NeedsTwo { int v; NeedsTwo(int a, int b) : v(a + b) {} };\n"
              "int main() { NeedsTwo bad = 3; return 0; }\n")
              .had_errors);
}

TEST_CASE("braced-init-list arguments and returns initialize aggregate parameters") {
    // V-05 regression: {9, 8} was typed as int before conversion checking.
    CHECK_FALSE(analyze_cpp(
                    "struct Pair { int x; int y; };\n"
                    "int sum_pair(Pair p) { return p.x * 10 + p.y; }\n"
                    "Pair make_pair() { return {1, 2}; }\n"
                    "struct Holder { int get(Pair p) const { return p.x * 10 + p.y; } };\n"
                    "int main() { Holder h; return sum_pair({9, 8}) + h.get({4, 6}); }\n")
                    .had_errors);
}

TEST_CASE("atomic pointer fetch_add/fetch_sub accept an integer pointer delta") {
    // V-05 regression: C11 7.17.7.5 allows an integer delta for atomic pointers.
    CHECK_FALSE(analyze(
                    "int *slot;\n"
                    "int main(void) {\n"
                    "  int *a = __atomic_fetch_add(&slot, 1, 0);\n"
                    "  int *b = __atomic_add_fetch(&slot, 2, 0);\n"
                    "  int *c = __atomic_fetch_sub(&slot, 1, 0);\n"
                    "  int *d = __atomic_sub_fetch(&slot, 2, 0);\n"
                    "  return a != 0 || b != 0 || c != 0 || d != 0;\n"
                    "}\n")
                    .had_errors);
    // The delta must still be an integer, not a pointer.
    CHECK(analyze("int *slot; int main(void) { return __atomic_fetch_add(&slot, slot, 0) != 0; }\n")
              .had_errors);
}

TEST_CASE("V-05 conversion follow-ups: postfix operators, nullptr constructors, arithmetic conversions") {
    // Postfix `counter++` selects operator++(int) and takes its return type.
    CHECK_FALSE(analyze_cpp(
                    "class Counter { public:\n"
                    "  Counter(int value) : value_(value) {}\n"
                    "  int operator++() { value_ = value_ + 1; return value_; }\n"
                    "  int operator++(int) { int old = value_; value_ = value_ + 1; return old; }\n"
                    "  int get() const { return value_; }\n"
                    " private: int value_;\n"
                    "};\n"
                    "int main() { Counter counter(3); int old = counter++; return old * 10 + counter.get(); }\n")
                    .had_errors);
    // nullptr (and integer literal 0) reach a pointer parameter through a
    // converting constructor; a non-null integer does not.
    CHECK_FALSE(analyze_cpp(
                    "struct S { int *pointer; S(int *input) : pointer(input) {} };\n"
                    "int main() { S s = nullptr; return s.pointer == nullptr ? 0 : 1; }\n")
                    .had_errors);
    CHECK_FALSE(analyze_cpp(
                    "struct S { int *pointer; S(int *input) : pointer(input) {} };\n"
                    "int main() { S s = 0; return 0; }\n")
                    .had_errors);
    CHECK(analyze_cpp(
              "struct S { int *pointer; S(int *input) : pointer(input) {} };\n"
              "int main() { S s = 1; return 0; }\n")
              .had_errors);
    // A record conversion operator makes a temporary usable in built-in
    // arithmetic on either side.
    CHECK_FALSE(analyze_cpp(
                    "struct S { int value; S(int input) : value(input) {} "
                    "operator int() const { return value; } };\n"
                    "S make() { return {7}; }\n"
                    "int main() { return make() + 1 + (1 + make()); }\n")
                    .had_errors);
    // A record with no conversion still cannot be returned as int.
    CHECK(analyze(
              "struct Plain { int value; };\n"
              "Plain make(void) { Plain p; p.value = 7; return p; }\n"
              "int take(void) { return make(); }\n")
              .had_errors);
}
