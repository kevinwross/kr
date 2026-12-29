#include "krc/frontend/parser.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace krc::frontend {

namespace {

bool is_storage_specifier(std::string_view text) {
    return text == "typedef" || text == "extern" || text == "static" || text == "auto" ||
           text == "register" || text == "_Thread_local";
}

bool is_function_specifier(std::string_view text) {
    return text == "inline" || text == "_Noreturn" || text == "__inline" ||
           text == "constexpr" || text == "explicit" || text == "noexcept" ||
           text == "final";
}

bool is_qualifier(std::string_view text) {
    return text == "const" || text == "volatile" || text == "restrict" ||
           text == "__restrict" || text == "_Atomic";
}

bool is_type_specifier(std::string_view text) {
    return text == "void" || text == "char" || text == "short" || text == "int" ||
           text == "long" || text == "float" || text == "double" || text == "signed" ||
           text == "unsigned" || text == "_Bool" || text == "bool" || text == "_Complex" ||
           text == "_Imaginary" || text == "struct" || text == "union" || text == "enum";
}

// The single-token simple-type-specifiers that can head a C++ functional cast
// with a parenthesised operand: `bool(x)`, `int(x)`, `double(x)`, `void(x)` and
// their value-initialising `T()` form. Multi-word spellings such as
// `unsigned long(x)` are not functional casts in the C++ grammar. Typedef
// names are recognized separately from the typedef table; class typedefs keep
// the call-expression path that constructs record temporaries.
bool is_keyword_functional_cast_type(std::string_view text) {
    return text == "bool" || text == "_Bool" || text == "char" || text == "short" ||
           text == "int" || text == "long" || text == "signed" || text == "unsigned" ||
           text == "float" || text == "double" || text == "void";
}

bool is_decl_specifier_keyword(std::string_view text) {
    return is_storage_specifier(text) || is_function_specifier(text) ||
           is_qualifier(text) || is_type_specifier(text) || text == "_Alignas";
}
bool contains_function_declarator(const AstNode& declarator) {
    if (declarator.kind == AstKind::FunctionDeclarator) {
        return true;
    }
    for (const auto& child : declarator.children) {
        if (child && contains_function_declarator(*child)) {
            return true;
        }
    }
    return false;
}

}  // namespace

Parser::Parser(std::vector<Token> tokens, DiagnosticEngine& diagnostics,
               const SourceManager& sources, bool cxx_mode)
    : tokens_(std::move(tokens)), diagnostics_(diagnostics), sources_(sources),
      cxx_mode_(cxx_mode) {}

const Token& Parser::peek(std::size_t lookahead) const {
    static const Token eof{TokenKind::Eof, {}, SourceLocation{}};
    const auto index = position_ + lookahead;
    return index < tokens_.size() ? tokens_[index] : eof;
}

bool Parser::at_end() const { return peek().is_eof(); }

bool Parser::check(std::string_view spelling) const { return peek().text == spelling; }

bool Parser::check_keyword(std::string_view spelling) const {
    return peek().kind == TokenKind::Keyword && peek().text == spelling;
}

bool Parser::match(std::string_view spelling) {
    if (!check(spelling)) {
        return false;
    }
    ++position_;
    return true;
}

bool Parser::expect(std::string_view spelling, std::string_view context) {
    if (match(spelling)) {
        return true;
    }
    error(peek(), "expected '" + std::string(spelling) + "' " + std::string(context));
    return false;
}

bool Parser::enter_nesting(int& depth, int limit, std::string_view what) {
    if (depth < limit) {
        return true;
    }
    if (!nesting_reported_) {
        nesting_reported_ = true;
        error(peek(), std::string(what) + " nesting is too deep (limit " +
                         std::to_string(limit) + ")");
    }
    // Stop parsing: each enclosing production unwinds on the end-of-stream
    // token without consuming the hostile input one level at a time.
    position_ = tokens_.size();
    return false;
}

bool Parser::check_angle_close() const {
    const auto& text = peek().text;
    return text == ">" || text == ">>" || text == ">>>";
}

bool Parser::consume_angle_close(int& depth, std::string* spelling) {
    if (depth <= 0 || !check_angle_close()) {
        return depth <= 0;
    }
    const int closers = static_cast<int>(peek().text.size());
    const int consumed = std::min(closers, depth);
    const int internal = std::min(consumed, depth - 1);
    if (spelling != nullptr) {
        for (int index = 0; index < internal; ++index) {
            if (!spelling->empty()) {
                spelling->push_back(' ');
            }
            spelling->push_back('>');
        }
    }
    const int leftover = closers - consumed;
    depth -= consumed;
    if (leftover == 0) {
        ++position_;
    } else {
        Token& token = tokens_[position_];
        token.text.assign(static_cast<std::size_t>(leftover), '>');
        token.location.offset += static_cast<std::uint32_t>(consumed);
        token.kind = TokenKind::Punctuator;
    }
    return depth == 0;
}

void Parser::error(const Token& token, std::string message) {
    had_error_ = true;
    diagnostics_.report(Severity::Error, token.location, std::move(message));
}

void Parser::synchronize() {
    while (!at_end()) {
        // Stop before the terminator; callers advance past it once. Consuming
        // the ';' here and letting the caller advance again dropped the token
        // that followed the statement.
        if (check(";")) {
            return;
        }
        if (check("}")) {
            return;
        }
        ++position_;
    }
}

void Parser::skip_balanced_parens() {
    if (!match("(")) {
        return;
    }
    int depth = 1;
    while (!at_end() && depth > 0) {
        if (match("(")) {
            ++depth;
        } else if (match(")")) {
            --depth;
        } else {
            ++position_;
        }
    }
}

void Parser::skip_attributes() {
    while (check("__attribute__") || check("__declspec") || check("__asm__")) {
        ++position_;
        if (check("(")) {
            skip_balanced_parens();
        }
    }
}

bool Parser::parse_noexcept_specifier() {
    // The caller checked the token. Only the literal `false` opts out; every
    // other parenthesised expression is accepted and treated as non-throwing,
    // because (ADR 0068) the model does not evaluate an exception specification.
    ++position_;
    if (!check("(")) {
        return false;
    }
    const bool false_literal = peek(1).kind == TokenKind::Identifier &&
                               peek(1).text == "false" && peek(2).text == ")";
    std::size_t depth = 0;
    while (!at_end()) {
        if (check("(")) {
            ++depth;
        } else if (check(")")) {
            --depth;
        }
        ++position_;
        if (depth == 0) {
            break;
        }
    }
    return false_literal;
}

std::unique_ptr<AstNode> Parser::parse_translation_unit() {
    auto root = make_ast(AstKind::TranslationUnit, peek().location);
    while (!at_end()) {
        auto declaration = parse_external_declaration();
        if (declaration) {
            if (declaration->kind == AstKind::TranslationUnit) {
                for (auto& child : declaration->children) {
                    root->children.push_back(std::move(child));
                }
            } else {
                root->children.push_back(std::move(declaration));
            }
        } else {
            synchronize();
            if (!at_end()) {
                ++position_;
            }
        }
    }
    return root;
}

std::unique_ptr<AstNode> Parser::parse_external_declaration() {
    if ((check("_Static_assert") || (cxx_mode_ && check("static_assert")))) {
        return parse_static_assert();
    }
    if (cxx_mode_ && check("template")) {
        const auto location = peek().location;
        ++position_;
        std::vector<std::string> parameters;
        // A parameter written with a type before its name (int N) is a value
        // parameter: N stands for a number, not a type (ADR 0033).
        std::vector<bool> parameter_is_value;
        // A parameter written `typename... Ts` is a pack: it absorbs the tail of an
        // instance's argument list rather than matching exactly one argument.
        std::vector<bool> parameter_is_pack;
        if (match("<")) {
            int depth = 1;
            bool in_default = false;
            while (depth > 0 && !at_end()) {
                if (check("<")) {
                    ++depth;
                    ++position_;
                    continue;
                }
                if (check_angle_close()) {
                    if (consume_angle_close(depth)) {
                        break;
                    }
                    continue;
                }
                if (depth > 1 || in_default) {
                    // Default template arguments are not modelled, but their
                    // tokens (including nested template-ids whose '>>' closes
                    // both the argument and the parameter list) must be skipped
                    // so the parameter list ends at the right '>'.
                    if (depth == 1 && check(",")) {
                        in_default = false;
                        ++position_;
                    } else {
                        ++position_;
                    }
                    continue;
                }
                if (check("=")) {
                    in_default = true;
                    ++position_;
                    continue;
                }
                bool is_value = false;
                bool is_pack = false;
                while (peek().kind == TokenKind::Keyword &&
                       is_decl_specifier_keyword(peek().text) &&
                       peek().text != "class") {
                    is_value = true;
                    ++position_;
                }
                // A type named by a typedef before the parameter's own name
                // (size_t N) is a value parameter too.
                if (peek().kind == TokenKind::Identifier &&
                    is_typedef_name(peek().text) &&
                    peek(1).kind == TokenKind::Identifier) {
                    is_value = true;
                    ++position_;
                }
                if (peek().kind == TokenKind::Identifier &&
                    (peek().text == "typename" || peek().text == "class")) {
                    ++position_;
                    // `typename... Ts` names a pack. The ellipsis is recorded so
                    // the instantiation can let this parameter absorb the tail of
                    // the argument list; discarding it left a class template unable
                    // to say which of its parameters was a pack.
                    is_pack = match("...");
                }
                if (peek().kind == TokenKind::Identifier) {
                    parameters.push_back(peek().text);
                    parameter_is_value.push_back(is_value);
                    parameter_is_pack.push_back(is_pack);
                    ++position_;
                } else {
                    ++position_;
                    continue;
                }
                if (!match(",")) {
                    continue;
                }
            }
            if (depth > 0) {
                error(peek(), "expected '>' after template parameter list");
            }
        }
        auto block = make_ast(AstKind::TranslationUnit, location);
        for (const auto& parameter : parameters) {
            // The int substitution exists once per name: every template that
            // names its parameter T shares one stub, which is only the fallback
            // for an all-int call (ADR 0031).
            if (!template_stubs_.insert(parameter).second) {
                continue;
            }
            auto specifiers = make_ast(AstKind::DeclSpecifiers, location);
            specifiers->labels.push_back("typedef");
            specifiers->labels.push_back("int");
            auto declaration = make_ast(AstKind::Declaration, location);
            declaration->children.push_back(std::move(specifiers));
            auto init = make_ast(AstKind::InitDeclarator, location, parameter);
            init->children.push_back(make_ast(AstKind::Declarator, location, parameter));
            declaration->children.push_back(std::move(init));
            block->children.push_back(std::move(declaration));
        }
        std::unordered_set<std::string> template_parameter_scope;
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (index >= parameter_is_value.size() || !parameter_is_value[index]) {
                template_parameter_scope.insert(parameters[index]);
            }
        }
        template_parameter_scopes_.push_back(std::move(template_parameter_scope));
        auto body = parse_external_declaration();
        template_parameter_scopes_.pop_back();
        if (body) {
            // The parameter names are recorded on each definition so Sema can
            // instantiate the pattern for argument types the int substitution
            // below does not cover. The typedef stubs stay for the common
            // all-int call, which resolves to the definition itself.
            const auto tag_labels = [&](AstNode& node) {
                for (std::size_t index = 0; index < parameters.size(); ++index) {
                    const bool is_value =
                        index < parameter_is_value.size() && parameter_is_value[index];
                    const bool is_pack =
                        index < parameter_is_pack.size() && parameter_is_pack[index];
                    node.labels.push_back(
                        (is_value ? "template-value-param:" : "template-param:") +
                        parameters[index]);
                    if (is_pack) {
                        node.labels.push_back("template-pack-param:" + parameters[index]);
                    }
                }
            };
            const auto tag_definition = [&](AstNode& definition) {
                if (definition.kind == AstKind::FunctionDefinition) {
                    tag_labels(definition);
                    return;
                }
                // A class template's specifier carries the same labels, so the
                // type path can record the pattern (ADR 0032).
                if (!definition.children.empty() && definition.children.front()) {
                    for (auto& specifier : definition.children.front()->children) {
                        if (specifier &&
                            (specifier->kind == AstKind::StructSpecifier ||
                             specifier->kind == AstKind::UnionSpecifier)) {
                            tag_labels(*specifier);
                        }
                    }
                }
            };
            tag_definition(*body);
            for (auto& child : body->children) {
                if (child) {
                    tag_definition(*child);
                }
            }
            if (body->kind == AstKind::TranslationUnit) {
                for (auto& child : body->children) {
                    block->children.push_back(std::move(child));
                }
            } else {
                block->children.push_back(std::move(body));
            }
        }
        return block;
    }
    if (cxx_mode_ && check("inline") && peek(1).text == "namespace") {
        ++position_;
    }
    if (cxx_mode_ && check("namespace")) {
        const auto location = peek().location;
        ++position_;
        if (check("inline")) {
            ++position_;
        }
        if (peek().kind == TokenKind::Identifier) {
            ++position_;
        }
        while (check("::")) {
            ++position_;
            if (peek().kind == TokenKind::Identifier) {
                ++position_;
            }
        }
        if (match("=")) {
            if (peek().kind == TokenKind::Identifier) {
                ++position_;
            }
            expect(";", "after namespace alias");
            return make_ast(AstKind::TranslationUnit, location);
        }
        auto block = make_ast(AstKind::TranslationUnit, location);
        expect("{", "after namespace");
        while (!check("}") && !at_end()) {
            auto declaration = parse_external_declaration();
            if (declaration) {
                if (declaration->kind == AstKind::TranslationUnit) {
                    for (auto& child : declaration->children) {
                        block->children.push_back(std::move(child));
                    }
                } else {
                    block->children.push_back(std::move(declaration));
                }
            } else {
                synchronize();
                if (!at_end()) {
                    ++position_;
                }
            }
        }
        expect("}", "after namespace body");
        return block;
    }
    if (cxx_mode_ && check("using")) {
        const auto location = peek().location;
        ++position_;
        if (check("namespace")) {
            ++position_;
            while (!check(";") && !at_end()) {
                ++position_;
            }
            expect(";", "after using-directive");
            return make_ast(AstKind::Declaration, location);
        }
        if (peek().kind != TokenKind::Identifier) {
            error(peek(), "expected alias name after 'using'");
            return nullptr;
        }
        const auto name = peek().text;
        ++position_;
        expect("=", "after using alias name");
        auto type = parse_type_name();
        expect(";", "after using alias");
        auto specifiers = make_ast(AstKind::DeclSpecifiers, location);
        specifiers->labels.push_back("typedef");
        auto declaration = make_ast(AstKind::Declaration, location);
        if (type) {
            specifiers->children.push_back(std::move(type));
        }
        declaration->children.push_back(std::move(specifiers));
        auto declarator = make_ast(AstKind::Declarator, location, name);
        auto init = make_ast(AstKind::InitDeclarator, location, name);
        init->children.push_back(std::move(declarator));
        declaration->children.push_back(std::move(init));
        register_typedefs(*declaration->children.front(), *declaration);
        return declaration;
    }
    return parse_declaration();
}

