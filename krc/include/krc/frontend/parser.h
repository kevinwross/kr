#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "krc/frontend/ast.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/lexer.h"
#include "krc/frontend/source_manager.h"

namespace krc::frontend {

class Parser {
public:
    Parser(std::vector<Token> tokens, DiagnosticEngine& diagnostics,
           const SourceManager& sources, bool cxx_mode = false);

    [[nodiscard]] std::unique_ptr<AstNode> parse_translation_unit();
    [[nodiscard]] bool had_error() const { return had_error_; }

private:
    // Hostile input can nest expressions or statements arbitrarily far. Each
    // recursive production has its own budget so a legitimate deep expression
    // is not penalised by unrelated constructs, and exceeding the budget stops
    // parsing with one diagnostic instead of overflowing the host stack.
    // These budgets are deliberately modest: each nested construct costs
    // several host stack frames in a Debug build, and the default Windows stack
    // is 1 MiB. Real sources stay far below 64; the limits stop hostile input
    // well before the stack does.
    static constexpr int kMaxExpressionNesting = 64;
    static constexpr int kMaxUnaryNesting = 64;
    static constexpr int kMaxAssignmentNesting = 64;
    static constexpr int kMaxConditionalNesting = 64;
    static constexpr int kMaxStatementNesting = 64;
    static constexpr int kMaxDeclaratorNesting = 64;

    struct NestingGuard {
        int& depth;
        explicit NestingGuard(int& value) : depth(value) { ++depth; }
        ~NestingGuard() { --depth; }
    };
    [[nodiscard]] bool enter_nesting(int& depth, int limit, std::string_view what);

    [[nodiscard]] const Token& peek(std::size_t lookahead = 0) const;
    [[nodiscard]] bool at_end() const;
    [[nodiscard]] bool check(std::string_view spelling) const;
    [[nodiscard]] bool check_keyword(std::string_view spelling) const;
    bool match(std::string_view spelling);
    bool expect(std::string_view spelling, std::string_view context);
    // The lexer fuses adjacent '>' tokens into '>>' and '>>>'. Template
    // scanners must treat those as closing several open template-argument
    // lists, not as one opaque token.
    [[nodiscard]] bool check_angle_close() const;
    // Applies the current '>', '>>' or '>>>' to `depth` (the number of open
    // template-argument lists including the one being scanned). Closers that
    // end an inner list are appended to `spelling`, with the same separating
    // space the scanners use between tokens. Excess closers remain in the token
    // stream by splitting the token in place, so an enclosing scanner still
    // sees them. Returns true once `depth` reaches zero.
    bool consume_angle_close(int& depth, std::string* spelling = nullptr);
    void error(const Token& token, std::string message);
    void synchronize();

    [[nodiscard]] std::unique_ptr<AstNode> parse_external_declaration();
    [[nodiscard]] std::unique_ptr<AstNode> parse_declaration();
    [[nodiscard]] std::unique_ptr<AstNode> parse_decl_specifiers();
    // Consumes <...> after a template name and returns each argument's token
    // text, joined by single spaces (ADR 0031, ADR 0032).
    std::vector<std::string> parse_template_argument_list();
    [[nodiscard]] std::unique_ptr<AstNode> parse_declarator(bool allow_abstract);
    // Parses a parameter list after its "(" has been consumed, through the
    // closing ")", and returns whether it is a prototype (parameters or
    // `(void)`). Shared by a function declarator and an in-class constructor
    // declaration, so both record the same parameter types.
    bool parse_parameter_list(AstNode& function);
    [[nodiscard]] std::unique_ptr<AstNode> parse_initializer();
    [[nodiscard]] std::unique_ptr<AstNode> parse_initializer_list();
    [[nodiscard]] std::unique_ptr<AstNode> parse_compound_statement();
    [[nodiscard]] std::unique_ptr<AstNode> parse_statement();
    [[nodiscard]] std::unique_ptr<AstNode> parse_try_statement();
    [[nodiscard]] std::unique_ptr<AstNode> parse_throw_statement();
    [[nodiscard]] std::unique_ptr<AstNode> parse_struct_specifier(bool is_union);
    [[nodiscard]] std::unique_ptr<AstNode> parse_enum_specifier();
    [[nodiscard]] std::unique_ptr<AstNode> parse_member_declaration();
    [[nodiscard]] std::unique_ptr<AstNode> parse_static_assert();
    [[nodiscard]] std::unique_ptr<AstNode> parse_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_assignment_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_conditional_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_binary_expression(int minimum_precedence);
    [[nodiscard]] std::unique_ptr<AstNode> parse_unary_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_postfix_expression();
    // Applies the postfix operators (subscript, call, member, increment) to an
    // already-parsed expression. Cast and `typeid` results use it so that
    // `static_cast<T>(x).m` and `typeid(x).name()` parse.
    [[nodiscard]] std::unique_ptr<AstNode> parse_postfix_tail(
        std::unique_ptr<AstNode> expression);
    [[nodiscard]] std::unique_ptr<AstNode> parse_primary_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_argument_list();
    [[nodiscard]] std::unique_ptr<AstNode> parse_type_name();
    [[nodiscard]] std::unique_ptr<AstNode> parse_generic_selection();
    [[nodiscard]] std::unique_ptr<AstNode> parse_lambda_expression();
    [[nodiscard]] std::unique_ptr<AstNode> parse_offsetof_expression();

