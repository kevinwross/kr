#pragma once

// Helpers shared by the translation units that define CIRGen. They lived in the top of
// c_irgen.cpp, which made that file a single 10,800-line translation unit and the
// largest single cost in a build; splitting the definitions across files requires the
// helpers to be visible to all of them.
//
// The anonymous namespace is deliberate: each including translation unit gets its own
// copy, so the helpers keep internal linkage and the call sites stay unqualified.

#include "irgen/c_irgen.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace krc::irgen {
// A reference to a record names the record it refers to. Inline because every
// translation unit defining CIRGen includes this header.
inline frontend::TypePtr record_object_type(frontend::TypePtr type) {
    if (type && type->is_reference && type->element) {
        return type->element;
    }
    return type;
}


namespace {

inline bool is_function_type(const frontend::AstNode& node) {
    return node.kind == frontend::AstKind::FunctionDeclarator;
}

inline bool is_move_call(const frontend::AstNode& node) {
    return node.kind == frontend::AstKind::CallExpression && !node.children.empty() &&
           node.children.front() &&
           node.children.front()->kind == frontend::AstKind::Identifier &&
           (node.children.front()->text == "std::move" ||
            node.children.front()->text == "std::forward") && node.children.size() > 1 &&
           node.children[1];
}

// True when `type` is a pointer to a record holding `lanes` f32 values, the
// shape a mat4 (16 lanes) or vec4 (4 lanes) lowers to.
inline bool points_to_float_lane_record(ir::TypePtr type, std::size_t lanes) {
    return type && type->kind == ir::TypeKind::Pointer &&
           ir::is_float_lane_record(type->element, lanes);
}

// Maps a declared function to the tile intrinsic it names. Matching is by
// symbol and signature, so a user function that happens to share one of the
// kr32::matrix names keeps its own body and stays an ordinary call.
inline ir::Intrinsic matrix_intrinsic(const ir::Function& function) {
    if (!function.type || function.type->kind != ir::TypeKind::Function ||
        !function.declaration) {
        return ir::Intrinsic::None;
    }
    const auto& parameters = function.type->parameters;
    const auto& result = function.type->return_type;
    const auto& name = function.name;
    if (name == "matrix_mul") {
        if (parameters.size() == 2 && points_to_float_lane_record(parameters[0], 16) &&
            points_to_float_lane_record(parameters[1], 16) &&
            ir::is_float_lane_record(result, 16)) {
            return ir::Intrinsic::MatrixMultiply;
        }
    } else if (name == "matrix_mul_add") {
        if (parameters.size() == 3 && points_to_float_lane_record(parameters[0], 16) &&
            points_to_float_lane_record(parameters[1], 16) &&
            points_to_float_lane_record(parameters[2], 16) &&
            ir::is_float_lane_record(result, 16)) {
            return ir::Intrinsic::MatrixMultiplyAdd;
        }
    } else if (name == "transpose") {
        if (parameters.size() == 1 && points_to_float_lane_record(parameters[0], 16) &&
            ir::is_float_lane_record(result, 16)) {
            return ir::Intrinsic::MatrixTranspose;
        }
    } else if (name == "transform") {
        if (parameters.size() == 2 && points_to_float_lane_record(parameters[0], 16) &&
            points_to_float_lane_record(parameters[1], 4) &&
            ir::is_float_lane_record(result, 4)) {
            return ir::Intrinsic::MatrixVectorTransform;
        }
    } else if (name == "dot") {
        if (parameters.size() == 2 && points_to_float_lane_record(parameters[0], 4) &&
            points_to_float_lane_record(parameters[1], 4) && ir::is_float(result) &&
            result->bits == 32) {
            return ir::Intrinsic::VectorDot;
        }
    } else if (name == "push") {
        if (parameters.size() == 1 && points_to_float_lane_record(parameters[0], 16) &&
            ir::is_void(result)) {
            return ir::Intrinsic::TransformPush;
        }
    } else if (name == "pop") {
        if (parameters.size() == 1 && points_to_float_lane_record(parameters[0], 16) &&
            ir::is_void(result)) {
            return ir::Intrinsic::TransformPop;
        }
    } else if (name == "drop") {
        if (parameters.empty() && ir::is_void(result)) {
            return ir::Intrinsic::TransformDrop;
        }
    }
    return ir::Intrinsic::None;
}

// The symbol suffix for a class's metadata: `_ZTV<tag>`, `_ZTI<tag>`,
// `_ZTS<tag>`. A qualified tag flattens to underscores so the name is a valid
// assembler symbol.
inline std::string type_symbol(const frontend::RecordInfo& record, std::string_view prefix) {
    std::string name(prefix);
    name += record.tag;
    for (auto& character : name) {
        const auto uc = static_cast<unsigned char>(character);
        if (!std::isalnum(uc) && character != '_') {
            character = '_';
        }
    }
    return name;
}

std::string mangle_method(std::string_view tag, std::string_view name);

// A method is keyed by its name, and by its constness only when the class
// declares that name twice: a real overload pair needs two entries, while a lone
// const method keeps the plain key so every existing lookup still finds it.
inline std::string method_key_of(std::string_view name, bool is_const) {
    return is_const ? std::string(name) + "#const" : std::string(name);
}

// The value category an assignment operator's parameter selects: `lvalue` for a
// copy assignment, `rvalue` for a move assignment, `value` for a by-value
// operand. It is part of the assignment's method key and of its mangled symbol,
// so an out-of-line copy and move assignment are two functions rather than a
// redefinition of one.
inline std::string reference_kind_of(const frontend::TypePtr& parameter) {
    if (!parameter || !parameter->is_reference) {
        return "value";
    }
    return parameter->is_rvalue_reference ? "rvalue" : "lvalue";
}

// Whether a function declarator carries `const`. The qualifier is on the
// FunctionDeclarator itself, so the walk stops there: a `const` inside a
// parameter's type belongs to that parameter, not to the method.
inline bool declarator_is_const(const frontend::AstNode& declarator) {
    if (declarator.kind == frontend::AstKind::FunctionDeclarator) {
        return std::find(declarator.labels.begin(), declarator.labels.end(),
                         "const") != declarator.labels.end();
    }
    for (const auto& child : declarator.children) {
        if (child && declarator_is_const(*child)) {
            return true;
        }
    }
    return false;
}

// Whether a function declarator says `noexcept(false)`, which opts a destructor
// or a copy/move constructor out of the implicit non-throwing rule (ADR 0068).
// The qualifier is recorded on the FunctionDeclarator itself.
inline bool declarator_declares_noexcept_false(const frontend::AstNode& declarator) {
    if (declarator.kind == frontend::AstKind::FunctionDeclarator) {
        return std::find(declarator.labels.begin(), declarator.labels.end(),
                         "noexcept-false") != declarator.labels.end();
    }
    for (const auto& child : declarator.children) {
        if (child && declarator_declares_noexcept_false(*child)) {
            return true;
        }
    }
    return false;
}

// Whether a function declarator carries an explicit non-throwing specification
// (`noexcept` or `noexcept(true)`; the parser records both as the `noexcept`
// label). An exception escaping such a function calls std::terminate
// ([except.spec]), which is the contract a statically known indirect call can
// enforce.
inline bool declarator_declares_noexcept(const frontend::AstNode& declarator) {
    if (declarator.kind == frontend::AstKind::FunctionDeclarator) {
        return std::find(declarator.labels.begin(), declarator.labels.end(),
                         "noexcept") != declarator.labels.end();
    }
    for (const auto& child : declarator.children) {
        if (child && declarator_declares_noexcept(*child)) {
            return true;
        }
    }
    return false;
}

// The symbol a method is emitted under. The constness suffix is appended to the
// mangled name rather than passed into it: the mangler rewrites every character
// of an operator name, so "operator==__const" would spell `op_eqeqconst`.
inline std::string method_symbol(std::string_view tag, std::string_view name,
                          bool is_const) {
    auto symbol = mangle_method(tag, name);
    if (is_const) {
        symbol += "__const";
    }
    return symbol;
}
inline std::string mangle_method(std::string_view tag, std::string_view name) {
    // The `<atomic>` free helpers (`atomic_flag_test`, `atomic_flag_test_and_set`,
    // `atomic_flag_clear`) are ordinary functions whose names already say
    // `atomic_flag_`; the member functions of the same names take a
    // class-qualified symbol so the two sets cannot collide and neither one's
    // emission order decides which body a call reaches.
    if (tag == "atomic_flag") {
        return std::string(tag) + "__" + std::string(name);
    }
    if (name.starts_with("operator")) {
        std::string suffix;
        for (const char character : name.substr(8)) {
            if (character == '+') {
                suffix += "add";
            } else if (character == '-') {
                suffix += "sub";
            } else if (character == '*') {
                suffix += "mul";
            } else if (character == '/') {
                suffix += "div";
            } else if (character == '=') {
                suffix += "eq";
            } else if (character == '<') {
                suffix += "lt";
            } else if (character == '>') {
                suffix += "gt";
            } else if (character == '(') {
                suffix += "call";
            } else if (character == '[') {
                suffix += "index";
            } else if ((character >= 'a' && character <= 'z') ||
                       (character >= 'A' && character <= 'Z') ||
                       (character >= '0' && character <= '9')) {
                suffix += character;
            }
        }
        return std::string(tag) + "_op_" + suffix;
    }
    if (name.starts_with("~")) {
        return std::string(tag) + "_dtor";
    }
    return std::string(tag) + "_" + std::string(name);
}

// A stable key for one parameter type, used only to tell same-name member
// overloads apart in the method tables and in their emitted symbols. It is
// never part of an object's public interface outside the symbol name itself, so
// a qualified spelling flattens to assembler-safe characters.
inline std::string overload_tag_key(std::string_view tag) {
    std::string key;
    for (const char character : tag) {
        const auto uc = static_cast<unsigned char>(character);
        key += std::isalnum(uc) || character == '_' ? character : '_';
    }
    return key;
}

inline std::string overload_type_key(const frontend::TypePtr& type) {
    if (!type) {
        return std::string("?");
    }
    std::string key;
    if (type->is_const) {
        key += "C";
    }
    if (type->is_volatile) {
        key += "V";
    }
    switch (type->kind) {
    case frontend::TypeKind::Void:
        key += "v";
        break;
    case frontend::TypeKind::Bool:
        key += "b";
        break;
    case frontend::TypeKind::Char:
        key += type->is_unsigned ? "uc" : "c";
        break;
    case frontend::TypeKind::Short:
        key += type->is_unsigned ? "us" : "s";
        break;
    case frontend::TypeKind::Int:
        key += type->is_unsigned ? "ui" : "i";
        break;
    case frontend::TypeKind::Long:
        key += type->is_unsigned ? "ul" : "l";
        break;
    case frontend::TypeKind::LongLong:
        key += type->is_unsigned ? "ux" : "x";
        break;
    case frontend::TypeKind::Float:
        key += "f";
        break;
    case frontend::TypeKind::Double:
        key += "d";
        break;
    case frontend::TypeKind::LongDouble:
        key += "D";
        break;
    case frontend::TypeKind::Pointer:
        key += type->is_reference ? (type->is_rvalue_reference ? "rr" : "r") : "p";
        key += overload_type_key(type->element);
        break;
    case frontend::TypeKind::Array:
        key += "a";
        key += std::to_string(type->array_count);
        key += "_";
        key += overload_type_key(type->element);
        break;
    case frontend::TypeKind::Function: {
        key += "F";
        key += overload_type_key(type->return_type);
        key += "(";
        for (const auto& parameter : type->parameters) {
            key += overload_type_key(parameter);
            key += ",";
        }
        key += ")";
        break;
    }
    case frontend::TypeKind::Record:
        key += "R";
        key += type->record ? overload_tag_key(type->record->tag)
                            : std::string("?");
        break;
    case frontend::TypeKind::Enum:
        key += "E";
        key += type->enum_info ? overload_tag_key(type->enum_info->tag)
                               : std::string("?");
        break;
    }
    return key;
}

// The overload identity of a member function's parameter list. Two same-name
// methods with different keys are distinct overloads.
inline std::string overload_signature_key(const frontend::TypePtr& function_type) {
    if (!function_type || function_type->kind != frontend::TypeKind::Function) {
        return std::string{};
    }
    std::vector<std::string> parts;
    for (const auto& parameter : function_type->parameters) {
        parts.push_back(overload_type_key(parameter));
    }
    if (function_type->variadic) {
        parts.push_back("...");
    }
    std::string key;
    for (std::size_t index = 0; index < parts.size(); ++index) {
        if (index != 0) {
            key += "_";
        }
        key += parts[index];
    }
    return key;
}

}  // namespace

}  // namespace krc::irgen
