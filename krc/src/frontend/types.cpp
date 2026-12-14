#include "krc/frontend/types.h"

#include <string>

namespace krc::frontend {

bool is_integer(const Type& type) {
    switch (type.kind) {
    case TypeKind::Bool:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::Int:
    case TypeKind::Long:
    case TypeKind::LongLong:
    case TypeKind::Enum:
        return true;
    default:
        return false;
    }
}

bool is_arithmetic(const Type& type) {
    return is_integer(type) || type.kind == TypeKind::Float || type.kind == TypeKind::Double ||
           type.kind == TypeKind::LongDouble;
}

bool is_scalar(const Type& type) { return is_arithmetic(type) || is_pointer(type); }

bool is_pointer(const Type& type) { return type.kind == TypeKind::Pointer; }

bool is_array(const Type& type) { return type.kind == TypeKind::Array; }

bool is_function(const Type& type) { return type.kind == TypeKind::Function; }

bool is_record(const Type& type) { return type.kind == TypeKind::Record; }

bool is_void(const Type& type) { return type.kind == TypeKind::Void; }

std::string type_name(const Type& type) {
    std::string inner;
    switch (type.kind) {
    case TypeKind::Void:
        inner = "void";
        break;
    case TypeKind::Bool:
        inner = "_Bool";
        break;
    case TypeKind::Char:
        inner = type.is_unsigned ? "unsigned char" : "char";
        break;
    case TypeKind::Short:
        inner = type.is_unsigned ? "unsigned short" : "short";
        break;
    case TypeKind::Int:
        inner = type.is_unsigned ? "unsigned int" : "int";
        break;
    case TypeKind::Long:
        inner = type.is_unsigned ? "unsigned long" : "long";
        break;
    case TypeKind::LongLong:
        inner = type.is_unsigned ? "unsigned long long" : "long long";
        break;
    case TypeKind::Float:
        inner = "float";
        break;
    case TypeKind::Double:
        inner = "double";
        break;
    case TypeKind::LongDouble:
        inner = "long double";
        break;
    case TypeKind::Pointer:
        inner = type.element ? type_name(*type.element) + " *" : "void *";
        break;
    case TypeKind::Array:
        if (type.element) {
            if (type.array_has_count) {
                inner = type_name(*type.element) + "[" + std::to_string(type.array_count) + "]";
            } else {
                inner = type_name(*type.element) + "[]";
            }
        } else {
            inner = "array";
        }
        break;
    case TypeKind::Function:
        inner = type.return_type ? type_name(*type.return_type) + " (...)" : "function";
        break;
    case TypeKind::Record:
        inner = (type.record && type.record->is_union ? "union " : "struct ") +
                (type.record ? type.record->tag : std::string{});
        break;
    case TypeKind::Enum:
        inner = "enum " + (type.enum_info ? type.enum_info->tag : std::string{});
        break;
    default:
        inner = "unknown";
        break;
    }
    // `_Atomic(T)` is the unambiguous spelling for atomic objects; in
    // particular it keeps an atomic pointer (`int * _Atomic`) distinct from a
    // pointer to an atomic object (`_Atomic int *`).
    if (type.is_atomic) {
        return "_Atomic(" + inner + ")";
    }
    return inner;
}

}  // namespace krc::frontend