std::unique_ptr<AstNode> Parser::parse_declaration() {
    if ((check("_Static_assert") || (cxx_mode_ && check("static_assert")))) {
        return parse_static_assert();
    }

    if (cxx_mode_ && check("extern") &&
        peek(1).kind == TokenKind::String) {
        position_ += 2;
        if (check("{")) {
            ++position_;
            auto block = make_ast(AstKind::TranslationUnit, peek().location);
            while (!check("}") && !at_end()) {
                auto declaration = parse_external_declaration();
                if (declaration) {
                    if (declaration->kind == AstKind::TranslationUnit) {
                        for (auto& child : declaration->children) {
                            block->children.push_back(std::move(child));
                        }
                    } else {
                        block->children.push_back(std::move(declaration));
                    }
                } else {
                    synchronize();
                    if (!at_end()) {
                        ++position_;
                    }
                }
            }
            expect("}", "after linkage block");
            return block;
        }
    }
    auto specifiers = parse_decl_specifiers();
    if (!specifiers) {
        if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
            (peek().text == "operator" ||
             (peek(1).is("::") &&
              ((peek(2).kind == TokenKind::Identifier) ||
               (peek(2).is("~") && peek(3).kind == TokenKind::Identifier))))) {
            specifiers = make_ast(AstKind::DeclSpecifiers, peek().location);
        } else {
            error(peek(), "expected declaration specifiers");
            return nullptr;
        }
    }

    if (cxx_mode_ && check("[")) {
        const auto location = peek().location;
        ++position_;
        auto binding = make_ast(AstKind::StructuredBinding, location);
        while (!check("]") && !at_end()) {
            if (peek().kind != TokenKind::Identifier) {
                error(peek(), "expected structured binding name");
                break;
            }
            binding->children.push_back(
                make_ast(AstKind::Identifier, peek().location, peek().text));
            ++position_;
            if (!match(",")) {
                break;
            }
        }
        expect("]", "after structured binding names");
        expect("=", "after structured binding");
        auto initializer = parse_initializer();
        if (initializer) {
            binding->children.push_back(std::move(initializer));
        }
        expect(";", "after structured binding");
        auto declaration = make_ast(AstKind::Declaration, location);
        declaration->children.push_back(std::move(specifiers));
        declaration->children.push_back(std::move(binding));
        return declaration;
    }

    if (match(";")) {
        auto declaration = make_ast(AstKind::Declaration, specifiers->location);
        declaration->children.push_back(std::move(specifiers));
        return declaration;
    }

    // `T name(expr)` is a declaration with a parenthesized initializer when the
    // first token inside the parenthesis cannot begin a parameter declaration:
    // a literal, an operator, or an expression keyword such as `new`. A bare
    // name is ambiguous and stays a parameter declaration unless the specifier
    // names a class, which is the constructor-initialized form.
    if (peek().kind == TokenKind::Identifier && peek(1).text == "(" &&
        peek(2).text != ")" && peek(2).kind != TokenKind::Eof &&
        paren_is_initializer(*specifiers, 2)) {
        auto declaration = make_ast(AstKind::Declaration, specifiers->location);
        declaration->children.push_back(std::move(specifiers));
        auto init = make_ast(AstKind::InitDeclarator, peek().location, peek().text);
        auto declarator = make_ast(AstKind::Declarator, peek().location, peek().text);
        ++position_;
        ++position_;  // (
        init->children.push_back(std::move(declarator));
        init->children.push_back(parse_argument_list());
        declaration->children.push_back(std::move(init));
        expect(";", "after constructor-initialized declaration");
        return declaration;
    }

    auto first_declarator = parse_declarator(false);
    if (!first_declarator) {
        return nullptr;
    }

    skip_attributes();
    if (contains_function_declarator(*first_declarator) &&
        (check("{") || check(":"))) {
        std::unique_ptr<AstNode> member_initializers;
        if (match(":")) {
            member_initializers =
                make_ast(AstKind::MemberInitializerList, peek().location);
            while (!check("{") && !at_end()) {
                if (peek().kind != TokenKind::Identifier) {
                    error(peek(), "expected member initializer");
                    break;
                }
                auto initializer =
                    make_ast(AstKind::MemberInitializer, peek().location, peek().text);
                ++position_;
                if (match("(")) {
                    initializer->children.push_back(parse_argument_list());
                } else if (cxx_mode_ && match("{")) {
                    auto arguments = make_ast(AstKind::ExpressionStatement,
                                              peek().location);
                    while (!check("}") && !at_end()) {
                        auto argument = parse_assignment_expression();
                        if (argument) {
                            arguments->children.push_back(std::move(argument));
                        }
                        if (!match(",")) {
                            break;
                        }
                    }
                    expect("}", "after braced member initializer");
                    initializer->children.push_back(std::move(arguments));
                }
                member_initializers->children.push_back(std::move(initializer));
                if (!match(",")) {
                    break;
                }
            }
        }
        auto body = parse_function_body(*first_declarator);
        auto definition = make_ast(AstKind::FunctionDefinition, specifiers->location,
                                   declarator_name(*first_declarator));
        definition->children.push_back(std::move(specifiers));
        definition->children.push_back(std::move(first_declarator));
        definition->children.push_back(std::move(body));
        if (member_initializers) {
            definition->children.push_back(std::move(member_initializers));
        }
        return definition;
    }

    auto declaration = make_ast(AstKind::Declaration, specifiers->location);
    declaration->children.push_back(std::move(specifiers));

    auto add_declarator = [&](std::unique_ptr<AstNode> declarator) {
        auto init = make_ast(AstKind::InitDeclarator, declarator->location,
                             declarator_name(*declarator));
        init->children.push_back(std::move(declarator));
        if (match("=")) {
            auto initializer = parse_initializer();
            if (cxx_mode_ && initializer &&
                initializer->kind == AstKind::CallExpression &&
                initializer->children.size() >= 2 && initializer->children[0] &&
                initializer->children[0]->kind == AstKind::Identifier &&
                initializer->children[1] &&
                declaration->children.front()) {
                const auto& labels = declaration->children.front()->labels;
                const auto callee = initializer->children[0]->text;
                const bool names_type =
                    std::any_of(labels.begin(), labels.end(),
                                [&](const std::string& label) {
                                    return label == callee &&
                                           (class_names_.contains(label) ||
                                            is_typedef_name(label));
                                });
                if (names_type) {
                    auto arguments = make_ast(AstKind::ExpressionStatement,
                                              initializer->children[1]->location);
                    arguments->children =
                        std::move(initializer->children[1]->children);
                    initializer = std::move(arguments);
                }
            }
            if (initializer) {
                init->children.push_back(std::move(initializer));
            }
        } else if (cxx_mode_ && check("{")) {
            // C++ direct-list-initialisation without `=`: `T x{...}` and
            // `T a[]{...}`. A function definition was handled above, so a brace
            // here belongs to the declarator being initialised.
            ++position_;
            auto arguments = make_ast(AstKind::ExpressionStatement, peek().location);
            // Direct-list-initialisation `T x{...}` is an aggregate list, not a
            // parenthesised constructor argument list; lowering must not mistake
            // a one-element brace list for a copy of an unrelated temporary.
            arguments->labels.push_back("braced");
            while (!check("}") && !at_end()) {
                auto argument = parse_assignment_expression();
                if (argument) {
                    arguments->children.push_back(std::move(argument));
                }
                if (!match(",")) {
                    break;
                }
            }
            expect("}", "after braced initializer");
            init->children.push_back(std::move(arguments));
        }
        declaration->children.push_back(std::move(init));
    };

    add_declarator(std::move(first_declarator));
    while (match(",")) {
        auto declarator = parse_declarator(false);
        if (!declarator) {
            break;
        }
        add_declarator(std::move(declarator));
    }
    expect(";", "after declaration");
    register_typedefs(*declaration->children.front(), *declaration);
    return declaration;
}

