#include "krc/frontend/ast.h"

#include <string_view>
#include <utility>
#include <vector>

namespace krc::frontend {

std::string_view ast_kind_name(AstKind kind) noexcept {
    switch (kind) {
    case AstKind::TranslationUnit:
        return "TranslationUnit";
    case AstKind::Declaration:
        return "Declaration";
    case AstKind::DeclSpecifiers:
        return "DeclSpecifiers";
    case AstKind::AlignasSpecifier:
        return "AlignasSpecifier";
    case AstKind::InitDeclarator:
        return "InitDeclarator";
    case AstKind::FunctionDefinition:
        return "FunctionDefinition";
    case AstKind::Declarator:
        return "Declarator";
    case AstKind::PointerDeclarator:
        return "PointerDeclarator";
    case AstKind::ReferenceDeclarator:
        return "ReferenceDeclarator";
    case AstKind::ArrayDeclarator:
        return "ArrayDeclarator";
    case AstKind::FunctionDeclarator:
        return "FunctionDeclarator";
    case AstKind::ParameterDeclaration:
        return "ParameterDeclaration";
    case AstKind::MemberDeclaration:
        return "MemberDeclaration";
    case AstKind::StructSpecifier:
        return "StructSpecifier";
    case AstKind::UnionSpecifier:
        return "UnionSpecifier";
    case AstKind::EnumSpecifier:
        return "EnumSpecifier";
    case AstKind::Enumerator:
        return "Enumerator";
    case AstKind::TypeName:
        return "TypeName";
    case AstKind::InitializerList:
        return "InitializerList";
    case AstKind::DesignatedInitializer:
        return "DesignatedInitializer";
    case AstKind::CompoundStatement:
        return "CompoundStatement";
    case AstKind::DeclarationStatement:
        return "DeclarationStatement";
    case AstKind::ExpressionStatement:
        return "ExpressionStatement";
    case AstKind::IfStatement:
        return "IfStatement";
    case AstKind::WhileStatement:
        return "WhileStatement";
    case AstKind::DoStatement:
        return "DoStatement";
    case AstKind::ForStatement:
        return "ForStatement";
    case AstKind::RangeForStatement:
        return "RangeForStatement";
    case AstKind::SwitchStatement:
        return "SwitchStatement";
    case AstKind::CaseStatement:
        return "CaseStatement";
    case AstKind::DefaultStatement:
        return "DefaultStatement";
    case AstKind::BreakStatement:
        return "BreakStatement";
    case AstKind::ContinueStatement:
        return "ContinueStatement";
    case AstKind::ReturnStatement:
        return "ReturnStatement";
    case AstKind::GotoStatement:
        return "GotoStatement";
    case AstKind::LabelStatement:
        return "LabelStatement";
    case AstKind::ThrowStatement:
        return "ThrowStatement";
    case AstKind::TryStatement:
        return "TryStatement";
    case AstKind::CatchClause:
        return "CatchClause";
    case AstKind::NullStatement:
        return "NullStatement";
    case AstKind::StaticAssertDeclaration:
        return "StaticAssertDeclaration";
    case AstKind::StructuredBinding:
        return "StructuredBinding";
    case AstKind::MemberInitializerList:
        return "MemberInitializerList";
    case AstKind::LambdaCapture:
        return "LambdaCapture";
    case AstKind::MemberInitializer:
        return "MemberInitializer";
    case AstKind::DefaultMemberInitializer:
        return "DefaultMemberInitializer";
    case AstKind::LambdaExpression:
        return "LambdaExpression";
    case AstKind::IntegerLiteral:
        return "IntegerLiteral";
    case AstKind::FloatLiteral:
        return "FloatLiteral";
    case AstKind::StringLiteral:
        return "StringLiteral";
    case AstKind::CharLiteral:
        return "CharLiteral";
    case AstKind::Identifier:
        return "Identifier";
    case AstKind::UnaryExpression:
        return "UnaryExpression";
    case AstKind::PostfixExpression:
        return "PostfixExpression";
    case AstKind::BinaryExpression:
        return "BinaryExpression";
    case AstKind::AssignmentExpression:
        return "AssignmentExpression";
    case AstKind::ConditionalExpression:
        return "ConditionalExpression";
    case AstKind::CallExpression:
        return "CallExpression";
    case AstKind::SubscriptExpression:
        return "SubscriptExpression";
    case AstKind::MemberExpression:
        return "MemberExpression";
    case AstKind::CastExpression:
        return "CastExpression";
    case AstKind::TypeIdExpression:
        return "TypeIdExpression";
    case AstKind::SizeofExpression:
        return "SizeofExpression";
    case AstKind::FoldExpression:
        return "FoldExpression";
    case AstKind::AlignofExpression:
        return "AlignofExpression";
    case AstKind::OffsetofExpression:
        return "OffsetofExpression";
    case AstKind::CompoundLiteral:
        return "CompoundLiteral";
    case AstKind::GenericSelection:
        return "GenericSelection";
    case AstKind::CommaExpression:
        return "CommaExpression";
    }
    return "Unknown";
}

std::unique_ptr<AstNode> make_ast(AstKind kind, SourceLocation location, std::string text) {
    auto node = std::make_unique<AstNode>();
    node->kind = kind;
    node->location = location;
    node->text = std::move(text);
    return node;
}

std::unique_ptr<AstNode> clone_ast(const AstNode& node) {
    auto copy = std::make_unique<AstNode>();
    struct Pending {
        const AstNode* source = nullptr;
        AstNode* target = nullptr;
    };
    std::vector<Pending> pending;
    pending.push_back({&node, copy.get()});
    while (!pending.empty()) {
        const Pending current = pending.back();
        pending.pop_back();
        current.target->kind = current.source->kind;
        current.target->location = current.source->location;
        current.target->end_location = current.source->end_location;
        current.target->text = current.source->text;
        current.target->labels = current.source->labels;
        current.target->children.resize(current.source->children.size());
        for (std::size_t index = 0; index < current.source->children.size(); ++index) {
            const auto& child = current.source->children[index];
            if (!child) {
                continue;
            }
            auto child_copy = std::make_unique<AstNode>();
            current.target->children[index] = std::move(child_copy);
            pending.push_back(
                {child.get(), current.target->children[index].get()});
        }
    }
    return copy;
}

namespace {

// A guard for rendering a pathological AST. Normal programs are far below this;
// the hostile-input case must not overflow the renderer's stack.
constexpr int kMaxDumpDepth = 48;

}  // namespace

void dump_ast(const AstNode& node, std::ostream& out, int indent) {
    struct Pending {
        const AstNode* node = nullptr;
        int indent = 0;
        int depth = 0;
    };
    std::vector<Pending> pending;
    pending.push_back({&node, indent, 0});
    while (!pending.empty()) {
        const Pending current = pending.back();
        pending.pop_back();
        for (int i = 0; i < current.indent; ++i) {
            out << "  ";
        }
        if (current.depth > kMaxDumpDepth) {
            out << "... (AST nesting too deep)\n";
            continue;
        }
        out << ast_kind_name(current.node->kind);
        if (!current.node->text.empty()) {
            out << " '" << current.node->text << "'";
        }
        for (const auto& label : current.node->labels) {
            out << " [" << label << ']';
        }
        out << '\n';
        for (auto child = current.node->children.rbegin();
             child != current.node->children.rend(); ++child) {
            if (*child) {
                pending.push_back({child->get(), current.indent + 1, current.depth + 1});
            }
        }
    }
}

}  // namespace krc::frontend