    [[nodiscard]] bool is_declaration_start() const;
    [[nodiscard]] bool is_type_name_start() const;
    // Whether the parenthesis at `offset` opens a parenthesized initializer
    // rather than a parameter declaration.
    [[nodiscard]] bool paren_is_initializer(const AstNode& specifiers,
                                            std::size_t offset) const;
    [[nodiscard]] bool is_typedef_name(std::string_view name) const;
    // Whether the token at `offset` names a type that can head a C++
    // functional cast: a single-token simple-type-specifier keyword (including
    // `void`), or a typedef whose unqualified type is a scalar, pointer,
    // reference, enum, array or function. Class typedefs stay on the
    // call-expression path so their constructors keep working.
    [[nodiscard]] bool is_functional_cast_type_name_at(std::size_t offset) const;
    [[nodiscard]] bool is_shadowed_local(std::string_view name) const;
    void push_parameter_scope(const AstNode& declarator);
    [[nodiscard]] std::unique_ptr<AstNode> parse_function_body(
        const AstNode& declarator);
    void record_declared_names(const AstNode& declaration);
    // Whether the `(` at `offset` opens a pointer/pointer-to-function/array
    // declarator (`(*)(int)`, `(*)[4]`) rather than a functional-cast operand
    // (`int(*p)`). Used to tell a C-style cast from a parenthesised functional
    // cast.
    [[nodiscard]] bool starts_pointer_declarator(std::size_t offset) const;
    // Whether a declaration's specifiers name a scalar type by syntax (builtin
    // arithmetic keywords or a previously recorded scalar typedef), with no
    // struct/union/enum specifier and no pointer/array/function declarator.
    [[nodiscard]] bool specifiers_are_scalar_type(const AstNode& specifiers) const;
    [[nodiscard]] bool is_assignment_operator(std::string_view spelling) const;
    [[nodiscard]] int precedence(std::string_view spelling) const;

    void skip_balanced_parens();
    void skip_attributes();
    // Consumes a `noexcept` specification at the current token and answers
    // whether it is the literal `noexcept(false)`. Bare `noexcept` and any other
    // parenthesised expression answer false: the expression is not evaluated
    // (ADR 0068 models only the implicit specification and this opt-out).
    bool parse_noexcept_specifier();
    [[nodiscard]] std::string declarator_name(const AstNode& declarator) const;
    void register_typedefs(const AstNode& specifiers, const AstNode& declaration);

    std::vector<Token> tokens_;
    DiagnosticEngine& diagnostics_;
    const SourceManager& sources_;
    std::size_t position_ = 0;
    std::unordered_set<std::string> typedef_names_;
    std::unordered_set<std::string> scalar_typedef_names_;
    // Pointer/reference/enum/void typedefs that head a functional cast, and
    // array/function typedefs whose functional cast is invalid but must still
    // parse as a cast so analysis can diagnose it.
    std::unordered_set<std::string> cast_typedef_names_;
    std::unordered_set<std::string> invalid_cast_typedef_names_;
    std::unordered_set<std::string> class_names_;
    // Names declared by non-typedef declarations in the scopes currently being
    // parsed. A local variable or parameter hides a typedef of the same name,
    // so `T(x)` is a call through that object rather than a functional cast.
    std::vector<std::unordered_set<std::string>> local_scopes_;
    std::string current_class_name_;
    bool specifiers_have_typedef_ = false;
    bool cxx_mode_ = false;
    int expression_depth_ = 0;
    int unary_depth_ = 0;
    int assignment_depth_ = 0;
    int conditional_depth_ = 0;
    int statement_depth_ = 0;
    int declarator_depth_ = 0;
    bool nesting_reported_ = false;
    // Template parameter names whose int substitution has been emitted.
    std::unordered_set<std::string> template_stubs_;
    // Template parameter names visible while parsing the template's own
    // declaration. They are scoped here rather than left in typedef_names_ so
    // a template parameter never leaks into the surrounding file scope.
    std::vector<std::unordered_set<std::string>> template_parameter_scopes_;
    bool had_error_ = false;
};

}  // namespace krc::frontend