std::vector<std::string> Parser::parse_template_argument_list() {
    std::vector<std::string> arguments;
    if (!match("<")) {
        return arguments;
    }
    std::string current;
    int depth = 1;
    while (!at_end() && depth > 0) {
        if (check("<")) {
            ++depth;
        } else if (check_angle_close()) {
            if (consume_angle_close(depth, &current)) {
                break;
            }
            continue;
        } else if (check(",") && depth == 1) {
            arguments.push_back(current);
            current.clear();
            ++position_;
            continue;
        }
        // A pack expansion is written `R...`, and the ellipsis belongs to the name:
        // emitting `R ...` made the argument spelling unresolvable, so a member
        // declared `Tup<R...>` fell back to the unparameterised record.
        if (!current.empty() && !(peek().is("...") && depth == 1)) {
            current += " ";
        }
        current += peek().text;
        ++position_;
    }
    if (!current.empty()) {
        arguments.push_back(current);
    }
    return arguments;
}
std::unique_ptr<AstNode> Parser::parse_decl_specifiers() {
    specifiers_have_typedef_ = false;
    auto node = make_ast(AstKind::DeclSpecifiers, peek().location);
    bool saw_specifier = false;
    // A typedef name after the base type is a declarator name, not a second
    // type specifier: `int T` with `typedef int T;` declares a parameter or
    // variable named T, which hides the typedef inside its scope.
    bool saw_type_specifier = false;

    for (;;) {
        skip_attributes();
        if (at_end()) {
            break;
        }
        const Token& token = peek();
        if (token.kind == TokenKind::Keyword && token.text == "__extension__") {
            ++position_;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "_Atomic" && peek(1).is("(")) {
            ++position_;
            ++position_;
            auto atomic_type = parse_type_name();
            if (atomic_type) {
                node->children.push_back(std::move(atomic_type));
            }
            node->labels.emplace_back("_Atomic");
            expect(")", "after _Atomic type");
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword &&
            (token.text == "typeof" || token.text == "__typeof__")) {
            error(token, "typeof is not supported");
            ++position_;
            if (check("(")) {
                skip_balanced_parens();
            }
            saw_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "struct") {
            node->children.push_back(parse_struct_specifier(false));
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "class") {
            node->children.push_back(parse_struct_specifier(false));
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "union") {
            node->children.push_back(parse_struct_specifier(true));
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "enum") {
            node->children.push_back(parse_enum_specifier());
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && token.text == "_Alignas") {
            ++position_;
            auto alignment_specifier =
                make_ast(AstKind::AlignasSpecifier, token.location);
            expect("(", "after '_Alignas'");
            const bool parenthesised_functional_cast =
                cxx_mode_ && is_functional_cast_type_name_at(0) && peek(1).is("(") &&
                !starts_pointer_declarator(1);
            if (!parenthesised_functional_cast && is_type_name_start()) {
                alignment_specifier->children.push_back(parse_type_name());
            } else {
                alignment_specifier->children.push_back(parse_assignment_expression());
            }
            expect(")", "after '_Alignas'");
            node->children.push_back(std::move(alignment_specifier));
            saw_specifier = true;
            continue;
        }
        if (cxx_mode_ && token.kind == TokenKind::Keyword &&
            token.text == "thread_local") {
            node->labels.push_back("static");
            ++position_;
            saw_specifier = true;
            continue;
        }
        if (token.kind == TokenKind::Keyword && is_decl_specifier_keyword(token.text)) {
            if (token.text == "typedef") {
                specifiers_have_typedef_ = true;
            }
            node->labels.push_back(token.text);
            ++position_;
            saw_specifier = true;
            saw_type_specifier = saw_type_specifier || is_type_specifier(token.text);
            continue;
        }
        if (cxx_mode_ && token.kind == TokenKind::Identifier &&
            token.text == "decltype" && peek(1).is("(")) {
            ++position_;
            ++position_;
            auto type = make_ast(AstKind::TypeName, token.location, "decltype");
            auto expression = parse_expression();
            if (expression) {
                type->children.push_back(std::move(expression));
            }
            expect(")", "after 'decltype'");
            node->children.push_back(std::move(type));
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        if (cxx_mode_ && token.kind == TokenKind::Identifier &&
            token.text == "alignas" && peek(1).is("(")) {
            ++position_;
            auto alignment_specifier = make_ast(AstKind::AlignasSpecifier, token.location);
            expect("(", "after 'alignas'");
            const bool parenthesised_functional_cast =
                cxx_mode_ && is_functional_cast_type_name_at(0) && peek(1).is("(") &&
                !starts_pointer_declarator(1);
            if (!parenthesised_functional_cast && is_type_name_start()) {
                alignment_specifier->children.push_back(parse_type_name());
            } else {
                alignment_specifier->children.push_back(parse_assignment_expression());
            }
            expect(")", "after 'alignas'");
            node->children.push_back(std::move(alignment_specifier));
            saw_specifier = true;
            continue;
        }
        if (cxx_mode_ && token.kind == TokenKind::Identifier &&
            token.text == "mutable") {
            node->labels.push_back(token.text);
            ++position_;
            saw_specifier = true;
            continue;
        }
        if (cxx_mode_ && token.kind == TokenKind::Identifier &&
            peek(1).is("::") && peek(2).kind == TokenKind::Identifier) {
            std::size_t offset = 2;
            while (peek(offset + 1).is("::") &&
                   peek(offset + 2).kind == TokenKind::Identifier) {
                offset += 2;
            }
            const auto& after = peek(offset + 1);
            const bool type_position =
                after.kind == TokenKind::Identifier || after.is("*") ||
                after.is("&") || after.is("const") ||
                after.is("volatile") ||
                (after.is("<") &&
                 class_names_.count(peek(offset).text) != 0);
            if (type_position &&
                is_typedef_name(peek(offset).text) &&
                peek(offset).text != token.text) {
                auto qualified = peek(offset).text;
                position_ += offset + 1;
                node->labels.push_back(std::move(qualified));
                // std::array<int, 4> is a qualified template-id (ADR 0033).
                if (check("<")) {
                    const auto arguments = parse_template_argument_list();
                    node->labels.push_back("template-id");
                    for (const auto& argument : arguments) {
                        node->labels.push_back("template-arg:" + argument);
                    }
                }
                saw_specifier = true;
                saw_type_specifier = true;
                continue;
            }
        }
        if (token.kind == TokenKind::Identifier && !saw_type_specifier &&
            is_typedef_name(token.text) && !(cxx_mode_ && peek(1).is("::"))) {
            node->labels.push_back(token.text);
            ++position_;
            // Box<int> names an instantiated class template (ADR 0032).
            if (cxx_mode_ && class_names_.count(token.text) != 0 && check("<")) {
                const auto arguments = parse_template_argument_list();
                node->labels.push_back("template-id");
                for (const auto& argument : arguments) {
                    node->labels.push_back("template-arg:" + argument);
                }
            }
            saw_specifier = true;
            saw_type_specifier = true;
            continue;
        }
        break;
    }

    return saw_specifier ? std::move(node) : nullptr;
}

bool Parser::is_typedef_name(std::string_view name) const {
    if (is_shadowed_local(name)) {
        return false;
    }
    if (typedef_names_.find(std::string(name)) != typedef_names_.end()) {
        return true;
    }
    for (const auto& scope : template_parameter_scopes_) {
        if (scope.find(std::string(name)) != scope.end()) {
            return true;
        }
    }
    return false;
}

bool Parser::is_shadowed_local(std::string_view name) const {
    const std::string key(name);
    for (auto scope = local_scopes_.rbegin(); scope != local_scopes_.rend(); ++scope) {
        if (scope->contains(key)) {
            return true;
        }
    }
    return false;
}

bool Parser::is_functional_cast_type_name_at(std::size_t offset) const {
    const Token& token = peek(offset);
    if (token.kind == TokenKind::Keyword) {
        return is_keyword_functional_cast_type(token.text);
    }
    if (token.kind != TokenKind::Identifier || is_shadowed_local(token.text)) {
        return false;
    }
    return scalar_typedef_names_.contains(token.text) ||
           cast_typedef_names_.contains(token.text) ||
           invalid_cast_typedef_names_.contains(token.text);
}

bool Parser::starts_pointer_declarator(std::size_t offset) const {
    std::size_t index = offset + 1;
    if (!peek(index).is("*") && !peek(index).is("&")) {
        return false;
    }
    while (peek(index).is("*") || peek(index).is("&") ||
           peek(index).is("const") || peek(index).is("volatile")) {
        ++index;
    }
    if (!peek(index).is(")")) {
        return false;
    }
    ++index;
    return peek(index).is("(") || peek(index).is("[");
}

bool Parser::specifiers_are_scalar_type(const AstNode& specifiers) const {
    bool saw_scalar = false;
    for (const auto& label : specifiers.labels) {
        if (label == "typedef" || label == "const" || label == "volatile" ||
            label == "restrict" || label == "__restrict" || label == "static" ||
            label == "extern" || label == "register" || label == "auto" ||
            label == "inline" || label == "__inline" || label == "constexpr" ||
            label == "thread_local" || label == "_Thread_local" ||
            label == "_Noreturn" || label == "_Atomic") {
            continue;
        }
        if (label == "char" || label == "short" || label == "int" ||
            label == "long" || label == "float" || label == "double" ||
            label == "signed" || label == "unsigned" || label == "bool" ||
            label == "_Bool") {
            saw_scalar = true;
            continue;
        }
        if (scalar_typedef_names_.contains(label)) {
            saw_scalar = true;
            continue;
        }
        // A struct/union/enum body, a template-id or an unknown type name is
        // not a scalar type this classification can vouch for.
        return false;
    }
    for (const auto& child : specifiers.children) {
        if (!child || child->kind == AstKind::AlignasSpecifier) {
            continue;
        }
        // `using Name = type;` carries the parsed type as a TypeName child.
        // parse_type_name always records an abstract declarator too; only the
        // empty one (`TypeName[DeclSpecifiers, Declarator{}]`) denotes a plain
        // scalar type, while a pointer/array/function declarator is not one.
        const bool plain_type_name =
            child->kind == AstKind::TypeName && !child->children.empty() &&
            child->children.front() &&
            (child->children.size() == 1 ||
             (child->children.size() == 2 && child->children[1] &&
              child->children[1]->kind == AstKind::Declarator &&
              child->children[1]->children.empty() &&
              child->children[1]->text.empty()));
        if (plain_type_name) {
            if (!specifiers_are_scalar_type(*child->children.front())) {
                return false;
            }
            saw_scalar = true;
            continue;
        }
        return false;
    }
    return saw_scalar;
}

bool Parser::parse_parameter_list(AstNode& function) {
    // The "(" has already been consumed. A constructor declaration used to skip
    // its parameters and keep only their count, so an out-of-line constructor in
    // another translation unit was stored with no parameter types: a later
    // `Game game(&display, ...)` then matched a zero-parameter constructor and
    // was lowered as aggregate initialization, never calling the constructor
    // (documentation audit follow-up, stng). Both declarators now share this
    // parser, so the types travel with every declaration.
    local_scopes_.emplace_back();
    // In C++ an empty parameter list is a prototype with no parameters; only C
    // reads `f()` as an unprototyped declaration. The distinction reaches IR as
    // the function type's `unprototyped` flag, which an indirect call must not
    // mistake for a variadic ABI on smaller targets.
    bool has_prototype = cxx_mode_ && check(")");
    if (!check(")")) {
        has_prototype = true;
        if (check("void") && peek(1).text == ")") {
            ++position_;
        } else {
            for (;;) {
                if (match("...")) {
                    function.labels.emplace_back("variadic");
                    break;
                }
                if (peek().kind == TokenKind::Identifier &&
                    (peek(1).is(",") || peek(1).is(")"))) {
                    error(peek(),
                          "K&R function definitions are not supported; "
                          "declare each parameter type");
                    ++position_;
                    if (match(",")) {
                        continue;
                    }
                    break;
                }
                auto parameter = make_ast(AstKind::ParameterDeclaration, peek().location);
                auto parameter_specifiers = parse_decl_specifiers();
                if (!parameter_specifiers) {
                    error(peek(), "expected parameter declaration");
                    break;
                }
                parameter->children.push_back(std::move(parameter_specifiers));
                // Ts... values declares a parameter pack. The syntax is
                // accepted here so the diagnostic comes from analysis rather
                // than from the declarator parser, which cannot describe a
                // pack at all.
                if (match("...")) {
                    parameter->labels.emplace_back("pack");
                }
                if (!check(",") && !check(")")) {
                    auto parameter_declarator = parse_declarator(true);
                    if (parameter_declarator) {
                        parameter->children.push_back(std::move(parameter_declarator));
                    }
                    // A parameter is visible in its own default argument and in
                    // later parameters' default arguments; it hides a typedef of
                    // the same name while those expressions are parsed.
                    if (parameter->children.size() > 1 && parameter->children[1]) {
                        const auto parameter_name =
                            declarator_name(*parameter->children[1]);
                        if (!parameter_name.empty()) {
                            local_scopes_.back().insert(parameter_name);
                        }
                    }
                    if (match("=")) {
                        auto default_value = parse_assignment_expression();
                        if (default_value) {
                            parameter->children.push_back(std::move(default_value));
                        }
                    }
                }
                function.children.push_back(std::move(parameter));
                if (match(",")) {
                    continue;
                }
                break;
            }
        }
    }
    expect(")", "after parameter list");
    local_scopes_.pop_back();
    return has_prototype;
}

std::unique_ptr<AstNode> Parser::parse_declarator(bool allow_abstract) {
    if (!enter_nesting(declarator_depth_, kMaxDeclaratorNesting, "declarator")) {
        return nullptr;
    }
    NestingGuard declarator_guard{declarator_depth_};
    int pointer_count = 0;
    // One entry per `*`, in source order: the qualifiers after `*` name the
    // pointer object itself (`int * const p`, `int * _Atomic p`), so they must
    // travel to Sema rather than being discarded.
    std::vector<std::vector<std::string>> pointer_labels;
    bool is_reference = false;
    bool is_rvalue_reference = false;
    while (match("*")) {
        ++pointer_count;
        std::vector<std::string> labels;
        while (check("const") || check("volatile") || check("restrict") || check("_Atomic") ||
               check("__restrict")) {
            if (check("_Atomic")) {
                labels.emplace_back("_Atomic");
            } else if (check("const")) {
                labels.emplace_back("const");
            } else if (check("volatile")) {
                labels.emplace_back("volatile");
            }
            ++position_;
        }
        pointer_labels.push_back(std::move(labels));
    }
    if (match("&")) {
        is_reference = true;
        if (check("&")) {
            ++position_;
            is_rvalue_reference = true;
        }
    } else if (match("&&")) {
        is_reference = true;
        is_rvalue_reference = true;
    }

    // A conversion operator names a type, and the name may take more than one
    // token: `operator int`, `operator long double`, `operator T` or
    // `operator T *`. The declaration and a class template's full
    // specialization both read the name, so record the whole spelling rather
    // than the first keyword.
    const auto append_conversion_type = [&](std::string& name) {
        bool consumed = false;
        for (;;) {
            const bool keyword_type =
                peek().kind == TokenKind::Keyword &&
                (is_type_specifier(peek().text) || is_qualifier(peek().text));
            const bool named_type =
                peek().kind == TokenKind::Identifier && is_typedef_name(peek().text);
            if (!keyword_type && !named_type) {
                break;
            }
            name += " " + peek().text;
            ++position_;
            consumed = true;
        }
        while (check("*")) {
            name += " *";
            ++position_;
            consumed = true;
        }
        return consumed;
    };

    std::unique_ptr<AstNode> direct;
    // A pointer-to-member declarator whose class is a template-id (or a
    // qualified name) spells the class before `::*`: `int (Box<int>::*p)()`.
    // Look ahead for that shape without consuming tokens; when it does not
    // match, the ordinary declarator paths below read the same tokens.
    if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
        (peek(1).is("::") || peek(1).is("<"))) {
        const auto at = [&](std::size_t offset) -> const Token& {
            return peek(offset);
        };
        std::size_t probe = 0;
        std::string class_name = at(probe).text;
        ++probe;
        bool ok = true;
        const auto scan_template_arguments = [&]() {
            if (!at(probe).is("<")) {
                return true;
            }
            int depth = 0;
            std::string spelling;
            while (at(probe).kind != TokenKind::Eof) {
                const auto& token = at(probe);
                if (!spelling.empty() &&
                    std::isalnum(static_cast<unsigned char>(spelling.back())) &&
                    !token.text.empty() &&
                    std::isalnum(static_cast<unsigned char>(token.text.front()))) {
                    spelling += ' ';
                }
                spelling += token.text;
                if (token.is("<")) {
                    ++depth;
                } else if (token.is(">")) {
                    --depth;
                } else if (token.is(">>")) {
                    depth -= 2;
                } else if (token.is(">>>")) {
                    depth -= 3;
                }
                ++probe;
                if (depth <= 0) {
                    break;
                }
            }
            if (depth > 0) {
                return false;
            }
            class_name += spelling;
            return true;
        };
        if (at(probe).is("<")) {
            ok = scan_template_arguments();
        }
        while (ok && at(probe).is("::") &&
               at(probe + 1).kind == TokenKind::Identifier) {
            class_name += "::" + at(probe + 1).text;
            probe += 2;
            if (at(probe).is("<")) {
                ok = scan_template_arguments();
            }
        }
        if (ok && at(probe).is("::") && at(probe + 1).is("*")) {
            const auto location = at(0).location;
            position_ += probe + 2;
            while (check("const") || check("volatile")) {
                ++position_;
            }
            auto inner = make_ast(AstKind::Declarator, location);
            if (peek().kind == TokenKind::Identifier) {
                inner->text = peek().text;
                ++position_;
            }
            auto pointer = make_ast(AstKind::PointerDeclarator, location);
            pointer->labels.push_back("member-pointer");
            pointer->text = class_name;
            pointer->children.push_back(std::move(inner));
            direct = std::move(pointer);
        }
    }
    if (direct == nullptr && peek().kind == TokenKind::Identifier &&
        peek().text == "operator") {
        const auto location = peek().location;
        ++position_;
        std::string name = "operator";
        if (peek().is("[") && peek(1).is("]")) {
            name += "[]";
            position_ += 2;
        } else if (peek().is("(") && peek(1).is(")")) {
            name += "()";
            position_ += 2;
        } else if (peek().kind == TokenKind::Punctuator) {
            name += peek().text;
            ++position_;
        } else {
            append_conversion_type(name);
        }
        direct = make_ast(AstKind::Declarator, location, std::move(name));
    } else if (direct == nullptr && cxx_mode_ &&
               peek().kind == TokenKind::Identifier &&
               peek(1).is("::") && peek(2).is("*")) {
        // A pointer-to-member declarator: `int (C::*p)(int)` has the class
        // qualifier inside the parenthesised declarator, so it is recognised
        // before the ordinary qualified-name path would consume `C::`.
        const auto location = peek().location;
        const std::string class_name = peek().text;
        position_ += 3;  // class, ::, *
        while (check("const") || check("volatile")) {
            ++position_;
        }
        auto inner = make_ast(AstKind::Declarator, location);
        if (peek().kind == TokenKind::Identifier) {
            inner->text = peek().text;
            ++position_;
        }
        auto pointer = make_ast(AstKind::PointerDeclarator, location);
        pointer->labels.push_back("member-pointer");
        pointer->text = class_name;
        pointer->children.push_back(std::move(inner));
        direct = std::move(pointer);
    } else if (direct == nullptr && peek().kind == TokenKind::Identifier) {
        std::string name = peek().text;
        const auto location = peek().location;
        ++position_;
        if (cxx_mode_) {
            while (check("::")) {
                ++position_;
                name += "::";
                if (check("~")) {
                    name += "~";
                    ++position_;
                }
                if (peek().kind != TokenKind::Identifier) {
                    break;
                }
                if (peek().text == "operator") {
                    name += "operator";
                    ++position_;
                    if (check("[") && peek(1).is("]")) {
                        name += "[]";
                        position_ += 2;
                    } else if (check("(") && peek(1).is(")")) {
                        name += "()";
                        position_ += 2;
                    } else if (peek().kind == TokenKind::Punctuator) {
                        name += peek().text;
                        ++position_;
                    } else {
                        append_conversion_type(name);
                    }
                } else {
                    name += peek().text;
                    ++position_;
                }
            }
        }
        direct = make_ast(AstKind::Declarator, location, std::move(name));
    } else if (direct == nullptr && match("(")) {
        direct = parse_declarator(allow_abstract);
        expect(")", "after parenthesized declarator");
    } else if (direct == nullptr && allow_abstract) {
        direct = make_ast(AstKind::Declarator, peek().location);
    } else if (direct == nullptr) {
        error(peek(), "expected declarator");
        return nullptr;
    }

    for (;;) {
        if (match("[")) {
            std::unique_ptr<AstNode> size;
            if (!check("]")) {
                if (check("static") || check("const") || check("volatile")) {
                    ++position_;
                }
                if (match("*")) {
                    size = make_ast(AstKind::IntegerLiteral, peek().location, "*");
                } else {
                    size = parse_assignment_expression();
                }
            }
            expect("]", "after array bound");
            auto array = make_ast(AstKind::ArrayDeclarator, direct->location);
            array->children.push_back(std::move(direct));
            if (size) {
                array->children.push_back(std::move(size));
            }
            direct = std::move(array);
            continue;
        }
        if (match("(")) {
            auto function = make_ast(AstKind::FunctionDeclarator, direct->location);
            function->children.push_back(std::move(direct));
            if (parse_parameter_list(*function)) {
                function->labels.emplace_back("prototype");
            }
            if (cxx_mode_ && match("->")) {
                auto trailing = parse_type_name();
                if (trailing) {
                    function->labels.emplace_back("trailing-return");
                    function->children.push_back(std::move(trailing));
                }
            }
            direct = std::move(function);
            continue;
        }
        if (cxx_mode_ &&
            (check("const") || check("volatile") || check("noexcept") ||
             check("override") || check("final") || check("&") || check("&&"))) {
            if (check("noexcept")) {
                direct->labels.emplace_back(parse_noexcept_specifier()
                                                ? "noexcept-false"
                                                : "noexcept");
                continue;
            }
            const bool is_const = check("const");
            const bool is_override = check("override");
            const bool is_final = check("final");
            ++position_;
            if (is_const) {
                // The trailing qualifier is what makes a member function callable
                // through a const object, so the front end has to keep it.
                direct->labels.emplace_back("const");
            }
            if (is_override) {
                direct->labels.emplace_back("override");
            }
            if (is_final) {
                direct->labels.emplace_back("final");
            }
            continue;
        }
        break;
    }

    // Prefix modifiers wrap the direct declarator in source order: the first
    // token is the outermost declarator node and the last is the innermost.
    // `int *&f()` is `*` before `&`, so the AST is Pointer(Reference(f)) and
    // the reference is the return type's outer wrapper. Wrapping the other way
    // round put `is_reference` on the inner pointer, which hid the reference
    // from return-type inspection while still mapping to the same IR type.
    if (is_reference) {
        auto reference = make_ast(AstKind::ReferenceDeclarator, direct->location);
        if (is_rvalue_reference) {
            reference->labels.push_back("rvalue");
        }
        reference->children.push_back(std::move(direct));
        direct = std::move(reference);
    }
    for (int index = pointer_count - 1; index >= 0; --index) {
        auto pointer = make_ast(AstKind::PointerDeclarator, direct->location);
        if (static_cast<std::size_t>(index) < pointer_labels.size()) {
            for (const auto& label : pointer_labels[static_cast<std::size_t>(index)]) {
                pointer->labels.push_back(label);
            }
        }
        pointer->children.push_back(std::move(direct));
        direct = std::move(pointer);
    }
    return direct;
}

