#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "doctest.h"
#include "krc/frontend/ast.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/parser.h"
#include "krc/frontend/preprocessor.h"
#include "krc/frontend/source_manager.h"
#include "krc/target/target.h"

using krc::frontend::AstKind;
using krc::frontend::DiagnosticEngine;
using krc::frontend::Parser;
using krc::frontend::Preprocessor;
using krc::frontend::SourceManager;

namespace {

struct Parsed {
    std::unique_ptr<krc::frontend::AstNode> root;
    bool had_errors = false;
};

Parsed parse(std::string source) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.c", std::move(source));
    Preprocessor preprocessor(sources, diagnostics,
                              krc::target::get_target(krc::target::TargetId::Kr32));
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources);
    auto root = parser.parse_translation_unit();
    return Parsed{std::move(root), diagnostics.has_errors()};
}

Parsed parse_cpp(std::string source) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.cpp", std::move(source));
    Preprocessor preprocessor(sources, diagnostics,
                              krc::target::get_target(krc::target::TargetId::Kr32));
    auto tokens = preprocessor.preprocess(file);
    Parser parser(std::move(tokens), diagnostics, sources, true);
    auto root = parser.parse_translation_unit();
    return Parsed{std::move(root), diagnostics.has_errors()};
}

}  // namespace

