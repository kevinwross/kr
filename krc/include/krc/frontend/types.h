#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "krc/frontend/source_manager.h"

namespace krc::frontend {

enum class TypeKind {
    Void,
    Bool,
    Char,
    Short,
    Int,
    Long,
    LongLong,
    Float,
    Double,
    LongDouble,
    Pointer,
    Array,
    Function,
    Record,
    Enum,
};

struct Type;
using TypePtr = std::shared_ptr<const Type>;
struct AstNode;

enum class AccessLevel {
    Public,
    Private,
    Protected,
};

struct RecordMember {
    std::string name;
    TypePtr type;
    SourceLocation location;
    bool bit_field = false;
    bool is_mutable = false;
    unsigned bit_width = 0;
    std::uint64_t alignment = 0;
    const AstNode* default_initializer = nullptr;
    AccessLevel access = AccessLevel::Public;
};

struct RecordMethod {
    std::string name;
    TypePtr type;
    bool is_virtual = false;
    bool is_static = false;
    bool is_pure = false;
    bool is_deleted = false;
    // An explicitly defaulted special member (`= default`). A copy assignment
    // defaulted on its first declaration is defined as deleted when the class
    // declares a move constructor, so the flag distinguishes it from a copy
    // assignment whose definition lives in another translation unit.
    bool is_defaulted = false;
    bool is_const = false;
    bool is_constexpr = false;
    bool is_override = false;
    bool is_final = false;
    // Default-argument expressions from the method's declaration, aligned with
    // the explicit parameters (null where a parameter has no default). An
    // out-of-line definition cannot repeat them, so constant evaluation and
    // call lowering read them here.
    std::vector<const AstNode*> default_arguments;
    SourceLocation location;
    AccessLevel access = AccessLevel::Public;
};

struct RecordInfo {
    std::string tag;
    bool is_union = false;
    bool complete = false;
    // The specifier that completed this record, so a second analysis of the
    // same definition is not mistaken for a redefinition.
    const AstNode* definition = nullptr;
    bool polymorphic = false;
    bool is_final = false;
    // `class` members are private until an access specifier says otherwise;
    // `struct` and `union` members are public.
    AccessLevel default_access = AccessLevel::Public;
    TypePtr base;
    std::vector<RecordMember> members;
    std::vector<RecordMethod> methods;
    // Names of functions and classes declared `friend` in this record.
    std::vector<std::string> friends;
    std::vector<std::string> friend_classes;
};

struct EnumInfo {
    std::string tag;
    bool complete = false;
    const AstNode* definition = nullptr;
    std::vector<std::pair<std::string, long long>> enumerators;
};

struct Type {
    TypeKind kind = TypeKind::Int;
    bool is_unsigned = false;
    bool is_const = false;
    bool is_volatile = false;
    // C11 `_Atomic` (or an atomic pointer, for `int * _Atomic`). Atomicity is a
    // qualifier in the C type system, so it travels with the other qualifiers;
    // IRGen turns an access to an atomic lvalue into an atomic IR operation.
    bool is_atomic = false;
    bool is_reference = false;
    bool is_rvalue_reference = false;
    // A pointer to a non-static member function. The represented value is an
    // ordinary function pointer whose first parameter is the class object, so
    // IR generation and the backends need no separate calling convention.
    bool is_member_pointer = false;
    // A pointer-to-member whose class is a template parameter that is not bound
    // while the template pattern itself is analysed. Instances rebuild the
    // member pointer with the real class. Lowering never sees this flag.
    bool dependent_member_pointer = false;
    std::shared_ptr<RecordInfo> member_class;
    std::int64_t member_adjustment = 0;

    std::string name;

    TypePtr element;
    std::uint64_t array_count = 0;
    bool array_has_count = false;

    TypePtr return_type;
    std::vector<TypePtr> parameters;
    bool variadic = false;
    bool has_prototype = false;
    // The exception specification of a function type: true for `noexcept` and
    // `noexcept(true)`, false for `noexcept(false)` and for an unannotated
    // declaration. A pointer whose element carries this flag declares a
    // non-throwing contract, which IRGen enforces at an indirect call (ADR 0068
    // amendment 2026-12-01).
    bool is_noexcept = false;
    std::size_t default_argument_count = 0;

    std::shared_ptr<RecordInfo> record;
    std::shared_ptr<EnumInfo> enum_info;
};

[[nodiscard]] bool is_integer(const Type& type);
[[nodiscard]] bool is_arithmetic(const Type& type);
[[nodiscard]] bool is_scalar(const Type& type);
[[nodiscard]] bool is_pointer(const Type& type);
[[nodiscard]] bool is_array(const Type& type);
[[nodiscard]] bool is_function(const Type& type);
[[nodiscard]] bool is_record(const Type& type);
[[nodiscard]] bool is_void(const Type& type);
[[nodiscard]] std::string type_name(const Type& type);

}  // namespace krc::frontend