std::unique_ptr<AstNode> Parser::parse_struct_specifier(bool is_union) {
    const auto location = peek().location;
    const bool is_class = peek().text == "class";
    ++position_;  // struct, class, or union
    auto node = make_ast(is_union ? AstKind::UnionSpecifier : AstKind::StructSpecifier, location);
    if (is_class) {
        node->labels.push_back("class");
    }
    skip_attributes();
    if (peek().kind == TokenKind::Identifier) {
        node->text = peek().text;
        if (is_class) {
            typedef_names_.insert(node->text);
            class_names_.insert(node->text);
        } else if (cxx_mode_ && !specifiers_have_typedef_) {
            typedef_names_.insert(node->text);
            class_names_.insert(node->text);
        }
        ++position_;
        // A class head written as a template-id is a partial specialization:
        // `struct Tuple<T, Rest...>` names a pattern rather than a definition. The
        // argument spellings are recorded so Sema can register the pattern apart
        // from the primary template.
        if (cxx_mode_ && check("<")) {
            ++position_;
            int depth = 1;
            std::string argument;
            while (!at_end() && depth > 0) {
                if (check("<")) {
                    ++depth;
                } else if (check_angle_close()) {
                    if (consume_angle_close(depth, &argument)) {
                        break;
                    }
                    continue;
                } else if (check(",") && depth == 1) {
                    if (!argument.empty()) {
                        node->labels.push_back("template-arg:" + argument);
                    }
                    argument.clear();
                    ++position_;
                    continue;
                }
                // Join tokens the way the template-id parser does: a
                // multi-token argument (`long double`, `T *`) is one spelling
                // with spaces between its tokens, so a specialization written
                // `struct atomic<long double>` matches `atomic<long double>`.
                if (!argument.empty() && !(peek().is("...") && depth == 1)) {
                    argument += " ";
                }
                argument += peek().text;
                ++position_;
            }
            if (!argument.empty()) {
                node->labels.push_back("template-arg:" + argument);
            }
            if (depth > 0) {
                error(peek(), "expected '>' after a specialization's argument list");
            }
            node->labels.push_back("specialization");
        }
    }
    skip_attributes();
    if (cxx_mode_ && check("final")) {
        node->labels.push_back("final");
        ++position_;
    }
    if (match(":")) {
        if (peek().kind == TokenKind::Identifier &&
            (peek().text == "public" || peek().text == "private" ||
             peek().text == "protected")) {
            ++position_;
        }
        if (peek().kind == TokenKind::Identifier) {
            node->labels.push_back("base:" + peek().text);
            ++position_;
        }
    }
    if (match("{")) {
        node->labels.push_back("definition");
        const auto previous_class = current_class_name_;
        current_class_name_ = node->text;
        std::string access;
        while (!check("}") && !at_end()) {
            if (peek().kind == TokenKind::Identifier &&
                (peek().text == "public" || peek().text == "private" ||
                 peek().text == "protected") &&
                peek(1).text == ":") {
                access = peek().text;
                position_ += 2;
                continue;
            }
            auto member = parse_member_declaration();
            if (member) {
                // The access level applies to every member that follows it,
                // so it travels with the member rather than the record.
                if (!access.empty()) {
                    member->labels.push_back("access:" + access);
                }
                node->children.push_back(std::move(member));
            } else {
                synchronize();
                if (!at_end() && !check("}")) {
                    ++position_;
                }
            }
        }
        expect("}", "after struct or union body");
        current_class_name_ = previous_class;
        if (!node->text.empty() && !specifiers_have_typedef_ && cxx_mode_) {
            typedef_names_.insert(node->text);
        }
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_member_declaration() {
    if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
        peek().text == "operator") {
        return parse_declaration();
    }
    const auto location = peek().location;
    std::vector<std::string> leading_specifiers;
    while (check("explicit") || check("constexpr") || check("inline")) {
        leading_specifiers.push_back(peek().text);
        ++position_;
    }
    if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
        peek().text == "operator") {
        return parse_declaration();
    }
    bool is_virtual = false;
    if (peek().kind == TokenKind::Identifier && peek().text == "virtual") {
        is_virtual = true;
        ++position_;
    }
    bool is_friend = false;
    if (cxx_mode_ && peek().kind == TokenKind::Identifier && peek().text == "friend") {
        is_friend = true;
        ++position_;
    }
    // A constructor carries the class name and no return type, so the ordinary
    // path parses nothing and discards the member. It is recognised here, but
    // only when the declaration ends in `;` or `=`: a definition with a member
    // initializer list or a body keeps the existing path.
    bool is_constructor_declaration = false;
    if (cxx_mode_ && !current_class_name_.empty() &&
        peek().kind == TokenKind::Identifier && peek().text == current_class_name_ &&
        peek(1).text == "(") {
        std::size_t scan = position_ + 1;
        std::size_t depth = 0;
        while (scan < tokens_.size()) {
            const auto& scanned = tokens_[scan].text;
            if (scanned == "(") {
                ++depth;
            } else if (scanned == ")") {
                --depth;
                if (depth == 0) {
                    ++scan;
                    break;
                }
            } else if (depth == 0 && (scanned == "{" || scanned == ";")) {
                break;
            }
            ++scan;
        }
        while (scan < tokens_.size() &&
               (tokens_[scan].text == "const" || tokens_[scan].text == "volatile" ||
                tokens_[scan].text == "override" || tokens_[scan].text == "final" ||
                tokens_[scan].text == "noexcept")) {
            // `noexcept(false)` and `noexcept(expr)` carry a parenthesised part
            // that the declaration lookahead must step over too.
            if (tokens_[scan].text == "noexcept" && scan + 1 < tokens_.size() &&
                tokens_[scan + 1].text == "(") {
                std::size_t noexcept_depth = 0;
                ++scan;
                do {
                    if (tokens_[scan].text == "(") {
                        ++noexcept_depth;
                    } else if (tokens_[scan].text == ")") {
                        --noexcept_depth;
                    }
                    ++scan;
                } while (scan < tokens_.size() && noexcept_depth > 0);
                continue;
            }
            ++scan;
        }
        is_constructor_declaration =
            scan < tokens_.size() &&
            (tokens_[scan].text == ";" || tokens_[scan].text == "=");
    }
    if (is_constructor_declaration) {
        auto specifiers = make_ast(AstKind::DeclSpecifiers, location);
        specifiers->labels.push_back("void");
        if (is_virtual) {
            specifiers->labels.push_back("virtual");
        }
        for (const auto& leading : leading_specifiers) {
            specifiers->labels.push_back(leading);
        }
        ++position_;  // the class name
        auto constructor_declarator = make_ast(AstKind::FunctionDeclarator, location);
        constructor_declarator->labels.push_back("prototype");
        constructor_declarator->labels.push_back("constructor");
        constructor_declarator->children.push_back(
            make_ast(AstKind::Declarator, location, current_class_name_));
        expect("(", "after the constructor name");
        // Parse the parameters exactly as a function declarator does, so the
        // declaration carries their types and a call in another translation unit
        // resolves to it instead of falling back to aggregate initialization.
        if (parse_parameter_list(*constructor_declarator)) {
            constructor_declarator->labels.push_back("constructor-args");
            std::size_t arity = 0;
            for (const auto& parameter : constructor_declarator->children) {
                if (parameter && parameter->kind == AstKind::ParameterDeclaration) {
                    ++arity;
                }
            }
            constructor_declarator->labels.push_back("constructor-arity:" +
                                                     std::to_string(arity));
        }
        while (check("const") || check("volatile") || check("override") ||
               check("final") || check("noexcept")) {
            if (check("noexcept")) {
                constructor_declarator->labels.push_back(
                    parse_noexcept_specifier() ? "noexcept-false" : "noexcept");
                continue;
            }
            ++position_;
        }
        auto constructor_member = make_ast(AstKind::MemberDeclaration, location);
        constructor_member->children.push_back(std::move(specifiers));
        constructor_member->children.push_back(std::move(constructor_declarator));
        if (is_friend) {
            constructor_member->labels.push_back("friend");
        }
        if (match("=")) {
            if (match("delete")) {
                constructor_member->labels.push_back("deleted");
            } else if (match("default")) {
                constructor_member->labels.push_back("defaulted");
            } else {
                static_cast<void>(parse_assignment_expression());
            }
        }
        expect(";", "after member declaration");
        return constructor_member;
    }
    if (check("~")) {
        ++position_;
        std::string destructor_name = "~";
        if (peek().kind == TokenKind::Identifier) {
            destructor_name += peek().text;
            ++position_;
        }
        if (match("(")) {
            std::size_t depth = 1;
            while (!at_end() && depth > 0) {
                if (check("(")) {
                    ++depth;
                } else if (check(")")) {
                    --depth;
                }
                ++position_;
            }
        }
        bool overrides = false;
        bool noexcept_declared = false;
        bool noexcept_false = false;
        while (check("override") || check("final") || check("noexcept")) {
            if (check("noexcept")) {
                noexcept_declared = true;
                noexcept_false = parse_noexcept_specifier() || noexcept_false;
                continue;
            }
            overrides = overrides || check("override");
            ++position_;
        }
        auto specifiers = make_ast(AstKind::DeclSpecifiers, location);
        specifiers->labels.push_back("void");
        if (is_virtual || overrides) {
            specifiers->labels.push_back("virtual");
        }
        auto declarator = make_ast(AstKind::FunctionDeclarator, location);
        declarator->labels.push_back("prototype");
        if (noexcept_declared) {
            declarator->labels.push_back(noexcept_false ? "noexcept-false"
                                                       : "noexcept");
        }
        declarator->children.push_back(
            make_ast(AstKind::Declarator, location, destructor_name));
        if (check("{")) {
            auto definition = make_ast(AstKind::FunctionDefinition, location,
                                       destructor_name);
            definition->children.push_back(std::move(specifiers));
            definition->children.push_back(std::move(declarator));
            definition->children.push_back(
                parse_function_body(*definition->children[1]));
            return definition;
        }
        bool destructor_defaulted = false;
        bool destructor_deleted = false;
        if (match("=")) {
            if (check("default")) {
                destructor_defaulted = true;
                ++position_;
            } else if (check("delete")) {
                destructor_deleted = true;
                ++position_;
            } else if (peek().kind == TokenKind::Integer) {
                ++position_;
            }
        }
        expect(";", "after destructor declaration");
        auto member = make_ast(AstKind::MemberDeclaration, location);
        // The special-member markers travel on the member node, as they do
        // for constructors, assignments and ordinary methods; Sema's
        // trivial-copyability check needs to tell a defaulted destructor from
        // a user-provided one.
        if (destructor_defaulted) {
            member->labels.push_back("defaulted");
        }
        if (destructor_deleted) {
            member->labels.push_back("deleted");
        }
        member->children.push_back(std::move(specifiers));
        member->children.push_back(std::move(declarator));
        return member;
    }
    if (!current_class_name_.empty() && peek().kind == TokenKind::Identifier &&
        peek().text == current_class_name_ && peek(1).text == "(") {
        auto specifiers = make_ast(AstKind::DeclSpecifiers, peek().location);
        specifiers->labels.push_back("void");
        for (const auto& label : leading_specifiers) {
            specifiers->labels.push_back(label);
        }
        auto declarator = parse_declarator(false);
        if (!declarator) {
            return nullptr;
        }
        if (check("{") || check(":")) {
            push_parameter_scope(*declarator);
            std::unique_ptr<AstNode> member_initializers;
            if (match(":")) {
                member_initializers =
                    make_ast(AstKind::MemberInitializerList, peek().location);
                while (!check("{") && !at_end()) {
                    if (peek().kind != TokenKind::Identifier) {
                        error(peek(), "expected member initializer");
                        break;
                    }
                    auto initializer = make_ast(AstKind::MemberInitializer,
                                                peek().location, peek().text);
                    ++position_;
                    if (match("(")) {
                        initializer->children.push_back(parse_argument_list());
                    } else if (cxx_mode_ && match("{")) {
                        auto arguments = make_ast(AstKind::ExpressionStatement,
                                                  peek().location);
                        while (!check("}") && !at_end()) {
                            auto argument = parse_assignment_expression();
                            if (argument) {
                                arguments->children.push_back(std::move(argument));
                            }
                            if (!match(",")) {
                                break;
                            }
                        }
                        expect("}", "after braced member initializer");
                        initializer->children.push_back(std::move(arguments));
                    }
                    member_initializers->children.push_back(std::move(initializer));
                    if (!match(",")) {
                        break;
                    }
                }
            }
            auto definition = make_ast(AstKind::FunctionDefinition, declarator->location,
                                       declarator_name(*declarator));
            definition->children.push_back(std::move(specifiers));
            definition->children.push_back(std::move(declarator));
            definition->children.push_back(
                parse_function_body(*definition->children[1]));
            if (member_initializers) {
                definition->children.push_back(std::move(member_initializers));
            }
            if (is_friend) {
                definition->labels.push_back("friend");
            }
            local_scopes_.pop_back();
            return definition;
        }
        return nullptr;
    }
    auto specifiers = parse_decl_specifiers();
    if (!specifiers) {
        return nullptr;
    }
    // `explicit`, `constexpr` and `inline` lead a member declaration before
    // the return type; keep them with the other specifiers so analysis can see
    // constexpr constructors/methods and IRGen can treat inline bodies alike.
    for (const auto& leading : leading_specifiers) {
        specifiers->labels.push_back(leading);
    }
    if (is_virtual) {
        specifiers->labels.push_back("virtual");
    }

    auto member = make_ast(AstKind::MemberDeclaration, specifiers->location);
    member->children.push_back(std::move(specifiers));
    if (is_friend) {
        member->labels.push_back("friend");
    }
    if (match(";")) {
        return member;
    }

    for (;;) {
        auto declarator = parse_declarator(false);
        if (!declarator) {
            break;
        }
        while (peek().text == "const" || peek().text == "volatile" ||
               peek().text == "override" || peek().text == "noexcept" ||
               peek().text == "final") {
            if (peek().text == "noexcept") {
                declarator->labels.push_back(parse_noexcept_specifier()
                                                 ? "noexcept-false"
                                                 : "noexcept");
                continue;
            }
            if (peek().text == "const") {
                // Recorded so Sema can refuse to call this member through a
                // const object only when it is not const-qualified.
                declarator->labels.push_back("const");
            }
            if (peek().text == "override") {
                declarator->labels.push_back("override");
            }
            if (peek().text == "final") {
                declarator->labels.push_back("final");
            }
            ++position_;
        }
        if (contains_function_declarator(*declarator) &&
            (check("{") || check(":"))) {
            push_parameter_scope(*declarator);
            std::unique_ptr<AstNode> member_initializers;
            if (match(":")) {
                member_initializers =
                    make_ast(AstKind::MemberInitializerList, peek().location);
                while (!check("{") && !at_end()) {
                    if (peek().kind != TokenKind::Identifier) {
                        error(peek(), "expected member initializer");
                        break;
                    }
                    auto initializer = make_ast(AstKind::MemberInitializer,
                                                peek().location, peek().text);
                    ++position_;
                    if (match("(")) {
                        initializer->children.push_back(parse_argument_list());
                    } else if (cxx_mode_ && match("{")) {
                        auto arguments = make_ast(AstKind::ExpressionStatement,
                                                  peek().location);
                        while (!check("}") && !at_end()) {
                            auto argument = parse_assignment_expression();
                            if (argument) {
                                arguments->children.push_back(std::move(argument));
                            }
                            if (!match(",")) {
                                break;
                            }
                        }
                        expect("}", "after braced member initializer");
                        initializer->children.push_back(std::move(arguments));
                    }
                    member_initializers->children.push_back(std::move(initializer));
                    if (!match(",")) {
                        break;
                    }
                }
            }
            auto definition = make_ast(AstKind::FunctionDefinition, declarator->location,
                                       declarator_name(*declarator));
            definition->children.push_back(std::move(member->children[0]));
            definition->children.push_back(std::move(declarator));
            definition->children.push_back(
                parse_function_body(*definition->children[1]));
            if (member_initializers) {
                definition->children.push_back(std::move(member_initializers));
            }
            local_scopes_.pop_back();
            return definition;
        }
        if (match(":")) {
            // A bit-field width is a conditional-expression: `a : 3 = 5` has the
            // width `3` and a separate default member initializer `5`, so an
            // assignment-expression here would swallow `3 = 5` as one node and
            // lose both the bit-field flag and the initializer.
            auto width = parse_conditional_expression();
            if (width) {
                member->children.push_back(std::move(width));
            }
        }
        const bool field_is_function =
            contains_function_declarator(*declarator);
        member->children.push_back(std::move(declarator));
        auto field_name = declarator_name(*member->children.back());
        skip_attributes();
        while (peek().text == "const" || peek().text == "volatile" ||
               peek().text == "override" || peek().text == "noexcept" ||
               peek().text == "final") {
            if (peek().text == "noexcept") {
                member->children.back()->labels.push_back(
                    parse_noexcept_specifier() ? "noexcept-false" : "noexcept");
                continue;
            }
            if (peek().text == "const") {
                member->children.back()->labels.push_back("const");
            }
            if (peek().text == "override") {
                member->children.back()->labels.push_back("override");
            }
            if (peek().text == "final") {
                member->children.back()->labels.push_back("final");
            }
            ++position_;
        }
        if (!field_is_function && !field_name.empty() && match("=")) {
            auto initializer =
                make_ast(AstKind::DefaultMemberInitializer, peek().location,
                         field_name);
            if (auto value = parse_assignment_expression()) {
                initializer->children.push_back(std::move(value));
            }
            member->children.push_back(std::move(initializer));
        } else if (!field_is_function && !field_name.empty() && match("{")) {
            auto initializer =
                make_ast(AstKind::DefaultMemberInitializer, peek().location,
                         field_name);
            auto list = make_ast(AstKind::InitializerList, peek().location);
            while (!check("}") && !at_end()) {
                auto value = parse_assignment_expression();
                if (value) {
                    list->children.push_back(std::move(value));
                }
                if (!match(",")) {
                    break;
                }
            }
            expect("}", "after member initializer");
            initializer->children.push_back(std::move(list));
            member->children.push_back(std::move(initializer));
        }
        if (!match(",")) {
            break;
        }
    }
    if (match("=")) {
        // A pure specifier is `= 0`; `= delete` and `= default` say what the
        // compiler must do about the definition instead.
        if (match("delete")) {
            member->labels.push_back("deleted");
        } else if (match("default")) {
            member->labels.push_back("defaulted");
        } else {
            auto pure_value = parse_assignment_expression();
            if (pure_value && pure_value->kind == AstKind::IntegerLiteral &&
                pure_value->text == "0") {
                member->labels.push_back("pure");
            } else {
                error(peek(), "pure-specifier must be '= 0'");
            }
        }
    }
    expect(";", "after member declaration");
    return member;
}