TEST_CASE("a constructor declaration records its parameter types") {
    // The declaration used to keep only the arity, so a call in another
    // translation unit could not match it and became aggregate initialization.
    const auto result = parse_cpp("struct T { explicit T(int a, double b); };\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);

    const krc::frontend::AstNode* constructor = nullptr;
    const auto visit = [&](const auto& self, const krc::frontend::AstNode& node) -> void {
        if (node.kind == AstKind::MemberDeclaration && node.children.size() == 2) {
            const auto* declarator = node.children[1].get();
            if (declarator != nullptr && declarator->kind == AstKind::FunctionDeclarator) {
                for (const auto& label : declarator->labels) {
                    if (label == "constructor") {
                        constructor = declarator;
                    }
                }
            }
        }
        for (const auto& child : node.children) {
            if (child) {
                self(self, *child);
            }
        }
    };
    visit(visit, *result.root);
    REQUIRE(constructor != nullptr);
    std::size_t parameters = 0;
    for (const auto& child : constructor->children) {
        if (child && child->kind == AstKind::ParameterDeclaration) {
            ++parameters;
        }
    }
    CHECK(parameters == 2);
}

TEST_CASE("parser accepts a simple function definition") {
    const auto result = parse("int main(void) { return 0; }\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    REQUIRE(result.root->children.size() == 1);
    CHECK(result.root->children[0]->kind == AstKind::FunctionDefinition);
    CHECK(result.root->children[0]->text == "main");
}

TEST_CASE("parser accepts the KR32 hello world program") {
    const auto result = parse(R"SRC(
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
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    CHECK(result.root->children.size() == 3);
    CHECK(result.root->children[0]->kind == AstKind::Declaration);
    CHECK(result.root->children[2]->kind == AstKind::FunctionDefinition);
}

TEST_CASE("parser accepts typedefs, structs, enums, and initializers") {
    const auto result = parse(R"SRC(
typedef struct Point { int x; int y; } Point;
Point p = {1, 2};
enum Color { Red, Green = 2 };
int main(void) {
    struct Point q;
    q.x = p.y;
    return q.x;
}
)SRC");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    CHECK(result.root->children.size() == 4);
}

TEST_CASE("parser accepts control flow and compound assignments") {
    const auto result = parse(R"SRC(
int f(int n) {
    int total = 0;
    for (int i = 0; i < n; i++) {
        if (i % 2 == 0) {
            total += i;
        } else {
            total -= i;
        }
    }
    do {
        total++;
    } while (total < 0);
    switch (total) {
    case 0:
        break;
    default:
        return total;
    }
    return total;
}
)SRC");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    REQUIRE(result.root->children.size() == 1);
    CHECK(result.root->children[0]->kind == AstKind::FunctionDefinition);
}

TEST_CASE("parser accepts arrays, function pointers, and calls") {
    const auto result = parse(R"SRC(
int (*fp)(int);
int a[3] = {1, 2, 3};
int main(void) {
    return fp(a[0]);
}
)SRC");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    CHECK(result.root->children.size() == 3);
}

TEST_CASE("parser accepts pointer-returning function definitions") {
    const auto result = parse("struct Node *new_node(void) { return 0; }\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    REQUIRE(result.root->children.size() == 1);
    CHECK(result.root->children[0]->kind == AstKind::FunctionDefinition);
    CHECK(result.root->children[0]->text == "new_node");
}

TEST_CASE("parser reports a missing semicolon") {
    const auto result = parse("int x = 1\nint main(void) { return x; }\n");
    CHECK(result.had_errors);
}

TEST_CASE("AST dump names the function") {
    const auto result = parse("int main(void) { return 0; }\n");
    REQUIRE(result.root);
    std::ostringstream out;
    krc::frontend::dump_ast(*result.root, out);
    CHECK(out.str().find("FunctionDefinition 'main'") != std::string::npos);
}

TEST_CASE("a declaration follows a label as a statement") {
    // In C++ a declaration is a statement, so `label: T object;` must parse;
    // it used to be read as an expression statement and rejected at the
    // declarator.
    const auto result = parse_cpp(R"SRC(
struct Value { int number; };
int main() {
label:
    Value value;
    return value.number;
}
)SRC");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    const krc::frontend::AstNode* label = nullptr;
    const auto visit = [&](const auto& self, const krc::frontend::AstNode& node) -> void {
        if (node.kind == AstKind::LabelStatement) {
            label = &node;
        }
        for (const auto& child : node.children) {
            if (child) {
                self(self, *child);
            }
        }
    };
    visit(visit, *result.root);
    REQUIRE(label != nullptr);
    CHECK(label->text == "label");
    REQUIRE(label->children.size() == 1);
    REQUIRE(label->children.front() != nullptr);
    CHECK(label->children.front()->kind == AstKind::Declaration);
}

TEST_CASE("parser splits fused '>>' in template argument lists") {
    // H-01/F3: the lexer emits '>>' and '>>>' as single punctuators. Every
    // template scanner used to look only for a standalone '>', so a nested
    // template-id ran past its closing brackets and consumed the rest of the
    // declaration (or file).
    const auto nested_declaration = parse_cpp(R"SRC(
template <typename T> struct Box { T value; };
Box<Box<int>> nested;
Box<Box<Box<int>>> deep;
int main() { return 0; }
)SRC");
    CHECK_FALSE(nested_declaration.had_errors);
    REQUIRE(nested_declaration.root);
    // The first template's parameter stub is emitted as a top-level declaration
    // alongside the four source declarations below.
    CHECK(nested_declaration.root->children.size() >= 4);

    const auto cast = parse_cpp(R"SRC(
template <typename T> struct Box { T value; };
int main() {
    Box<Box<int>>* pointer = static_cast<Box<Box<int>>*>(0);
    return pointer != 0;
}
)SRC");
    CHECK_FALSE(cast.had_errors);

    const auto explicit_call = parse_cpp(R"SRC(
template <typename T> int pick(T value) { return value; }
int main() { return pick<Box<int>>(1); }
)SRC");
    CHECK_FALSE(explicit_call.had_errors);

    const auto qualified = parse_cpp(R"SRC(
template <typename T> struct Outer { static int pick(); };
int main() { return Outer<Inner<int>>::pick(); }
)SRC");
    CHECK_FALSE(qualified.had_errors);

    const auto specialization = parse_cpp(R"SRC(
template <typename T> struct Box;
template <typename T> struct Wrap;
template <typename T> struct Box<Wrap<T>> { int value; };
)SRC");
    CHECK_FALSE(specialization.had_errors);

    const auto template_parameter_default = parse_cpp(R"SRC(
template <typename T> struct Box { T value; };
template <typename T = Box<int>> struct Holder { T value; };
Holder<int> holder;
)SRC");
    CHECK_FALSE(template_parameter_default.had_errors);
}

TEST_CASE("parser diagnoses excessively deep nesting") {
    // F1: hostile input used to recurse until the host stack overflowed. Past
    // the nesting limit the parser must stop with a diagnostic instead.
    const std::string parens = std::string(600, '(') + "1" + std::string(600, ')');
    const auto expression = parse_cpp("int f() { return " + parens + "; }\n");
    CHECK(expression.had_errors);

    std::string blocks;
    for (int index = 0; index < 600; ++index) {
        blocks += '{';
    }
    blocks += "return 0;";
    for (int index = 0; index < 600; ++index) {
        blocks += '}';
    }
    const auto statements = parse("int main(void) " + blocks + "\n");
    CHECK(statements.had_errors);

    // dump_ast is recursive too, but gets a bounded rendering. 56 unary
    // operators parse (the expression tree is the hostile shape here) and the
    // dump must stop rather than walk an unlimited tree.
    const auto deep_unary = parse_cpp("int f() { return " + std::string(56, '!') + "1; }\n");
    CHECK_FALSE(deep_unary.had_errors);
    REQUIRE(deep_unary.root);
    std::ostringstream out;
    krc::frontend::dump_ast(*deep_unary.root, out);
    CHECK(out.str().find("too deep") != std::string::npos);
    auto copy = krc::frontend::clone_ast(*deep_unary.root);
    REQUIRE(copy);
}

TEST_CASE("parser recovery does not consume the token after a terminator") {
    // M-04: synchronize() consumed a ';' and its callers advanced again,
    // dropping the first token of the next declaration. The following valid
    // function must survive recovery from the bad using-alias declaration.
    const auto result = parse_cpp("using = int;\nint good() { return 1; }\n");
    CHECK(result.had_errors);
    REQUIRE(result.root);
    bool found_good = false;
    for (const auto& child : result.root->children) {
        if (child && child->kind == AstKind::FunctionDefinition &&
            child->text == "good") {
            found_good = true;
        }
    }
    CHECK(found_good);
}

TEST_CASE("adjacent string literals keep a wide prefix and reject mixed prefixes") {
    // DGX Medium: mixed-prefix concatenation dropped the wide prefix when the
    // ordinary literal came first.
    const auto result = parse_cpp("const char* s = \"a\" L\"b\";\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    std::ostringstream out;
    krc::frontend::dump_ast(*result.root, out);
    CHECK(out.str().find("StringLiteral 'L\"ab\"'") != std::string::npos);

    const auto mixed = parse_cpp("const char* s = L\"a\" u\"b\";\n");
    CHECK(mixed.had_errors);
}

TEST_CASE("static_assert message must be a string and pure specifiers must be zero") {
    CHECK(parse("_Static_assert(1, 5);\n").had_errors);
    CHECK_FALSE(parse("_Static_assert(1, \"ok\");\n").had_errors);
    CHECK(parse_cpp("struct S { virtual void f() = 5; };\n").had_errors);
    CHECK_FALSE(parse_cpp("struct S { virtual void f() = 0; };\n").had_errors);
}

TEST_CASE("lambda parameter lists accept a trailing comma") {
    const auto result = parse_cpp("auto f = [](int value,) { return value; };\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.root);
    CHECK_FALSE(result.root->children.empty());
}