std::unique_ptr<AstNode> Parser::parse_enum_specifier() {
    const auto location = peek().location;
    ++position_;  // enum
    auto node = make_ast(AstKind::EnumSpecifier, location);
    bool scoped = false;
    if (check("class") || check("struct")) {
        scoped = true;
        node->labels.push_back("scoped");
        ++position_;
    }
    if (peek().kind == TokenKind::Identifier) {
        node->text = peek().text;
        if (cxx_mode_ && !specifiers_have_typedef_) {
            typedef_names_.insert(node->text);
        }
        ++position_;
    }
    skip_attributes();
    if (match(":")) {
        static_cast<void>(parse_type_name());
    }
    if (match("{")) {
        while (!check("}") && !at_end()) {
            if (peek().kind != TokenKind::Identifier) {
                error(peek(), "expected enumerator name");
                break;
            }
            auto enumerator = make_ast(
                AstKind::Enumerator, peek().location,
                scoped && !node->text.empty() ? node->text + "::" + peek().text
                                              : peek().text);
            ++position_;
            if (match("=")) {
                auto value = parse_assignment_expression();
                if (value) {
                    enumerator->children.push_back(std::move(value));
                }
            }
            node->children.push_back(std::move(enumerator));
            if (!match(",")) {
                break;
            }
        }
        expect("}", "after enum body");
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_initializer() {
    if (!match("{")) {
        return parse_assignment_expression();
    }

    auto list = make_ast(AstKind::InitializerList, peek().location);
    while (!check("}") && !at_end()) {
        std::unique_ptr<AstNode> designator;
        if (match(".")) {
            designator = make_ast(AstKind::DesignatedInitializer, peek().location);
            do {
                if (peek().kind != TokenKind::Identifier) {
                    error(peek(), "expected member designator");
                    break;
                }
                designator->children.push_back(
                    make_ast(AstKind::Identifier, peek().location, peek().text));
                ++position_;
            } while (match("."));
            expect("=", "after member designator");
        } else if (match("[")) {
            auto index = parse_assignment_expression();
            expect("]", "after array designator");
            expect("=", "after array designator");
            designator = make_ast(AstKind::DesignatedInitializer, index ? index->location
                                                                         : peek().location);
            if (index) {
                designator->children.push_back(std::move(index));
            }
        }

        auto value = parse_initializer();
        if (designator) {
            if (value) {
                designator->children.push_back(std::move(value));
            }
            list->children.push_back(std::move(designator));
        } else if (value) {
            list->children.push_back(std::move(value));
        }
        if (!match(",")) {
            break;
        }
    }
    expect("}", "after initializer list");
    return list;
}

void Parser::push_parameter_scope(const AstNode& declarator) {
    // Collect the parameter names of the innermost function declarator, which
    // is the function being defined. Parameters hide typedefs in the body and
    // in a constructor's member-initializer list.
    std::unordered_set<std::string> parameters;
    const AstNode* current = &declarator;
    const AstNode* function = nullptr;
    while (current != nullptr) {
        if (current->kind == AstKind::FunctionDeclarator) {
            function = current;
        }
        if (current->kind == AstKind::Declarator) {
            break;
        }
        current = current->children.empty() ? nullptr
                                            : current->children.front().get();
    }
    if (function != nullptr) {
        for (std::size_t index = 1; index < function->children.size(); ++index) {
            const auto* parameter = function->children[index].get();
            if (parameter && parameter->kind == AstKind::ParameterDeclaration &&
                parameter->children.size() > 1 && parameter->children[1]) {
                const auto name = declarator_name(*parameter->children[1]);
                if (!name.empty()) {
                    parameters.insert(name);
                }
            }
        }
    }
    local_scopes_.push_back(std::move(parameters));
}

std::unique_ptr<AstNode> Parser::parse_function_body(const AstNode& declarator) {
    push_parameter_scope(declarator);
    auto body = parse_compound_statement();
    local_scopes_.pop_back();
    return body;
}

void Parser::record_declared_names(const AstNode& declaration) {
    if (declaration.kind != AstKind::Declaration || declaration.children.empty() ||
        local_scopes_.empty()) {
        return;
    }
    const auto* specifiers = declaration.children.front().get();
    if (specifiers != nullptr &&
        std::find(specifiers->labels.begin(), specifiers->labels.end(), "typedef") !=
            specifiers->labels.end()) {
        return;
    }
    for (std::size_t index = 1; index < declaration.children.size(); ++index) {
        const auto* init = declaration.children[index].get();
        if (!init || init->kind != AstKind::InitDeclarator ||
            init->children.empty() || !init->children.front()) {
            continue;
        }
        const auto name = declarator_name(*init->children.front());
        if (!name.empty()) {
            local_scopes_.back().insert(name);
        }
    }
}

std::unique_ptr<AstNode> Parser::parse_compound_statement() {
    const auto location = peek().location;
    expect("{", "to start compound statement");
    auto body = make_ast(AstKind::CompoundStatement, location);
    local_scopes_.emplace_back();
    while (!check("}") && !at_end()) {
        std::unique_ptr<AstNode> item;
        if ((check("_Static_assert") || (cxx_mode_ && check("static_assert")))) {
            item = parse_static_assert();
        } else if (is_declaration_start()) {
            item = parse_declaration();
        } else {
            item = parse_statement();
        }
        if (item) {
            record_declared_names(*item);
            body->children.push_back(std::move(item));
        } else {
            synchronize();
            if (!at_end() && !check("}")) {
                ++position_;
            }
        }
    }
    body->end_location = peek().location;
    expect("}", "to close compound statement");
    local_scopes_.pop_back();
    return body;
}

bool Parser::paren_is_initializer(const AstNode& specifiers,
                                  std::size_t offset) const {
    const auto& first = peek(offset);
    switch (first.kind) {
    case TokenKind::Integer:
    case TokenKind::Float:
    case TokenKind::String:
    case TokenKind::Char:
        return true;
    case TokenKind::Keyword:
        return first.text == "new" || first.text == "true" ||
               first.text == "false" || first.text == "nullptr" ||
               first.text == "this";
    case TokenKind::Punctuator:
        return first.text == "-" || first.text == "+" || first.text == "!" ||
               first.text == "~" || first.text == "(" || first.text == "&" ||
               first.text == "*";
    case TokenKind::Identifier: {
        const bool class_specifier =
            std::any_of(specifiers.labels.begin(), specifiers.labels.end(),
                        [&](const std::string& label) {
                            return class_names_.contains(label);
                        });
        return class_specifier && !class_names_.contains(first.text) &&
               !is_typedef_name(first.text);
    }
    default:
        return false;
    }
}
bool Parser::is_declaration_start() const {
    const Token& token = peek();
    if (token.text == "__extension__") {
        const Token& next = peek(1);
        return (next.kind == TokenKind::Keyword && is_decl_specifier_keyword(next.text)) ||
               (next.kind == TokenKind::Identifier && is_typedef_name(next.text));
    }
    // At statement start `void(x)` is the functional cast expression, not a
    // declaration of a parenthesised variable x of type void. A pointer or
    // reference declarator (`void (*p)(int)`) is still a declaration.
    if (cxx_mode_ && token.kind == TokenKind::Keyword && token.text == "void" &&
        peek(1).is("(") && !peek(2).is("*") && !peek(2).is("&")) {
        return false;
    }
    if (token.kind == TokenKind::Keyword && is_decl_specifier_keyword(token.text)) {
        return true;
    }
    if (token.kind == TokenKind::Keyword && (token.text == "typeof" || token.text == "__typeof__")) {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Keyword &&
        token.text == "thread_local") {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Keyword &&
        (token.text == "namespace" || token.text == "using")) {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Identifier &&
        peek(1).is("::") && peek(2).kind == TokenKind::Identifier) {
        std::size_t offset = 2;
        while (peek(offset + 1).is("::") &&
               peek(offset + 2).kind == TokenKind::Identifier) {
            offset += 2;
        }
        const auto& after = peek(offset + 1);
        if (after.is("<") && class_names_.count(peek(offset).text) != 0) {
            return true;
        }
        return after.kind == TokenKind::Identifier || after.is("*") ||
               after.is("&") || after.is("const") ||
               after.is("volatile");
    }
    if (cxx_mode_ && token.kind == TokenKind::Identifier &&
        token.text == "operator") {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Identifier && peek(1).is("::")) {
        return false;
    }
    if (token.kind == TokenKind::Identifier && is_typedef_name(token.text)) {
        return true;
    }
    // An unqualified class template-id starts a type name (`new Box<int>(1)`,
    // `sizeof(Box<int>)`, functional construction of an instance).
    if (cxx_mode_ && token.kind == TokenKind::Identifier &&
        class_names_.count(token.text) != 0 && peek(1).is("<")) {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Identifier && token.text == "decltype" &&
        peek(1).is("(")) {
        return true;
    }
    if (cxx_mode_ && token.kind == TokenKind::Identifier && token.text == "alignas" &&
        peek(1).is("(")) {
        return true;
    }
    return token.text == "_Static_assert" ||
           (cxx_mode_ && token.text == "static_assert") ||
           token.text == "__attribute__" || token.text == "__declspec";
}

bool Parser::is_type_name_start() const {
    const Token& token = peek();
    if (token.kind == TokenKind::Keyword &&
        (is_type_specifier(token.text) || is_qualifier(token.text) || token.text == "_Alignas")) {
        return true;
    }
    if (token.kind == TokenKind::Identifier && is_typedef_name(token.text)) {
        return true;
    }
    // std::array<int, 4> starts a declaration when the last component of the
    // qualified name is a class and a < follows it.
    if (cxx_mode_ && token.kind == TokenKind::Identifier && peek(1).is("::")) {
        std::size_t offset = 2;
        while (peek(offset + 1).is("::") &&
               peek(offset + 2).kind == TokenKind::Identifier) {
            offset += 2;
        }
        return peek(offset).kind == TokenKind::Identifier &&
               class_names_.count(peek(offset).text) != 0 &&
               peek(offset + 1).is("<");
    }
    return false;
}

std::unique_ptr<AstNode> Parser::parse_statement() {
    if (!enter_nesting(statement_depth_, kMaxStatementNesting, "statement")) {
        return nullptr;
    }
    NestingGuard statement_guard{statement_depth_};
    if (check("{")) {
        return parse_compound_statement();
    }
    if (cxx_mode_ && check("try")) {
        return parse_try_statement();
    }
    if (cxx_mode_ && check("throw")) {
        return parse_throw_statement();
    }
    if (match(";")) {
        return make_ast(AstKind::NullStatement, peek().location);
    }
    if (check("if")) {
        const auto location = peek().location;
        ++position_;
        const bool is_constexpr = match("constexpr");
        expect("(", "after 'if'");
        auto condition = parse_expression();
        expect(")", "after 'if' condition");
        auto statement = parse_statement();
        auto node = make_ast(AstKind::IfStatement, location);
        if (is_constexpr) {
            node->labels.push_back("constexpr");
        }
        node->children.push_back(std::move(condition));
        node->children.push_back(std::move(statement));
        if (match("else")) {
            node->children.push_back(parse_statement());
        }
        return node;
    }
    if (check("while")) {
        const auto location = peek().location;
        ++position_;
        expect("(", "after 'while'");
        auto condition = parse_expression();
        expect(")", "after 'while' condition");
        auto node = make_ast(AstKind::WhileStatement, location);
        node->children.push_back(std::move(condition));
        node->children.push_back(parse_statement());
        return node;
    }
    if (check("do")) {
        const auto location = peek().location;
        ++position_;
        auto body = parse_statement();
        expect("while", "after 'do' body");
        expect("(", "after 'while'");
        auto condition = parse_expression();
        expect(")", "after 'do-while' condition");
        expect(";", "after 'do-while'");
        auto node = make_ast(AstKind::DoStatement, location);
        node->children.push_back(std::move(body));
        node->children.push_back(std::move(condition));
        return node;
    }
    if (check("for")) {
        const auto location = peek().location;
        ++position_;
        expect("(", "after 'for'");
        // A declaration in the for-init is scoped to the loop: it hides a
        // typedef in the condition, update and body, and stops hiding it after.
        local_scopes_.emplace_back();
        if (cxx_mode_ && is_declaration_start()) {
            const auto saved = position_;
            auto specifiers = parse_decl_specifiers();
            auto declarator = parse_declarator(false);
            if (specifiers && declarator && match(":")) {
                auto range = parse_expression();
                expect(")", "after range-for");
                auto node = make_ast(AstKind::RangeForStatement, location);
                const auto name = declarator_name(*declarator);
                if (!name.empty()) {
                    local_scopes_.back().insert(name);
                }
                node->children.push_back(std::move(specifiers));
                node->children.push_back(std::move(declarator));
                node->children.push_back(std::move(range));
                node->children.push_back(parse_statement());
                local_scopes_.pop_back();
                return node;
            }
            position_ = saved;
        }
        auto node = make_ast(AstKind::ForStatement, location);

        if (check(";")) {
            ++position_;
            node->children.push_back(nullptr);
        } else if (is_declaration_start()) {
            auto initializer = parse_declaration();
            if (initializer) {
                record_declared_names(*initializer);
            }
            node->children.push_back(std::move(initializer));
        } else {
            node->children.push_back(parse_expression());
            expect(";", "after 'for' initializer");
        }
        if (!check(";")) {
            node->children.push_back(parse_expression());
        } else {
            node->children.push_back(nullptr);
        }
        expect(";", "after 'for' condition");
        if (!check(")")) {
            node->children.push_back(parse_expression());
        } else {
            node->children.push_back(nullptr);
        }
        expect(")", "after 'for' clauses");
        node->children.push_back(parse_statement());
        local_scopes_.pop_back();
        return node;
    }
    if (check("switch")) {
        const auto location = peek().location;
        ++position_;
        expect("(", "after 'switch'");
        auto condition = parse_expression();
        expect(")", "after 'switch' condition");
        auto node = make_ast(AstKind::SwitchStatement, location);
        node->children.push_back(std::move(condition));
        node->children.push_back(parse_statement());
        return node;
    }
    if (check("case")) {
        const auto location = peek().location;
        ++position_;
        auto value = parse_conditional_expression();
        expect(":", "after 'case' value");
        auto node = make_ast(AstKind::CaseStatement, location);
        node->children.push_back(std::move(value));
        if (!check("}") && !at_end()) {
            node->children.push_back(parse_statement());
        }
        return node;
    }
    if (check("default")) {
        const auto location = peek().location;
        ++position_;
        expect(":", "after 'default'");
        auto node = make_ast(AstKind::DefaultStatement, location);
        if (!check("}") && !at_end()) {
            node->children.push_back(parse_statement());
        }
        return node;
    }
    if (check("break")) {
        const auto location = peek().location;
        ++position_;
        expect(";", "after 'break'");
        return make_ast(AstKind::BreakStatement, location);
    }
    if (check("continue")) {
        const auto location = peek().location;
        ++position_;
        expect(";", "after 'continue'");
        return make_ast(AstKind::ContinueStatement, location);
    }
    if (check("return")) {
        const auto location = peek().location;
        ++position_;
        auto node = make_ast(AstKind::ReturnStatement, location);
        if (!check(";")) {
            node->children.push_back(parse_expression());
        }
        expect(";", "after 'return'");
        return node;
    }
    if (check("goto")) {
        const auto location = peek().location;
        ++position_;
        if (peek().kind != TokenKind::Identifier) {
            error(peek(), "expected label after 'goto'");
            return nullptr;
        }
        auto node = make_ast(AstKind::GotoStatement, location, peek().text);
        ++position_;
        expect(";", "after 'goto'");
        return node;
    }
    if (peek().kind == TokenKind::Identifier && peek(1).text == ":") {
        const auto location = peek().location;
        const auto label = peek().text;
        position_ += 2;
        auto node = make_ast(AstKind::LabelStatement, location, label);
        if (!check("}") && !at_end()) {
            node->children.push_back(parse_statement());
        }
        return node;
    }
    if ((check("_Static_assert") || (cxx_mode_ && check("static_assert")))) {
        return parse_static_assert();
    }
    // In C++ a declaration is a statement ([stmt.pre]), so a declaration may
    // follow a label, a `case` or a `default`: `label: T object;` used to be
    // parsed as an expression statement, which read `T` as a value and then
    // reported `expected ';' after expression statement` at the declarator.
    if (cxx_mode_ && is_declaration_start()) {
        return parse_declaration();
    }

    const auto location = peek().location;
    auto expression = parse_expression();
    expect(";", "after expression statement");
    auto node = make_ast(AstKind::ExpressionStatement, location);
    if (expression) {
        node->children.push_back(std::move(expression));
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_static_assert() {
    const auto location = peek().location;
    ++position_;
    expect("(", "after '_Static_assert'");
    auto condition = parse_assignment_expression();
    std::unique_ptr<AstNode> message;
    if (match(",")) {
        if (peek().kind == TokenKind::String) {
            message = parse_primary_expression();
        } else {
            error(peek(), "_Static_assert message must be a string literal");
            static_cast<void>(parse_assignment_expression());
        }
    }
    expect(")", "after '_Static_assert'");
    expect(";", "after '_Static_assert'");
    auto node = make_ast(AstKind::StaticAssertDeclaration, location);
    if (condition) {
        node->children.push_back(std::move(condition));
    }
    if (message) {
        node->children.push_back(std::move(message));
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_expression() {
    if (!enter_nesting(expression_depth_, kMaxExpressionNesting, "expression")) {
        return nullptr;
    }
    NestingGuard expression_guard{expression_depth_};
    auto expression = parse_assignment_expression();
    if (!expression) {
        return nullptr;
    }
    while (match(",")) {
        auto right = parse_assignment_expression();
        if (!right) {
            break;
        }
        auto comma = make_ast(AstKind::CommaExpression, expression->location);
        comma->children.push_back(std::move(expression));
        comma->children.push_back(std::move(right));
        expression = std::move(comma);
    }
    return expression;
}

std::unique_ptr<AstNode> Parser::parse_assignment_expression() {
    if (!enter_nesting(assignment_depth_, kMaxAssignmentNesting, "assignment expression")) {
        return nullptr;
    }
    NestingGuard assignment_guard{assignment_depth_};
    auto left = parse_conditional_expression();
    if (is_assignment_operator(peek().text)) {
        const auto location = peek().location;
        const auto operation = peek().text;
        ++position_;
        auto right = parse_assignment_expression();
        auto node = make_ast(AstKind::AssignmentExpression, location, operation);
        node->children.push_back(std::move(left));
        node->children.push_back(std::move(right));
        return node;
    }
    return left;
}

std::unique_ptr<AstNode> Parser::parse_conditional_expression() {
    if (!enter_nesting(conditional_depth_, kMaxConditionalNesting, "conditional expression")) {
        return nullptr;
    }
    NestingGuard conditional_guard{conditional_depth_};
    auto condition = parse_binary_expression(1);
    if (!condition) {
        return nullptr;
    }
    if (match("?")) {
        auto when_true = parse_expression();
        expect(":", "in conditional expression");
        auto when_false = parse_conditional_expression();
        auto node = make_ast(AstKind::ConditionalExpression, condition->location);
        node->children.push_back(std::move(condition));
        node->children.push_back(std::move(when_true));
        node->children.push_back(std::move(when_false));
        return node;
    }
    return condition;
}

bool Parser::is_assignment_operator(std::string_view spelling) const {
    return spelling == "=" || spelling == "+=" || spelling == "-=" || spelling == "*=" ||
           spelling == "/=" || spelling == "%=" || spelling == "<<=" || spelling == ">>=" ||
           spelling == "&=" || spelling == "^=" || spelling == "|=";
}

int Parser::precedence(std::string_view spelling) const {
    if (spelling == "||") {
        return 1;
    }
    if (spelling == "&&") {
        return 2;
    }
    if (spelling == "|") {
        return 3;
    }
    if (spelling == "^") {
        return 4;
    }
    if (spelling == "&") {
        return 5;
    }
    if (spelling == "==" || spelling == "!=") {
        return 6;
    }
    if (spelling == "<" || spelling == ">" || spelling == "<=" || spelling == ">=") {
        return 7;
    }
    if (spelling == "<<" || spelling == ">>") {
        return 8;
    }
    if (spelling == "+" || spelling == "-") {
        return 9;
    }
    if (spelling == "*" || spelling == "/" || spelling == "%") {
        return 10;
    }
    return 0;
}

std::unique_ptr<AstNode> Parser::parse_binary_expression(int minimum_precedence) {
    auto left = parse_unary_expression();
    while (!at_end()) {
        const auto operation_precedence = precedence(peek().text);
        if (operation_precedence < minimum_precedence || operation_precedence == 0) {
            break;
        }
        const auto location = peek().location;
        const auto operation = peek().text;
        ++position_;
        // (expr op ...) folds the pack named in xpr over op: the ellipsis
        // sits where the right operand would begin, so it is recognised here.
        if (cxx_mode_ && check("...")) {
            ++position_;
            auto node = make_ast(AstKind::FoldExpression, location, operation);
            if (check(operation)) {
                // Binary fold: `(init op ... op pack)` or `(pack op ... op init)`.
                ++position_;
                auto right = parse_binary_expression(operation_precedence + 1);
                node->labels.push_back("binary-fold");
                node->children.push_back(std::move(left));
                if (right) {
                    node->children.push_back(std::move(right));
                }
            } else {
                // Unary right fold: `(pack op ...)`.
                node->children.push_back(std::move(left));
            }
            return node;
        }
        auto right = parse_binary_expression(operation_precedence + 1);
        auto node = make_ast(AstKind::BinaryExpression, location, operation);
        node->children.push_back(std::move(left));
        node->children.push_back(std::move(right));
        left = std::move(node);
    }
    return left;
}

std::unique_ptr<AstNode> Parser::parse_unary_expression() {
    if (!enter_nesting(unary_depth_, kMaxUnaryNesting, "unary expression")) {
        return nullptr;
    }
    NestingGuard unary_guard{unary_depth_};
    const auto location = peek().location;
    if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
        (peek().text == "static_cast" || peek().text == "reinterpret_cast" ||
         peek().text == "const_cast" || peek().text == "dynamic_cast")) {
        const auto cast_kind = peek().text;
        ++position_;
        expect("<", "after cast keyword");
        auto type = parse_type_name();
        expect(">", "after cast type");
        expect("(", "after cast type");
        auto operand = parse_expression();
        expect(")", "after cast operand");
        auto node = make_ast(AstKind::CastExpression, location);
        // The four named casts share one node; semantics differ, so record
        // which keyword produced it.
        node->labels.push_back(cast_kind);
        if (type) {
            node->children.push_back(std::move(type));
        }
        if (operand) {
            node->children.push_back(std::move(operand));
        }
        return parse_postfix_tail(std::move(node));
    }
    if (cxx_mode_ && peek().kind == TokenKind::Identifier && peek().text == "typeid" &&
        peek(1).is("(")) {
        ++position_;
        expect("(", "after 'typeid'");
        auto node = make_ast(AstKind::TypeIdExpression, location);
        // A type name rather than an expression names the static type; the
        // parser distinguishes them the same way a declaration does. A scalar
        // functional cast is an expression (`typeid(bool(x))`), not a type name
        // followed by a parenthesized declarator.
        const bool parenthesised_functional_cast =
            is_functional_cast_type_name_at(0) && peek(1).is("(") &&
            !starts_pointer_declarator(1);
        if (!parenthesised_functional_cast && is_type_name_start()) {
            node->children.push_back(parse_type_name());
        } else {
            node->children.push_back(parse_expression());
        }
        expect(")", "after 'typeid' operand");
        return parse_postfix_tail(std::move(node));
    }
    if (cxx_mode_ && check("[")) {
        return parse_lambda_expression();
    }
    if (check("new")) {
        ++position_;
        if (check("(")) {
            ++position_;
            auto placement = make_ast(AstKind::UnaryExpression, location,
                                      "placement_new");
            auto address = parse_expression();
            if (address) {
                placement->children.push_back(std::move(address));
            }
            expect(")", "after placement address");
            if (peek().kind == TokenKind::Identifier && peek(1).text == "(") {
                placement->children.push_back(
                    make_ast(AstKind::TypeName, peek().location, peek().text));
                ++position_;
            } else if (is_type_name_start()) {
                placement->children.push_back(parse_type_name());
            } else if (peek().kind == TokenKind::Identifier) {
                placement->children.push_back(
                    make_ast(AstKind::TypeName, peek().location, peek().text));
                ++position_;
            }
            if (match("(")) {
                placement->children.push_back(parse_argument_list());
            }
            return placement;
        }
        auto node = make_ast(AstKind::UnaryExpression, location, "new");
        if (peek().kind == TokenKind::Identifier && peek(1).text == "(") {
            node->children.push_back(
                make_ast(AstKind::TypeName, peek().location, peek().text));
            ++position_;
        } else if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
                   peek(1).is("::") &&
                   peek(2).kind == TokenKind::Identifier) {
            auto qualified = peek(2).text;
            const auto type_location = peek().location;
            position_ += 3;
            while (check("::") &&
                   peek(1).kind == TokenKind::Identifier) {
                qualified = peek(1).text;
                position_ += 2;
            }
            node->children.push_back(
                make_ast(AstKind::TypeName, type_location,
                        std::move(qualified)));
        } else if (cxx_mode_ && peek().kind == TokenKind::Keyword &&
                   peek(1).text == "(") {
            node->children.push_back(
                make_ast(AstKind::TypeName, peek().location, peek().text));
            ++position_;
        } else if (cxx_mode_ && peek().kind == TokenKind::Identifier &&
                   peek(1).is("<") && class_names_.count(peek().text) != 0) {
            // `new Box<int>(1)`: parse the class template-id as a type name
            // without letting the abstract declarator parser read `(1)` as a
            // parenthesised declarator; the argument list belongs to `new`.
            auto specifiers = parse_decl_specifiers();
            if (specifiers) {
                auto type = make_ast(AstKind::TypeName, specifiers->location);
                type->children.push_back(std::move(specifiers));
                node->children.push_back(std::move(type));
            }
        } else if (is_type_name_start()) {
            auto type = parse_type_name();
            if (type) {
                // `new T[n]()` reads the trailing `()` as an abstract
                // function declarator around the array; it belongs to the new
                // expression as value-initialisation, so unwrap the array and
                // keep an empty argument list for the lowering path.
                bool value_initialized = false;
                if (type->children.size() > 1 && type->children[1] &&
                    type->children[1]->kind == AstKind::FunctionDeclarator &&
                    !type->children[1]->children.empty() &&
                    type->children[1]->children.front() &&
                    type->children[1]->children.front()->kind ==
                        AstKind::ArrayDeclarator) {
                    auto function = std::move(type->children[1]);
                    auto array = std::move(function->children[0]);
                    type->children[1] = std::move(array);
                    value_initialized = true;
                }
                node->children.push_back(std::move(type));
                if (value_initialized) {
                    node->children.push_back(make_ast(AstKind::ExpressionStatement,
                                                      location));
                }
            }
        } else if (peek().kind == TokenKind::Identifier) {
            auto type = make_ast(AstKind::TypeName, peek().location, peek().text);
            ++position_;
            node->children.push_back(std::move(type));
        }
        if (match("(")) {
            node->children.push_back(parse_argument_list());
        } else if (cxx_mode_ && check("{")) {
            const auto arguments_location = peek().location;
            ++position_;
            auto arguments =
                make_ast(AstKind::ExpressionStatement, arguments_location);
            while (!check("}") && !at_end()) {
                auto argument = parse_assignment_expression();
                if (argument) {
                    arguments->children.push_back(std::move(argument));
                }
                if (!match(",")) {
                    break;
                }
            }
            expect("}", "after braced new arguments");
            node->children.push_back(std::move(arguments));
        } else if (match("[")) {
            auto count = parse_assignment_expression();
            if (count) {
                node->children.push_back(std::move(count));
            }
            expect("]", "after new array bound");
            if (cxx_mode_ && check("{")) {
                const auto initializer_location = peek().location;
                ++position_;
                auto initializers =
                    make_ast(AstKind::ExpressionStatement,
                             initializer_location);
                while (!check("}") && !at_end()) {
                    auto element = parse_assignment_expression();
                    if (element) {
                        initializers->children.push_back(
                            std::move(element));
                    }
                    if (!match(",")) {
                        break;
                    }
                }
                expect("}", "after new array initializer");
                node->children.push_back(std::move(initializers));
            }
        }
        return node;
    }
    if (check("delete")) {
        ++position_;
        bool array = false;
        if (match("[")) {
            expect("]", "after delete[]");
            array = true;
        }
        auto operand = parse_unary_expression();
        auto node = make_ast(AstKind::UnaryExpression, location,
                             array ? "delete[]" : "delete");
        node->children.push_back(std::move(operand));
        return node;
    }
    if (check("__extension__")) {
        ++position_;
        return parse_unary_expression();
    }
    if (check("++") || check("--") || check("+") || check("-") || check("!") || check("~") ||
        check("*") || check("&")) {
        const auto operation = peek().text;
        ++position_;
        auto operand = parse_unary_expression();
        auto node = make_ast(AstKind::UnaryExpression, location, operation);
        node->children.push_back(std::move(operand));
        if (cxx_mode_ && operation == "&" && !node->children.empty() &&
            node->children.front() &&
            node->children.front()->kind == AstKind::Identifier &&
            node->children.front()->text.find("::") != std::string::npos) {
            // Qualified address-of: Sema decides whether `Class::name` names a
            // non-static member function or a static/namespace entity.
            node->labels.push_back("member-address");
        }
        return node;
    }
    if (check("sizeof") || check("_Alignof") || check("alignof")) {
        const bool is_sizeof = check("sizeof");
        ++position_;
        // sizeof...(pack) is its own form: the ellipsis follows the keyword and
        // the operand is a name, so it is recorded as a call-shaped node that
        // instantiation folds to a number.
        if (is_sizeof && check("...") && peek(1).is("(")) {
            ++position_;
            auto node = make_ast(AstKind::SizeofExpression, location, "sizeof...");
            if (match("(")) {
                auto operand = parse_expression();
                expect(")", "after the operand of sizeof...");
                if (operand) {
                    node->children.push_back(std::move(operand));
                }
            }
            return node;
        }
        auto node = make_ast(is_sizeof ? AstKind::SizeofExpression : AstKind::AlignofExpression,
                             location);
        // `sizeof(bool(x))` measures the functional-cast operand's type, not a
        // type name with a parenthesized declarator; `sizeof(int (*)(int))`
        // still names a type because its declarator starts with `*` or `&`.
        const bool parenthesised_functional_cast =
            cxx_mode_ && is_functional_cast_type_name_at(1) && peek(2).is("(") &&
            !starts_pointer_declarator(2);
        if (check("(") && peek(1).kind != TokenKind::Eof &&
            !parenthesised_functional_cast &&
            (is_type_name_start() || peek(1).kind == TokenKind::Keyword ||
             peek(1).kind == TokenKind::Identifier)) {
            const auto saved = position_;
            ++position_;
            if (is_type_name_start()) {
                auto type = parse_type_name();
                expect(")", "after type in sizeof");
                if (type) {
                    node->children.push_back(std::move(type));
                }
                return node;
            }
            position_ = saved;
        }
        node->children.push_back(parse_unary_expression());
        return node;
    }

    // C++ functional cast: `bool(x)`, `int(x)`, `double(x)`, `void(x)`, and a
    // scalar, pointer, reference, enum, array or function typedef name, plus
    // their value-initialising `T()` form. Array/function typedef casts parse
    // here so analysis diagnoses them as invalid casts. The operand is one
    // expression, so `T(a, b)` is a syntax error while `T((a, b))` still
    // supplies a parenthesised comma expression. Class typedef names keep the
    // call-expression path that constructs record temporaries.
    if (cxx_mode_ && is_functional_cast_type_name_at(0) && peek(1).is("(")) {
        const auto type_location = peek().location;
        auto specifiers = make_ast(AstKind::DeclSpecifiers, type_location);
        specifiers->labels.push_back(peek().text);
        ++position_;
        auto type = make_ast(AstKind::TypeName, type_location);
        type->children.push_back(std::move(specifiers));
        expect("(", "after functional-cast type");
        std::unique_ptr<AstNode> operand;
        if (check(")")) {
            // Value-initialising a scalar yields zero; `bool()` is false.
            operand = make_ast(AstKind::IntegerLiteral, peek().location, "0");
        } else {
            operand = parse_assignment_expression();
        }
        expect(")", "after functional-cast operand");
        auto node = make_ast(AstKind::CastExpression, type_location);
        node->labels.emplace_back("functional-cast");
        node->children.push_back(std::move(type));
        if (operand) {
            node->children.push_back(std::move(operand));
        }
        return node;
    }

    if (check("(")) {
        const auto saved = position_;
        // A parenthesised expression can itself begin with a scalar functional
        // cast, `(bool(x) ? ...)`. That is not a C-style cast, and parsing the
        // type name would read the functional-cast operand as a parenthesised
        // declarator (or report it as one when the operand is a literal). A
        // pointer/function-pointer declarator starts with `*` or `&`, so
        // `(int (*)(int))fn` still takes the C-style cast path.
        const bool parenthesised_functional_cast =
            cxx_mode_ && is_functional_cast_type_name_at(1) && peek(2).is("(") &&
            !starts_pointer_declarator(2);
        ++position_;
        if (!parenthesised_functional_cast && is_type_name_start()) {
            auto type = parse_type_name();
            if (type && match(")")) {
                if (check("{")) {
                    auto initializer = parse_initializer();
                    auto node = make_ast(AstKind::CompoundLiteral, location);
                    node->children.push_back(std::move(type));
                    if (initializer) {
                        node->children.push_back(std::move(initializer));
                    }
                    return node;
                }
                auto operand = parse_unary_expression();
                auto node = make_ast(AstKind::CastExpression, location);
                node->children.push_back(std::move(type));
                node->children.push_back(std::move(operand));
                return node;
            }
        }
        position_ = saved;
    }

    return parse_postfix_expression();
}

std::unique_ptr<AstNode> Parser::parse_lambda_expression() {
    const auto location = peek().location;
    expect("[", "at lambda start");
    auto node = make_ast(AstKind::LambdaExpression, location);
    std::vector<std::unique_ptr<AstNode>> init_captures;
    while (!check("]") && !at_end()) {
        if ((check("=") || check("&")) && peek(1).is("]")) {
            node->labels.push_back(peek().text);
            ++position_;
            break;
        }
        const bool by_reference = match("&");
        if (peek().kind != TokenKind::Identifier) {
            error(peek(), "expected lambda capture name");
            break;
        }
        const auto capture_name = peek().text;
        ++position_;
        if (match("=")) {
            auto initializer = parse_assignment_expression();
            auto capture = make_ast(AstKind::LambdaCapture, location, capture_name);
            if (initializer) {
                capture->children.push_back(std::move(initializer));
            }
            init_captures.push_back(std::move(capture));
        } else {
            node->labels.push_back((by_reference ? "&" : "") + capture_name);
        }
        if (!match(",")) {
            break;
        }
    }
    expect("]", "after lambda capture list");
    auto declarator = make_ast(AstKind::FunctionDeclarator, location);
    declarator->labels.push_back("prototype");
    declarator->children.push_back(make_ast(AstKind::Declarator, location));
    if (match("(")) {
        if (!check(")")) {
            for (;;) {
                auto parameter = make_ast(AstKind::ParameterDeclaration, peek().location);
                auto specifiers = parse_decl_specifiers();
                if (!specifiers) {
                    error(peek(), "expected lambda parameter");
                    break;
                }
                parameter->children.push_back(std::move(specifiers));
                if (!check(",") && !check(")")) {
                    auto parameter_declarator = parse_declarator(true);
                    if (parameter_declarator) {
                        parameter->children.push_back(std::move(parameter_declarator));
                    }
                }
                declarator->children.push_back(std::move(parameter));
                if (match(",")) {
                    if (check(")")) {
                        break;
                    }
                    continue;
                }
                break;
            }
        }
        expect(")", "after lambda parameter list");
    }
    if (check("mutable")) {
        ++position_;
    }
    if (cxx_mode_ && match("->")) {
        auto trailing = parse_type_name();
        if (trailing) {
            declarator->labels.push_back("trailing-return");
            declarator->children.push_back(std::move(trailing));
        }
    }
    node->children.push_back(std::move(declarator));
    node->children.push_back(parse_function_body(*node->children.back()));
    for (auto& capture : init_captures) {
        node->children.push_back(std::move(capture));
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_postfix_expression() {
    return parse_postfix_tail(parse_primary_expression());
}

std::unique_ptr<AstNode> Parser::parse_postfix_tail(std::unique_ptr<AstNode> expression) {
    if (!expression) {
        return nullptr;
    }
    for (;;) {
        if (cxx_mode_ && check("<") &&
            expression->kind == AstKind::Identifier) {
            const auto saved = position_;
            ++position_;
            // Explicit template arguments are kept on the call so a deduction
            // can be overridden: dd<double>(1, 2) instantiates for double
            // (ADR 0031). Each argument is the token text between commas.
            std::vector<std::string> explicit_arguments;
            std::string current;
            int depth = 1;
            // Splitting a fused `>>` is destructive. Remember the original
            // token so a scan that fails its lookahead can be undone exactly.
            std::optional<Token> split_backup;
            std::size_t split_position = 0;
            const auto consume_closer = [&](int& scan_depth, std::string* spelling) {
                if ((check(">>") || check(">>>")) && !split_backup) {
                    split_backup = peek();
                    split_position = position_;
                }
                return consume_angle_close(scan_depth, spelling);
            };
            while (!at_end() && depth > 0) {
                if (check("<")) {
                    ++depth;
                } else if (check_angle_close()) {
                    if (consume_closer(depth, &current)) {
                        break;
                    }
                    continue;
                } else if (check(",") && depth == 1) {
                    explicit_arguments.push_back(current);
                    current.clear();
                    ++position_;
                    continue;
                }
                // A pack expansion is written `R...`, and the ellipsis belongs to the name:
                // the same rule the declaration path applies. Emitting `R ...` left the
                // spelling unresolvable, so a template-id in an expression context -- a
                // constructor call such as `Tup<Ts...>(v...)` -- never expanded.
                if (!current.empty() && !(peek().is("...") && depth == 1)) {
                    current += " ";
                }
                current += peek().text;
                ++position_;
            }
            if (!current.empty()) {
                explicit_arguments.push_back(current);
            }
            if (depth == 0 && check("(")) {
                expression->labels.push_back("template-id");
                for (const auto& argument : explicit_arguments) {
                    expression->labels.push_back("template-arg:" + argument);
                }
                continue;
            }
            position_ = saved;
            if (split_backup) {
                tokens_[split_position] = *split_backup;
            }
        }
        if (match("[")) {
            auto index = parse_expression();
            expect("]", "after subscript");
            auto node = make_ast(AstKind::SubscriptExpression, expression->location);
            node->children.push_back(std::move(expression));
            node->children.push_back(std::move(index));
            expression = std::move(node);
            continue;
        }
        if (match("(")) {
            auto arguments = parse_argument_list();
            auto node = make_ast(AstKind::CallExpression, expression->location);
            node->children.push_back(std::move(expression));
            node->children.push_back(std::move(arguments));
            expression = std::move(node);
            continue;
        }
        if (cxx_mode_ && (check(".*") || check("->*"))) {
            const auto operation = peek().text;
            const auto location = peek().location;
            ++position_;
            auto member_pointer = parse_unary_expression();
            auto node =
                make_ast(AstKind::BinaryExpression, location, operation);
            node->labels.push_back("member-pointer");
            node->children.push_back(std::move(expression));
            node->children.push_back(std::move(member_pointer));
            expression = std::move(node);
            continue;
        }
        if (check(".") || check("->")) {
            const auto operation = peek().text;
            const auto location = peek().location;
            ++position_;
            if (peek().kind != TokenKind::Identifier) {
                error(peek(), "expected member name");
                break;
            }
            auto node = make_ast(AstKind::MemberExpression, location, peek().text);
            node->labels.push_back(operation);
            node->children.push_back(std::move(expression));
            ++position_;
            expression = std::move(node);
            continue;
        }
        if (check("++") || check("--")) {
            const auto operation = peek().text;
            const auto location = peek().location;
            ++position_;
            auto node = make_ast(AstKind::PostfixExpression, location, operation);
            node->children.push_back(std::move(expression));
            expression = std::move(node);
            continue;
        }
        if (cxx_mode_ && check("{") &&
            expression->kind == AstKind::Identifier) {
            const auto location = peek().location;
            ++position_;
            auto arguments = make_ast(AstKind::ExpressionStatement, location);
            while (!check("}") && !at_end()) {
                auto argument = parse_assignment_expression();
                if (argument) {
                    arguments->children.push_back(std::move(argument));
                }
                if (!match(",")) {
                    break;
                }
            }
            expect("}", "after braced argument list");
            auto node = make_ast(AstKind::CallExpression, expression->location);
            node->children.push_back(std::move(expression));
            node->children.push_back(std::move(arguments));
            expression = std::move(node);
            continue;
        }
        break;
    }
    return expression;
}

std::unique_ptr<AstNode> Parser::parse_argument_list() {
    auto node = make_ast(AstKind::ExpressionStatement, peek().location);
    if (check(")")) {
        ++position_;
        return node;
    }
    for (;;) {
        auto argument = parse_assignment_expression();
        if (argument) {
            // `f(pack...)` expands one argument into the pack's arity. The
            // ellipsis is recorded on the argument, and instantiation replaces
            // it with the expanded parameters, which exist only per instance.
            if (cxx_mode_ && match("...")) {
                argument->labels.emplace_back("pack-expansion");
            }
            node->children.push_back(std::move(argument));
        }
        if (!match(",")) {
            break;
        }
    }
    expect(")", "after argument list");
    return node;
}

std::unique_ptr<AstNode> Parser::parse_try_statement() {
    const auto location = peek().location;
    ++position_;
    auto node = make_ast(AstKind::TryStatement, location);
    node->children.push_back(parse_statement());
    while (check("catch")) {
        const auto catch_location = peek().location;
        ++position_;
        expect("(", "after 'catch'");
        auto clause = make_ast(AstKind::CatchClause, catch_location);
        local_scopes_.emplace_back();
        if (match("...")) {
            // catch-all: no parameter
        } else {
            auto specifiers = parse_decl_specifiers();
            // A handler parameter may be unnamed: `catch (T)` is a valid
            // by-value handler, so the declarator is the abstract form a
            // prototype parameter also allows.
            auto declarator = parse_declarator(true);
            const auto catch_name =
                declarator ? declarator_name(*declarator) : std::string{};
            auto parameter =
                make_ast(AstKind::ParameterDeclaration, catch_location);
            parameter->children.push_back(std::move(specifiers));
            parameter->children.push_back(std::move(declarator));
            clause->children.push_back(std::move(parameter));
            if (!catch_name.empty()) {
                local_scopes_.back().insert(catch_name);
            }
        }
        expect(")", "after catch parameter");
        clause->children.push_back(parse_statement());
        local_scopes_.pop_back();
        node->children.push_back(std::move(clause));
    }
    return node;
}

std::unique_ptr<AstNode> Parser::parse_throw_statement() {
    const auto location = peek().location;
    ++position_;
    auto node = make_ast(AstKind::ThrowStatement, location);
    if (!check(";")) {
        node->children.push_back(parse_expression());
    }
    expect(";", "after 'throw'");
    return node;
}

std::unique_ptr<AstNode> Parser::parse_primary_expression() {
    const Token token = peek();
    if (cxx_mode_ && token.is("{")) {
        return parse_initializer();
    }
    switch (token.kind) {
    case TokenKind::Integer:
        ++position_;
        return make_ast(AstKind::IntegerLiteral, token.location, token.text);
    case TokenKind::Float:
        ++position_;
        return make_ast(AstKind::FloatLiteral, token.location, token.text);
    case TokenKind::Char:
        ++position_;
        return make_ast(AstKind::CharLiteral, token.location, token.text);
    case TokenKind::String: {
        std::string prefix;
        std::string contents;
        bool first = true;
        while (peek().kind == TokenKind::String) {
            const auto raw = peek().text;
            const auto quote = raw.find('"');
            const auto token_prefix =
                quote == std::string::npos ? std::string{} : raw.substr(0, quote);
            if (quote != std::string::npos) {
                if (first) {
                    prefix = token_prefix;
                    first = false;
                } else if (cxx_mode_) {
                    const auto base_prefix = [](const std::string& spelling) {
                        if (spelling == "u8") {
                            return std::string("u8");
                        }
                        if (spelling == "u" || spelling == "U" ||
                            spelling == "L") {
                            return spelling;
                        }
                        return std::string{};
                    };
                    const auto current_base = base_prefix(prefix);
                    const auto token_base = base_prefix(token_prefix);
                    if (current_base.empty()) {
                        // An ordinary literal beside a prefixed one takes the
                        // prefix: "a" L"b" is wide, not narrow.
                        prefix = token_prefix;
                    } else if (!token_base.empty() &&
                               current_base != token_base) {
                        error(peek(), "incompatible string literal prefixes");
                    }
                }
                auto body = raw.substr(quote + 1);
                if (!body.empty() && body.back() == '"') {
                    body.pop_back();
                }
                contents += body;
            }
            ++position_;
        }
        return make_ast(AstKind::StringLiteral, token.location,
                        prefix + "\"" + contents + "\"");
    }
    case TokenKind::Identifier:
        if (cxx_mode_ && token.text == "nullptr") {
            ++position_;
            return make_ast(AstKind::IntegerLiteral, token.location, "0");
        }
        if (cxx_mode_ && (token.text == "true" || token.text == "false")) {
            ++position_;
            auto node = make_ast(AstKind::IntegerLiteral, token.location,
                                 token.text == "true" ? "1" : "0");
            // The spelling is the literal 1 or 0, but the C++ type is bool;
            // keeping the label lets Sema and IRGen type it as bool without
            // changing the constant-evaluation path.
            node->labels.push_back("bool-literal");
            return node;
        }
        if (token.text == "_Generic") {
            return parse_generic_selection();
        }
        if (token.text == "__builtin_offsetof" && peek(1).is("(")) {
            return parse_offsetof_expression();
        }
        ++position_;
        if (cxx_mode_) {
            // A qualified name whose prefix is a template-id: `Box<int>::pick`. The `<` was
            // otherwise read as a comparison, so the `::` after the closing `>` had nowhere
            // to go and the whole expression failed with `expected expression`. The scan
            // below only commits when the `>` is followed by a scope, which keeps `a < b`
            // an ordinary comparison; `;`, `{` and `}` cannot appear inside a template
            // argument list, so they end the scan early rather than running to end of file.
            std::string qualified = token.text;
            std::vector<std::string> template_arguments;
            bool qualified_any = false;
            for (;;) {
                if (check("::") && peek(1).kind == TokenKind::Identifier) {
                    ++position_;
                    qualified += "::";
                    qualified += peek().text;
                    ++position_;
                    qualified_any = true;
                    continue;
                }
                if (!check("<")) {
                    break;
                }
                const auto saved = position_;
                std::optional<Token> split_backup;
                std::size_t split_position = 0;
                const auto restore = [&]() {
                    position_ = saved;
                    if (split_backup) {
                        tokens_[split_position] = *split_backup;
                    }
                };
                const auto consume_closer = [&](int& scan_depth, std::string* spelling) {
                    if ((check(">>") || check(">>>")) && !split_backup) {
                        split_backup = peek();
                        split_position = position_;
                    }
                    return consume_angle_close(scan_depth, spelling);
                };
                ++position_;
                std::vector<std::string> arguments;
                std::string current;
                int depth = 1;
                bool closed = false;
                bool hopeless = false;
                while (!at_end()) {
                    if (check(";") || check("{") || check("}")) {
                        hopeless = true;
                        break;
                    }
                    if (check("<")) {
                        ++depth;
                    } else if (check_angle_close()) {
                        if (consume_closer(depth, &current)) {
                            closed = true;
                            break;
                        }
                        continue;
                    } else if (check(",") && depth == 1) {
                        arguments.push_back(current);
                        current.clear();
                        ++position_;
                        continue;
                    }
                    if (!current.empty() && !(peek().is("...") && depth == 1)) {
                        current += " ";
                    }
                    current += peek().text;
                    ++position_;
                }
                if (hopeless || !closed) {
                    restore();
                    break;
                }
                if (!current.empty()) {
                    arguments.push_back(current);
                }
                if (!(check("::") && peek(1).kind == TokenKind::Identifier)) {
                    restore();
                    break;
                }
                qualified += "<";
                for (std::size_t index = 0; index < arguments.size(); ++index) {
                    if (index != 0) {
                        qualified += ", ";
                    }
                    qualified += arguments[index];
                }
                qualified += ">";
                template_arguments = arguments;
                qualified_any = true;
            }
            if (qualified_any) {
                auto node =
                    make_ast(AstKind::Identifier, token.location, std::move(qualified));
                if (!template_arguments.empty()) {
                    node->labels.push_back("template-id");
                    for (const auto& argument : template_arguments) {
                        node->labels.push_back("template-arg:" + argument);
                    }
                }
                return node;
            }
        }
        return make_ast(AstKind::Identifier, token.location, token.text);
    case TokenKind::Keyword:
        if (token.text == "_Generic") {
            return parse_generic_selection();
        }
        break;
    default:
        break;
    }

    if (match("(")) {
        if (cxx_mode_ && check("...")) {
            // Unary left fold: `(... op pack)`.
            const auto fold_location = peek().location;
            ++position_;
            if (peek().kind == TokenKind::Punctuator && precedence(peek().text) > 0) {
                const auto operation = peek().text;
                ++position_;
                auto operand = parse_unary_expression();
                expect(")", "after unary left fold expression");
                auto node = make_ast(AstKind::FoldExpression, fold_location, operation);
                node->labels.push_back("left-fold");
                if (operand) {
                    node->children.push_back(std::move(operand));
                }
                return node;
            }
            error(peek(), "expected operator after '...' in fold expression");
            while (!check(")") && !at_end()) {
                ++position_;
            }
            expect(")", "after fold expression");
            return make_ast(AstKind::IntegerLiteral, fold_location, "0");
        }
        auto expression = parse_expression();
        expect(")", "after parenthesized expression");
        return expression;
    }

    error(token, "expected expression");
    if (!at_end()) {
        ++position_;
    }
    return nullptr;
}

std::unique_ptr<AstNode> Parser::parse_offsetof_expression() {
    const auto location = peek().location;
    ++position_;  // __builtin_offsetof
    expect("(", "after '__builtin_offsetof'");
    auto node = make_ast(AstKind::OffsetofExpression, location);
    auto type = parse_type_name();
    if (type) {
        node->children.push_back(std::move(type));
    }
    expect(",", "in '__builtin_offsetof'");
    for (;;) {
        if (peek().kind != TokenKind::Identifier) {
            error(peek(), "expected member designator in '__builtin_offsetof'");
            break;
        }
        node->children.push_back(make_ast(AstKind::Identifier, peek().location, peek().text));
        ++position_;
        if (!match(".")) {
            break;
        }
    }
    expect(")", "after '__builtin_offsetof'");
    return node;
}

std::unique_ptr<AstNode> Parser::parse_generic_selection() {
    const auto location = peek().location;
    ++position_;
    expect("(", "after '_Generic'");
    auto node = make_ast(AstKind::GenericSelection, location);
    node->children.push_back(parse_assignment_expression());
    while (match(",")) {
        if (match("default")) {
            node->labels.emplace_back("default");
        } else {
            node->children.push_back(parse_type_name());
        }
        expect(":", "in '_Generic' association");
        node->children.push_back(parse_assignment_expression());
    }
    expect(")", "after '_Generic'");
    return node;
}

std::unique_ptr<AstNode> Parser::parse_type_name() {
    auto specifiers = parse_decl_specifiers();
    if (!specifiers) {
        error(peek(), "expected type name");
        return nullptr;
    }
    auto declarator = parse_declarator(true);
    auto node = make_ast(AstKind::TypeName, specifiers->location);
    node->children.push_back(std::move(specifiers));
    if (declarator) {
        node->children.push_back(std::move(declarator));
    }
    return node;
}

std::string Parser::declarator_name(const AstNode& declarator) const {
    if (declarator.kind == AstKind::Declarator) {
        return declarator.text;
    }
    if (declarator.kind == AstKind::PointerDeclarator ||
        declarator.kind == AstKind::ReferenceDeclarator ||
        declarator.kind == AstKind::ArrayDeclarator ||
        declarator.kind == AstKind::FunctionDeclarator) {
        for (const auto& child : declarator.children) {
            if (child) {
                const auto name = declarator_name(*child);
                if (!name.empty()) {
                    return name;
                }
            }
        }
    }
    return {};
}

void Parser::register_typedefs(const AstNode& specifiers, const AstNode& declaration) {
    bool is_typedef = false;
    for (const auto& label : specifiers.labels) {
        if (label == "typedef") {
            is_typedef = true;
            break;
        }
    }
    if (!is_typedef) {
        return;
    }
    // Remember which typedef names can head a C++ functional cast. A plain
    // scalar base is a scalar typedef; pointer/reference/enum/void bases are
    // castable; array/function bases are invalid casts and still parse as casts
    // so analysis can diagnose them; class typedefs keep the call-expression
    // path that constructs record temporaries.
    const auto classify = [&](const auto& self, const AstNode& specs,
                              const AstNode* declarator) -> int {
        // A `using Alias = type;` declaration keeps the aliased type in a
        // TypeName child instead of the declaration's labels.
        if (specs.children.size() == 1 && specs.children[0] &&
            specs.children[0]->kind == AstKind::TypeName) {
            const auto& type_name = *specs.children[0];
            if (type_name.children.empty() || !type_name.children[0]) {
                return 0;
            }
            const AstNode* type_declarator =
                type_name.children.size() > 1 ? type_name.children[1].get() : nullptr;
            return self(self, *type_name.children[0], type_declarator);
        }
        bool base_scalar = specifiers_are_scalar_type(specs);
        bool base_enum = false;
        bool base_void = false;
        bool base_alias_cast = false;
        bool base_invalid = false;
        for (const auto& label : specs.labels) {
            if (label == "enum") {
                base_enum = true;
            } else if (label == "struct" || label == "union" || label == "class") {
            } else if (label == "void") {
                base_void = true;
            } else if (scalar_typedef_names_.contains(label)) {
                base_scalar = true;
            } else if (cast_typedef_names_.contains(label)) {
                base_alias_cast = true;
            } else if (invalid_cast_typedef_names_.contains(label)) {
                // An alias of an array/function typedef is itself invalid as a
                // functional cast unless the new declarator makes it a pointer.
                base_invalid = true;
                base_scalar = false;
                base_enum = false;
                base_void = false;
                base_alias_cast = false;
            } else if (class_names_.contains(label)) {
            }
        }
        for (const auto& child : specs.children) {
            if (!child) {
                continue;
            }
            if (child->kind == AstKind::EnumSpecifier) {
                base_enum = true;
            } else if (child->kind == AstKind::StructSpecifier ||
                       child->kind == AstKind::UnionSpecifier) {
            }
        }
        AstKind top = AstKind::Declarator;
        const AstNode* current = declarator;
        while (current != nullptr) {
            if (current->kind == AstKind::Declarator) {
                break;
            }
            top = current->kind;
            current = current->children.empty() ? nullptr
                                                : current->children.front().get();
        }
        if (top == AstKind::PointerDeclarator || top == AstKind::ReferenceDeclarator) {
            return 2;
        }
        if (top == AstKind::ArrayDeclarator || top == AstKind::FunctionDeclarator) {
            return 3;
        }
        if (base_invalid) {
            return 3;
        }
        if (base_scalar) {
            return 1;
        }
        if (base_enum || base_void || base_alias_cast) {
            return 2;
        }
        // A record typedef (including a struct/class head) keeps the
        // call-expression path that constructs record temporaries.
        return 0;
    };
    for (const auto& child : declaration.children) {
        if (!child || child->kind != AstKind::InitDeclarator || child->children.empty()) {
            continue;
        }
        const auto name = declarator_name(*child->children.front());
        if (name.empty()) {
            continue;
        }
        typedef_names_.insert(name);
        const auto kind =
            classify(classify, specifiers, child->children.front().get());
        if (kind == 1) {
            scalar_typedef_names_.insert(name);
        } else if (kind == 2) {
            cast_typedef_names_.insert(name);
        } else if (kind == 3) {
            invalid_cast_typedef_names_.insert(name);
        }
    }
}

}  // namespace krc::frontend
