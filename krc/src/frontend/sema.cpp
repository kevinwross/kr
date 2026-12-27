#include "krc/frontend/sema.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace krc::frontend {

namespace {

// The diagnostic a `throw` or `try` gets when `-fno-exceptions` is in force.
// Named once so every rejected construct says the same thing.
constexpr std::string_view kExceptionsDisabled =
    "exception handling is disabled by -fno-exceptions";

// The diagnostic a `typeid` expression or a `dynamic_cast` gets when
// `-fno-rtti` is in force. One message for both, as GCC uses one flag name for
// both rejections.
constexpr std::string_view kRttiDisabled = "RTTI is disabled by -fno-rtti";

// Rounds a constant to the precision of its source floating type. Every KR
// profile represents a floating width of at most 64 bits; the only narrower
// width is binary32, which rounds through the host `float`.
double round_to_float_width(double value, std::uint32_t bits) {
    if (bits != 0 && bits < 64) {
        return static_cast<double>(static_cast<float>(value));
    }
    return value;
}

// A braced-init-list argument (`f({1, 2})`) is list-initialisation of the
// parameter, not an expression with the placeholder int type analyze_expression
// gives an InitializerList. It is valid for aggregate record and array targets.
bool braced_list_initializes_target(const AstNode& expression,
                                    const TypePtr& parameter) {
    if (expression.kind != AstKind::InitializerList || !parameter) {
        return false;
    }
    TypePtr target = parameter;
    while (target && target->is_reference && target->element) {
        target = target->element;
    }
    return target &&
           (target->kind == TypeKind::Record || target->kind == TypeKind::Array);
}

long long signed_min_value(unsigned bits) {
    return bits >= 64 ? std::numeric_limits<long long>::min()
                      : -(1LL << (bits - 1));
}

long long signed_max_value(unsigned bits) {
    return bits >= 64 ? std::numeric_limits<long long>::max()
                      : (1LL << (bits - 1)) - 1;
}

// Signed arithmetic in the constant evaluator runs in the unsigned domain so
// host signed overflow is never exercised; the caller decides whether the
// mathematical result fits the expression's target type.
bool checked_signed_add(long long left, long long right, long long& result) {
    const auto bits = static_cast<unsigned long long>(left) +
                      static_cast<unsigned long long>(right);
    result = static_cast<long long>(bits);
    return !(((left >= 0) == (right >= 0)) && ((result >= 0) != (left >= 0)));
}

bool checked_signed_sub(long long left, long long right, long long& result) {
    const auto bits = static_cast<unsigned long long>(left) -
                      static_cast<unsigned long long>(right);
    result = static_cast<long long>(bits);
    return !(((left >= 0) != (right >= 0)) && ((result >= 0) != (left >= 0)));
}

bool checked_signed_mul(long long left, long long right, long long& result) {
    const long long minimum = std::numeric_limits<long long>::min();
    if ((left == -1 && right == minimum) ||
        (right == -1 && left == minimum)) {
        return false;
    }
    result = static_cast<long long>(
        static_cast<unsigned long long>(left) *
        static_cast<unsigned long long>(right));
    return left == 0 || right == 0 || result / left == right;
}

bool is_declarator_kind(AstKind kind) {
    return kind == AstKind::Declarator || kind == AstKind::PointerDeclarator ||
           kind == AstKind::ReferenceDeclarator ||
           kind == AstKind::ArrayDeclarator || kind == AstKind::FunctionDeclarator;
}

// Adds a template pattern's parameters to the active set for the duration of
// its pattern analysis, restoring the enclosing set on every return path.
struct ActiveTemplateParameterGuard {
    std::unordered_set<std::string>& active;
    std::unordered_set<std::string> saved;

    ActiveTemplateParameterGuard(std::unordered_set<std::string>& target,
                                 const std::vector<std::string>& parameters)
        : active(target), saved(target) {
        for (const auto& parameter : parameters) {
            active.insert(parameter);
        }
    }
    ~ActiveTemplateParameterGuard() { active = std::move(saved); }
    ActiveTemplateParameterGuard(const ActiveTemplateParameterGuard&) = delete;
    ActiveTemplateParameterGuard& operator=(
        const ActiveTemplateParameterGuard&) = delete;
};

// Whether two declarations name the same function type. `declare_ordinary`
// keeps one symbol per name, so it needs this to tell a C++ overload (a
// different signature, which is legal) from a redefinition (the same signature
// defined twice). Deliberately structural: the types come from separate
// declarators, so pointer identity is not enough.
bool same_declared_type(const TypePtr& left, const TypePtr& right) {
    if (left == right) {
        return true;
    }
    if (!left || !right || left->kind != right->kind) {
        return false;
    }
    if (left->is_unsigned != right->is_unsigned ||
        left->is_const != right->is_const ||
        left->is_volatile != right->is_volatile ||
        left->is_atomic != right->is_atomic ||
        left->is_reference != right->is_reference ||
        left->is_rvalue_reference != right->is_rvalue_reference ||
        left->variadic != right->variadic ||
        left->array_has_count != right->array_has_count ||
        left->array_count != right->array_count) {
        return false;
    }
    if (left->kind == TypeKind::Record) {
        return left->record && right->record &&
               left->record->tag == right->record->tag;
    }
    if (left->kind == TypeKind::Enum) {
        return left->enum_info && right->enum_info &&
               left->enum_info->tag == right->enum_info->tag;
    }
    if (left->kind == TypeKind::Pointer || left->kind == TypeKind::Array) {
        return same_declared_type(left->element, right->element);
    }
    if (left->kind == TypeKind::Function) {
        if (left->parameters.size() != right->parameters.size() ||
            !same_declared_type(left->return_type, right->return_type)) {
            return false;
        }
        for (std::size_t index = 0; index < left->parameters.size(); ++index) {
            if (!same_declared_type(left->parameters[index],
                                    right->parameters[index])) {
                return false;
            }
        }
    }
    return true;
}

// The same type with its top-level const, volatile and atomic qualifiers
// removed, for deciding whether one pointer type is related to another by a
// qualification conversion. The element type keeps its own qualifiers.
TypePtr without_top_qualifiers(const TypePtr& type) {
    if (!type || (!type->is_const && !type->is_volatile && !type->is_atomic)) {
        return type;
    }
    auto copy = std::make_shared<Type>(*type);
    copy->is_const = false;
    copy->is_volatile = false;
    copy->is_atomic = false;
    return copy;
}

std::uint64_t round_up(std::uint64_t value, std::uint64_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1) / alignment * alignment;
}

// A declarator nests its pieces, so a qualifier recorded on the function part
// is not visible on the outermost node.
// A record is abstract until every pure virtual member it inherits is overridden
// by a non-pure one; an object of such a type can never be created.
bool record_is_abstract(const RecordInfo& record) {
    std::vector<std::string> still_pure;
    for (const auto* level = &record; level != nullptr;
         level = level->base && level->base->kind == TypeKind::Record &&
                         level->base->record
                     ? level->base->record.get()
                     : nullptr) {
        for (const auto& method : level->methods) {
            if (method.is_pure &&
                std::find(still_pure.begin(), still_pure.end(), method.name) ==
                    still_pure.end()) {
                still_pure.push_back(method.name);
            }
        }
    }
    // A non-pure member anywhere in the chain overrides the pure one, whichever
    // level declared it.
    for (const auto* level = &record; level != nullptr;
         level = level->base && level->base->kind == TypeKind::Record &&
                         level->base->record
                     ? level->base->record.get()
                     : nullptr) {
        for (const auto& method : level->methods) {
            if (!method.is_pure) {
                const auto found =
                    std::find(still_pure.begin(), still_pure.end(), method.name);
                if (found != still_pure.end()) {
                    still_pure.erase(found);
                }
            }
        }
    }
    return !still_pure.empty();
}

// Whether a member function declarator is `const`. The qualifier is recorded on
// the FunctionDeclarator itself; a parameter's `const` belongs to that parameter,
// so the walk stops there instead of recursing into the parameter list.
bool function_declarator_is_const(const AstNode& declarator) {
    if (declarator.kind == AstKind::FunctionDeclarator) {
        return std::find(declarator.labels.begin(), declarator.labels.end(),
                         "const") != declarator.labels.end();
    }
    for (const auto& child : declarator.children) {
        if (child && function_declarator_is_const(*child)) {
            return true;
        }
    }
    return false;
}

bool declarator_has_label(const AstNode& declarator, const std::string& label) {
    if (std::find(declarator.labels.begin(), declarator.labels.end(), label) !=
        declarator.labels.end()) {
        return true;
    }
    for (const auto& child : declarator.children) {
        if (child && declarator_has_label(*child, label)) {
            return true;
        }
    }
    return false;
}

constexpr int kMaxExpressionNesting = 48;
constexpr int kMaxStatementNesting = 48;

struct DepthGuard {
    int& depth;
    explicit DepthGuard(int& value) : depth(value) { ++depth; }
    ~DepthGuard() { --depth; }
};

enum class StatementFlow {
    FallsThrough,
    Returns,
    Unknown,
};

// A deliberately conservative end-of-body reachability check for C++. Only
// shapes whose flow is unambiguous are classified; switches, loops and
// try/catch stay Unknown so a valid function is never rejected. `if constexpr`
// also stays Unknown (the selected branch is not known here).
StatementFlow statement_flow(const AstNode& statement) {
    switch (statement.kind) {
    case AstKind::ReturnStatement:
    case AstKind::ThrowStatement:
        return StatementFlow::Returns;
    case AstKind::CompoundStatement: {
        for (auto child = statement.children.rbegin();
             child != statement.children.rend(); ++child) {
            if (*child) {
                return statement_flow(**child);
            }
        }
        return StatementFlow::FallsThrough;
    }
    case AstKind::LabelStatement:
        if (!statement.children.empty() && statement.children.front()) {
            return statement_flow(*statement.children.front());
        }
        return StatementFlow::FallsThrough;
    case AstKind::IfStatement: {
        if (std::find(statement.labels.begin(), statement.labels.end(),
                      "constexpr") != statement.labels.end()) {
            return StatementFlow::Unknown;
        }
        if (statement.children.size() < 3 || !statement.children[2]) {
            return StatementFlow::FallsThrough;
        }
        const auto when_true =
            statement.children[1] ? statement_flow(*statement.children[1])
                                  : StatementFlow::FallsThrough;
        const auto when_false = statement_flow(*statement.children[2]);
        if (when_true == StatementFlow::Returns &&
            when_false == StatementFlow::Returns) {
            return StatementFlow::Returns;
        }
        if (when_true == StatementFlow::Unknown ||
            when_false == StatementFlow::Unknown) {
            return StatementFlow::Unknown;
        }
        return StatementFlow::FallsThrough;
    }
    case AstKind::ExpressionStatement:
        if (!statement.children.empty() && statement.children.front() &&
            statement.children.front()->kind == AstKind::CallExpression &&
            !statement.children.front()->children.empty() &&
            statement.children.front()->children.front() &&
            statement.children.front()->children.front()->text ==
                "__builtin_unreachable") {
            return StatementFlow::Returns;
        }
        return StatementFlow::FallsThrough;
    case AstKind::Declaration:
    case AstKind::DeclarationStatement:
    case AstKind::NullStatement:
    case AstKind::StaticAssertDeclaration:
    case AstKind::CaseStatement:
    case AstKind::DefaultStatement:
        return StatementFlow::FallsThrough;
    default:
        return StatementFlow::Unknown;
    }
}

}  // namespace

Sema::Sema(DiagnosticEngine& diagnostics, const target::TargetProfile& profile,
           bool cxx_mode, bool exceptions, bool rtti)
    : diagnostics_(diagnostics), profile_(profile), cxx_mode_(cxx_mode),
      exceptions_enabled_(exceptions), rtti_enabled_(rtti) {
    void_type_ = make_builtin(TypeKind::Void);
    bool_type_ = make_builtin(TypeKind::Bool, true);
    char_type_ = make_builtin(TypeKind::Char, profile_.char_unsigned);
    short_type_ = make_builtin(TypeKind::Short);
    int_type_ = make_builtin(TypeKind::Int);
    long_type_ = make_builtin(TypeKind::Long);
    long_long_type_ = make_builtin(TypeKind::LongLong);
    float_type_ = make_builtin(TypeKind::Float);
    double_type_ = make_builtin(TypeKind::Double);
    long_double_type_ = make_builtin(TypeKind::LongDouble);

    const auto size_kind = profile_.size_t_bits <= 16   ? TypeKind::Short
                           : profile_.size_t_bits <= 32 ? TypeKind::Int
                                                        : TypeKind::LongLong;
    size_type_ = make_builtin(size_kind, true);
    ptrdiff_type_ = make_builtin(size_kind);
    intmax_type_ = make_builtin(profile_.intmax_bits <= 32 ? TypeKind::Long
                                                           : TypeKind::LongLong);
}

Sema::~Sema() {
    // Record members and methods point back to their own record type: a member
    // `Node *next` names Node through its pointer element, and every method's
    // `this` parameter names the record. Break those shared_ptr cycles once the
    // Sema (and all types it owns) is being dropped. break_cycles() normally
    // clears the method types when code generation finishes; doing it here too
    // covers a record whose tag was declared in a scope that has since been
    // popped (a function-local failed template instantiation), which the live
    // scopes can no longer reach.
    for (const auto& weak : record_infos_) {
        if (auto record = weak.lock()) {
            record->members.clear();
            record->methods.clear();
            record->base.reset();
        }
    }
}

TypePtr Sema::make_builtin(TypeKind kind, bool is_unsigned) const {
    auto type = std::make_shared<Type>();
    type->kind = kind;
    type->is_unsigned = is_unsigned;
    return type;
}

TypePtr Sema::pointer_to(TypePtr element) const {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Pointer;
    type->element = std::move(element);
    return type;
}

TypePtr Sema::array_of(TypePtr element, std::uint64_t count, bool has_count) const {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Array;
    type->element = std::move(element);
    type->array_count = count;
    type->array_has_count = has_count;
    return type;
}

TypePtr Sema::function_of(TypePtr result, std::vector<TypePtr> parameters, bool variadic,
                          bool has_prototype) const {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Function;
    type->return_type = std::move(result);
    type->parameters = std::move(parameters);
    type->variadic = variadic;
    type->has_prototype = has_prototype;
    return type;
}

TypePtr Sema::qualify(TypePtr type, bool is_const, bool is_volatile,
                      bool is_atomic) const {
    if (!type) {
        return type;
    }
    auto qualified = std::make_shared<Type>(*type);
    qualified->is_const = qualified->is_const || is_const;
    qualified->is_volatile = qualified->is_volatile || is_volatile;
    qualified->is_atomic = qualified->is_atomic || is_atomic;
    return qualified;
}

namespace {

// A copy/move constructor or assignment takes this very record, by value or
// through a reference (cv-qualified either way). A constructor taking another
// record, an integer or a pointer is a converting form and does not make the
// copy operations non-trivial.
bool same_record_parameter(const TypePtr& parameter, const RecordInfo& record) {
    if (!parameter) {
        return false;
    }
    const Type* type = parameter.get();
    if (type->is_reference && type->element) {
        type = type->element.get();
    }
    return type && type->kind == TypeKind::Record && type->record.get() == &record;
}

// A record is trivially copyable when its bases and members are, its destructor
// is not user-provided, and its copy/move constructors and assignments are not
// user-provided. A defaulted or deleted special member does not by itself make
// the record non-trivial: a defaulted copy operation is trivial when the
// members are (checked by recursion), and a deleted one is not eligible.
// Constructors and assignments whose first parameter is not this record are
// converting members and leave the implicit copy operations alone. A
// user-declared destructor that is not defaulted is treated as non-trivial,
// including a deleted one (conservative: a class with no destructor is not a
// useful atomic value type).
bool record_is_trivially_copyable(const RecordInfo& record) {
    if (!record.complete) {
        return false;
    }
    for (const auto& method : record.methods) {
        if (method.name == "~" + record.tag) {
            if (!method.is_defaulted || method.is_deleted) {
                return false;
            }
            continue;
        }
        if (method.name == record.tag ||
            method.name.rfind(record.tag + "#", 0) == 0) {
            if (!method.type || method.type->kind != TypeKind::Function) {
                continue;
            }
            const auto& parameters = method.type->parameters;
            if (parameters.empty() ||
                !same_record_parameter(parameters.front(), record)) {
                continue;
            }
            // Every parameter after this record must be defaulted for the
            // constructor to be the copy/move constructor; a required extra
            // parameter makes it a converting constructor.
            const auto required =
                parameters.size() > method.type->default_argument_count
                    ? parameters.size() - method.type->default_argument_count
                    : 0;
            if (required > 1) {
                continue;
            }
            if (!method.is_defaulted && !method.is_deleted) {
                return false;
            }
            continue;
        }
        if (method.name == "operator=" ||
            method.name.rfind("operator=#", 0) == 0) {
            if (!method.type || method.type->kind != TypeKind::Function ||
                method.type->parameters.size() != 1 ||
                !same_record_parameter(method.type->parameters.front(), record)) {
                continue;
            }
            if (!method.is_defaulted && !method.is_deleted) {
                return false;
            }
        }
    }
    if (record.base && record.base->kind == TypeKind::Record &&
        record.base->record && !record_is_trivially_copyable(*record.base->record)) {
        return false;
    }
    for (const auto& member : record.members) {
        if (!member.type) {
            continue;
        }
        // A pointer member is trivially copyable whatever it points at; an
        // array (including a multidimensional array) is trivially copyable when
        // its element type is.
        const Type* element = member.type.get();
        while (element && element->kind == TypeKind::Array && element->element) {
            element = element->element.get();
        }
        if (element && element->kind == TypeKind::Record && element->record &&
            !record_is_trivially_copyable(*element->record)) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool Sema::is_supported_atomic_type(const Type& type) const {
    if (type.kind == TypeKind::Pointer) {
        return true;
    }
    switch (type.kind) {
    case TypeKind::Record:
        // `_Atomic struct`/`union` and a C++ template's aggregate value type:
        // the object is copied as a byte image under the runtime hash lock.
        return type.record && record_is_trivially_copyable(*type.record);
    case TypeKind::Bool:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::Int:
    case TypeKind::Long:
    case TypeKind::LongLong:
    case TypeKind::Enum: {
        const auto bytes = size_of(type);
        return bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8;
    }
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::LongDouble: {
        const auto bytes = size_of(type);
        return bytes == 4 || bytes == 8;
    }
    default:
        return false;
    }
}

TypePtr Sema::decay(TypePtr type) const {
    if (!type) {
        return type;
    }
    if (type->kind == TypeKind::Array && type->element) {
        return pointer_to(type->element);
    }
    if (type->kind == TypeKind::Function) {
        return pointer_to(type);
    }
    return type;
}

std::uint32_t Sema::integer_bits_of(const Type& type) const {
    switch (type.kind) {
    case TypeKind::Bool:
        return 1;
    case TypeKind::Char:
        return profile_.char_bits;
    case TypeKind::Short:
        return profile_.short_bits;
    case TypeKind::Int:
        return profile_.int_bits;
    case TypeKind::Long:
        return profile_.long_bits;
    case TypeKind::LongLong:
        return profile_.long_long_bits;
    case TypeKind::Enum:
        return profile_.int_bits;
    default:
        return 0;
    }
}

TypePtr Sema::promote(TypePtr type) const {
    if (!type) {
        return int_type_;
    }
    switch (type->kind) {
    case TypeKind::Bool:
        // `_Bool` has a range of 0..1, which every int represents.
        return int_type_;
    case TypeKind::Char:
    case TypeKind::Short: {
        // C11 6.3.1.1: promote to int when int represents every value of the
        // source type; otherwise to unsigned int. On KR216 (16-bit int) an
        // unsigned short shares int's width and promotes to unsigned int,
        // while the 32-bit-int targets promote it to int.
        const auto bits = integer_bits_of(*type);
        const bool fits_int = type->is_unsigned ? bits < profile_.int_bits
                                                : bits <= profile_.int_bits;
        return fits_int ? int_type_ : make_builtin(TypeKind::Int, true);
    }
    case TypeKind::Enum:
        return int_type_;
    default:
        return type;
    }
}

TypePtr Sema::promote_integer_for_width(TypePtr type,
                                        std::uint32_t bit_width) const {
    if (!type || !is_integer(*type)) {
        return type;
    }
    const auto declared_bits = integer_bits_of(*type);
    if (bit_width == 0 ||
        (declared_bits != 0 && bit_width > declared_bits)) {
        return promote(type);
    }
    // C11 6.3.1.1p2: the width restricts the values of a bit-field. An int
    // represents every value of a signed field no wider than int and every
    // value of an unsigned field narrower than int; an unsigned field exactly
    // int-wide promotes to unsigned int, and a wider field keeps its type.
    if (type->is_unsigned) {
        if (bit_width < profile_.int_bits) {
            return int_type_;
        }
        if (bit_width == profile_.int_bits) {
            return make_builtin(TypeKind::Int, true);
        }
        return type;
    }
    return bit_width <= profile_.int_bits ? int_type_ : type;
}

long long Sema::normalize_integer_value(long long value,
                                        const Type& type) const {
    if (type.kind == TypeKind::Bool) {
        return value != 0 ? 1 : 0;
    }
    const auto bits = static_cast<unsigned>(integer_bits_of(type));
    if (bits == 0 || bits >= 64) {
        return value;
    }
    const auto mask = (1ull << bits) - 1;
    auto narrowed = static_cast<unsigned long long>(value) & mask;
    if (!type.is_unsigned && (narrowed & (1ull << (bits - 1))) != 0) {
        narrowed |= ~mask;
    }
    return static_cast<long long>(narrowed);
}

long long Sema::convert_integer_value(long long value, const Type& to) const {
    if (to.kind == TypeKind::Bool) {
        return value != 0 ? 1 : 0;
    }
    if (to.is_unsigned) {
        // A negative signed value sign-extends to the target width before the
        // modulo reduction, so int -1 becomes ULONG_MAX rather than 65535.
        auto converted = static_cast<unsigned long long>(value);
        const auto bits = static_cast<unsigned>(integer_bits_of(to));
        if (bits > 0 && bits < 64) {
            converted &= (1ull << bits) - 1;
        }
        return static_cast<long long>(converted);
    }
    return normalize_integer_value(value, to);
}

TypePtr Sema::integer_common_type(TypePtr left, TypePtr right) const {
    auto left_type = promote(left);
    auto right_type = promote(right);
    if (!left_type || !right_type || !is_integer(*left_type) ||
        !is_integer(*right_type)) {
        return int_type_;
    }
    const int left_rank = rank(*left_type);
    const int right_rank = rank(*right_type);
    if (left_type->is_unsigned == right_type->is_unsigned) {
        if (left_rank != right_rank) {
            return left_rank > right_rank ? left_type : right_type;
        }
        const auto left_bits = integer_bits_of(*left_type);
        const auto right_bits = integer_bits_of(*right_type);
        if (left_bits != right_bits) {
            return left_bits > right_bits ? left_type : right_type;
        }
        return left_type;
    }
    const TypePtr signed_type = left_type->is_unsigned ? right_type : left_type;
    const TypePtr unsigned_type = left_type->is_unsigned ? left_type : right_type;
    if (rank(*unsigned_type) >= rank(*signed_type)) {
        return unsigned_type;
    }
    // The signed type has the higher rank. It wins when it can represent every
    // value of the unsigned type; otherwise both convert to its unsigned
    // counterpart (C11 6.3.1.8).
    if (integer_bits_of(*signed_type) > integer_bits_of(*unsigned_type)) {
        return signed_type;
    }
    return make_builtin(signed_type->kind, true);
}

int Sema::rank(const Type& type) const {
    switch (type.kind) {
    case TypeKind::Bool:
        return 1;
    case TypeKind::Char:
        return 2;
    case TypeKind::Short:
        return 3;
    case TypeKind::Int:
    case TypeKind::Enum:
        return 4;
    case TypeKind::Long:
        return 5;
    case TypeKind::LongLong:
        return 6;
    case TypeKind::Float:
        return 7;
    case TypeKind::Double:
        return 8;
    case TypeKind::LongDouble:
        return 9;
    default:
        return 0;
    }
}

TypePtr Sema::usual_arithmetic(TypePtr left, TypePtr right) const {
    if (!left || !right) {
        return int_type_;
    }
    if (left->kind == TypeKind::LongDouble || right->kind == TypeKind::LongDouble) {
        return long_double_type_;
    }
    if (left->kind == TypeKind::Double || right->kind == TypeKind::Double) {
        return double_type_;
    }
    if (left->kind == TypeKind::Float || right->kind == TypeKind::Float) {
        return float_type_;
    }
    if (is_integer(*left) && is_integer(*right)) {
        // One definition of the integer usual arithmetic conversions for both
        // expression typing and constant evaluation (C11 6.3.1.8).
        return integer_common_type(left, right);
    }
    return int_type_;
}

void Sema::push_scope(bool catch_scope) {
    scopes_.emplace_back();
    scopes_.back().id = next_scope_id_++;
    scopes_.back().catch_scope = catch_scope;
}

void Sema::pop_scope() {
    if (scopes_.size() > 1) {
        scopes_.pop_back();
    }
}

bool Sema::at_global_scope() const { return scopes_.size() == 1; }

Sema::Symbol* Sema::lookup_ordinary(std::string_view name) {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        const auto found = scope->ordinary.find(std::string(name));
        if (found != scope->ordinary.end()) {
            return &found->second;
        }
    }
    const auto separator = name.rfind("::");
    if (separator != std::string_view::npos) {
        return lookup_ordinary(name.substr(separator + 2));
    }
    return nullptr;
}

Sema::Symbol* Sema::lookup_tag(std::string_view name) {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        const auto found = scope->tags.find(std::string(name));
        if (found != scope->tags.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

bool Sema::declare_ordinary(Symbol symbol) {
    auto& ordinary = scopes_.back().ordinary;
    const auto found = ordinary.find(symbol.name);
    if (found != ordinary.end()) {
        auto& previous = found->second;
        if (previous.kind == SymbolKind::Function && symbol.kind == SymbolKind::Function) {
            if (previous.defined && symbol.defined) {
                // An out-of-line copy and move assignment operator are two
                // overloads of one name, and IRGen keys them separately by
                // operand value category. Only that pair is exempt here: a
                // duplicate definition of any other function keeps its
                // redefinition diagnostic.
                const std::string_view assignment_suffix = "operator=";
                const bool assignment_overload =
                    symbol.name.size() >= assignment_suffix.size() &&
                    symbol.name.compare(symbol.name.size() -
                                            assignment_suffix.size(),
                                        assignment_suffix.size(),
                                        assignment_suffix) == 0 &&
                    !same_declared_type(previous.type, symbol.type);
                if (assignment_overload) {
                    return true;
                }
                // Out-of-line member definitions are overloads selected by the
                // class declaration; IRGen keys them by signature and constness,
                // so the qualified translation-unit spelling may repeat.
                if (symbol.name.find("::") != std::string::npos) {
                    return true;
                }
                error(symbol.location, "redefinition of function '" + symbol.name + "'");
                return false;
            }
            if (symbol.defined) {
                previous.defined = true;
            }
            if (symbol.type) {
                // A definition written after a prototype does not repeat default
                // arguments; keep the count the declaration established.
                if (previous.type && previous.type->kind == TypeKind::Function &&
                    symbol.type->kind == TypeKind::Function &&
                    previous.type->default_argument_count >
                        symbol.type->default_argument_count) {
                    auto merged = std::make_shared<Type>(*symbol.type);
                    merged->default_argument_count =
                        previous.type->default_argument_count;
                    previous.type = std::move(merged);
                } else {
                    previous.type = symbol.type;
                }
            }
            return true;
        }
        if (previous.kind == SymbolKind::Variable && symbol.kind == SymbolKind::Variable &&
            at_global_scope()) {
            if (!previous.defined || !symbol.defined) {
                previous.defined = previous.defined || symbol.defined;
                if (symbol.type) {
                    previous.type = symbol.type;
                }
                return true;
            }
        }
        if (previous.kind == SymbolKind::Typedef && symbol.kind == SymbolKind::Typedef &&
            previous.type == symbol.type) {
            return true;
        }
        error(symbol.location, "redefinition of '" + symbol.name + "'");
        return false;
    }
    const bool variable = symbol.kind == SymbolKind::Variable;
    const auto declared_name = symbol.name;
    ordinary.emplace(declared_name, std::move(symbol));
    if (variable) {
        scopes_.back().declared_variables.push_back(declared_name);
    }
    return true;
}

bool Sema::declare_tag(Symbol symbol) {
    auto& tags = scopes_.back().tags;
    if (tags.find(symbol.name) != tags.end()) {
        error(symbol.location, "redefinition of tag '" + symbol.name + "'");
        return false;
    }
    tags.emplace(symbol.name, std::move(symbol));
    return true;
}

Sema::JumpScope Sema::capture_jump_scope() const {
    JumpScope state;
    state.path.reserve(scopes_.size());
    for (const auto& scope : scopes_) {
        state.path.push_back(scope.id);
        if (scope.catch_scope) {
            state.catch_scopes.push_back(scope.id);
        }
        if (!scope.declared_variables.empty()) {
            state.with_variables.push_back(scope.id);
            state.variable_names.push_back(
                {scope.id, scope.declared_variables.back()});
        }
    }
    return state;
}

void Sema::finish_goto_diagnostics() {
    // C permits jumping into a block (only a variably modified type's scope is
    // restricted), and C scopes own no destructors for the transfer to skip.
    // C++ forbids entering the scope of a variable, so only C++ is diagnosed.
    if (cxx_mode_) {
        for (const auto& pending : function_gotos_) {
            const auto label = function_labels_.find(pending.label);
            if (label == function_labels_.end()) {
                // IRGen reports an undefined label, naming the target.
                continue;
            }
            const auto& target = label->second.scope;
            // A jump that leaves scopes is always modellable; only the scopes
            // the label's chain adds to the jump's chain are entered by the
            // transfer.
            std::size_t common = 0;
            while (common < pending.scope.path.size() &&
                   common < target.path.size() &&
                   pending.scope.path[common] == target.path[common]) {
                ++common;
            }
            bool enters_catch = false;
            const std::string* entered_name = nullptr;
            for (std::size_t index = common; index < target.path.size(); ++index) {
                const auto id = target.path[index];
                if (std::find(target.catch_scopes.begin(),
                              target.catch_scopes.end(),
                              id) != target.catch_scopes.end()) {
                    enters_catch = true;
                }
                for (const auto& entry : target.variable_names) {
                    if (entry.first == id) {
                        entered_name = &entry.second;
                    }
                }
            }
            if (enters_catch) {
                error(pending.location,
                      "goto to label '" + pending.label +
                          "' jumps into a catch handler");
            } else if (entered_name != nullptr) {
                error(pending.location,
                      "goto to label '" + pending.label +
                          "' enters the scope of '" + *entered_name +
                          "' that the jump does not execute");
            }
        }
    }
    function_labels_.clear();
    function_gotos_.clear();
}

void Sema::error(const SourceLocation& location, std::string message) {
    had_error_ = true;
    diagnostics_.report(Severity::Error, location, std::move(message));
}

void Sema::warning(const SourceLocation& location, std::string message) {
    diagnostics_.report(Severity::Warning, location, std::move(message));
}

void Sema::check_member_access(const SourceLocation& location, const RecordInfo& record,
                               const std::string& name, AccessLevel access) {
    if (access == AccessLevel::Public) {
        return;
    }
    if (std::find(record.friends.begin(), record.friends.end(), current_function_name_) !=
        record.friends.end()) {
        return;
    }
    if (enclosing_record_ != nullptr) {
        // The defining class reaches its own members, and a class derived from
        // the declaring one reaches its protected members.
        if (enclosing_record_ == &record) {
            return;
        }
        if (std::find(record.friend_classes.begin(), record.friend_classes.end(),
                      enclosing_record_->tag) != record.friend_classes.end()) {
            return;
        }
        if (access == AccessLevel::Protected) {
            for (auto* base = enclosing_record_->base.get(); base != nullptr;) {
                const auto* base_record =
                    base->kind == TypeKind::Record ? base->record.get() : nullptr;
                if (base_record == &record) {
                    return;
                }
                base = base_record != nullptr ? base_record->base.get() : nullptr;
            }
        }
    }
    error(location, "'" + record.tag + "::" + name + "' is " +
                        (access == AccessLevel::Private ? "private" : "protected"));
}

TypePtr Sema::base_type_from_specifiers(const AstNode& specifiers, bool& is_typedef,
                                        bool& is_extern, bool& is_static) {
    is_typedef = false;
    is_extern = false;
    is_static = false;

    bool saw_void = false;
    bool saw_bool = false;
    bool saw_char = false;
    bool saw_short = false;
    bool saw_int = false;
    bool saw_float = false;
    bool saw_double = false;
    bool saw_signed = false;
    bool saw_unsigned = false;
    bool saw_complex = false;
    bool saw_imaginary = false;
    bool is_const = false;
    bool is_volatile = false;
    bool is_atomic = false;
    int long_count = 0;
    TypePtr typedef_type;
    TypePtr base;

    for (const auto& label : specifiers.labels) {
        if (label == "typedef") {
            is_typedef = true;
        } else if (label == "extern") {
            is_extern = true;
        } else if (label == "static") {
            is_static = true;
        } else if (label == "const") {
            is_const = true;
        } else if (label == "volatile") {
            is_volatile = true;
        } else if (label == "void") {
            saw_void = true;
        } else if (label == "_Bool" || label == "bool") {
            saw_bool = true;
        } else if (label == "char") {
            saw_char = true;
        } else if (label == "short") {
            saw_short = true;
        } else if (label == "int") {
            saw_int = true;
        } else if (label == "float") {
            saw_float = true;
        } else if (label == "double") {
            saw_double = true;
        } else if (label == "signed") {
            saw_signed = true;
        } else if (label == "unsigned") {
            saw_unsigned = true;
        } else if (label == "long") {
            ++long_count;
        } else if (label == "_Complex") {
            saw_complex = true;
        } else if (label == "_Imaginary") {
            saw_imaginary = true;
        } else if (label == "_Atomic") {
            if (profile_.has_atomics) {
                is_atomic = true;
            } else {
                error(specifiers.location, "_Atomic is not supported for target '" +
                                               std::string(profile_.name) + "'");
            }
        } else if (label == "_Thread_local" || label == "thread_local") {
            // Thread storage duration is static storage on this single-threaded
            // VM. C++ spells the specifier thread_local and C11 spells it
            // _Thread_local; the declaration path gives a block-scope object
            // static storage and a guarded initializer, so the specifier only
            // has to be accepted here.
        } else if (label == "_Alignas" || label == "__inline" || label == "inline" ||
                   label == "_Noreturn") {
            // Qualifiers and function specifiers do not affect the value type here.
        } else if (const auto class_pattern = templates_.find(label);
                   class_pattern != templates_.end() &&
                   class_pattern->second.is_class &&
                   class_instances_.find(label) == class_instances_.end() &&
                   std::any_of(specifiers.labels.begin(), specifiers.labels.end(),
                               [](const std::string& argument_label) {
                                   return argument_label.rfind("template-arg:", 0) == 0;
                               })) {
            // Box<double> instantiates the class template; the pattern's own
            // record stands for the unparameterised spelling (ADR 0032).
            std::vector<std::string> arguments;
            for (const auto& argument_label : specifiers.labels) {
                constexpr std::string_view prefix = "template-arg:";
                if (argument_label.rfind(prefix, 0) == 0) {
                    arguments.push_back(argument_label.substr(prefix.size()));
                }
            }
            if (arguments.empty()) {
                continue;
            }
            arguments = expand_template_arguments(arguments);
            const auto instance = instantiate_class_template(label, arguments);
            if (!instance) {
                continue;
            }
            if (typedef_type) {
                error(specifiers.location, "multiple type names in declaration");
            }
            typedef_type = instance;
        } else if (const auto binding = template_bindings_.find(label);
                   binding != template_bindings_.end()) {
            // A template parameter shadows the file-scope name while an
            // instantiation is analyzed (ADR 0031).
            if (typedef_type) {
                error(specifiers.location, "multiple type names in declaration");
            }
            typedef_type = binding->second;
        } else if (auto* symbol = lookup_ordinary(label);
                   symbol != nullptr && symbol->kind == SymbolKind::Typedef) {
            if (typedef_type) {
                error(specifiers.location, "multiple typedef names in declaration");
            }
            typedef_type = symbol->type;
        }
    }

    for (const auto& child : specifiers.children) {
        if (!child) {
            continue;
        }
        if (child->kind == AstKind::StructSpecifier) {
            // A class template whose parameters include a value needs that
            // value while its own record is analysed; the stub the parser emits
            // names it, and the instance replaces it with a literal (ADR 0033).
            std::vector<std::string> value_stubs;
            for (const auto& label : child->labels) {
                constexpr std::string_view value_prefix = "template-value-param:";
                if (label.rfind(value_prefix, 0) == 0) {
                    const auto name = label.substr(value_prefix.size());
                    value_stubs.push_back(name);
                    template_value_bindings_.emplace(name, 1);
                }
            }
            base = record_type(*child, false);
            for (const auto& stub : value_stubs) {
                template_value_bindings_.erase(stub);
            }
            if ((cxx_mode_ ||
                 std::find(child->labels.begin(), child->labels.end(), "class") !=
                     child->labels.end()) &&
                !child->text.empty() && lookup_ordinary(child->text) == nullptr) {
                Symbol symbol;
                symbol.kind = SymbolKind::Typedef;
                symbol.name = child->text;
                symbol.type = base;
                symbol.location = child->location;
                declare_ordinary(std::move(symbol));
            }
        } else if (child->kind == AstKind::UnionSpecifier) {
            base = record_type(*child, true);
        } else if (child->kind == AstKind::EnumSpecifier) {
            base = enum_type(*child);
        } else if (child->kind == AstKind::TypeName) {
            base = analyze_type_name(*child);
        }
    }

    if (saw_complex) {
        error(specifiers.location, "_Complex is not supported");
    }
    if (saw_imaginary) {
        error(specifiers.location, "_Imaginary is not supported");
    }
    if (saw_signed && saw_unsigned) {
        error(specifiers.location, "both 'signed' and 'unsigned' in declaration");
    }
    if (saw_short && long_count > 0) {
        error(specifiers.location, "both 'short' and 'long' in declaration");
    }
    if (long_count > 2) {
        error(specifiers.location, "too many 'long' specifiers");
    }

    if (typedef_type) {
        if (!base) {
            base = typedef_type;
        }
    } else if (!base) {
        if (saw_void) {
            base = void_type_;
        } else if (saw_bool) {
            base = bool_type_;
        } else if (saw_float) {
            base = float_type_;
        } else if (saw_double) {
            base = long_count > 0 ? long_double_type_ : double_type_;
        } else if (saw_char) {
            base = make_builtin(TypeKind::Char,
                                saw_unsigned || (!saw_signed && profile_.char_unsigned));
        } else if (saw_short) {
            base = make_builtin(TypeKind::Short, saw_unsigned);
        } else if (long_count >= 2) {
            base = make_builtin(TypeKind::LongLong, saw_unsigned);
        } else if (long_count == 1) {
            base = make_builtin(TypeKind::Long, saw_unsigned);
        } else if (saw_int || saw_signed || saw_unsigned) {
            base = make_builtin(TypeKind::Int, saw_unsigned);
        }
    }

    if (!base) {
        if (specifiers.labels.empty() && specifiers.children.empty()) {
            return void_type_;
        }
        base = int_type_;
    }
    // plan.md §4.3: a type a profile cannot represent is diagnosed where it is
    // named, rather than lowered to something meaningless — `long long` became
    // a zero-width type and `float`/`double` reached the IR on a profile with
    // no FPU. A typedef carries the diagnostic from its own declaration.
    if (!typedef_type) {
        const char* unsupported = nullptr;
        if (base->kind == TypeKind::LongLong && profile_.long_long_bits == 0) {
            unsupported = "long long";
        } else if (base->kind == TypeKind::Float && profile_.float_bits == 0) {
            unsupported = "float";
        } else if (base->kind == TypeKind::Double && profile_.double_bits == 0) {
            unsupported = "double";
        } else if (base->kind == TypeKind::LongDouble && profile_.long_double_bits == 0) {
            unsupported = "long double";
        }
        if (unsupported != nullptr) {
            error(specifiers.location, std::string("'") + unsupported +
                                           "' is not supported by the " +
                                           std::string(profile_.name) + " profile");
        }
    }
    if (is_atomic && base && !is_supported_atomic_type(*base)) {
        error(specifiers.location,
              "'_Atomic' requires a 1-, 2-, 4- or 8-byte integer, a 4- or 8-byte "
              "floating type, a pointer, or a trivially copyable struct or union; '" +
                  type_name(*base) + "' is not supported");
    }
    if (is_const || is_volatile || is_atomic) {
        base = qualify(base, is_const, is_volatile, is_atomic);
    }
    return base;
}

TypePtr Sema::record_type(const AstNode& specifier, bool is_union) {
    // A tagged specifier is a class template pattern: remember it, then analyse
    // the unparameterised record as before (ADR 0032).
    std::vector<std::string> template_parameters;
    {
        std::unordered_set<std::string> record_type_value_parameters;
        for (const auto& label : specifier.labels) {
            constexpr std::string_view prefix = "template-param:";
            constexpr std::string_view value_prefix = "template-value-param:";
            if (label.rfind(value_prefix, 0) == 0) {
                const auto name = label.substr(value_prefix.size());
                template_parameters.push_back(name);
                record_type_value_parameters.insert(name);
            } else if (label.rfind(prefix, 0) == 0) {
                template_parameters.push_back(label.substr(prefix.size()));
            }
        }
        const bool is_specialization =
            std::find(specifier.labels.begin(), specifier.labels.end(),
                      "specialization") != specifier.labels.end();
        if (!specifier.text.empty() && is_specialization) {
            // A partial specialization is registered apart from the primary: it is
            // a pattern that matches some argument lists, not a second definition
            // of the name. Its pack parameter is the one the parser labelled, and
            // every parameter before it is fixed.
            TemplateInfo info;
            info.parameters = template_parameters;
            info.definition = &specifier;
            info.name = specifier.text;
            info.is_class = true;
            info.value_parameters = std::move(record_type_value_parameters);
            specializations_[specifier.text].push_back(std::move(info));
        } else if (!template_parameters.empty() && !specifier.text.empty() &&
                   templates_.find(specifier.text) == templates_.end()) {
            TemplateInfo info;
            info.parameters = template_parameters;
            info.definition = &specifier;
            info.name = specifier.text;
            info.is_class = true;
            info.value_parameters = std::move(record_type_value_parameters);
            templates_.emplace(specifier.text, std::move(info));
        }
    }
    ActiveTemplateParameterGuard template_parameter_scope(
        active_template_parameters_, template_parameters);
    const auto& tag = specifier.text;
    std::shared_ptr<RecordInfo> info;
    TypePtr type;

    if (!tag.empty()) {
        if (auto* existing = lookup_tag(tag)) {
            if (!existing->type || existing->type->kind != TypeKind::Record) {
                error(specifier.location, "'" + tag + "' is not a struct or union tag");
                return int_type_;
            }
            type = existing->type;
            info = type->record;
            if (info && info->is_union != is_union) {
                error(specifier.location, "tag '" + tag + "' is used with a different kind");
            }
        } else {
            auto new_type = std::make_shared<Type>();
            new_type->kind = TypeKind::Record;
            info = std::make_shared<RecordInfo>();
            info->tag = tag;
            info->is_union = is_union;
            record_infos_.push_back(info);
            new_type->record = info;
            type = new_type;
            declare_tag(Symbol{SymbolKind::RecordTag, tag, type, specifier.location, false, 0});
            if (cxx_mode_ && lookup_ordinary(tag) == nullptr) {
                Symbol type_name;
                type_name.kind = SymbolKind::Typedef;
                type_name.name = tag;
                type_name.type = type;
                type_name.location = specifier.location;
                declare_ordinary(std::move(type_name));
            }
        }
    } else {
        auto new_type = std::make_shared<Type>();
        new_type->kind = TypeKind::Record;
        info = std::make_shared<RecordInfo>();
        info->is_union = is_union;
        record_infos_.push_back(info);
        new_type->record = info;
        type = new_type;
    }

    if (!info) {
        return type;
    }
    if (specifier.children.empty() &&
        std::find(specifier.labels.begin(), specifier.labels.end(),
                  "definition") == specifier.labels.end()) {
        return type;
    }
    if (info->complete) {
        // The same specifier is analyzed again when a typedef declaration
        // reaches its declarator; that is not a redefinition.
        if (info->definition != &specifier &&
            std::find(specifier.labels.begin(), specifier.labels.end(),
                      "specialization") == specifier.labels.end()) {
            error(specifier.location, "redefinition of " +
                                          std::string(is_union ? "union " : "struct ") + tag);
            return type;
        }
        return type;
    }

    info->definition = &specifier;
    info->complete = true;
    if (std::find(specifier.labels.begin(), specifier.labels.end(), "class") !=
        specifier.labels.end()) {
        info->default_access = AccessLevel::Private;
    }
    for (const auto& label : specifier.labels) {
        if (label == "final") {
            info->is_final = true;
        }
        if (label.starts_with("base:")) {
            const auto base_name = label.substr(5);
            info->base = type_named(base_name);
            if (info->base && (info->base->kind != TypeKind::Record ||
                               !info->base->record)) {
                error(specifier.location,
                      "base '" + base_name + "' is not a class type");
                info->base = nullptr;
            } else if (!info->base) {
                error(specifier.location,
                      "unknown base class '" + base_name + "'");
            }
            if (info->base && info->base->kind == TypeKind::Record &&
                info->base->record && info->base->record->is_final) {
                error(specifier.location,
                      "cannot derive from final class '" + info->base->record->tag +
                          "'");
            }
        }
    }
    // Bodies are analysed after every member is registered: a member body may
    // name a member declared later in the class.
    std::vector<const AstNode*> member_bodies;
    for (const auto& member : specifier.children) {
        if (!member) {
            continue;
        }
        if (member->kind == AstKind::FunctionDefinition &&
            member->children.size() >= 2 && member->children[0] && member->children[1]) {
            bool is_typedef = false;
            bool is_extern = false;
            bool is_static = false;
            auto result = base_type_from_specifiers(*member->children[0], is_typedef, is_extern,
                                                    is_static);
            auto function_type = build_declarator_type(*member->children[1], result);
            // Recorded while the bindings are active: this is the instance's
            // member signature, and code generation re-reads it after they are
            // gone (ADR 0035, and the same-name overload identity below).
            if (function_type != nullptr) {
                declarator_types_.emplace(member->children[1].get(), function_type);
            }
            if (function_type && function_type->kind == TypeKind::Function) {
                const auto& labels = member->children[0]->labels;
                const bool is_virtual =
                    std::find(labels.begin(), labels.end(), "virtual") != labels.end();
                AccessLevel access = info->default_access;
                for (const auto& label : member->labels) {
                    if (label == "access:public") {
                        access = AccessLevel::Public;
                    } else if (label == "access:private") {
                        access = AccessLevel::Private;
                    } else if (label == "access:protected") {
                        access = AccessLevel::Protected;
                    }
                }
                RecordMethod method_entry;
                method_entry.name = declarator_name(*member->children[1]);
                method_entry.type = function_type;
                method_entry.is_virtual = is_virtual;
                method_entry.is_static = is_static;
                method_entry.is_const =
                    function_declarator_is_const(*member->children[1]);
                method_entry.is_constexpr =
                    std::find(labels.begin(), labels.end(), "constexpr") !=
                    labels.end();
                method_entry.is_override =
                    declarator_has_label(*member->children[1], "override");
                method_entry.is_final =
                    declarator_has_label(*member->children[1], "final");
                for (const auto& parameter :
                     parameters_of(*member->children[1])) {
                    method_entry.default_arguments.push_back(
                        parameter.default_value);
                }
                method_entry.location = member->location;
                method_entry.access = access;
                info->methods.push_back(std::move(method_entry));
                member_bodies.push_back(member.get());
            }
            continue;
        }
        analyze_member_declaration(*member, *info);
    }
    // A class template's own record stands for the unparameterised spelling
    // (ADR 0032), so a body there is analysed with stub types: inside Holder<T>,
    // T* is int* and a body written for the real element fails on it. Only an
    // instance analyses its members' bodies, with the bindings that make them
    // valid.
    const bool pattern_only =
        !is_class_instance(info->tag) &&
        std::any_of(specifier.labels.begin(), specifier.labels.end(),
                    [](const std::string& label) {
                        return label.rfind("template-param:", 0) == 0 ||
                               label.rfind("template-value-param:", 0) == 0;
                    });
    if (pattern_only) {
        member_bodies.clear();
    }
    for (const auto* definition : member_bodies) {
        // An in-class body is analysed in the record's scope, like an
        // out-of-line one, once every member it may name exists.
        const auto saved_function_name = current_function_name_;
        const auto saved_enclosing_record = enclosing_record_;
        const auto* declarator = definition->children[1].get();
        current_function_name_ =
            info->tag + "::" + declarator_name(*declarator);
        enclosing_record_ = info.get();
        analyze_function_body(*definition, info.get());
        enclosing_record_ = saved_enclosing_record;
        current_function_name_ = saved_function_name;
    }
    // A derived member may not override one the base marked final, and an
    // `override` marker must name something the base actually declares.
    for (const auto& declared : info->methods) {
        bool found_in_base = false;
        bool base_marked_final = false;
        for (const auto* base =
                 info->base && info->base->kind == TypeKind::Record && info->base->record
                     ? info->base->record.get()
                     : nullptr;
             base != nullptr;
             base = base->base && base->base->record ? base->base->record.get() : nullptr) {
            for (const auto& inherited : base->methods) {
                if (inherited.name == declared.name) {
                    found_in_base = true;
                    base_marked_final = base_marked_final || inherited.is_final;
                }
            }
        }
        if (base_marked_final) {
            error(declared.location, "'" + info->tag + "::" + declared.name +
                                         "' overrides a final member");
        } else if (declared.is_override && !found_in_base) {
            error(declared.location,
                  "'" + info->tag + "::" + declared.name +
                      "' is marked override but overrides no base member");
        }
    }
    info->polymorphic =
        std::any_of(info->methods.begin(), info->methods.end(),
                    [](const RecordMethod& method) { return method.is_virtual; }) ||
        (info->base && info->base->kind == TypeKind::Record && info->base->record &&
         info->base->record->polymorphic);
    return type;
}

void Sema::analyze_member_declaration(const AstNode& member, RecordInfo& record) {
    if (member.children.empty()) {
        return;
    }
    const auto* specifiers = member.children.front().get();
    if (!specifiers) {
        return;
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(*specifiers, is_typedef, is_extern, is_static);

    AccessLevel access = record.default_access;
    for (const auto& label : member.labels) {
        if (label == "access:public") {
            access = AccessLevel::Public;
        } else if (label == "access:private") {
            access = AccessLevel::Private;
        } else if (label == "access:protected") {
            access = AccessLevel::Protected;
        }
    }
    const bool is_friend = std::find(member.labels.begin(), member.labels.end(), "friend") !=
                           member.labels.end();
    if (is_friend && member.children.size() == 1) {
        // `friend class X;` grants X access and declares no member. Without
        // this, the declaration reads as an anonymous member and copies X's
        // fields into this record.
        if (base && base->kind == TypeKind::Record && base->record &&
            !base->record->tag.empty()) {
            record.friend_classes.push_back(base->record->tag);
        }
        return;
    }

    std::uint64_t declaration_alignment = 0;
    for (const auto& specifier : specifiers->children) {
        if (!specifier || specifier->kind != AstKind::AlignasSpecifier ||
            specifier->children.empty() || !specifier->children.front()) {
            continue;
        }
        const auto* operand = specifier->children.front().get();
        long long alignment = 0;
        if (operand->kind == AstKind::TypeName) {
            alignment = static_cast<long long>(align_of(*analyze_type_name(*operand)));
        } else if (!evaluate_constant(*operand, alignment)) {
            error(specifier->location, "_Alignas requires an integer constant");
            continue;
        }
        if (alignment <= 0 || (alignment & (alignment - 1)) != 0) {
            error(specifier->location, "_Alignas requires a positive power of two");
            continue;
        }
        declaration_alignment = std::max(declaration_alignment,
                                         static_cast<std::uint64_t>(alignment));
    }

    if (member.children.size() == 1) {
        if (base && base->kind == TypeKind::Record && base->record && base->record->complete) {
            for (const auto& anonymous : base->record->members) {
                bool duplicate = false;
                for (const auto& existing : record.members) {
                    if (existing.name == anonymous.name) {
                        error(anonymous.location, "duplicate member '" + anonymous.name + "'");
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) {
                    record.members.push_back(anonymous);
                }
            }
        }
        return;
    }

    unsigned bit_width = 0;
    long long bit_width_value = 0;
    bool has_bit_width = false;
    for (std::size_t index = 1; index < member.children.size(); ++index) {
        const auto* child = member.children[index].get();
        if (!child) {
            continue;
        }
        if (child->kind == AstKind::DefaultMemberInitializer) {
            if (!record.members.empty() &&
                record.members.back().name == child->text) {
                record.members.back().default_initializer = child;
            }
            continue;
        }
        if (!is_declarator_kind(child->kind)) {
            long long width = 0;
            if (evaluate_constant(*child, width)) {
                bit_width_value = width;
                bit_width = width > 0 && width <= 0xFFFFFFFFLL
                                ? static_cast<unsigned>(width)
                                : 0u;
                has_bit_width = true;
            }
            continue;
        }
        auto type = build_declarator_type(*child, base);
        // Recorded while the bindings are active, for the same reason a local
        // declaration records its type (ADR 0035): code generation re-reads a
        // class-template instance's member declaration and must not resolve a
        // parameter to the pattern's stub.
        if (type != nullptr) {
            declarator_types_.emplace(child, type);
        }
        const auto name = declarator_name(*child);
        if (name.empty()) {
            continue;
        }
        if (type->kind == TypeKind::Function) {
            bool is_virtual = false;
            for (const auto& label : member.children[0]->labels) {
                if (label == "virtual") {
                    is_virtual = true;
                }
            }
            const bool is_pure = std::find(member.labels.begin(), member.labels.end(),
                                           "pure") != member.labels.end();
            const bool is_deleted = std::find(member.labels.begin(), member.labels.end(),
                                              "deleted") != member.labels.end();
            const bool is_defaulted =
                std::find(member.labels.begin(), member.labels.end(), "defaulted") !=
                member.labels.end();
            // `const` is recorded on the declarator by the parser; the plain
            // `= delete`, `= default` and pure markers travel on the member node.
            const bool is_const = function_declarator_is_const(*child);
            const bool is_override = declarator_has_label(*child, "override");
            const bool is_final = declarator_has_label(*child, "final");
            if (is_friend) {
                // A friend declaration names a non-member function that may
                // reach this record's non-public members.
                record.friends.push_back(name);
                continue;
            }
            RecordMethod entry;
            entry.name = name;
            entry.type = type;
            entry.is_virtual = is_virtual;
            entry.is_static = is_static;
            entry.is_pure = is_pure;
            entry.is_deleted = is_deleted;
            entry.is_defaulted = is_defaulted;
            entry.is_const = is_const;
            entry.is_constexpr =
                member.children.size() > 0 && member.children[0] &&
                std::find(member.children[0]->labels.begin(),
                          member.children[0]->labels.end(),
                          "constexpr") != member.children[0]->labels.end();
            entry.is_override = is_override;
            entry.is_final = is_final;
            for (const auto& parameter : parameters_of(*child)) {
                entry.default_arguments.push_back(parameter.default_value);
            }
            entry.location = member.location;
            entry.access = access;
            // A constructor is registered under its own name plus its arity, so
            // a construction matches the constructor it would actually call.
            if (name == record.tag) {
                std::string arity_label = "constructor-arity:";
                std::string suffix;
                for (const auto& label : child->labels) {
                    if (label.rfind(arity_label, 0) == 0) {
                        suffix = "#" + label.substr(arity_label.size());
                        break;
                    }
                }
                // `explicit` decides whether a conversion may be implicit, so it
                // travels with the registered constructor's name.
                const bool is_explicit =
                    std::find(member.children[0]->labels.begin(),
                              member.children[0]->labels.end(),
                              "explicit") != member.children[0]->labels.end();
                entry.name = record.tag + suffix + (is_explicit ? ":explicit" : "");
            }
            record.methods.push_back(std::move(entry));
            continue;
        }
        if (is_static) {
            // A static data member lives at class scope whether or not it has
            // an in-class initializer, so a member body may name it. Only an
            // initialized one is a definition; the others are completed by an
            // out-of-class definition.
            bool has_initializer = false;
            for (const auto& member_child : member.children) {
                if (member_child &&
                    member_child->kind == AstKind::DefaultMemberInitializer) {
                    has_initializer = true;
                    break;
                }
            }
            scopes_.front().ordinary[record.tag + "::" + name] =
                Symbol{SymbolKind::Variable, record.tag + "::" + name, type,
                       child->location, has_initializer, 0};
            continue;
        }
        for (const auto& existing : record.members) {
            if (existing.name == name) {
                error(child->location, "duplicate member '" + name + "'");
            }
        }
        if (has_bit_width && type && type->is_atomic) {
            error(child->location, "'_Atomic' cannot be applied to a bit-field");
        }
        RecordMember member_info;
        member_info.name = name;
        member_info.type = std::move(type);
        member_info.location = child->location;
        member_info.alignment = declaration_alignment;
        member_info.access = access;
        // `mutable` travels on the declaration specifiers.
        const auto& specifier_labels = specifiers->labels;
        member_info.is_mutable =
            std::find(specifier_labels.begin(), specifier_labels.end(), "mutable") !=
            specifier_labels.end();
        if (has_bit_width) {
            if (member_info.type && !is_integer(*member_info.type)) {
                error(child->location,
                      "bit-field has non-integral type '" +
                          type_name(*member_info.type) + "'");
            } else if (bit_width_value <= 0) {
                error(child->location,
                      "bit-field width must be a positive integer");
            } else if (member_info.type) {
                const auto declared_bits = integer_bits_of(*member_info.type);
                if (declared_bits != 0 &&
                    static_cast<unsigned long long>(bit_width_value) >
                        declared_bits) {
                    error(child->location,
                          "bit-field width " +
                              std::to_string(bit_width_value) +
                              " exceeds the width of type '" +
                              type_name(*member_info.type) + "' (" +
                              std::to_string(declared_bits) + " bits)");
                }
            }
            member_info.bit_field = true;
            member_info.bit_width = bit_width;
            has_bit_width = false;
        }
        record.members.push_back(std::move(member_info));
    }
}

TypePtr Sema::enum_type(const AstNode& specifier) {
    const auto& tag = specifier.text;
    std::shared_ptr<EnumInfo> info;
    TypePtr type;

    if (!tag.empty()) {
        if (auto* existing = lookup_tag(tag)) {
            if (!existing->type || existing->type->kind != TypeKind::Enum) {
                error(specifier.location, "'" + tag + "' is not an enum tag");
                return int_type_;
            }
            type = existing->type;
            info = type->enum_info;
        } else {
            auto new_type = std::make_shared<Type>();
            new_type->kind = TypeKind::Enum;
            new_type->is_unsigned = false;
            info = std::make_shared<EnumInfo>();
            info->tag = tag;
            new_type->enum_info = info;
            type = new_type;
            declare_tag(Symbol{SymbolKind::EnumTag, tag, type, specifier.location, false, 0});
            if (cxx_mode_ && lookup_ordinary(tag) == nullptr) {
                Symbol type_name;
                type_name.kind = SymbolKind::Typedef;
                type_name.name = tag;
                type_name.type = type;
                type_name.location = specifier.location;
                declare_ordinary(std::move(type_name));
            }
        }
    } else {
        auto new_type = std::make_shared<Type>();
        new_type->kind = TypeKind::Enum;
        info = std::make_shared<EnumInfo>();
        new_type->enum_info = info;
        type = new_type;
    }

    if (!info || specifier.children.empty()) {
        return type;
    }
    if (info->complete) {
        if (info->definition != &specifier) {
            error(specifier.location, "redefinition of enum '" + tag + "'");
        }
        return type;
    }
    info->definition = &specifier;
    info->complete = true;
    long long next_value = 0;
    for (const auto& enumerator : specifier.children) {
        if (!enumerator || enumerator->kind != AstKind::Enumerator) {
            continue;
        }
        if (!enumerator->children.empty()) {
            long long value = 0;
            if (evaluate_constant(*enumerator->children.front(), value)) {
                next_value = value;
            } else {
                error(enumerator->location,
                      "enumerator value for '" + enumerator->text +
                          "' is not an integer constant");
            }
        }
        info->enumerators.emplace_back(enumerator->text, next_value);
        Symbol constant{SymbolKind::EnumConstant, enumerator->text, int_type_,
                        enumerator->location, true, next_value};
        declare_ordinary(std::move(constant));
        ++next_value;
    }
    return type;
}

void Sema::collect_declarator(const AstNode& declarator,
                              std::vector<const AstNode*>& operations,
                              std::string& name) const {
    if (declarator.kind == AstKind::Declarator) {
        name = declarator.text;
        return;
    }
    if (declarator.children.empty()) {
        return;
    }
    collect_declarator(*declarator.children.front(), operations, name);
    operations.push_back(&declarator);
}

std::string Sema::declarator_name(const AstNode& declarator) const {
    std::vector<const AstNode*> operations;
    std::string name;
    collect_declarator(declarator, operations, name);
    return name;
}

const AstNode* Sema::find_function_declarator(const AstNode& declarator) const {
    const AstNode* current = &declarator;
    while (current != nullptr) {
        if (current->kind == AstKind::FunctionDeclarator) {
            return current;
        }
        if (current->children.empty()) {
            return nullptr;
        }
        current = current->children.front().get();
    }
    return nullptr;
}

std::vector<Sema::ParameterView> Sema::parameters_of(
    const AstNode& declarator) {
    std::vector<ParameterView> result;
    const AstNode* function = find_function_declarator(declarator);
    if (function == nullptr) {
        function = &declarator;
    }
    for (std::size_t index = 1; index < function->children.size(); ++index) {
        const auto* parameter = function->children[index].get();
        if (!parameter || parameter->kind != AstKind::ParameterDeclaration) {
            continue;
        }
        ParameterView view;
        if (parameter->children.size() > 1 && parameter->children[1]) {
            view.name = declarator_name(*parameter->children[1]);
        }
        view.type = parameter_type(*parameter);
        if (parameter->children.size() > 2 && parameter->children[2]) {
            view.default_value = parameter->children[2].get();
        }
        result.push_back(std::move(view));
    }
    return result;
}

std::size_t Sema::required_parameter_count(
    const std::vector<ParameterView>& parameters,
    const std::vector<const AstNode*>& defaults) const {
    std::size_t required = 0;
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        const bool has_default =
            (index < defaults.size() && defaults[index] != nullptr) ||
            parameters[index].default_value != nullptr;
        if (!has_default) {
            required = index + 1;
        }
    }
    return required;
}

bool Sema::evaluate_argument_values(
    const std::vector<const AstNode*>& arguments,
    std::vector<ConstantValue>& values) {
    values.clear();
    for (const auto* argument : arguments) {
        if (argument == nullptr) {
            return false;
        }
        ConstantValue value;
        if (!evaluate_constant_value(*argument, value)) {
            return false;
        }
        values.push_back(std::move(value));
    }
    return true;
}

bool Sema::convert_provided_arguments(
    const std::vector<ConstantValue>& raw,
    const std::vector<ParameterView>& parameters,
    std::vector<ConstantValue>& values) {
    values.clear();
    if (raw.size() > parameters.size()) {
        return false;
    }
    for (std::size_t index = 0; index < raw.size(); ++index) {
        ConstantValue value = raw[index];
        if (parameters[index].type &&
            !convert_constant_value(value, parameters[index].type)) {
            return false;
        }
        values.push_back(std::move(value));
    }
    return true;
}

bool Sema::evaluate_provided_arguments(
    const std::vector<const AstNode*>& arguments,
    const std::vector<ParameterView>& parameters,
    std::vector<ConstantValue>& values) {
    std::vector<ConstantValue> raw;
    return evaluate_argument_values(arguments, raw) &&
           convert_provided_arguments(raw, parameters, values);
}

bool Sema::apply_default_arguments(
    const std::vector<ParameterView>& parameters,
    const std::vector<const AstNode*>& defaults,
    std::size_t provided_count) {
    for (std::size_t index = provided_count; index < parameters.size();
         ++index) {
        const AstNode* default_value =
            index < defaults.size() ? defaults[index] : nullptr;
        if (default_value == nullptr) {
            default_value = parameters[index].default_value;
        }
        if (default_value == nullptr) {
            return false;
        }
        ConstantValue value;
        if (!evaluate_constant_value(*default_value, value)) {
            return false;
        }
        if (parameters[index].type &&
            !convert_constant_value(value, parameters[index].type)) {
            return false;
        }
        if (!parameters[index].name.empty()) {
            constant_locals_[parameters[index].name] = std::move(value);
        }
    }
    return true;
}

void Sema::remember_free_function_defaults(
    std::string_view name, const TypePtr& type,
    const std::vector<ParameterView>& parameters) {
    if (!type || type->kind != TypeKind::Function) {
        return;
    }
    std::vector<const AstNode*> defaults(parameters.size(), nullptr);
    bool has_default = false;
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        defaults[index] = parameters[index].default_value;
        has_default = has_default || defaults[index] != nullptr;
    }
    if (!has_default) {
        return;
    }
    auto& entries = free_function_defaults_[std::string(name)];
    for (auto& entry : entries) {
        if (same_declared_type(entry.type, type)) {
            entry.defaults = std::move(defaults);
            return;
        }
    }
    entries.push_back(FunctionDefaults{type, std::move(defaults)});
}

std::vector<const AstNode*> Sema::free_function_defaults_for(
    std::string_view name, const TypePtr& type) const {
    const auto found = free_function_defaults_.find(std::string(name));
    if (found == free_function_defaults_.end() || !type) {
        return {};
    }
    for (const auto& entry : found->second) {
        if (same_declared_type(entry.type, type)) {
            return entry.defaults;
        }
    }
    return {};
}

TypePtr Sema::parameter_type(const AstNode& parameter) {
    if (parameter.children.empty()) {
        return int_type_;
    }
    const auto* specifiers = parameter.children.front().get();
    if (!specifiers) {
        return int_type_;
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(*specifiers, is_typedef, is_extern, is_static);
    if (parameter.children.size() > 1) {
        if (const auto* declarator = parameter.children[1].get()) {
            base = build_declarator_type(*declarator, base);
        }
    }
    if (base && (base->kind == TypeKind::Array || base->kind == TypeKind::Function)) {
        base = decay(base);
    }
    return base;
}

TypePtr Sema::apply_declarator_operations(const std::vector<const AstNode*>& operations,
                                          TypePtr base) {
    TypePtr type = std::move(base);
    for (auto operation = operations.rbegin(); operation != operations.rend(); ++operation) {
        const auto& node = **operation;
        switch (node.kind) {
        case AstKind::PointerDeclarator: {
            if (std::find(node.labels.begin(), node.labels.end(),
                          "member-pointer") != node.labels.end()) {
                TypePtr class_type;
                bool dependent_class = false;
                if (const auto binding = template_bindings_.find(node.text);
                    binding != template_bindings_.end()) {
                    class_type = binding->second;
                } else if (active_template_parameters_.count(node.text) != 0) {
                    dependent_class = true;
                } else if (auto* tag = lookup_tag(node.text); tag && tag->type) {
                    class_type = tag->type;
                } else if (auto* symbol = lookup_ordinary(node.text);
                           symbol && symbol->type) {
                    class_type = symbol->type;
                } else {
                    class_type = type_from_class_spelling(node.text);
                }
                while (class_type && class_type->is_reference &&
                       class_type->element) {
                    class_type = class_type->element;
                }
                if (!class_type || class_type->kind != TypeKind::Record ||
                    !class_type->record) {
                    if (dependent_class) {
                        if (!type || type->kind != TypeKind::Function) {
                            auto pointer = std::make_shared<Type>(
                                *pointer_to(std::move(type)));
                            pointer->is_member_pointer = true;
                            pointer->dependent_member_pointer = true;
                            type = std::move(pointer);
                            break;
                        }
                        auto member_function =
                            std::make_shared<Type>(*type);
                        member_function->parameters.insert(
                            member_function->parameters.begin(),
                            pointer_to(int_type_));
                        auto pointer = pointer_to(member_function);
                        auto member_pointer =
                            std::make_shared<Type>(*pointer);
                        member_pointer->is_member_pointer = true;
                        member_pointer->dependent_member_pointer = true;
                        type = std::move(member_pointer);
                        break;
                    }
                    error(node.location,
                          "pointer-to-member class '" + node.text +
                              "' is not a class");
                    type = pointer_to(std::move(type));
                    break;
                }
                if (!type || type->kind != TypeKind::Function) {
                    auto pointer =
                        std::make_shared<Type>(*pointer_to(std::move(type)));
                    pointer->is_member_pointer = true;
                    pointer->member_class = class_type->record;
                    pointer->member_adjustment = 0;
                    type = std::move(pointer);
                    break;
                }
                auto member_function = std::make_shared<Type>(*type);
                member_function->parameters.insert(
                    member_function->parameters.begin(),
                    pointer_to(class_type));
                auto pointer = pointer_to(member_function);
                auto member_pointer = std::make_shared<Type>(*pointer);
                member_pointer->is_member_pointer = true;
                member_pointer->member_class = class_type->record;
                member_pointer->member_adjustment = 0;
                type = std::move(member_pointer);
                break;
            }
            type = pointer_to(std::move(type));
            // `int * _Atomic p` makes the pointer object atomic; the qualifier
            // after `*` names the pointer, not the pointee. `_Atomic int *p`
            // arrives on the base type instead and never reaches this branch.
            const bool pointer_atomic =
                std::find(node.labels.begin(), node.labels.end(), "_Atomic") !=
                node.labels.end();
            if (pointer_atomic) {
                if (!profile_.has_atomics) {
                    error(node.location, "_Atomic pointer is not supported for target '" +
                                             std::string(profile_.name) + "'");
                } else if (type && !is_supported_atomic_type(*type)) {
                    error(node.location,
                          "'_Atomic' requires a 1-, 2-, 4- or 8-byte integer, a 4- or "
                          "8-byte floating type, a pointer, or a trivially copyable "
                          "struct or union");
                } else {
                    type = qualify(std::move(type), false, false, true);
                }
            }
            const bool pointer_const =
                std::find(node.labels.begin(), node.labels.end(), "const") !=
                node.labels.end();
            const bool pointer_volatile =
                std::find(node.labels.begin(), node.labels.end(), "volatile") !=
                node.labels.end();
            if (pointer_const || pointer_volatile) {
                type = qualify(std::move(type), pointer_const, pointer_volatile,
                               false);
            }
            break;
        }
        case AstKind::ReferenceDeclarator: {
            auto reference = std::make_shared<Type>(*pointer_to(std::move(type)));
            reference->is_reference = true;
            reference->is_rvalue_reference =
                std::find(node.labels.begin(), node.labels.end(), "rvalue") !=
                node.labels.end();
            type = std::move(reference);
            break;
        }
        case AstKind::ArrayDeclarator: {
            bool has_count = false;
            std::uint64_t count = 0;
            if (node.children.size() > 1) {
                long long value = 0;
                if (evaluate_constant(*node.children[1], value) && value >= 0) {
                    count = static_cast<std::uint64_t>(value);
                    has_count = true;
                } else if (allow_runtime_array_bound_) {
                    // `new T[n]`: the bound is evaluated at run time by the
                    // allocation lowering, which reads this declarator; the
                    // type is an array of unknown bound for this expression.
                    static_cast<void>(analyze_expression(*node.children[1]));
                } else {
                    error(node.location, "variable length arrays are not supported");
                }
            }
            type = array_of(std::move(type), count, has_count);
            break;
        }
        case AstKind::FunctionDeclarator: {
            if (std::find(node.labels.begin(), node.labels.end(),
                          "trailing-return") != node.labels.end()) {
                for (std::size_t index = 1; index < node.children.size(); ++index) {
                    const auto* child = node.children[index].get();
                    if (child && child->kind == AstKind::TypeName) {
                        if (auto trailing = analyze_type_name(*child)) {
                            type = std::move(trailing);
                        }
                        break;
                    }
                }
            }
            std::vector<TypePtr> parameters;
            bool variadic = false;
            bool has_prototype = false;
            bool is_noexcept = false;
            std::size_t default_count = 0;
            for (const auto& label : node.labels) {
                if (label == "variadic") {
                    variadic = true;
                } else if (label == "prototype") {
                    has_prototype = true;
                } else if (label == "noexcept") {
                    is_noexcept = true;
                }
            }
            for (std::size_t index = 1; index < node.children.size(); ++index) {
                const auto* child = node.children[index].get();
                if (child && child->kind == AstKind::ParameterDeclaration) {
                    parameters.push_back(parameter_type(*child));
                    if (child->children.size() > 2 && child->children[2]) {
                        ++default_count;
                    }
                }
            }
            type = function_of(std::move(type), std::move(parameters), variadic,
                               has_prototype);
            if (type) {
                auto updated = std::make_shared<Type>(*type);
                updated->default_argument_count = default_count;
                // The specification belongs to the function type, not to one
                // declaration of it: a pointer to this type carries the contract
                // wherever the pointer is called (ADR 0068 amendment).
                updated->is_noexcept = is_noexcept;
                type = std::move(updated);
            }
            break;
        }
        default:
            break;
        }
    }
    return type;
}

TypePtr Sema::build_declarator_type(const AstNode& declarator, TypePtr base) {
    std::vector<const AstNode*> operations;
    std::string name;
    collect_declarator(declarator, operations, name);
    return adjust_conversion_return_type(
        apply_declarator_operations(operations, std::move(base)), name);
}

TypePtr Sema::adjust_conversion_return_type(TypePtr type, const std::string& name) {
    if (!type || type->kind != TypeKind::Function || !type->return_type ||
        type->return_type->kind != TypeKind::Void) {
        return type;
    }
    // An out-of-line definition spells the class before the operator:
    // `Box<T>::operator T`. `operator+` (no space) is a symbol operator, not
    // a conversion.
    auto conversion_name = name;
    const auto separator = conversion_name.rfind("::");
    if (separator != std::string::npos) {
        conversion_name = conversion_name.substr(separator + 2);
    }
    if (conversion_name.rfind("operator ", 0) != 0) {
        return type;
    }
    const auto conversion = template_argument_type(conversion_name.substr(9));
    if (!conversion) {
        return type;
    }
    auto adjusted = std::make_shared<Type>(*type);
    adjusted->return_type = conversion;
    return adjusted;
}

void Sema::break_cycles() {
    // A record's methods hold function types that name the record back through
    // their `this` parameter and value returns. Walk every record that is still
    // alive, not only the tags in the scopes: a record declared in a function
    // or block scope (a local template instantiation, and the failed
    // instantiation that never became usable) has no surviving tag symbol once
    // that scope is popped, but its record and method types are still linked in
    // a cycle that would otherwise leak.
    for (const auto& weak : record_infos_) {
        if (auto record = weak.lock()) {
            for (auto& method : record->methods) {
                method.type.reset();
            }
        }
    }
}

void Sema::analyze(const AstNode& translation_unit) {
    scopes_.clear();
    push_scope();
    declare_ordinary(Symbol{SymbolKind::Function, "__builtin_va_start",
                            function_of(pointer_to(char_type_), {}, false, true), {}, false,
                            0});
    for (const auto& child : translation_unit.children) {
        if (!child) {
            continue;
        }
        switch (child->kind) {
        case AstKind::FunctionDefinition:
            analyze_function_definition(*child);
            break;
        case AstKind::Declaration:
            analyze_declaration(*child);
            break;
        case AstKind::StaticAssertDeclaration:
            analyze_static_assert(*child);
            break;
        default:
            analyze_statement(*child);
            break;
        }
    }
}

std::optional<Sema::GlobalSymbol> Sema::global_symbol(std::string_view name) const {
    if (scopes_.empty()) {
        return std::nullopt;
    }
    const auto found = scopes_.front().ordinary.find(std::string(name));
    if (found == scopes_.front().ordinary.end()) {
        return std::nullopt;
    }
    GlobalSymbol result;
    switch (found->second.kind) {
    case SymbolKind::Variable:
        result.kind = GlobalSymbol::Kind::Variable;
        break;
    case SymbolKind::Function:
        result.kind = GlobalSymbol::Kind::Function;
        break;
    case SymbolKind::Typedef:
        result.kind = GlobalSymbol::Kind::Typedef;
        break;
    case SymbolKind::EnumConstant:
    case SymbolKind::RecordTag:
    case SymbolKind::EnumTag:
        return std::nullopt;
    }
    result.type = found->second.type;
    result.defined = found->second.defined;
    return result;
}

namespace {

std::vector<long long> decode_string_literal(std::string_view text) {
    while (text.size() >= 2 && (text[0] == 'u' || text[0] == 'U' || text[0] == 'L')) {
        text.remove_prefix(text[0] == 'u' && text.size() >= 3 && text[1] == '8' ? 2 : 1);
    }
    if (text.size() < 2 || text.front() != '"') {
        return {};
    }
    text.remove_prefix(1);
    if (!text.empty() && text.back() == '"') {
        text.remove_suffix(1);
    }
    std::vector<long long> bytes;
    for (std::size_t index = 0; index < text.size(); ++index) {
        unsigned char character = static_cast<unsigned char>(text[index]);
        if (character != '\\' || index + 1 >= text.size()) {
            bytes.push_back(character);
            continue;
        }
        ++index;
        const char escape = text[index];
        switch (escape) {
        case 'n':
            bytes.push_back('\n');
            break;
        case 't':
            bytes.push_back('\t');
            break;
        case 'r':
            bytes.push_back('\r');
            break;
        case 'a':
            bytes.push_back(7);
            break;
        case 'b':
            bytes.push_back(8);
            break;
        case 'f':
            bytes.push_back(12);
            break;
        case 'v':
            bytes.push_back(11);
            break;
        case '?':
        case '\\':
        case '\'':
        case '"':
            bytes.push_back(static_cast<unsigned char>(escape));
            break;
        case 'x': {
            long long value = 0;
            int digits = 0;
            while (index + 1 < text.size()) {
                const char next = text[index + 1];
                int digit = -1;
                if (next >= '0' && next <= '9') {
                    digit = next - '0';
                } else if (next >= 'a' && next <= 'f') {
                    digit = next - 'a' + 10;
                } else if (next >= 'A' && next <= 'F') {
                    digit = next - 'A' + 10;
                }
                if (digit < 0) {
                    break;
                }
                // Hexadecimal escapes consume any number of digits; accumulate
                // only the low 32 bits so a hostile literal cannot overflow the
                // host accumulator.
                if (digits < 8) {
                    value = value * 16 + digit;
                }
                ++digits;
                ++index;
            }
            if (digits == 0) {
                return {};
            }
            bytes.push_back(value);
            break;
        }
        default:
            if (escape >= '0' && escape <= '7') {
                long long value = escape - '0';
                int digits = 1;
                while (digits < 3 && index + 1 < text.size() &&
                       text[index + 1] >= '0' && text[index + 1] <= '7') {
                    value = value * 8 + (text[index + 1] - '0');
                    ++index;
                    ++digits;
                }
                bytes.push_back(value);
            } else {
                bytes.push_back(static_cast<unsigned char>(escape));
            }
            break;
        }
    }
    return bytes;
}

std::uint64_t string_literal_length(std::string_view text) {
    // Count decoded bytes, not escape spellings: `"\x41\101"` is two bytes.
    return static_cast<std::uint64_t>(decode_string_literal(text).size());
}

}  // namespace

TypePtr Sema::declaration_type(const AstNode& specifiers, const AstNode* declarator) {
    if (declarator != nullptr) {
        if (const auto recorded = declarator_types_.find(declarator);
            recorded != declarator_types_.end() && recorded->second) {
            return recorded->second;
        }
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(specifiers, is_typedef, is_extern, is_static);
    if (declarator) {
        base = build_declarator_type(*declarator, base);
    }
    return base;
}

TypePtr Sema::type_from_specifiers(const AstNode& specifiers) {
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    return base_type_from_specifiers(specifiers, is_typedef, is_extern, is_static);
}

TypePtr Sema::type_from_type_name_node(const AstNode& type_name) {
    return analyze_type_name(type_name);
}

std::uint64_t Sema::size_of_type(TypePtr type) const {
    return type ? size_of(*type) : 0;
}

std::uint64_t Sema::align_of_type(TypePtr type) const {
    return type ? align_of(*type) : 1;
}

bool Sema::evaluate_constant_expression(const AstNode& expression, long long& value) {
    if (const auto folded = constant_folds_.find(&expression);
        folded != constant_folds_.end()) {
        value = folded->second;
        return true;
    }
    return evaluate_constant(expression, value);
}

bool Sema::evaluate_float_constant(const AstNode& expression, double& value) {
    ConstantValue constant;
    if (!evaluate_constant_value(expression, constant) || constant.is_pointer) {
        return false;
    }
    value = constant.is_floating ? constant.real
                                 : static_cast<double>(constant.integer);
    return true;
}

bool Sema::convert_constant_value(ConstantValue& value, TypePtr target) {
    if (!target) {
        return false;
    }
    if (target->kind == TypeKind::Bool) {
        const bool truth = value.truthy();
        value = ConstantValue{};
        value.integer_type = bool_type_;
        value.integer = truth ? 1 : 0;
        return true;
    }
    if (is_integer(*target)) {
        if (value.is_pointer || value.is_array || value.is_record) {
            return false;
        }
        if (value.is_floating) {
            if (!std::isfinite(value.real)) {
                return false;
            }
            const double truncated = std::trunc(value.real);
            if (truncated < -9223372036854775808.0 ||
                truncated >= 9223372036854775808.0) {
                return false;
            }
            value.is_floating = false;
            value.integer = static_cast<long long>(truncated);
        }
        const long long normalized =
            normalize_integer_value(value.integer, *target);
        value = ConstantValue{};
        value.integer_type = target;
        value.integer = normalized;
        return true;
    }
    if (target->kind == TypeKind::Float || target->kind == TypeKind::Double ||
        target->kind == TypeKind::LongDouble) {
        if (value.is_pointer || value.is_array || value.is_record) {
            return false;
        }
        std::uint32_t width = 64;
        if (target->kind == TypeKind::Float) {
            width = profile_.float_bits == 0 ? 32 : profile_.float_bits;
        } else if (target->kind == TypeKind::Double) {
            width = profile_.double_bits == 0 ? 64 : profile_.double_bits;
        } else {
            width = profile_.long_double_bits == 0 ? 64 : profile_.long_double_bits;
        }
        ConstantValue converted;
        converted.is_floating = true;
        converted.float_bits = width;
        converted.integer_type = target;
        if (value.is_floating) {
            converted.real = round_to_float_width(value.real, width);
        } else if (width == 32) {
            converted.real = static_cast<double>(static_cast<float>(value.integer));
        } else {
            converted.real = static_cast<double>(value.integer);
        }
        value = converted;
        return true;
    }
    if (target->kind == TypeKind::Pointer) {
        if (value.is_array && value.array_value) {
            // Array-to-pointer decay keeps the backing constant array so
            // `p[i]` and pointer arithmetic stay evaluable.
            const auto key =
                "array:" +
                std::to_string(reinterpret_cast<std::uintptr_t>(
                    value.array_value.get()));
            value.is_pointer = true;
            value.is_array = false;
            value.pointer_nonnull = true;
            value.pointer_array = std::move(value.array_value);
            value.pointer_array_index = 0;
            value.pointer_key = key;
            value.integer_type = target;
            return true;
        }
        if (value.is_pointer) {
            value.integer_type = target;
            return true;
        }
        if (value.is_floating || value.is_record) {
            return false;
        }
        const bool nonnull = value.integer != 0;
        const auto integer_bits = value.integer;
        value = ConstantValue{};
        value.is_pointer = true;
        value.pointer_nonnull = nonnull;
        value.pointer_key =
            nonnull ? "intptr:" + std::to_string(integer_bits) : std::string{};
        value.integer_type = target;
        return true;
    }
    if (target->is_reference && target->element) {
        return convert_constant_value(value, target->element);
    }
    if (target->kind == TypeKind::Array) {
        if (!value.is_array || !value.array_value) {
            return false;
        }
        const std::uint64_t count = target->array_has_count
                                        ? target->array_count
                                        : value.array_value->elements.size();
        if (value.array_value->elements.size() != count) {
            return false;
        }
        for (auto& element : value.array_value->elements) {
            if (!target->element ||
                !convert_constant_value(element, target->element)) {
                return false;
            }
        }
        value.integer_type = target;
        value.array_value->type = target;
        return true;
    }
    if (target->kind == TypeKind::Record) {
        if (!value.is_record || !value.record_value) {
            return false;
        }
        value.integer_type = target;
        value.record_value->type = target;
        return true;
    }
    return false;
}

Sema::ConstantValue Sema::zero_constant_for(TypePtr type) {
    ConstantValue value;
    if (!type) {
        value.integer_type = int_type_;
        return value;
    }
    switch (type->kind) {
    case TypeKind::Float:
    case TypeKind::Double:
    case TypeKind::LongDouble: {
        value.is_floating = true;
        value.integer_type = type;
        if (type->kind == TypeKind::Float) {
            value.float_bits = profile_.float_bits == 0 ? 32 : profile_.float_bits;
        } else if (type->kind == TypeKind::Double) {
            value.float_bits = profile_.double_bits == 0 ? 64 : profile_.double_bits;
        } else {
            value.float_bits =
                profile_.long_double_bits == 0 ? 64 : profile_.long_double_bits;
        }
        value.real = 0.0;
        return value;
    }
    case TypeKind::Array: {
        value.is_array = true;
        value.integer_type = type;
        value.array_value = std::make_shared<ArrayConstant>();
        value.array_value->type = type;
        const std::uint64_t count =
            type->array_has_count ? type->array_count : 0;
        for (std::uint64_t index = 0; index < count; ++index) {
            value.array_value->elements.push_back(
                zero_constant_for(type->element));
        }
        return value;
    }
    case TypeKind::Pointer:
    case TypeKind::Function:
        value.is_pointer = true;
        value.pointer_nonnull = false;
        value.integer_type = type;
        return value;
    case TypeKind::Record: {
        value.is_record = true;
        value.integer_type = type;
        value.record_value = std::make_shared<RecordConstant>();
        value.record_value->type = type;
        if (type->record) {
            const auto fill = [&](const auto& self, const RecordInfo& record) -> void {
                if (record.base && record.base->record) {
                    self(self, *record.base->record);
                }
                for (const auto& member : record.members) {
                    ConstantValue initial;
                    const AstNode* default_value = member.default_initializer;
                    if (default_value &&
                        default_value->kind == AstKind::DefaultMemberInitializer &&
                        !default_value->children.empty()) {
                        default_value = default_value->children.front().get();
                    }
                    if (default_value &&
                        evaluate_initializer_value(member.type, default_value,
                                                   initial) &&
                        (!member.type || convert_constant_value(initial, member.type))) {
                        value.record_value->fields.emplace_back(member.name,
                                                               std::move(initial));
                    } else {
                        value.record_value->fields.emplace_back(
                            member.name, zero_constant_for(member.type));
                    }
                }
            };
            fill(fill, *type->record);
        }
        return value;
    }
    default:
        value.integer_type = type;
        value.integer = 0;
        return value;
    }
}

Sema::ConstantValue* Sema::find_record_field(ConstantValue& record,
                                             std::string_view name) {
    if (!record.is_record || !record.record_value) {
        return nullptr;
    }
    for (auto& field : record.record_value->fields) {
        if (field.first == name) {
            return &field.second;
        }
    }
    return nullptr;
}

Sema::ConstantValue* Sema::resolve_constant_lvalue(
    const AstNode& expression) {
    if (expression.kind == AstKind::Identifier) {
        const auto local = constant_locals_.find(expression.text);
        if (local != constant_locals_.end()) {
            return &local->second;
        }
        if (active_record_ != nullptr) {
            for (auto& field : active_record_->fields) {
                if (field.first == expression.text) {
                    return &field.second;
                }
            }
        }
        return nullptr;
    }
    if (expression.kind == AstKind::SubscriptExpression) {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return nullptr;
        }
        ConstantValue* base =
            resolve_constant_lvalue(*expression.children[0]);
        ConstantValue evaluated_base;
        const ConstantValue* source = base;
        if (source == nullptr) {
            if (!evaluate_constant_value(*expression.children[0],
                                         evaluated_base)) {
                return nullptr;
            }
            source = &evaluated_base;
        }
        ConstantValue index;
        if (!evaluate_constant_value(*expression.children[1], index) ||
            index.is_floating || index.is_pointer || index.is_array ||
            index.is_record || index.integer < 0) {
            return nullptr;
        }
        if (source->is_array && source->array_value) {
            const auto position = static_cast<std::size_t>(index.integer);
            if (position >= source->array_value->elements.size()) {
                return nullptr;
            }
            return &source->array_value->elements[position];
        }
        if (source->is_pointer && source->pointer_array) {
            const auto position = source->pointer_array_index + index.integer;
            if (position < 0 || static_cast<std::size_t>(position) >=
                                    source->pointer_array->elements.size()) {
                return nullptr;
            }
            return &source->pointer_array->elements[static_cast<std::size_t>(
                position)];
        }
        return nullptr;
    }
    if (expression.kind == AstKind::MemberExpression) {
        if (expression.children.empty() || !expression.children.front()) {
            return nullptr;
        }
        if (expression.children.front()->kind == AstKind::Identifier &&
            expression.children.front()->text == "this" &&
            active_record_ != nullptr) {
            for (auto& field : active_record_->fields) {
                if (field.first == expression.text) {
                    return &field.second;
                }
            }
            return nullptr;
        }
        ConstantValue* base =
            resolve_constant_lvalue(*expression.children.front());
        if (base == nullptr) {
            return nullptr;
        }
        return find_record_field(*base, expression.text);
    }
    if (expression.kind == AstKind::UnaryExpression &&
        expression.text == "*" && !expression.children.empty() &&
        expression.children.front()) {
        ConstantValue* pointer =
            resolve_constant_lvalue(*expression.children.front());
        ConstantValue evaluated;
        const ConstantValue* source = pointer;
        if (source == nullptr) {
            if (!evaluate_constant_value(*expression.children.front(),
                                         evaluated)) {
                return nullptr;
            }
            source = &evaluated;
        }
        if (source->is_pointer && source->pointer_array) {
            const auto position = source->pointer_array_index;
            if (position < 0 || static_cast<std::size_t>(position) >=
                                    source->pointer_array->elements.size()) {
                return nullptr;
            }
            return &source->pointer_array->elements[static_cast<std::size_t>(
                position)];
        }
        return nullptr;
    }
    return nullptr;
}

TypePtr Sema::record_type_for_name(std::string_view name) {
    // A variable or function with the name shadows a typedef/class name.
    if (auto* ordinary = lookup_ordinary(name)) {
        if (ordinary->kind != SymbolKind::Typedef || !ordinary->type) {
            return nullptr;
        }
        auto type = ordinary->type;
        while (type && type->is_reference && type->element) {
            type = type->element;
        }
        return type && type->kind == TypeKind::Record ? type : nullptr;
    }
    if (auto* tag = lookup_tag(name); tag && tag->type &&
        tag->type->kind == TypeKind::Record) {
        return tag->type;
    }
    return nullptr;
}

std::vector<const AstNode*> Sema::method_definitions(
    const RecordInfo& record, std::string_view name) const {
    std::vector<const AstNode*> result;
    for (const RecordInfo* level = &record; level != nullptr;
         level = level->base && level->base->record ? level->base->record.get()
                                                    : nullptr) {
        if (level->definition) {
            for (const auto& child : level->definition->children) {
                if (!child || child->kind != AstKind::FunctionDefinition ||
                    child->text != name || child->children.size() < 3 ||
                    !child->children[0] || !child->children[1] ||
                    !child->children[2]) {
                    continue;
                }
                result.push_back(child.get());
            }
        }
        const auto out_of_line =
            out_of_line_method_definitions_.find(level);
        if (out_of_line != out_of_line_method_definitions_.end()) {
            for (const auto* definition : out_of_line->second) {
                if (!definition ||
                    definition->children.size() < 3 ||
                    !definition->children[0] || !definition->children[1] ||
                    !definition->children[2]) {
                    continue;
                }
                const auto separator = definition->text.rfind("::");
                const std::string_view suffix =
                    separator == std::string::npos
                        ? std::string_view(definition->text)
                        : std::string_view(definition->text)
                              .substr(separator + 2);
                if (suffix == name) {
                    result.push_back(definition);
                }
            }
        }
    }
    return result;
}

const AstNode* Sema::find_method_definition(const RecordInfo& record,
                                            std::string_view name,
                                            std::size_t arity,
                                            bool& is_constexpr) const {
    is_constexpr = false;
    for (const auto* candidate : method_definitions(record, name)) {
        if (!candidate || candidate->children.size() < 3 ||
            !candidate->children[0] || !candidate->children[1] ||
            !candidate->children[2]) {
            continue;
        }
        const auto* function = find_function_declarator(*candidate->children[1]);
        if (!function) {
            function = candidate->children[1].get();
        }
        std::size_t count = 0;
        for (std::size_t index = 1; index < function->children.size(); ++index) {
            const auto* parameter = function->children[index].get();
            if (parameter && parameter->kind == AstKind::ParameterDeclaration) {
                ++count;
            }
        }
        if (count != arity) {
            continue;
        }
        is_constexpr =
            std::find(candidate->children[0]->labels.begin(),
                      candidate->children[0]->labels.end(),
                      "constexpr") != candidate->children[0]->labels.end();
        return candidate;
    }
    return nullptr;
}

std::vector<const AstNode*> Sema::method_defaults(
    const RecordInfo& record, std::string_view name,
    const std::vector<ParameterView>& parameters) const {
    std::vector<const AstNode*> result(parameters.size(), nullptr);
    const auto matches = [&](const RecordMethod& method,
                             bool check_types) -> bool {
        if (!method.type || method.type->kind != TypeKind::Function ||
            method.type->parameters.size() != parameters.size()) {
            return false;
        }
        const std::string constructor_prefix = std::string(name) + "#";
        if (method.name != name &&
            method.name.rfind(constructor_prefix, 0) != 0) {
            return false;
        }
        if (!check_types) {
            return true;
        }
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (method.type->parameters[index] && parameters[index].type &&
                !same_declared_type(method.type->parameters[index],
                                    parameters[index].type)) {
                return false;
            }
        }
        return true;
    };
    for (const bool check_types : {true, false}) {
        for (const RecordInfo* level = &record; level != nullptr;
             level = level->base && level->base->record
                         ? level->base->record.get()
                         : nullptr) {
            for (const auto& method : level->methods) {
                if (!matches(method, check_types)) {
                    continue;
                }
                for (std::size_t index = 0; index < parameters.size();
                     ++index) {
                    if (index < method.default_arguments.size()) {
                        result[index] = method.default_arguments[index];
                    }
                }
                return result;
            }
        }
    }
    return result;
}

bool Sema::resolve_member_address(const AstNode& expression, TypePtr& result) {
    if (expression.children.empty() || !expression.children.front()) {
        return false;
    }
    const auto& qualified = expression.children.front()->text;
    const auto separator = qualified.rfind("::");
    if (separator == std::string::npos) {
        return false;
    }
    auto class_name = qualified.substr(0, separator);
    const auto method_name = qualified.substr(separator + 2);
    TypePtr class_type;
    if (auto* tag = lookup_tag(class_name); tag && tag->type) {
        class_type = tag->type;
    } else if (auto* symbol = lookup_ordinary(class_name);
               symbol && symbol->type) {
        class_type = symbol->type;
    } else {
        class_type = type_from_class_spelling(class_name);
    }
    if (!class_type && class_name.rfind("::") != std::string::npos) {
        class_name = class_name.substr(class_name.rfind("::") + 2);
        if (auto* tag = lookup_tag(class_name); tag && tag->type) {
            class_type = tag->type;
        } else if (auto* symbol = lookup_ordinary(class_name);
                   symbol && symbol->type) {
            class_type = symbol->type;
        }
    }
    while (class_type && class_type->is_reference && class_type->element) {
        class_type = class_type->element;
    }
    if (!class_type || class_type->kind != TypeKind::Record ||
        !class_type->record) {
        error(expression.location,
              "'" + qualified + "' does not name a class member function");
        return false;
    }
    struct MemberCandidate {
        const RecordMethod* method = nullptr;
        const RecordInfo* owner = nullptr;
    };
    std::vector<MemberCandidate> candidates;
    for (const RecordInfo* level = class_type->record.get(); level != nullptr;
         level = level->base && level->base->record ? level->base->record.get()
                                                    : nullptr) {
        for (const auto& method : level->methods) {
            if (method.name == method_name && method.type &&
                method.type->kind == TypeKind::Function) {
                candidates.push_back(MemberCandidate{&method, level});
            }
        }
    }
    // A derived declaration hides a base declaration with the same signature;
    // only the most-derived one remains in the addressable member set. Without
    // this, `&D::f` for an override matched both D::f and B::f and was reported
    // ambiguous although C++ has exactly one member in D's scope.
    {
        std::vector<MemberCandidate> visible;
        for (const auto& candidate : candidates) {
            bool hidden = false;
            for (const auto& prior : visible) {
                if (prior.method->name == candidate.method->name &&
                    prior.method->is_static == candidate.method->is_static &&
                    prior.method->is_const == candidate.method->is_const &&
                    prior.method->type && candidate.method->type &&
                    same_declared_type(prior.method->type,
                                       candidate.method->type)) {
                    hidden = true;
                    break;
                }
            }
            if (!hidden) {
                visible.push_back(candidate);
            }
        }
        candidates = std::move(visible);
    }
    if (candidates.empty()) {
        // No member function of that name: &Class::field names a data member,
        // whose pointer-to-member is an offset into the object.
        const RecordMember* data_member = nullptr;
        const RecordInfo* data_owner = nullptr;
        TypePtr data_owner_type = nullptr;
        for (const RecordInfo* level = class_type->record.get();
             level != nullptr && data_member == nullptr;
             level = level->base && level->base->record
                         ? level->base->record.get()
                         : nullptr) {
            for (const auto& member : level->members) {
                if (member.name == method_name && member.type) {
                    data_member = &member;
                    data_owner = level;
                    break;
                }
            }
            if (data_member != nullptr) {
                for (TypePtr current = class_type;
                     current && current->record;
                     current = current->record->base) {
                    if (current->record.get() == level) {
                        data_owner_type = current;
                        break;
                    }
                }
            }
        }
        if (data_member == nullptr || data_owner == nullptr) {
            error(expression.location,
                  "no member named '" + method_name + "' in class '" +
                      class_name + "'");
            return false;
        }
        TypePtr expected_data = expected_member_address_type_;
        while (expected_data && expected_data->is_reference &&
               expected_data->element) {
            expected_data = expected_data->element;
        }
        if (expected_data != nullptr) {
            const bool matches =
                expected_data->kind == TypeKind::Pointer &&
                expected_data->is_member_pointer &&
                expected_data->element && data_member->type &&
                same_declared_type(expected_data->element, data_member->type);
            if (!matches) {
                error(expression.location,
                      "address of data member '" + qualified +
                          "' does not match the target pointer type");
                return false;
            }
        }
        const auto offsets = member_offsets(*data_owner);
        std::uint64_t offset = 0;
        for (std::size_t index = 0; index < data_owner->members.size();
             ++index) {
            if (&data_owner->members[index] == data_member) {
                offset = offsets[index];
                break;
            }
        }
        check_member_access(expression.location, *data_owner, method_name,
                            data_member->access);
        auto pointer = std::make_shared<Type>(*pointer_to(data_member->type));
        pointer->is_member_pointer = true;
        pointer->member_class = data_owner_type
                                    ? data_owner_type->record
                                    : std::shared_ptr<RecordInfo>();
        pointer->member_adjustment = static_cast<std::int64_t>(offset);
        result = pointer;
        MemberAddressTarget target;
        target.class_name = data_owner->tag;
        target.method_name = method_name;
        target.is_data = true;
        target.data_offset = offset;
        target.data_type = data_member->type;
        member_address_targets_[&expression] = std::move(target);
        return true;
    }
    TypePtr expected = expected_member_address_type_;
    while (expected && expected->is_reference && expected->element) {
        expected = expected->element;
    }
    const auto matches_expected = [&](const RecordMethod& method) {
        if (!expected || expected->kind != TypeKind::Pointer ||
            !expected->element ||
            expected->element->kind != TypeKind::Function) {
            return false;
        }
        if (method.is_static == expected->is_member_pointer) {
            return false;
        }
        const auto& expected_function = *expected->element;
        const auto& parameters = method.type->parameters;
        const std::size_t offset = method.is_static ? 0 : 1;
        if (expected_function.parameters.size() != parameters.size() + offset ||
            !method.type->return_type ||
            !expected_function.return_type ||
            !same_declared_type(expected_function.return_type,
                                method.type->return_type)) {
            return false;
        }
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (!same_declared_type(expected_function.parameters[index + offset],
                                    parameters[index])) {
                return false;
            }
        }
        return true;
    };
    const RecordMethod* selected = candidates.front().method;
    const RecordInfo* owner = candidates.front().owner;
    if (expected == nullptr) {
        if (candidates.size() > 1) {
            error(expression.location,
                  "address of overloaded member function '" + qualified +
                      "' is ambiguous without a target type");
            return false;
        }
    } else {
        const RecordMethod* matched = nullptr;
        const RecordInfo* matched_owner = nullptr;
        std::size_t match_count = 0;
        for (const auto& candidate : candidates) {
            if (!matches_expected(*candidate.method)) {
                continue;
            }
            matched = candidate.method;
            matched_owner = candidate.owner;
            ++match_count;
        }
        if (match_count == 1) {
            selected = matched;
            owner = matched_owner;
        } else {
            error(expression.location,
                  match_count == 0
                      ? "no overload of member function '" + qualified +
                            "' matches the target pointer type"
                      : "address of overloaded member function '" + qualified +
                            "' is ambiguous");
            return false;
        }
    }
    check_member_access(expression.location, *owner, method_name,
                        selected->access);
    if (selected->is_static) {
        // A static member function's address is an ordinary function pointer;
        // no object parameter is prepended and no member-pointer adjustment is
        // involved.
        result = pointer_to(selected->type);
        MemberAddressTarget target;
        target.class_name = owner->tag;
        target.method_name = method_name;
        target.is_const = selected->is_const;
        target.is_static = true;
        member_address_targets_[&expression] = std::move(target);
        return true;
    }
    // The owner may be an inherited base; the member pointer's class and object
    // parameter name the owner, so an object of a derived class is accepted
    // through the base chain.
    TypePtr owner_type = class_type;
    std::shared_ptr<RecordInfo> owner_shared = class_type->record;
    for (TypePtr current = class_type; current && current->record;
         current = current->record->base) {
        if (current->record.get() == owner) {
            owner_type = current;
            owner_shared = current->record;
            break;
        }
    }
    // A method's stored type lists only its explicit parameters; a member
    // pointer value is an ordinary function pointer whose first parameter is
    // the object, matching the function-pointer declarator form.
    auto member_function = std::make_shared<Type>(*selected->type);
    member_function->parameters.insert(member_function->parameters.begin(),
                                       pointer_to(owner_type));
    auto pointer = pointer_to(member_function);
    auto member_pointer = std::make_shared<Type>(*pointer);
    member_pointer->is_member_pointer = true;
    member_pointer->member_class = owner_shared;
    member_pointer->member_adjustment = 0;
    result = std::move(member_pointer);
    MemberAddressTarget target;
    target.class_name = owner->tag;
    target.method_name = method_name;
    target.is_const = selected->is_const;
    target.is_virtual = selected->is_virtual;
    member_address_targets_[&expression] = std::move(target);
    return true;
}

bool Sema::evaluate_array_initializer(const TypePtr& array_type,
                                      const AstNode* initializer,
                                      ConstantValue& value) {
    if (!array_type || array_type->kind != TypeKind::Array ||
        !array_type->element) {
        return false;
    }
    const TypePtr element_type = array_type->element;
    const bool char_element = element_type->kind == TypeKind::Char;
    std::uint64_t count =
        array_type->array_has_count ? array_type->array_count : 0;
    std::shared_ptr<ArrayConstant> result = std::make_shared<ArrayConstant>();
    result->type = array_type;
    if (initializer == nullptr) {
        // Default-initialise every element (scalars zero, records through
        // their default constructor or default member initializers).
    } else if (initializer->kind == AstKind::StringLiteral && char_element) {
        const auto bytes = decode_string_literal(initializer->text);
        if (count == 0) {
            count = bytes.size() + 1;
        }
        if (bytes.size() + 1 > count) {
            return false;
        }
        for (const auto byte : bytes) {
            ConstantValue element;
            element.integer_type = element_type;
            element.integer =
                normalize_integer_value(byte, *element_type);
            result->elements.push_back(std::move(element));
        }
    } else if (initializer->kind == AstKind::InitializerList ||
               initializer->kind == AstKind::ExpressionStatement) {
        if (!array_type->array_has_count) {
            count = initializer->children.size();
        }
        for (const auto& child : initializer->children) {
            if (!child) {
                continue;
            }
            if (result->elements.size() >= count) {
                return false;
            }
            ConstantValue element;
            if (!evaluate_initializer_value(element_type, child.get(),
                                            element)) {
                return false;
            }
            result->elements.push_back(std::move(element));
        }
    } else {
        return false;
    }
    while (result->elements.size() < count) {
        ConstantValue element;
        if (!evaluate_initializer_value(element_type, nullptr, element)) {
            return false;
        }
        result->elements.push_back(std::move(element));
    }
    if (result->elements.size() > count) {
        return false;
    }
    TypePtr completed = array_type;
    if (!array_type->array_has_count) {
        auto updated = std::make_shared<Type>(*array_type);
        updated->array_count = count;
        updated->array_has_count = true;
        completed = std::move(updated);
        result->type = completed;
    }
    value = ConstantValue{};
    value.is_array = true;
    value.array_value = std::move(result);
    value.integer_type = std::move(completed);
    return true;
}

bool Sema::evaluate_initializer_value(const TypePtr& target,
                                      const AstNode* initializer,
                                      ConstantValue& value) {
    TypePtr resolved = target;
    while (resolved && resolved->is_reference && resolved->element) {
        resolved = resolved->element;
    }
    if (!resolved) {
        if (initializer == nullptr) {
            return false;
        }
        return evaluate_constant_value(*initializer, value);
    }
    if (resolved->kind == TypeKind::Array) {
        return evaluate_array_initializer(resolved, initializer, value);
    }
    if (resolved->kind == TypeKind::Record) {
        if (initializer == nullptr) {
            return evaluate_record_constructor(resolved, {}, value) &&
                   (!value.is_record || convert_constant_value(value, resolved));
        }
        const bool braced =
            initializer->kind == AstKind::InitializerList ||
            initializer->kind == AstKind::ExpressionStatement;
        if (braced) {
            std::vector<const AstNode*> arguments;
            for (const auto& argument : initializer->children) {
                if (argument) {
                    arguments.push_back(argument.get());
                }
            }
            if (evaluate_record_constructor(resolved, arguments, value)) {
                return convert_constant_value(value, resolved);
            }
            // Aggregate list-initialisation: zero/default-initialise every
            // field and then assign the listed values in declaration order.
            ConstantValue aggregate = zero_constant_for(resolved);
            if (!aggregate.is_record || !aggregate.record_value) {
                return false;
            }
            std::size_t field_index = 0;
            for (auto& field : aggregate.record_value->fields) {
                if (field_index >= arguments.size()) {
                    break;
                }
                ConstantValue field_value;
                if (!evaluate_initializer_value(field.second.integer_type,
                                                arguments[field_index],
                                                field_value)) {
                    return false;
                }
                if (field.second.integer_type &&
                    !convert_constant_value(field_value,
                                            field.second.integer_type)) {
                    return false;
                }
                field.second = std::move(field_value);
                ++field_index;
            }
            if (field_index != arguments.size()) {
                return false;
            }
            value = std::move(aggregate);
            return true;
        }
        ConstantValue evaluated;
        if (!evaluate_constant_value(*initializer, evaluated) ||
            !convert_constant_value(evaluated, resolved)) {
            return false;
        }
        value = std::move(evaluated);
        return true;
    }
    if (initializer == nullptr) {
        value = zero_constant_for(resolved);
        return true;
    }
    if (initializer->kind == AstKind::InitializerList ||
        initializer->kind == AstKind::ExpressionStatement) {
        if (initializer->children.empty()) {
            value = zero_constant_for(resolved);
            return true;
        }
        if (initializer->children.size() != 1) {
            return false;
        }
        return evaluate_initializer_value(resolved,
                                          initializer->children.front().get(),
                                          value);
    }
    ConstantValue evaluated;
    if (!evaluate_constant_value(*initializer, evaluated) ||
        !convert_constant_value(evaluated, resolved)) {
        return false;
    }
    value = std::move(evaluated);
    return true;
}

bool Sema::evaluate_record_constructor(
    const TypePtr& record_type, const std::vector<const AstNode*>& arguments,
    ConstantValue& value) {
    if (!record_type || record_type->kind != TypeKind::Record ||
        !record_type->record || constant_depth_ > 32) {
        return false;
    }
    const RecordInfo& record = *record_type->record;
    // Arguments are evaluated in the caller's scope before parameter names
    // shadow anything, and before overload selection converts them.
    std::vector<ConstantValue> raw_arguments;
    if (!evaluate_argument_values(arguments, raw_arguments)) {
        return false;
    }
    struct ConstructorCandidate {
        const AstNode* definition = nullptr;
        std::vector<ParameterView> parameters;
        std::vector<const AstNode*> defaults;
    };
    std::vector<ConstructorCandidate> candidates;
    bool saw_constructor = false;
    for (const auto* candidate : method_definitions(record, record.tag)) {
        if (!candidate || candidate->children.size() < 3 ||
            !candidate->children[0] || !candidate->children[1] ||
            !candidate->children[2]) {
            continue;
        }
        saw_constructor = true;
        const bool candidate_constexpr =
            std::find(candidate->children[0]->labels.begin(),
                      candidate->children[0]->labels.end(),
                      "constexpr") != candidate->children[0]->labels.end();
        if (!candidate_constexpr) {
            continue;
        }
        auto parameters = parameters_of(*candidate->children[1]);
        auto defaults = method_defaults(record, record.tag, parameters);
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (parameters[index].default_value != nullptr) {
                if (index >= defaults.size()) {
                    defaults.resize(index + 1, nullptr);
                }
                if (defaults[index] == nullptr) {
                    defaults[index] = parameters[index].default_value;
                }
            }
        }
        const auto required = required_parameter_count(parameters, defaults);
        if (raw_arguments.size() < required ||
            raw_arguments.size() > parameters.size()) {
            continue;
        }
        std::vector<ConstantValue> converted;
        if (!convert_provided_arguments(raw_arguments, parameters, converted)) {
            continue;
        }
        ConstructorCandidate entry;
        entry.definition = candidate;
        entry.parameters = std::move(parameters);
        entry.defaults = std::move(defaults);
        candidates.push_back(std::move(entry));
    }
    ConstantValue result = zero_constant_for(record_type);
    if (candidates.empty()) {
        // No matching constructor: an empty argument list value-initialises an
        // aggregate to zero; a non-empty list would need aggregate paren-init.
        if (!saw_constructor && arguments.empty()) {
            value = std::move(result);
            return true;
        }
        return false;
    }
    std::size_t best_index = 0;
    int best_score = std::numeric_limits<int>::max();
    bool ambiguous = false;
    for (std::size_t candidate_index = 0; candidate_index < candidates.size();
         ++candidate_index) {
        const auto& candidate = candidates[candidate_index];
        int score = 0;
        for (std::size_t index = 0; index < raw_arguments.size(); ++index) {
            const auto& raw = raw_arguments[index];
            const bool null_constant =
                !raw.is_floating && !raw.is_pointer && raw.integer == 0;
            const auto rank = conversion_rank(
                raw.integer_type, candidate.parameters[index].type,
                null_constant);
            score += rank.value_or(4);
        }
        if (score < best_score) {
            best_score = score;
            best_index = candidate_index;
            ambiguous = false;
        } else if (score == best_score) {
            ambiguous = true;
        }
    }
    if (ambiguous) {
        return false;
    }
    const auto& selected = candidates[best_index];
    const AstNode* definition = selected.definition;
    auto saved_locals = std::move(constant_locals_);
    constant_locals_.clear();
    std::vector<ConstantValue> provided;
    static_cast<void>(convert_provided_arguments(raw_arguments,
                                                  selected.parameters,
                                                  provided));
    for (std::size_t index = 0; index < provided.size(); ++index) {
        if (!selected.parameters[index].name.empty()) {
            constant_locals_[selected.parameters[index].name] = provided[index];
        }
    }
    RecordConstant* saved_record = active_record_;
    active_record_ = result.record_value.get();
    ++constant_depth_;
    bool ok =
        apply_default_arguments(selected.parameters, selected.defaults,
                                raw_arguments.size());
    // Member-initializer list (part of the constructor definition).
    if (ok && definition->children.size() > 3 && definition->children[3]) {
        for (const auto& initializer : definition->children[3]->children) {
            if (!initializer || initializer->kind != AstKind::MemberInitializer) {
                continue;
            }
            if (initializer->text == record.tag) {
                // A delegating constructor names the class itself; evaluate the
                // target constructor and let this body run on its object.
                std::vector<const AstNode*> delegated_arguments;
                if (!initializer->children.empty() &&
                    initializer->children.front()) {
                    for (const auto& argument :
                         initializer->children.front()->children) {
                        if (argument) {
                            delegated_arguments.push_back(argument.get());
                        }
                    }
                }
                ConstantValue delegated;
                if (!evaluate_record_constructor(record_type, delegated_arguments,
                                                 delegated) ||
                    !delegated.record_value) {
                    ok = false;
                    break;
                }
                result = std::move(delegated);
                active_record_ = result.record_value.get();
                continue;
            }
            ConstantValue* field = find_record_field(result, initializer->text);
            if (field == nullptr) {
                // A base-class initializer is not represented as a field.
                continue;
            }
            const AstNode* argument_node =
                !initializer->children.empty() && initializer->children.front()
                    ? initializer->children.front().get()
                    : nullptr;
            if (!evaluate_initializer_value(field->integer_type, argument_node,
                                            *field)) {
                ok = false;
                break;
            }
            if (field->integer_type &&
                !convert_constant_value(*field, field->integer_type)) {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        ConstantValue ignored;
        static_cast<void>(
            evaluate_constexpr_body(*definition->children[2], ignored));
    }
    --constant_depth_;
    active_record_ = saved_record;
    constant_locals_ = std::move(saved_locals);
    if (!ok) {
        return false;
    }
    value = std::move(result);
    return true;
}

bool Sema::evaluate_constexpr_function(
    const AstNode& definition, const std::vector<const AstNode*>& arguments,
    ConstantValue& value) {
    if (definition.children.size() < 3 || !definition.children[1] ||
        !definition.children[2]) {
        return false;
    }
    TypePtr function_type;
    if (const auto found = declarator_types_.find(definition.children[1].get());
        found != declarator_types_.end() && found->second &&
        found->second->kind == TypeKind::Function) {
        function_type = found->second;
    }
    auto parameters = parameters_of(*definition.children[1]);
    std::vector<const AstNode*> defaults(parameters.size(), nullptr);
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        defaults[index] = parameters[index].default_value;
    }
    const auto declared_defaults =
        free_function_defaults_for(definition.text, function_type);
    for (std::size_t index = 0;
         index < declared_defaults.size() && index < defaults.size(); ++index) {
        if (defaults[index] == nullptr) {
            defaults[index] = declared_defaults[index];
        }
    }
    const auto required = required_parameter_count(parameters, defaults);
    if (arguments.size() < required || arguments.size() > parameters.size()) {
        return false;
    }
    std::vector<ConstantValue> raw_arguments;
    if (!evaluate_argument_values(arguments, raw_arguments)) {
        return false;
    }
    std::vector<ConstantValue> provided;
    if (!convert_provided_arguments(raw_arguments, parameters, provided)) {
        return false;
    }
    auto saved = std::move(constant_locals_);
    constant_locals_.clear();
    for (std::size_t index = 0; index < provided.size(); ++index) {
        if (!parameters[index].name.empty()) {
            constant_locals_[parameters[index].name] = provided[index];
        }
    }
    RecordConstant* saved_record = active_record_;
    active_record_ = nullptr;
    ++constant_depth_;
    bool ok = apply_default_arguments(parameters, defaults, provided.size());
    ConstantValue result;
    const bool evaluated =
        ok && evaluate_constexpr_body(*definition.children[2], result);
    --constant_depth_;
    active_record_ = saved_record;
    constant_locals_ = std::move(saved);
    if (!evaluated) {
        return false;
    }
    TypePtr return_type = int_type_;
    if (function_type && function_type->return_type) {
        return_type = function_type->return_type;
    }
    if (return_type->kind == TypeKind::Void) {
        value = ConstantValue{};
        return true;
    }
    if (!convert_constant_value(result, return_type)) {
        return false;
    }
    value = std::move(result);
    return true;
}

bool Sema::evaluate_record_method(const AstNode& member,
                                  const AstNode& arguments_node,
                                  const ConstantValue& object,
                                  ConstantValue& value) {
    if (!object.is_record || !object.record_value ||
        !object.record_value->type || !object.record_value->type->record ||
        constant_depth_ > 32) {
        return false;
    }
    const auto& arguments = arguments_node.children;
    std::vector<const AstNode*> argument_nodes;
    for (const auto& argument : arguments) {
        if (argument) {
            argument_nodes.push_back(argument.get());
        }
    }
    const RecordInfo& record = *object.record_value->type->record;
    std::vector<ConstantValue> raw_arguments;
    if (!evaluate_argument_values(argument_nodes, raw_arguments)) {
        return false;
    }
    struct MethodCandidate {
        const AstNode* definition = nullptr;
        std::vector<ParameterView> parameters;
        std::vector<const AstNode*> defaults;
    };
    std::vector<MethodCandidate> candidates;
    bool saw_method = false;
    for (const auto* candidate : method_definitions(record, member.text)) {
        if (!candidate || candidate->children.size() < 3 ||
            !candidate->children[0] || !candidate->children[1] ||
            !candidate->children[2]) {
            continue;
        }
        saw_method = true;
        const bool candidate_constexpr =
            std::find(candidate->children[0]->labels.begin(),
                      candidate->children[0]->labels.end(),
                      "constexpr") != candidate->children[0]->labels.end();
        if (!candidate_constexpr) {
            continue;
        }
        auto parameters = parameters_of(*candidate->children[1]);
        auto defaults = method_defaults(record, member.text, parameters);
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (parameters[index].default_value != nullptr) {
                if (index >= defaults.size()) {
                    defaults.resize(index + 1, nullptr);
                }
                if (defaults[index] == nullptr) {
                    defaults[index] = parameters[index].default_value;
                }
            }
        }
        const auto required = required_parameter_count(parameters, defaults);
        if (raw_arguments.size() < required ||
            raw_arguments.size() > parameters.size()) {
            continue;
        }
        std::vector<ConstantValue> converted;
        if (!convert_provided_arguments(raw_arguments, parameters, converted)) {
            continue;
        }
        MethodCandidate entry;
        entry.definition = candidate;
        entry.parameters = std::move(parameters);
        entry.defaults = std::move(defaults);
        candidates.push_back(std::move(entry));
    }
    if (candidates.empty()) {
        (void)saw_method;
        return false;
    }
    std::size_t best_index = 0;
    int best_score = std::numeric_limits<int>::max();
    bool ambiguous = false;
    for (std::size_t candidate_index = 0; candidate_index < candidates.size();
         ++candidate_index) {
        const auto& candidate = candidates[candidate_index];
        int score = 0;
        for (std::size_t index = 0; index < raw_arguments.size(); ++index) {
            const auto& raw = raw_arguments[index];
            const bool null_constant =
                !raw.is_floating && !raw.is_pointer && raw.integer == 0;
            const auto rank = conversion_rank(
                raw.integer_type, candidate.parameters[index].type,
                null_constant);
            score += rank.value_or(4);
        }
        if (score < best_score) {
            best_score = score;
            best_index = candidate_index;
            ambiguous = false;
        } else if (score == best_score) {
            ambiguous = true;
        }
    }
    if (ambiguous) {
        return false;
    }
    const auto& selected = candidates[best_index];
    const AstNode* definition = selected.definition;
    // A constexpr method observes the object's fields; edits stay local unless
    // the caller keeps the object (constexpr objects are immutable here).
    RecordConstant fields = *object.record_value;
    auto saved_locals = std::move(constant_locals_);
    constant_locals_.clear();
    std::vector<ConstantValue> provided;
    static_cast<void>(convert_provided_arguments(raw_arguments,
                                                  selected.parameters,
                                                  provided));
    for (std::size_t index = 0; index < provided.size(); ++index) {
        if (!selected.parameters[index].name.empty()) {
            constant_locals_[selected.parameters[index].name] = provided[index];
        }
    }
    RecordConstant* saved_record = active_record_;
    active_record_ = &fields;
    ++constant_depth_;
    bool ok = apply_default_arguments(selected.parameters, selected.defaults,
                                      provided.size());
    ConstantValue result;
    const bool evaluated_body =
        ok && evaluate_constexpr_body(*definition->children[2], result);
    --constant_depth_;
    active_record_ = saved_record;
    constant_locals_ = std::move(saved_locals);
    if (!evaluated_body) {
        return false;
    }
    TypePtr return_type = int_type_;
    if (const auto found = declarator_types_.find(definition->children[1].get());
        found != declarator_types_.end() && found->second &&
        found->second->kind == TypeKind::Function &&
        found->second->return_type) {
        return_type = found->second->return_type;
    }
    if (return_type->kind == TypeKind::Void) {
        value = ConstantValue{};
        return true;
    }
    if (!convert_constant_value(result, return_type)) {
        return false;
    }
    value = std::move(result);
    return true;
}

namespace {

// The name a template instantiation is mangled with: the source type name, so
// `max(1.5, 2.5)` becomes `max__double` (docs/abi.md, ADR 0031).
std::string template_type_tag(const TypePtr& type) {
    if (!type) {
        return "void";
    }
    switch (type->kind) {
    case TypeKind::Void:
        return "void";
    case TypeKind::Bool:
        return "bool";
    case TypeKind::Char:
        return type->is_unsigned ? "uchar" : "char";
    case TypeKind::Short:
        return type->is_unsigned ? "ushort" : "short";
    case TypeKind::Int:
        return type->is_unsigned ? "uint" : "int";
    case TypeKind::Long:
        return type->is_unsigned ? "ulong" : "long";
    case TypeKind::LongLong:
        return type->is_unsigned ? "ullong" : "llong";
    case TypeKind::Float:
        return "float";
    case TypeKind::Double:
        return "double";
    case TypeKind::LongDouble:
        return "longdouble";
    case TypeKind::Pointer:
        return std::string("ptr_") + template_type_tag(type->element);
    case TypeKind::Array:
        return std::string("array_") + template_type_tag(type->element);
    case TypeKind::Record:
        return type->record ? type->record->tag : "record";
    case TypeKind::Enum:
        return type->enum_info ? type->enum_info->tag : "enum";
    case TypeKind::Function:
        return "function";
    }
    return "unknown";
}

// The source spelling of a type, so a conversion operator written against a
// template parameter (`operator T`) can be renamed to the bound type
// (`operator int`, `operator long double`, `operator Pair *`). The spelling is
// one the parser's type-name path resolves again.
std::string template_type_spelling(const TypePtr& type) {
    if (!type) {
        return "void";
    }
    switch (type->kind) {
    case TypeKind::Void:
        return "void";
    case TypeKind::Bool:
        return "bool";
    case TypeKind::Char:
        return type->is_unsigned ? "unsigned char" : "char";
    case TypeKind::Short:
        return type->is_unsigned ? "unsigned short" : "short";
    case TypeKind::Int:
        return type->is_unsigned ? "unsigned int" : "int";
    case TypeKind::Long:
        return type->is_unsigned ? "unsigned long" : "long";
    case TypeKind::LongLong:
        return type->is_unsigned ? "unsigned long long" : "long long";
    case TypeKind::Float:
        return "float";
    case TypeKind::Double:
        return "double";
    case TypeKind::LongDouble:
        return "long double";
    case TypeKind::Pointer:
        return template_type_spelling(type->element) + " *";
    case TypeKind::Record:
        return type->record ? type->record->tag : "record";
    case TypeKind::Enum:
        return type->enum_info ? type->enum_info->tag : "enum";
    case TypeKind::Array:
        return template_type_spelling(type->element) + " *";
    case TypeKind::Function:
        return "void *";
    }
    return "int";
}

// True when the declarator wraps its named type in a pointer or reference.
bool declarator_has_indirection(const AstNode& declarator) {
    if (declarator.kind == AstKind::PointerDeclarator ||
        declarator.kind == AstKind::ReferenceDeclarator) {
        return true;
    }
    for (const auto& child : declarator.children) {
        if (child && declarator_has_indirection(*child)) {
            return true;
        }
    }
    return false;
}

// The declarator that names the function. The name is the front child chain
// of the function declarator, the same walk ind_function_declarator makes;
// descending into every child would reach a parameter's name instead.
const AstNode* function_name_declarator(const AstNode& declarator) {
    const AstNode* current = &declarator;
    while (current != nullptr) {
        if (current->kind == AstKind::Declarator) {
            return current;
        }
        if (current->children.empty()) {
            return nullptr;
        }
        current = current->children.front().get();
    }
    return nullptr;
}

}  // namespace

namespace {

// The position of a class template's pack parameter, or the parameter count when
// it has none. The parser records the pack as a label on the pattern's specifier,
// which lands on the definition or on its first child depending on the form, so
// both are read. A pattern's pack is always its last parameter in the ordering
// this slice supports, but the position is computed rather than assumed.
std::size_t pack_parameter_index(const std::vector<std::string>& parameters,
                                 const AstNode* definition) {
    if (definition == nullptr || parameters.empty()) {
        return parameters.size();
    }
    std::vector<std::string> labels = definition->labels;
    if (!definition->children.empty() && definition->children.front()) {
        for (const auto& label : definition->children.front()->labels) {
            labels.push_back(label);
        }
    }
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        const auto label = std::string("template-pack-param:") + parameters[index];
        if (std::find(labels.begin(), labels.end(), label) != labels.end()) {
            return index;
        }
    }
    return parameters.size();
}

// The mangled tag for an instantiated class: `Box__double` (ADR 0032).
std::string class_instance_tag(const std::string& tag,
                               const std::vector<std::string>& parameters,
                               const std::unordered_map<std::string, TypePtr>& bindings,
                               const std::unordered_map<std::string, long long>& values,
                               const std::unordered_map<std::string, std::size_t>& arities) {
    std::string name = tag;
    for (const auto& parameter : parameters) {
        name += "__";
        if (const auto value = values.find(parameter); value != values.end()) {
            name += std::to_string(value->second);
            continue;
        }
        const auto bound = bindings.find(parameter);
        name += bound == bindings.end() ? "unknown" : template_type_tag(bound->second);
        // A pack is identified by its arity: the same pattern at three arguments
        // and at two is two instances, and without the arity every instance of a
        // pack template collapses onto the first element's tag.
        const auto arity = arities.find(parameter);
        if (arity != arities.end()) {
            name += "__" + std::to_string(arity->second);
        }
    }
    return name;
}

// Reads an integer literal, decimal or 0x-prefixed hexadecimal.
bool parse_integer_text(const std::string& text, long long& value) {
    std::string trimmed;
    for (const auto character : text) {
        if (character != ' ' && character != '\t') {
            trimmed += character;
        }
    }
    if (trimmed.empty()) {
        return false;
    }
    std::size_t used = 0;
    try {
        const auto unsigned_text = trimmed[0] == '-' ? trimmed.substr(1) : trimmed;
        if (unsigned_text.rfind("0x", 0) == 0 || unsigned_text.rfind("0X", 0) == 0) {
            value = std::stoll(unsigned_text.substr(2), &used, 16);
            if (used + 2 != unsigned_text.size()) {
                return false;
            }
        } else {
            value = std::stoll(unsigned_text, &used, 10);
            if (used != unsigned_text.size()) {
                return false;
            }
        }
    } catch (const std::exception&) {
        return false;
    }
    if (trimmed[0] == '-') {
        value = -value;
    }
    return true;
}

// Replaces every reference to a value parameter with its number, so the
// instance's array bounds and expressions are literals (ADR 0033).
// Rewrites the injected class name of a pattern into the instance's tag, so
// `C* self()` inside `C<int>` means `C__int*` (ADR 0032).
void rewrite_instance_tag(AstNode& node, const std::string& from,
                          const std::string& to) {
    // A node that carries its own template arguments names a **different**
    // instantiation, so its class name is not the injected one. Renaming it too
    // turned `Tup<R...>` inside `Tup<int, int>` into `Tup__int__int__1` — the
    // record currently being built — whose layout then contains itself.
    const bool names_another_instantiation =
        std::any_of(node.labels.begin(), node.labels.end(),
                    [](const std::string& label) {
                        return label.rfind("template-arg:", 0) == 0;
                    });
    for (auto& label : node.labels) {
        if (!names_another_instantiation && label == from) {
            label = to;
        }
    }
    if (!names_another_instantiation && node.kind == AstKind::Identifier &&
        node.text == from) {
        node.text = to;
    }
    for (auto& child : node.children) {
        if (child) {
            rewrite_instance_tag(*child, from, to);
        }
    }
}
void substitute_value_parameters(
    AstNode& node, const std::unordered_map<std::string, long long>& values) {
    // A template argument is spelled as a label, so `array<T, N>` keeps `N` in a
    // label rather than in an expression: a value binding can satisfy it there
    // and a type lookup cannot, which is why the parameter's type stayed a stub.
    for (auto& label : node.labels) {
        constexpr std::string_view prefix = "template-arg:";
        if (label.rfind(prefix, 0) != 0) {
            continue;
        }
        const auto found = values.find(label.substr(prefix.size()));
        if (found != values.end()) {
            label = std::string(prefix) + std::to_string(found->second);
        }
    }
    for (auto& child : node.children) {
        if (!child) {
            continue;
        }
        if (child->kind == AstKind::Identifier) {
            const auto found = values.find(child->text);
            if (found != values.end()) {
                child->kind = AstKind::IntegerLiteral;
                child->text = std::to_string(found->second);
            }
        }
        substitute_value_parameters(*child, values);
    }
}

}  // namespace

// A class member whose signature carries the pack parameter needs two things done
// together, and doing only one of them is worse than doing neither.
//
// The signature must take one parameter per element: `tuple(T first, Rest... rest)`
// otherwise has a single parameter for the whole pack, so `tuple<int, char, long>`
// cannot be called with three arguments at all.
//
// The arguments that forward the pack must be rewritten to match, because the
// expansion named the parameters `rest`, `rest1`, ...: `tail(rest...)` has to become
// `tail(rest)` at arity one and `tail()` at arity zero. Rewriting the signature
// alone leaves `rest...` naming a parameter that no longer exists, which is the
// `use of undeclared identifier 'rest'` that made an earlier attempt look like a
// missing language feature.
//
// The arity is keyed by the *class* template's parameter spelling, which is what the
// member's pack specifier carries (`Rest`), not the parameter's own name (`rest`).
void Sema::expand_member_packs(
    AstNode& specifier,
    const std::unordered_map<std::string, std::size_t>& arities) {
    for (auto& member : specifier.children) {
        if (!member || member->kind != AstKind::FunctionDefinition ||
            member->children.size() < 2 || !member->children[1]) {
            continue;
        }
        auto* function =
            const_cast<AstNode*>(find_function_declarator(*member->children[1]));
        if (function == nullptr) {
            continue;
        }
        auto pack_position = function->children.size();
        auto spelling = std::string{};
        for (std::size_t index = 0; index < function->children.size(); ++index) {
            auto* parameter = function->children[index].get();
            if (parameter == nullptr ||
                parameter->kind != AstKind::ParameterDeclaration ||
                std::find(parameter->labels.begin(), parameter->labels.end(), "pack") ==
                    parameter->labels.end()) {
                continue;
            }
            pack_position = index;
            if (!parameter->children.empty() && parameter->children[0]) {
                for (const auto& label : parameter->children[0]->labels) {
                    if (label != "const" && label != "volatile") {
                        spelling = label;
                    }
                }
            }
            break;
        }
        const auto arity = arities.find(spelling);
        if (pack_position == function->children.size() || spelling.empty() ||
            arity == arities.end()) {
            continue;
        }
        auto* parameter = function->children[pack_position].get();
        parameter->labels.erase(
            std::remove(parameter->labels.begin(), parameter->labels.end(), "pack"),
            parameter->labels.end());
        const auto pack_name = parameter->children.size() > 1 && parameter->children[1]
                                   ? declarator_name(*parameter->children[1])
                                   : std::string{};
        if (pack_name.empty()) {
            continue;
        }
        // The arguments that forward the pack, rewritten before the signature grows
        // so a failure here leaves the member untouched.
        const auto expand_arguments = [&](auto& self,
                                          std::vector<std::unique_ptr<AstNode>>& nodes)
            -> void {
            for (std::size_t index = 0; index < nodes.size();) {
                auto& node = nodes[index];
                if (!node) {
                    ++index;
                    continue;
                }
                if (node->kind == AstKind::Identifier && node->text == pack_name &&
                    std::find(node->labels.begin(), node->labels.end(),
                              "pack-expansion") != node->labels.end()) {
                    std::vector<std::unique_ptr<AstNode>> expanded;
                    for (std::size_t element = 0; element < arity->second; ++element) {
                        auto copy = std::make_unique<AstNode>();
                        copy->kind = AstKind::Identifier;
                        copy->location = node->location;
                        copy->text = element == 0 ? pack_name
                                                  : pack_name + std::to_string(element);
                        expanded.push_back(std::move(copy));
                    }
                    nodes.erase(nodes.begin() + static_cast<std::ptrdiff_t>(index));
                    nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(index),
                                 std::make_move_iterator(expanded.begin()),
                                 std::make_move_iterator(expanded.end()));
                    index += arity->second;
                    continue;
                }
                self(self, node->children);
                ++index;
            }
        };
        for (std::size_t index = 2; index < member->children.size(); ++index) {
            if (member->children[index]) {
                expand_arguments(expand_arguments, member->children[index]->children);
            }
        }
        // A pack that received nothing contributes no parameter at all.
        if (arity->second == 0) {
            function->children.erase(function->children.begin() +
                                     static_cast<std::ptrdiff_t>(pack_position));
            continue;
        }
        for (std::size_t copy = 1; copy < arity->second; ++copy) {
            auto duplicated = clone_ast(*parameter);
            if (duplicated->children.size() > 1 && duplicated->children[1]) {
                auto* declarator = const_cast<AstNode*>(duplicated->children[1].get());
                while (declarator != nullptr && declarator->kind != AstKind::Declarator) {
                    declarator = declarator->children.empty()
                                     ? nullptr
                                     : declarator->children.front().get();
                }
                if (declarator != nullptr) {
                    declarator->text = pack_name + std::to_string(copy);
                }
            }
            function->children.insert(function->children.begin() +
                                          static_cast<std::ptrdiff_t>(pack_position + copy),
                                      std::move(duplicated));
        }
    }
}

TypePtr Sema::instantiate_class_template(const std::string& tag,
                                         const std::vector<std::string>& arguments) {
    const auto pattern = templates_.find(tag);
    if (pattern == templates_.end() || !pattern->second.is_class ||
        !pattern->second.definition) {
        return nullptr;
    }
    // A registered partial specialization wins over the primary when its fixed
    // parameters fit the argument list: Tuple<T, Rest...> fixes one, so it takes
    // every arity of at least one and the primary keeps the empty case. That is the
    // whole ordering this slice supports -- argument count, not a partial order.
    // A specialization whose arguments spell a pattern (`atomic<T*>`) matches
    // structurally instead: its parameter binds to the pointer's pointee, not to
    // the whole pointer argument.
    const auto spelled_arguments_of = [](const TemplateInfo& info) {
        std::vector<std::string> spelled;
        if (!info.definition) {
            return spelled;
        }
        constexpr std::string_view prefix = "template-arg:";
        for (const auto& label : info.definition->labels) {
            if (label.rfind(prefix, 0) == 0) {
                spelled.push_back(label.substr(prefix.size()));
            }
        }
        if (spelled.empty() && !info.definition->children.empty() &&
            info.definition->children.front()) {
            for (const auto& label : info.definition->children.front()->labels) {
                if (label.rfind(prefix, 0) == 0) {
                    spelled.push_back(label.substr(prefix.size()));
                }
            }
        }
        return spelled;
    };
    const auto normalized_argument = [](std::string text) {
        std::string result;
        for (const char character : text) {
            if (character != ' ' && character != '\t') {
                result += character;
            }
        }
        return result;
    };
    const auto is_template_parameter = [](const std::vector<std::string>& parameters,
                                          const std::string& name) {
        return std::find(parameters.begin(), parameters.end(), name) != parameters.end();
    };
    // A full specialization matches by the types its arguments resolve to, so
    // `atomic<size_t>` reaches the `atomic<unsigned long>` specialization and
    // `atomic<long double>` matches a specialization written with the same two
    // words. Value arguments compare by their spelling.
    const auto same_specialization_argument = [&](const std::string& left,
                                                  const std::string& right) {
        if (left == right) {
            return true;
        }
        const auto left_type = template_argument_type(left);
        const auto right_type = template_argument_type(right);
        return left_type && right_type && same_declared_type(left_type, right_type);
    };
    const auto match_class_pattern = [&](const TemplateInfo& candidate,
                                         std::unordered_map<std::string, TypePtr>& found) {
        const auto spelled = spelled_arguments_of(candidate);
        if (spelled.empty() || spelled.size() != arguments.size()) {
            return false;
        }
        found.clear();
        for (std::size_t index = 0; index < spelled.size(); ++index) {
            const auto pattern = normalized_argument(spelled[index]);
            const auto argument_type = template_argument_type(arguments[index]);
            if (pattern.empty() || !argument_type) {
                return false;
            }
            std::size_t stars = 0;
            while (stars < pattern.size() &&
                   pattern[pattern.size() - 1 - stars] == '*') {
                ++stars;
            }
            if (stars > 0) {
                const auto name = pattern.substr(0, pattern.size() - stars);
                if (!is_template_parameter(candidate.parameters, name)) {
                    return false;
                }
                auto bound = argument_type;
                for (std::size_t level = 0; level < stars; ++level) {
                    if (!bound || bound->kind != TypeKind::Pointer || !bound->element) {
                        return false;
                    }
                    bound = bound->element;
                }
                if (const auto existing = found.find(name); existing != found.end()) {
                    if (!same_declared_type(existing->second, bound)) {
                        return false;
                    }
                } else {
                    found.emplace(name, bound);
                }
                continue;
            }
            if (is_template_parameter(candidate.parameters, pattern)) {
                if (const auto existing = found.find(pattern); existing != found.end()) {
                    if (!same_declared_type(existing->second, argument_type)) {
                        return false;
                    }
                } else {
                    found.emplace(pattern, argument_type);
                }
                continue;
            }
            const auto concrete = template_argument_type(pattern);
            if (!concrete || !same_declared_type(concrete, argument_type)) {
                return false;
            }
        }
        for (const auto& parameter : candidate.parameters) {
            if (candidate.value_parameters.count(parameter) != 0) {
                continue;
            }
            if (!found.contains(parameter)) {
                return false;
            }
        }
        return true;
    };
    const TemplateInfo* selected = &pattern->second;
    std::unordered_map<std::string, TypePtr> pattern_bindings;
    bool pattern_matched = false;
    if (const auto found = specializations_.find(tag);
        found != specializations_.end()) {
        for (const auto& candidate : found->second) {
            if (candidate.parameters.empty()) {
                const auto spelled = spelled_arguments_of(candidate);
                if (!spelled.empty() && spelled.size() == arguments.size()) {
                    bool same = true;
                    for (std::size_t index = 0; index < spelled.size(); ++index) {
                        if (!same_specialization_argument(spelled[index], arguments[index])) {
                            same = false;
                            break;
                        }
                    }
                    if (same) {
                        selected = &candidate;
                        break;
                    }
                }
                continue;
            }
            const auto pack =
                pack_parameter_index(candidate.parameters, candidate.definition);
            if (pack != candidate.parameters.size()) {
                // The pack absorbs whatever the fixed parameters leave, which may
                // be nothing: `Tup<char>` matches `Tup<T, Rest...>` with an empty
                // Rest, so arity equal to the fixed count belongs to the
                // specialization. Asking for one argument per pack instead gave
                // that arity to the primary, whose members differ -- which is why
                // `Tup<int, char>::tail` had no size.
                if (arguments.size() >= pack) {
                    selected = &candidate;
                    break;
                }
                continue;
            }
            // No pack: a plain parameter list matches by arity (a redundant
            // partial specialization), while spelled patterns match structurally.
            const auto spelled = spelled_arguments_of(candidate);
            bool plain_parameters = !spelled.empty();
            for (const auto& spelling : spelled) {
                if (!is_template_parameter(candidate.parameters,
                                           normalized_argument(spelling))) {
                    plain_parameters = false;
                    break;
                }
            }
            if (!plain_parameters) {
                std::unordered_map<std::string, TypePtr> matched;
                if (match_class_pattern(candidate, matched)) {
                    selected = &candidate;
                    pattern_bindings = std::move(matched);
                    pattern_matched = true;
                    break;
                }
                continue;
            }
            if (arguments.size() == candidate.parameters.size()) {
                selected = &candidate;
                break;
            }
        }
    }
    const TemplateInfo& pattern_info = *selected;
    const bool pattern_specialization = pattern_matched && !pattern_info.parameters.empty();
    std::unordered_map<std::string, TypePtr> bindings;
    std::unordered_map<std::string, long long> value_bindings;
    // A pack's arity, keyed by the pack's name, so the instance's signature can
    // take that many arguments and sizeof... can fold to it.
    std::unordered_map<std::string, std::size_t> pack_arities;
    // A pack parameter absorbs the tail of the argument list rather than matching
    // exactly one argument, which is what makes `Pack<int, char>` an instance
    // with arity 2 (ADR 0045). The parameter is identified by the label the parser
    // records on the pattern's specifier.
    const auto pack_index =
        pack_parameter_index(pattern_info.parameters, pattern_info.definition);
    if (pattern_specialization) {
        // The pattern already supplied every binding; the parameter count need
        // not equal the argument count because a pattern may fix a concrete type.
    } else if (!pattern_info.parameters.empty() &&
               pack_index == pattern_info.parameters.size()) {
        if (arguments.size() != pattern_info.parameters.size()) {
            return nullptr;
        }
    } else if (!pattern_info.parameters.empty() &&
               arguments.size() < pack_index) {
        // A pack may be empty, but the fixed parameters before it may not.
        return nullptr;
    }
    // The pack's arity is recorded before the arguments are walked, so a
    // zero-argument instance gets one: an empty pack is arity zero, and leaving it
    // unset made the instance tag say `unknown`, which is not a stable key -- the
    // same tag then described every empty instance, and a recursive record such as
    // tuple<> recursed forever looking for it.
    if (pack_index != pattern_info.parameters.size()) {
        pack_arities[pattern_info.parameters[pack_index]] =
            arguments.size() - pack_index;
    }
    // The instance's arguments in the order they were written, so a function
    // template whose signature names this class template can deduce its own
    // parameters from them. A value argument has no type and would misalign the
    // positions, so an instance built with one records nothing.
    std::vector<TypePtr> argument_types;
    bool has_value_argument = false;
    if (pattern_specialization) {
        // A pattern specialization's parameters were bound from the pattern
        // (`T*` binds T to the pointee), not positionally from the arguments.
        bindings = std::move(pattern_bindings);
        std::vector<TypePtr> resolved;
        bool all_types = true;
        for (const auto& argument : arguments) {
            auto type = template_argument_type(argument);
            if (!type) {
                all_types = false;
                break;
            }
            resolved.push_back(std::move(type));
        }
        if (all_types) {
            argument_types = std::move(resolved);
        }
    }
    // A specialization binds no parameters: it names its arguments in its specifier and
    // its body is used verbatim. This loop walks the arguments and indexes the parameter
    // list at the same position, so entering it with no parameters indexed
    // `parameters[0]` out of range and crashed the compiler.
    for (std::size_t index = 0;
         index < arguments.size() && !pattern_info.parameters.empty() &&
         !pattern_specialization;
         ++index) {
        if (pack_index != pattern_info.parameters.size() && index >= pack_index) {
            // Every remaining argument belongs to the pack. Each element is bound
            // under its own name so a body can refer to them without expanding the
            // pack.
            const auto pack_parameter = pattern_info.parameters[pack_index];
            const auto element = template_argument_type(arguments[index]);
            if (!element) {
                return nullptr;
            }
            argument_types.push_back(element);
            bindings.emplace(pack_parameter + std::to_string(index - pack_index),
                             element);
            if (index == pack_index) {
                bindings.emplace(pack_parameter, element);
            }
            continue;
        }
        const auto parameter = pattern_info.parameters[index];
        if (pattern_info.value_parameters.count(parameter) != 0) {
            long long value = 0;
            if (!parse_integer_text(arguments[index], value)) {
                return nullptr;
            }
            value_bindings.emplace(parameter, value);
            has_value_argument = true;
            continue;
        }
        const auto bound = template_argument_type(arguments[index]);
        if (!bound) {
            return nullptr;
        }
        argument_types.push_back(bound);
        if (const auto existing = bindings.find(parameter); existing != bindings.end()) {
            // A parameter can be deduced from more than one position; the two
            // types come from separate declarators, so compare structurally
            // rather than by TypePtr identity.
            if (!same_declared_type(existing->second, bound)) {
                return nullptr;
            }
        } else {
            bindings.emplace(parameter, bound);
        }
    }

    // A full specialization records no parameters, so the loop above records no
    // argument types either. Deduction from an instance such as atomic<bool>
    // needs them just like a primary instance does: recover the types from the
    // specialization's spelled arguments. Value and nested-template spellings
    // are left unrecorded rather than guessed.
    if (pattern_info.parameters.empty() && !arguments.empty()) {
        std::vector<TypePtr> spelled_types;
        bool all_types = true;
        for (const auto& argument : arguments) {
            long long numeric = 0;
            if (argument.empty() || parse_integer_text(argument, numeric) ||
                argument == "true" || argument == "false" || argument == "nullptr" ||
                argument.find('<') != std::string::npos ||
                argument.find('>') != std::string::npos ||
                argument.find(',') != std::string::npos ||
                argument.find('\'') != std::string::npos ||
                argument.find('"') != std::string::npos ||
                argument.find('.') != std::string::npos) {
                all_types = false;
                break;
            }
            auto type = template_argument_type(argument);
            if (!type) {
                all_types = false;
                break;
            }
            spelled_types.push_back(std::move(type));
        }
        if (all_types) {
            argument_types = std::move(spelled_types);
        }
    }

    // The cache is keyed by the instance's tag, not the spelled arguments: a
    // reference through a template parameter (Box<T>) and one through the
    // type (Box<int>) name the same instance.
    // The instance's tag names the types the arguments resolve to, so a
    // typedef spelling and the type it aliases share one instance
    // (`atomic<size_t>` and `atomic<unsigned long>`) and a multi-word
    // specialization (`atomic<long double>`) gets an assembler-safe tag.
    const auto specialization_argument_tag = [&](const std::string& argument) {
        if (const auto type = template_argument_type(argument)) {
            return template_type_tag(type);
        }
        std::string raw;
        for (const char character : argument) {
            raw += (std::isalnum(static_cast<unsigned char>(character)) ||
                    character == '_')
                       ? character
                       : '_';
        }
        return raw;
    };
    auto instance_tag =
        class_instance_tag(tag, pattern_info.parameters, bindings, value_bindings,
                          pack_arities);
    if ((pattern_info.parameters.empty() || pattern_specialization) &&
        !arguments.empty()) {
        instance_tag = tag;
        for (const auto& argument : arguments) {
            instance_tag += "__" + specialization_argument_tag(argument);
        }
    }
    if (!has_value_argument) {
        class_instance_arguments_.emplace(instance_tag, argument_types);
    }
    if (const auto cached = class_instances_.find(instance_tag);
        cached != class_instances_.end()) {
        if (cached->second) {
            return cached->second;
        }
        // The instance is being built and one of its members refers to it: the
        // tag already names the record, so a reference resolves to the
        // incomplete type instead of starting a second instantiation.
        return type_named(instance_tag);
    }
    // The null entry marks the instance as in progress for that self-reference.
    class_instances_.emplace(instance_tag, nullptr);
    auto clone = clone_ast(*pattern_info.definition);
    clone->text = instance_tag;
    // Code generation collects a class's methods from its declaration
    // specifiers, so the instantiation is kept in a holder of that shape.
    // A value parameter becomes a literal in the instance, so its array bounds
    // and expressions are ordinary integer constants (ADR 0033).
    substitute_value_parameters(*clone, value_bindings);
    // The injected class name inside the pattern means the instance.
    for (auto& member : clone->children) {
        if (member) {
            rewrite_instance_tag(*member, tag, instance_tag);
        }
    }

    // A constructor or destructor is recognised by its class's name, so the
    // instance's members must carry the instance's tag (ADR 0032).
    for (auto& member : clone->children) {
        if (!member || (member->kind != AstKind::FunctionDefinition &&
                        member->kind != AstKind::MemberDeclaration) ||
            member->children.size() < 2 || !member->children[1]) {
            continue;
        }
        auto* named = const_cast<AstNode*>(
            function_name_declarator(*member->children[1]));
        if (!named) {
            continue;
        }
        if (named->text == tag) {
            named->text = instance_tag;
        } else if (named->text == "~" + tag) {
            named->text = "~" + instance_tag;
        } else if (named->text.rfind("operator ", 0) == 0) {
            // A conversion operator names its target through a parameter
            // (`operator T`); give the instance the concrete spelling so code
            // generation can recover the target type from the name.
            std::string rewritten = "operator";
            std::string current;
            const auto tokens = named->text.substr(9);
            for (std::size_t index = 0; index <= tokens.size(); ++index) {
                const char character = index < tokens.size() ? tokens[index] : ' ';
                if (character == ' ' || character == '\t') {
                    if (!current.empty()) {
                        const auto binding = bindings.find(current);
                        rewritten += " " +
                                     (binding != bindings.end() && binding->second
                                          ? template_type_spelling(binding->second)
                                          : current);
                        current.clear();
                    }
                    continue;
                }
                current += character;
            }
            named->text = rewritten;
        }
    }
    // A member whose signature carries the pack takes one parameter per element, and
    // the arguments that forward the pack are rewritten to match.
    expand_member_packs(*clone, pack_arities);
    auto holder = make_ast(AstKind::DeclSpecifiers, clone->location);
    auto* specifier = clone.get();
    holder->children.push_back(std::move(clone));
    clone = std::move(holder);
    clone->labels.erase(
        std::remove_if(clone->labels.begin(), clone->labels.end(),
                       [](const std::string& label) {
                           return label.rfind("template-param:", 0) == 0 ||
                                  label.rfind("template-value-param:", 0) == 0 ||
                                  label.rfind("template-pack-param:", 0) == 0;
                       }),
        clone->labels.end());

    // The instance is analysed at file scope with only its own bindings active,
    // so the pattern's own names cannot leak into it and vice versa.
    auto saved_scopes = std::move(scopes_);
    scopes_.clear();
    scopes_.push_back(std::move(saved_scopes.front()));
    // A nested instantiation replaces both maps for its own analysis, and building
    // one record can instantiate another -- a `tail` member names a shorter tuple.
    // The enclosing instance's maps are restored afterwards so the rest of this
    // record is still analysed with its own bindings; clearing them instead left a
    // later member, or a member body, resolving `T` to its `int` stub.
    auto saved_bindings = std::move(template_bindings_);
    auto saved_pack_arities = std::move(template_pack_arities_);
    template_bindings_ = bindings;
    // sizeof...(pack) in a member body reads this map, so it must be live for the
    // duration of the instance's analysis (ADR 0045).
    template_pack_arities_ = pack_arities;
    auto type = record_type(*specifier, false);
    template_pack_arities_ = std::move(saved_pack_arities);
    template_bindings_ = std::move(saved_bindings);
    saved_scopes.front() = std::move(scopes_.front());
    scopes_ = std::move(saved_scopes);
    class_instantiations_.push_back(clone.get());
    class_instantiation_storage_.push_back(std::move(clone));
    if (type) {
        class_instances_.emplace(instance_tag, type);
    }
    return type;
}
std::vector<std::string> Sema::expand_template_arguments(
    const std::vector<std::string>& arguments) const {
    std::vector<std::string> expanded;
    for (const auto& argument : arguments) {
        constexpr std::string_view ellipsis = "...";
        if (argument.size() <= ellipsis.size() ||
            argument.compare(argument.size() - ellipsis.size(), ellipsis.size(),
                             ellipsis) != 0) {
            expanded.push_back(argument);
            continue;
        }
        const auto pack = argument.substr(0, argument.size() - ellipsis.size());
        const auto arity = template_pack_arities_.find(pack);
        if (arity == template_pack_arities_.end()) {
            expanded.push_back(argument);
            continue;
        }
        for (std::size_t index = 0; index < arity->second; ++index) {
            expanded.push_back(pack + std::to_string(index));
        }
    }
    return expanded;
}

bool Sema::deduce_class_template_arguments(
    const AstNode& specifier, const TypePtr& argument,
    const std::vector<std::string>& parameters,
    std::unordered_map<std::string, TypePtr>& bindings,
    std::unordered_map<std::string, std::size_t>& pack_arities) const {
    // The specifier's arguments, in the order they were written: `Tup<T, Rest...>`
    // spells two.
    std::vector<std::string> spelled;
    for (const auto& label : specifier.labels) {
        constexpr std::string_view prefix = "template-arg:";
        if (label.rfind(prefix, 0) == 0) {
            spelled.push_back(label.substr(prefix.size()));
        }
    }
    if (spelled.empty()) {
        return false;
    }
    // Every spelling must name a parameter of the function template. A concrete
    // type in the list (`Tup<int, Rest...>`) would have to be matched against the
    // instance's argument structurally, which this slice does not do; falling back
    // leaves the call behaving exactly as it did before this path existed.
    const auto names_parameter = [&](const std::string& name) {
        return std::find(parameters.begin(), parameters.end(), name) !=
               parameters.end();
    };
    for (const auto& spelling : spelled) {
        const auto pack = spelling.size() > 3 &&
                          spelling.compare(spelling.size() - 3, 3, "...") == 0;
        const auto name =
            pack ? spelling.substr(0, spelling.size() - 3) : spelling;
        if (!names_parameter(name)) {
            return false;
        }
    }
    // The record the argument names, unwrapped from a pointer, an array or a
    // reference. A reference parameter's argument arrives as the record itself,
    // which is why the pointer forms are only the first case here.
    auto type = argument;
    while (type && (type->kind == TypeKind::Pointer || type->kind == TypeKind::Array) &&
           type->element) {
        type = type->element;
    }
    if (!type || type->kind != TypeKind::Record || !type->record) {
        return false;
    }
    const auto supplied = class_instance_arguments_.find(type->record->tag);
    // The argument's record can be the class template's own pattern, which `tuple<>` is
    // and which the instance table does not hold because a pattern is not an instance.
    // The parameter's specifier names the template among its labels -- not in its text,
    // which is empty -- so matching a label against the record's tag identifies it. Every
    // spelling is already known to name a parameter of this template, and each is a pack,
    // so the pattern stands for the instance with no arguments.
    const bool pattern_as_empty_instance =
        supplied == class_instance_arguments_.end() &&
        class_instances_.find(type->record->tag) == class_instances_.end() &&
        std::any_of(specifier.labels.begin(), specifier.labels.end(),
                    [&](const std::string& label) {
                        return label == type->record->tag;
                    }) &&
        std::all_of(spelled.begin(), spelled.end(), [](const std::string& spelling) {
            return spelling.size() > 3 &&
                   spelling.compare(spelling.size() - 3, 3, "...") == 0;
        });
    if (supplied == class_instance_arguments_.end() && !pattern_as_empty_instance) {
        return false;
    }
    static const std::vector<TypePtr> no_arguments;
    const auto& arguments =
        pattern_as_empty_instance ? no_arguments : supplied->second;
    std::size_t position = 0;
    for (const auto& spelling : spelled) {
        const auto pack = spelling.size() > 3 &&
                          spelling.compare(spelling.size() - 3, 3, "...") == 0;
        if (pack) {
            // The pack takes every argument the fixed spellings before it did not,
            // including none at all. Each element is bound under the name a class
            // instance uses for it, which is the name a template-id in the body
            // expands to (Rest0, Rest1, ...).
            const auto name = spelling.substr(0, spelling.size() - 3);
            for (std::size_t index = position; index < arguments.size(); ++index) {
                bindings[name + std::to_string(index - position)] = arguments[index];
            }
            if (position < arguments.size()) {
                bindings[name] = arguments[position];
            }
            pack_arities[name] = arguments.size() - position;
            position = arguments.size();
            continue;
        }
        if (position >= arguments.size()) {
            return false;
        }
        bindings[spelling] = arguments[position];
        ++position;
    }
    return true;
}

TypePtr Sema::template_argument_type(const std::string& spelling) const {
    // A pack expansion reaches this point only when there was no instance pack to
    // expand it: a member written `Tup<Rest...>` is expanded into the pack's element
    // names before its arguments are resolved. Answering with the `int` stub instead
    // made the member's type the enclosing instance's first argument, and inside a
    // recursive template that names the record being built.
    if (spelling.find("...") != std::string::npos) {
        return nullptr;
    }
    // The parser records a template argument as the spellings of its tokens joined
    // by spaces, so `Box<int*>` reaches here as `int *`. Split the pointer,
    // reference and qualifier tokens out before handing the base spelling to
    // `type_from_specifiers`; otherwise the `*` was dropped into a specifier label
    // and every `Box<int*>` instance was really `Box<int>`.
    std::vector<std::string> tokens;
    std::string word;
    const auto flush = [&]() {
        if (!word.empty()) {
            tokens.push_back(word);
            word.clear();
        }
    };
    for (std::size_t index = 0; index < spelling.size(); ++index) {
        const char character = spelling[index];
        if (character == ' ' || character == '\t') {
            flush();
            continue;
        }
        if (character == '*' || character == '&') {
            flush();
            if (character == '&' && index + 1 < spelling.size() &&
                spelling[index + 1] == '&') {
                tokens.emplace_back("&&");
                ++index;
            } else {
                tokens.emplace_back(1, character);
            }
            continue;
        }
        word += character;
    }
    flush();
    if (tokens.empty()) {
        return nullptr;
    }
    std::vector<std::string> base_tokens;
    std::size_t position = 0;
    while (position < tokens.size() && tokens[position] != "*" && tokens[position] != "&" &&
           tokens[position] != "&&") {
        base_tokens.push_back(tokens[position]);
        ++position;
    }
    if (base_tokens.empty()) {
        return nullptr;
    }
    auto specifiers = make_ast(AstKind::DeclSpecifiers, SourceLocation{});
    specifiers->labels = std::move(base_tokens);
    auto type = const_cast<Sema*>(this)->type_from_specifiers(*specifiers);
    if (!type) {
        return nullptr;
    }
    for (; position < tokens.size(); ++position) {
        const auto& token = tokens[position];
        if (token == "*") {
            type = pointer_to(std::move(type));
        } else if (token == "&" || token == "&&") {
            auto reference = std::make_shared<Type>(*pointer_to(std::move(type)));
            reference->is_reference = true;
            reference->is_rvalue_reference = token == "&&";
            type = std::move(reference);
        } else if (token == "const" || token == "volatile") {
            type = qualify(type, token == "const", token == "volatile");
        } else {
            return nullptr;
        }
    }
    return type;
}

TypePtr Sema::type_from_class_spelling(std::string_view spelling) {
    if (auto* tag = lookup_tag(spelling); tag && tag->type) {
        return tag->type;
    }
    if (auto* symbol = lookup_ordinary(spelling); symbol && symbol->type) {
        return symbol->type;
    }
    const auto open = spelling.find('<');
    const auto close = spelling.rfind('>');
    if (open == std::string_view::npos || close == std::string_view::npos ||
        close <= open) {
        return nullptr;
    }
    std::string pattern(spelling.substr(0, open));
    if (const auto separator = pattern.rfind("::");
        separator != std::string::npos) {
        pattern = pattern.substr(separator + 2);
    }
    while (!pattern.empty() &&
           (pattern.back() == ' ' || pattern.back() == '\t')) {
        pattern.pop_back();
    }
    std::vector<std::string> arguments;
    int depth = 0;
    std::string current;
    for (const char character : spelling.substr(open + 1, close - open - 1)) {
        if (character == '<') {
            ++depth;
        } else if (character == '>') {
            --depth;
        } else if (character == ',' && depth == 0) {
            arguments.push_back(current);
            current.clear();
            continue;
        }
        current += character;
    }
    arguments.push_back(current);
    for (auto& argument : arguments) {
        const auto first = argument.find_first_not_of(" \t");
        const auto last = argument.find_last_not_of(" \t");
        argument = first == std::string::npos
                       ? std::string{}
                       : argument.substr(first, last - first + 1);
    }
    return instantiate_class_template(pattern, arguments);
}

TypePtr Sema::type_of_name(const AstNode& node) {
    // A name node that carries `template-arg:` labels names a template-id, as a
    // constructor call `Box<T>(value)` does. Resolving it by spelling would answer
    // with the unparameterised record, so the instantiation is asked instead --
    // the same call `type_from_specifiers` makes when the specifier carries the
    // labels. Without this the instance's body is emitted against the pattern.
    std::vector<std::string> arguments;
    const std::string prefix = "template-arg:";
    for (const auto& label : node.labels) {
        if (label.rfind(prefix, 0) == 0) {
            arguments.push_back(label.substr(prefix.size()));
        }
    }
    if (arguments.empty()) {
        return type_named(node.text);
    }
    arguments = expand_template_arguments(arguments);
    // The pattern is registered under the unqualified name, so a qualified template-id
    // must be instantiated by its last component. Passing the qualified spelling found
    // no pattern, fell back to the unparameterised record below, and code generation
    // then emitted the pattern's constructor for `std::tuple<int, int>(3, 4)`.
    std::string pattern_name = node.text;
    if (const auto separator = pattern_name.rfind("::");
        separator != std::string::npos) {
        pattern_name = pattern_name.substr(separator + 2);
    }
    if (const auto instance = instantiate_class_template(pattern_name, arguments)) {
        return instance;
    }
    return type_named(node.text);
}

namespace {

// Rewrites a fold node in place into a left-associative chain over the pack's
// expanded parameters: `(v + ...)` with three elements becomes (v + v1) + v2.
// The parameters are named `v`, `v1`, ... by the signature expansion, which is
// why the arity is needed here rather than only in Sema's fold for sizeof....
void fold_over_pack(AstNode& node, const std::string& name, std::size_t arity,
                    const std::string& operation) {
    const auto element = [&](std::size_t index) {
        auto identifier = std::make_unique<AstNode>();
        identifier->kind = AstKind::Identifier;
        identifier->location = node.location;
        identifier->text =
            index == 0 ? name : name + std::to_string(index);
        return identifier;
    };
    const auto has_label = [&](std::string_view label) {
        return std::find(node.labels.begin(), node.labels.end(), label) !=
               node.labels.end();
    };
    const bool binary = has_label("binary-fold");
    const bool left_unary = has_label("left-fold");
    const bool pack_on_right =
        binary && node.children.size() > 1 && node.children[1] &&
        node.children[1]->text == name;
    const bool pack_on_left =
        binary && !node.children.empty() && node.children[0] &&
        node.children[0]->text == name;
    std::unique_ptr<AstNode> init;
    if (pack_on_right) {
        init = std::move(node.children[0]);
    } else if (pack_on_left) {
        init = std::move(node.children[1]);
    }
    const auto combine = [&](std::unique_ptr<AstNode> left,
                             std::unique_ptr<AstNode> right) {
        auto combined = std::make_unique<AstNode>();
        combined->kind = AstKind::BinaryExpression;
        combined->location = node.location;
        combined->text = operation;
        combined->children.push_back(std::move(left));
        combined->children.push_back(std::move(right));
        return combined;
    };
    const auto identity = [&]() {
        auto value = std::make_unique<AstNode>();
        value->kind = AstKind::IntegerLiteral;
        value->location = node.location;
        value->text =
            operation == "*" || operation == "&&" || operation == "&" ? "1" : "0";
        return value;
    };
    std::unique_ptr<AstNode> result;
    if (binary) {
        // Binary left fold `(init op ... op pack)` is left-associative;
        // binary right fold `(pack op ... op init)` is right-associative.
        result = std::move(init);
        if (pack_on_right) {
            for (std::size_t index = 0; index < arity; ++index) {
                result = combine(std::move(result), element(index));
            }
        } else if (pack_on_left) {
            for (std::size_t index = arity; index-- > 0;) {
                result = combine(element(index), std::move(result));
            }
        }
    } else if (left_unary) {
        if (arity == 0) {
            result = identity();
        } else {
            result = element(0);
            for (std::size_t index = 1; index < arity; ++index) {
                result = combine(std::move(result), element(index));
            }
        }
    } else {
        // Unary right fold `(pack op ...)` is right-associative.
        if (arity == 0) {
            result = identity();
        } else {
            result = element(arity - 1);
            for (std::size_t index = arity - 1; index-- > 0;) {
                result = combine(element(index), std::move(result));
            }
        }
    }
    node.labels.clear();
    node.kind = result->kind;
    node.text = result->text;
    node.location = result->location;
    node.children = std::move(result->children);
}

}  // namespace
std::string Sema::instantiate_template_call(
    const AstNode& callee, const std::vector<std::string>& explicit_arguments,
    const std::vector<TypePtr>& arguments) {
    // Templates are registered under the name their declaration spells, so a
    // call through a namespace — `std::make_unique(...)` — has to fall back to the
    // unqualified tail. Without that, a template in a namespace is never found and
    // the call targets a symbol nothing defines.
    auto pattern = templates_.find(callee.text);
    if (pattern == templates_.end()) {
        const auto separator = callee.text.rfind("::");
        if (separator != std::string::npos) {
            pattern = templates_.find(callee.text.substr(separator + 2));
        }
    }
    if (pattern == templates_.end() || !pattern->second.definition ||
        pattern->second.definition->children.size() < 2 ||
        !pattern->second.definition->children[1]) {
        return {};
    }
    // The parameters hang off the FunctionDeclarator, which may sit under a
    // PointerDeclarator when the return type has indirection: `T* construct(...)`
    // nests the function declarator one level down, and reading the outer node's
    // children yields the function declarator itself rather than the parameters.
    // That made the deduction loop see a single non-parameter child, so a pack in
    // such a signature was never considered and its type stayed unbound.
    const auto* pattern_function =
        find_function_declarator(*pattern->second.definition->children[1]);
    const auto& parameters =
        pattern_function ? pattern_function->children
                         : pattern->second.definition->children[1]->children;
    std::unordered_map<std::string, TypePtr> bindings;
    std::unordered_map<std::string, long long> value_bindings;
    // A value parameter is not reached by the positional deduction loop below, which
    // returns early on a parameter whose type is a template-id. Deduce it here instead,
    // from the argument whose parameter type names it: for `int f(Fixed<N>&)` called with
    // `Fixed<2>`, the argument's type records the instance tag `Fixed__2`, so the value is
    // the integer after the pattern's name. The parameter list carries the function's own
    // name at index 0, so the parameter at position p takes argument p - 1.
    for (std::size_t index = 0; index < pattern->second.parameters.size(); ++index) {
        const auto& name = pattern->second.parameters[index];
        if (pattern->second.value_parameters.count(name) == 0) {
            continue;
        }
        if (index < explicit_arguments.size()) {
            continue;
        }
        for (std::size_t position = 1; position < parameters.size(); ++position) {
            const AstNode* specifier =
                parameters[position] && !parameters[position]->children.empty()
                    ? parameters[position]->children[0].get()
                    : nullptr;
            if (specifier == nullptr) {
                continue;
            }
            std::string pattern_name;
            bool names_this_parameter = false;
            // `<string_view>` is included; `<cstring>` is not, and relying on a transitive
            // include here broke the GCC and Clang builds while MSVC compiled.
            constexpr std::string_view template_arg_label{"template-arg:"};
            for (const auto& label : specifier->labels) {
                if (label == "template-id") {
                    continue;
                }
                if (label.rfind(template_arg_label, 0) == 0) {
                    if (label.substr(template_arg_label.size()) == name) {
                        names_this_parameter = true;
                    }
                    continue;
                }
                if (pattern_name.empty()) {
                    pattern_name = label;
                }
            }
            if (!names_this_parameter || pattern_name.empty()) {
                continue;
            }
            const auto argument_index = position - 1;
            if (argument_index >= arguments.size() || !arguments[argument_index]) {
                continue;
            }
            const auto& argument = arguments[argument_index];
            std::shared_ptr<RecordInfo> record;
            if (argument->record) {
                record = argument->record;
            } else if (argument->element && argument->element->record) {
                record = argument->element->record;
            }
            if (!record) {
                continue;
            }
            const std::string prefix = pattern_name + "__";
            if (record->tag.rfind(prefix, 0) != 0) {
                continue;
            }
            const auto digits = record->tag.substr(prefix.size());
            if (digits.empty() ||
                digits.find_first_not_of("0123456789") != std::string::npos) {
                continue;
            }
            try {
                value_bindings.emplace(name, std::stoll(digits));
            } catch (const std::exception&) {
                error(callee.location,
                      "value template parameter '" + name + "' is out of range");
                return {};
            }
            break;
        }
        if (value_bindings.count(name) == 0) {
            error(callee.location,
                  "cannot deduce the value template parameter '" + name +
                      "'; write it explicitly");
            return {};
        }
    }
    // A pack's arity, keyed by the pack's name, so the instance's signature can
    // take that many arguments and sizeof... can fold to it.
    std::unordered_map<std::string, std::size_t> pack_arities;
    // An explicit argument list overrides deduction: parameter i is bound to
    // the spelled type, and only the rest are deduced from the call.
    std::unordered_set<std::string> explicit_bound;
    for (std::size_t index = 0;
         index < explicit_arguments.size() &&
         index < pattern->second.parameters.size();
         ++index) {
        const auto& parameter_name = pattern->second.parameters[index];
        if (pattern->second.value_parameters.count(parameter_name) != 0) {
            // A number, not a type: constant<3> binds N to 3 and the body is
            // emitted with the literal in place (ADR 0033).
            const auto& spelled = explicit_arguments[index];
            if (spelled.empty() ||
                spelled.find_first_not_of("0123456789") != std::string::npos) {
                return {};
            }
            try {
                value_bindings.emplace(parameter_name, std::stoll(spelled));
            } catch (const std::exception&) {
                error(callee.location,
                      "value template argument for '" + parameter_name +
                          "' is out of range");
                return {};
            }
            continue;
        }
        const auto bound = template_argument_type(explicit_arguments[index]);
        if (!bound) {
            return {};
        }
        bindings.emplace(parameter_name, bound);
        explicit_bound.insert(parameter_name);
    }
    std::size_t argument_index = 0;
    for (std::size_t index = 1; index < parameters.size(); ++index) {
        const auto* parameter = parameters[index].get();
        if (!parameter || parameter->kind != AstKind::ParameterDeclaration ||
            parameter->children.size() < 2 || !parameter->children[0]) {
            continue;
        }
        // A pack is considered even when no argument is left: that is the
        // zero-arity instance, not a missing argument.
        const bool pack_head =
            std::find(parameter->labels.begin(), parameter->labels.end(), "pack") !=
            parameter->labels.end();
        if (!pack_head && argument_index >= arguments.size()) {
            continue;
        }
        const auto& labels = parameter->children[0]->labels;
        const auto template_parameter =
            std::find_if(labels.begin(), labels.end(), [&](const std::string& label) {
                return std::find(pattern->second.parameters.begin(),
                                 pattern->second.parameters.end(),
                                 label) != pattern->second.parameters.end();
            });
        if (template_parameter == labels.end()) {
            // A parameter whose type is a class template-id spells its arguments as
            // labels rather than naming a template parameter directly, so the search
            // above finds nothing: `arity_of(Tup<T, Rest...>&)`. Deduce from the
            // instance's recorded argument list. An explicitly spelled argument is
            // left alone: binding it here as well would silently overrule the caller.
            const bool explicitly_spelled =
                std::any_of(labels.begin(), labels.end(), [&](const std::string& label) {
                    constexpr std::string_view prefix = "template-arg:";
                    return label.rfind(prefix, 0) == 0 &&
                           explicit_bound.count(label.substr(prefix.size())) != 0;
                });
            if (!explicitly_spelled &&
                deduce_class_template_arguments(*parameter->children[0],
                                                arguments[argument_index],
                                                pattern->second.parameters, bindings,
                                                pack_arities)) {
                argument_index++;
                continue;
            }
            argument_index++;
            continue;
        }
        if (explicit_bound.count(*template_parameter) != 0) {
            argument_index++;
            continue;
        }
        const bool is_pack = pack_head;
        if (is_pack) {
            // Every remaining argument belongs to the pack. Its arity becomes part
            // of the instance, and the element type is the arguments' shared one:
            // a pack of mixed types needs a per-position binding this does not
            // have, so it is refused rather than mistyped.
            // A pack that received no argument is still a pack: its arity is
            // zero, which the signature expansion removes entirely. Returning
            // here would leave the call targeting the pattern.
            if (argument_index >= arguments.size()) {
                pack_arities.emplace(*template_parameter, std::size_t{0});
                if (parameter->children.size() > 1 && parameter->children[1]) {
                    const auto empty_name =
                        declarator_name(*parameter->children[1]);
                    if (!empty_name.empty()) {
                        pack_arities.emplace(empty_name, std::size_t{0});
                    }
                }
                break;
            }
            if (!arguments[argument_index]) {
                return {};
            }
            const auto element = arguments[argument_index];
            // Type pointers are not shared between two occurrences of int, so
            // the comparison is structural: kind, signedness, and the element for
            // the kinds that carry one.
            const auto same_shape = [](const TypePtr& left, const TypePtr& right,
                                     const auto& self) -> bool {
                if (!left || !right) {
                    return left == right;
                }
                if (left->kind != right->kind ||
                    left->is_unsigned != right->is_unsigned) {
                    return false;
                }
                if (left->kind == TypeKind::Pointer ||
                    left->kind == TypeKind::Array) {
                    return self(left->element, right->element, self);
                }
                if (left->kind == TypeKind::Record) {
                    return left->record && right->record &&
                           left->record->tag == right->record->tag;
                }
                return true;
            };
            // A pack whose elements differ is allowed: the instance name carries each
            // element's type, so `{int, int}` and `{int, char}` are two instances rather
            // than one. Before that, enabling this made the second call site store a
            // `tuple<int, int>` into a `tuple<int, char>`, so the refusal was right until
            // the name distinguished them.
            (void)same_shape;
            bindings.emplace(*template_parameter, element);
            const auto arity = arguments.size() - argument_index;
            pack_arities.emplace(*template_parameter, arity);
            for (std::size_t position = 0; position < arity; ++position) {
                bindings.emplace(*template_parameter + std::to_string(position),
                                 arguments[argument_index + position]);
            }
            if (parameter->children.size() > 1 && parameter->children[1]) {
                const auto parameter_name = declarator_name(*parameter->children[1]);
                if (!parameter_name.empty()) {
                    pack_arities.emplace(parameter_name, arity);
                }
            }
            argument_index = arguments.size();
            break;
        }
        TypePtr bound = arguments[argument_index];
        if (!bound) {
            return {};
        }
        if (declarator_has_indirection(*parameter->children[1])) {
            // `T*` and `T&` deduce from a pointer, a reference, or an array
            // that decays to a pointer; a value argument cannot deduce either.
            if (bound->kind == TypeKind::Array && bound->element) {
                bound = bound->element;
            } else if (bound->kind == TypeKind::Pointer && bound->element) {
                bound = bound->element;
            } else {
                return {};
            }
        }
        // A by-value `const T` still deduces T without the qualifier. The same
        // parameter deduced from two positions can arrive as two separately
        // built Type objects, so compare them structurally.
        const auto existing = bindings.find(*template_parameter);
        if (existing != bindings.end()) {
            if (!same_declared_type(existing->second, bound)) {
                return {};
            }
        } else {
            bindings.emplace(*template_parameter, bound);
        }
        argument_index++;
    }
    if (bindings.empty() && value_bindings.empty() && pack_arities.empty()) {
        return {};
    }
    // A value parameter is not deduced from an argument's type, so a call that
    // omits it cannot pick an instance. Say so at the call rather than leaving a
    // symbol nothing defines.
    for (const auto& name : pattern->second.value_parameters) {
        if (value_bindings.count(name) == 0) {
            error(callee.location,
                  "cannot deduce the value template parameter '" + name +
                      "'; write it explicitly");
            return {};
        }
    }
    // The parser instantiates the all-int case as the definition itself, so a
    // call that deduces only `int` needs no clone.
    // The all-int shortcut assumes the pattern itself is the int instance. A
    // value parameter makes the pattern uncallable, so there is nothing to
    // reuse and the instance must be built.
    if (value_bindings.empty() && pack_arities.empty() &&
        bindings.size() == 1 &&
        bindings.begin()->second->kind == TypeKind::Int &&
        !bindings.begin()->second->is_unsigned) {
        return {};
    }
    std::string mangled = pattern->second.name;
    for (const auto& name : pattern->second.parameters) {
        // A pack contributes every element's type and its arity, and nothing else. Its
        // own binding is the first element, so appending that as well produced
        // `tuple_head__int__uchar__uchar__1` for a one-element pack: the accessor was
        // instantiated under a name its call sites never asked for. The separator is
        // emitted per piece here rather than once up front, because a pack emits none of
        // its own.
        if (const auto arity = pack_arities.find(name); arity != pack_arities.end()) {
            for (std::size_t index = 0; index < arity->second; ++index) {
                const auto element = bindings.find(name + std::to_string(index));
                mangled += "__";
                mangled += element == bindings.end()
                               ? "unknown"
                               : template_type_tag(element->second);
            }
            mangled += "__" + std::to_string(arity->second);
            continue;
        }
        mangled += "__";
        const auto value_binding = value_bindings.find(name);
        if (value_binding != value_bindings.end()) {
            mangled += std::to_string(value_binding->second);
            continue;
        }
        const auto binding = bindings.find(name);
        mangled += binding == bindings.end() ? "unknown"
                                             : template_type_tag(binding->second);
    }
    if (instantiated_names_.count(mangled) != 0) {
        return mangled;
    }

    auto clone = clone_ast(*pattern->second.definition);
    clone->labels.erase(
        std::remove_if(clone->labels.begin(), clone->labels.end(),
                       [](const std::string& label) {
                           return label.rfind("template-param:", 0) == 0 ||
                                  label.rfind("template-value-param:", 0) == 0 ||
                                  label.rfind("template-pack-param:", 0) == 0;
                       }),
        clone->labels.end());
    if (auto* named = const_cast<AstNode*>(function_name_declarator(*clone->children[1]))) {
        named->text = mangled;
    }
    clone->text = mangled;

    // A pack parameter becomes one parameter per argument, so the instance takes
    // exactly the arguments the call passes. Each copy keeps the pack's name,
    // which is what sizeof...(name) folded against above.
    if (!pack_arities.empty()) {
        auto* function =
            const_cast<AstNode*>(find_function_declarator(*clone->children[1]));
        if (function != nullptr) {
            for (std::size_t index = 0; index < function->children.size();
                 ++index) {
                auto* parameter = function->children[index].get();
                if (parameter == nullptr ||
                    parameter->kind != AstKind::ParameterDeclaration ||
                    std::find(parameter->labels.begin(), parameter->labels.end(),
                              "pack") == parameter->labels.end()) {
                    continue;
                }
                parameter->labels.erase(
                    std::remove(parameter->labels.begin(), parameter->labels.end(),
                                  "pack"),
                    parameter->labels.end());
                const auto arity = pack_arities.begin()->second;
                // A pack that received no arguments contributes no parameter at
                // all, so it is removed rather than kept.
                if (arity == 0) {
                    function->children.erase(function->children.begin() +
                                             static_cast<std::ptrdiff_t>(index));
                    break;
                }
                const auto pack_name = parameter->children.size() > 1 &&
                                               parameter->children[1]
                                           ? declarator_name(*parameter->children[1])
                                           : std::string{};
                // The pack's template parameter, so a duplicate's type can name its own
                // element rather than the head's. Without this every expanded parameter
                // took the head's type: `make_tuple('a', 1000)` narrowed the int to a char
                // and returned a truncated value. The parameter carries no labels of its
                // own; its type is the specifier in children[0].
                std::string pack_template_parameter;
                if (!parameter->children.empty() && parameter->children[0]) {
                    for (const auto& label : parameter->children[0]->labels) {
                        if (std::find(pattern->second.parameters.begin(),
                                      pattern->second.parameters.end(),
                                      label) != pattern->second.parameters.end()) {
                            pack_template_parameter = label;
                            break;
                        }
                    }
                }
                for (std::size_t copy = 1; copy < arity; ++copy) {
                    auto duplicated = clone_ast(*parameter);
                    if (!pack_template_parameter.empty() && !duplicated->children.empty() &&
                        duplicated->children[0]) {
                        for (auto& label : duplicated->children[0]->labels) {
                            if (label == pack_template_parameter) {
                                label = pack_template_parameter + std::to_string(copy);
                            }
                        }
                    }
                    if (!pack_name.empty() && duplicated->children.size() > 1 &&
                        duplicated->children[1]) {
                        auto* declarator =
                            const_cast<AstNode*>(duplicated->children[1].get());
                        while (declarator != nullptr &&
                               declarator->kind != AstKind::Declarator) {
                            declarator = declarator->children.empty()
                                             ? nullptr
                                             : declarator->children.front().get();
                        }
                        if (declarator != nullptr) {
                            declarator->text = pack_name + std::to_string(copy);
                        }
                    }
                    // Each duplicate goes after the previous one. Inserting every copy at
                    // `index + 1` pushed the earlier ones right, so a three-element pack
                    // arrived as `values, values2, values1` and the instance read its
                    // second element from the third argument.
                    function->children.insert(function->children.begin() +
                                                  static_cast<std::ptrdiff_t>(index + copy),
                                              std::move(duplicated));
                }
                break;
            }
        }
    }

    // A fold over the pack becomes a chain over the expanded parameters, which
    // exist only after the signature expansion above. The pack is named by the
    // function parameter, so the entry keyed by a template parameter is skipped.
    if (!pack_arities.empty()) {
        auto pack_name = std::string{};
        auto pack_arity = std::size_t{0};
        for (const auto& entry : pack_arities) {
            if (std::find(pattern->second.parameters.begin(),
                          pattern->second.parameters.end(),
                          entry.first) == pattern->second.parameters.end()) {
                pack_name = entry.first;
                pack_arity = entry.second;
            }
        }
        if (!pack_name.empty()) {
            const auto rewrite = [](AstNode& node, const std::string& name,
                                    std::size_t arity,
                                    const auto& self) -> void {
                if (node.kind == AstKind::FoldExpression && !node.children.empty()) {
                    const bool binary =
                        std::find(node.labels.begin(), node.labels.end(),
                                  "binary-fold") != node.labels.end();
                    const bool pack_on_right =
                        binary && node.children.size() > 1 && node.children[1] &&
                        node.children[1]->text == name;
                    const bool pack_on_left =
                        binary && node.children[0] && node.children[0]->text == name;
                    const bool unary_pack =
                        !binary && node.children[0] &&
                        node.children[0]->text == name;
                    if (pack_on_right || pack_on_left || unary_pack) {
                        fold_over_pack(node, name, arity, node.text);
                        return;
                    }
                }
                // `f(pack...)` forwards the pack as that many arguments. The
                // signature expansion named the parameters `name`, `name1`, ...,
                // so the marked argument becomes those identifiers.
                if (node.kind == AstKind::CallExpression &&
                    node.children.size() > 1 && node.children[1]) {
                    auto& arguments = node.children[1]->children;
                    for (std::size_t index = 0; index < arguments.size();
                         ++index) {
                        auto& argument = arguments[index];
                        if (!argument ||
                            std::find(argument->labels.begin(),
                                      argument->labels.end(),
                                      "pack-expansion") ==
                                argument->labels.end() ||
                            argument->kind != AstKind::Identifier ||
                            argument->text != name) {
                            continue;
                        }
                        std::vector<std::unique_ptr<AstNode>> expanded;
                        for (std::size_t position = 0; position < arity;
                             ++position) {
                            auto element = std::make_unique<AstNode>();
                            element->kind = AstKind::Identifier;
                            element->location = argument->location;
                            element->text =
                                position == 0
                                    ? name
                                    : name + std::to_string(position);
                            expanded.push_back(std::move(element));
                        }
                        arguments.erase(arguments.begin() +
                                        static_cast<std::ptrdiff_t>(index));
                        arguments.insert(
                            arguments.begin() +
                                static_cast<std::ptrdiff_t>(index),
                            std::make_move_iterator(expanded.begin()),
                            std::make_move_iterator(expanded.end()));
                        break;
                    }
                }
                for (auto& child : node.children) {
                    if (child) {
                        self(*child, name, arity, self);
                    }
                }
            };
            rewrite(*clone, pack_name, pack_arity, rewrite);
        }
    }

    // Analyze the clone at file scope: a template body sees its own scope and
    // the file's, never the caller's.
    auto saved_scopes = std::move(scopes_);
    scopes_.clear();
    scopes_.push_back(std::move(saved_scopes.front()));
    template_bindings_ = bindings;
    template_value_bindings_ = value_bindings;
    template_pack_arities_ = pack_arities;
    if (!value_bindings.empty()) {
        substitute_value_parameters(*clone, value_bindings);
    }
    instantiated_names_.insert(mangled);
    analyze_function_definition(*clone);
    template_bindings_.clear();
    template_value_bindings_.clear();
    template_pack_arities_.clear();
    saved_scopes.front() = std::move(scopes_.front());
    scopes_ = std::move(saved_scopes);
    instantiations_.push_back(clone.get());
    instantiation_storage_.push_back(std::move(clone));
    return mangled;
}
void Sema::analyze_declaration(const AstNode& declaration) {
    if (declaration.children.empty()) {
        return;
    }
    const auto* specifiers = declaration.children.front().get();
    if (!specifiers) {
        return;
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(*specifiers, is_typedef, is_extern, is_static);

    if (declaration.children.size() > 1 && declaration.children[1] &&
        declaration.children[1]->kind == AstKind::StructuredBinding) {
        const auto& binding = *declaration.children[1];
        if (binding.children.empty()) {
            return;
        }
        const auto* initializer = binding.children.back().get();
        auto bound_type = base;
        if (initializer && initializer->kind == AstKind::Identifier) {
            if (auto* symbol = lookup_ordinary(initializer->text)) {
                bound_type = symbol->type ? symbol->type : base;
            }
        } else if (initializer) {
            bound_type = analyze_initializer(*initializer, nullptr);
        }
        const auto* record =
            bound_type && bound_type->kind == TypeKind::Record
                ? bound_type->record.get()
                : nullptr;
        for (std::size_t index = 0; index + 1 < binding.children.size(); ++index) {
            const auto* name_node = binding.children[index].get();
            if (!name_node) {
                continue;
            }
            auto field_type = int_type_;
            if (record && index < record->members.size()) {
                field_type = record->members[index].type;
            } else if (bound_type && bound_type->kind == TypeKind::Array &&
                       bound_type->element && index < bound_type->array_count) {
                field_type = bound_type->element;
            }
            declare_ordinary(Symbol{SymbolKind::Variable, name_node->text, field_type,
                                    name_node->location, true, 0});
        }
        return;
    }

    for (std::size_t index = 1; index < declaration.children.size(); ++index) {
        const auto* init = declaration.children[index].get();
        if (!init || init->kind != AstKind::InitDeclarator || init->children.empty()) {
            continue;
        }
        const auto* declarator = init->children.front().get();
        if (!declarator) {
            continue;
        }
        const bool has_initializer = init->children.size() > 1;
        auto declaration_base = base;
        if (has_initializer &&
            std::find(specifiers->labels.begin(), specifiers->labels.end(), "auto") !=
                specifiers->labels.end()) {
            declaration_base = analyze_initializer(*init->children[1], nullptr);
        }
        auto type = build_declarator_type(*declarator, declaration_base);
        // An array declared without a bound takes its length from the
        // initializer. Completing the type here makes a later sizeof see the
        // real length; before this the count stayed zero and a global
        // `static const int n = sizeof(array)` initialized to zero.
        if (type && type->kind == TypeKind::Array && type->element &&
            !type->array_has_count && has_initializer &&
            init->children.size() > 1 && init->children[1]) {
            const auto* initializer = init->children[1].get();
            std::uint64_t inferred = 0;
            if (initializer->kind == AstKind::StringLiteral) {
                inferred = string_literal_length(initializer->text) + 1;
            } else if (initializer->kind == AstKind::InitializerList ||
                       initializer->kind == AstKind::ExpressionStatement) {
                inferred = initializer->children.size();
            }
            if (inferred > 0) {
                auto completed = std::make_shared<Type>(*type);
                completed->array_count = inferred;
                completed->array_has_count = true;
                type = std::move(completed);
            }
        }
        // Recorded while the bindings are active, for a later reader that would
        // otherwise see the pattern's stub (ADR 0035).
        declarator_types_.emplace(declarator, type);
        if (!is_typedef && type && type->kind == TypeKind::Record && type->record &&
            record_is_abstract(*type->record)) {
            error(declarator->location,
                  "cannot instantiate abstract class '" + type->record->tag + "'");
        }
        // A record declared without an initializer is default-constructed.
        if (!is_typedef && !has_initializer && type && type->kind == TypeKind::Record &&
            type->record) {
            for (const auto* record = type->record.get(); record != nullptr;
                 record = record->base && record->base->kind == TypeKind::Record &&
                                  record->base->record
                              ? record->base->record.get()
                              : nullptr) {
                for (const auto& constructor : record->methods) {
                    // A C++ empty parameter list records `#0` (and `:explicit`
                    // when written); a constructor registered before that was
                    // spelled with the bare tag. Both name the default
                    // constructor.
                    const bool default_constructor =
                        constructor.name == record->tag ||
                        constructor.name.rfind(record->tag + "#0", 0) == 0;
                    if (default_constructor && constructor.is_deleted) {
                        error(declarator->location,
                              "call to deleted constructor '" + record->tag + "::" +
                                  record->tag + "'");
                    }
                }
            }
        }
        const auto name = declarator_name(*declarator);
        if (name.empty()) {
            error(declarator->location, "declaration has no name");
            continue;
        }

        SymbolKind kind = SymbolKind::Variable;
        if (is_typedef) {
            kind = SymbolKind::Typedef;
        } else if (type && type->kind == TypeKind::Function) {
            kind = SymbolKind::Function;
        }
        if (kind == SymbolKind::Function) {
            remember_free_function_defaults(name, type,
                                            parameters_of(*declarator));
        }
        Symbol symbol{kind, name, type, declarator->location, has_initializer, 0};
        if (kind == SymbolKind::Function &&
            std::find(specifiers->labels.begin(), specifiers->labels.end(),
                      "constexpr") != specifiers->labels.end()) {
            symbol.is_constexpr_function = true;
        }
        if (std::find(specifiers->labels.begin(), specifiers->labels.end(),
                      "constexpr") != specifiers->labels.end()) {
            ConstantValue constant;
            bool evaluated = false;
            const AstNode* init_value =
                has_initializer && init->children.size() > 1
                    ? init->children[1].get()
                    : nullptr;
            if (init_value != nullptr ||
                (type && (type->kind == TypeKind::Record ||
                          type->kind == TypeKind::Array))) {
                evaluated = evaluate_initializer_value(type, init_value, constant);
            }
            if (!evaluated && kind == SymbolKind::Variable) {
                error(declarator->location,
                      "constexpr variable '" + name +
                          "' must be initialized by a constant expression");
            }
            if (evaluated && (!type || convert_constant_value(constant, type))) {
                if (constant.is_array) {
                    symbol.is_array_constant = true;
                    symbol.array_constant = constant.array_value;
                    symbol.is_constant_value = true;
                } else if (constant.is_record) {
                    symbol.is_record_constant = true;
                    symbol.record_constant = constant.record_value;
                    symbol.is_constant_value = true;
                } else if (constant.is_pointer) {
                    symbol.is_pointer_constant = true;
                    symbol.pointer_is_nonnull = constant.pointer_nonnull;
                    symbol.pointer_key = constant.pointer_key;
                    symbol.pointer_array_constant = constant.pointer_array;
                    symbol.pointer_array_index = constant.pointer_array_index;
                    symbol.is_constant_value = true;
                } else if (constant.is_floating) {
                    symbol.is_floating_constant = true;
                    symbol.constant_real = constant.real;
                    symbol.constant_float_bits = constant.float_bits;
                    symbol.is_constant_value = true;
                } else {
                    symbol.constant_value = constant.integer;
                    symbol.is_constant_value = true;
                }
            }
        }
        bool registered_overload_declaration = false;
        if (cxx_mode_ && kind == SymbolKind::Function &&
            name.find("::") == std::string::npos && type &&
            type->kind == TypeKind::Function) {
            auto* previous = lookup_ordinary(name);
            if (previous == nullptr ||
                previous->kind == SymbolKind::Function) {
                auto& overloads = function_overloads_[name];
                bool matched = false;
                for (auto& entry : overloads) {
                    if (entry.type && same_declared_type(entry.type, type)) {
                        matched = true;
                        entry.is_constexpr =
                            entry.is_constexpr ||
                            symbol.is_constexpr_function;
                        break;
                    }
                }
                if (!matched) {
                    FunctionOverload entry;
                    entry.type = type;
                    entry.is_constexpr = symbol.is_constexpr_function;
                    entry.location = declarator->location;
                    entry.link_name =
                        overloads.empty()
                            ? name
                            : name + "__ov" +
                                  std::to_string(overloads.size());
                    overloads.push_back(std::move(entry));
                }
                if (overloads.size() == 1) {
                    declare_ordinary(std::move(symbol));
                }
                registered_overload_declaration = true;
            }
        }
        if (!registered_overload_declaration) {
            declare_ordinary(std::move(symbol));
        }

        if (has_initializer) {
            if (init->children[1] &&
                init->children[1]->kind == AstKind::ExpressionStatement) {
                // `T x(a, b)` calls one of the record's constructors, so a
                // deleted one is refused only when the argument list selects it.
                std::vector<const AstNode*> arguments;
                for (const auto& argument : init->children[1]->children) {
                    if (argument) {
                        arguments.push_back(argument.get());
                    }
                }
                if (type && type->kind == TypeKind::Record && type->record) {
                    // Rank the record's constructors against the argument list:
                    // a deleted one is reported only when it is the selected
                    // constructor, so `unique_ptr<T> p(new T)`,
                    // `T y(static_cast<T&&>(x))` and `C c(5)` beside a deleted
                    // copy constructor are not refused. An argument whose type
                    // the syntax does not name leaves the choice unresolved.
                    const auto choice = choose_constructor(*type->record, arguments);
                    if (choice.resolved && choice.method &&
                        choice.method->is_deleted) {
                        error(declarator->location,
                              "call to deleted constructor '" +
                                  type->record->tag + "::" + type->record->tag + "'");
                    }
                }
                for (const auto& argument : init->children[1]->children) {
                    if (argument) {
                        static_cast<void>(analyze_expression(*argument));
                    }
                }
            } else {
                // The initializer's own type decides whether this is a copy of a
                // record or a conversion into one; the initializer analysis below
                // reports the target type, so ask the expression directly.
                // A literal or a named value converts; so does a single-element braced
                // list in copy-list initialisation. Designated initialisers are a
                // different node and are left alone.
                const bool scalar_initializer =
                    init->children[1]->kind == AstKind::IntegerLiteral ||
                    init->children[1]->kind == AstKind::Identifier;
                const bool list_initializer =
                    init->children[1]->kind == AstKind::InitializerList &&
                    init->children[1]->children.size() == 1;
                const bool converts = type && type->kind == TypeKind::Record &&
                                      type->record &&
                                      (scalar_initializer || list_initializer);
                if (converts) {
                    // The initializer converts into the record through a
                    // constructor; report a deleted or explicit one only when
                    // the argument list actually selects it. A literal beside a
                    // deleted copy constructor selects the value constructor,
                    // and a record beside a deleted copy constructor selects
                    // the copy constructor.
                    std::vector<const AstNode*> arguments;
                    const auto* initializer = init->children[1].get();
                    if (initializer->kind == AstKind::InitializerList) {
                        for (const auto& element : initializer->children) {
                            if (!element) {
                                continue;
                            }
                            const auto* value = element.get();
                            if (value->kind == AstKind::DesignatedInitializer &&
                                !value->children.empty()) {
                                value = value->children.back().get();
                            }
                            arguments.push_back(value);
                        }
                    } else {
                        arguments.push_back(initializer);
                    }
                    const auto choice = choose_constructor(*type->record, arguments);
                    if (choice.resolved && choice.method) {
                        if (choice.method->is_deleted) {
                            error(declarator->location,
                                  "call to deleted constructor '" + type->record->tag +
                                      "::" + type->record->tag + "'");
                        } else if (choice.method->name.ends_with(":explicit")) {
                            error(declarator->location,
                                  "constructor '" + type->record->tag + "::" +
                                      type->record->tag +
                                      "' is explicit; use direct initialisation");
                        }
                    }
                }
                analyze_initializer(*init->children[1], type);
            }
        }
    }
}

TypePtr Sema::function_overload_type(std::string_view link_name) const {
    for (const auto& [name, entries] : function_overloads_) {
        static_cast<void>(name);
        for (const auto& entry : entries) {
            if (entry.link_name == link_name) {
                return entry.type;
            }
        }
    }
    return nullptr;
}

void Sema::analyze_function_definition(const AstNode& definition) {

    // Record the template pattern the parser tagged, then analyze the
    // int-substituted definition exactly as before. (ADR 0031)
    std::vector<std::string> template_parameters;
    std::unordered_set<std::string> template_value_parameters;
    for (const auto& label : definition.labels) {
        constexpr std::string_view prefix = "template-param:";
        constexpr std::string_view value_prefix = "template-value-param:";
        if (label.rfind(value_prefix, 0) == 0) {
            const auto name = label.substr(value_prefix.size());
            template_parameters.push_back(name);
            template_value_parameters.insert(name);
        } else if (label.rfind(prefix, 0) == 0) {
            template_parameters.push_back(label.substr(prefix.size()));
        }
    }
    ActiveTemplateParameterGuard template_parameter_scope(
        active_template_parameters_, template_parameters);
    if (!template_parameters.empty() && !definition.text.empty() &&
        templates_.find(definition.text) == templates_.end()) {
        TemplateInfo info;
        info.parameters = template_parameters;
        info.value_parameters = template_value_parameters;
        info.definition = &definition;
        info.name = definition.text;
        templates_.emplace(definition.text, std::move(info));
    }
    if (definition.children.size() < 3) {
        return;
    }
    const auto* specifiers = definition.children[0].get();
    const auto* declarator = definition.children[1].get();
    if (!specifiers || !declarator || !definition.children[2]) {
        return;
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(*specifiers, is_typedef, is_extern, is_static);
    auto type = build_declarator_type(*declarator, base);
    // Recorded while an instance's bindings are active: code generation reads it
    // back after they are gone, and a reference return would otherwise look like
    // a value return (ADR 0035).
    if (type != nullptr) {
        declarator_types_.emplace(declarator, type);
    }
        if (!is_typedef && type && type->kind == TypeKind::Record && type->record &&
            record_is_abstract(*type->record)) {
            error(declarator->location,
                  "cannot instantiate abstract class '" + type->record->tag + "'");
        }
    const auto name = declarator_name(*declarator);
    if (!type || type->kind != TypeKind::Function) {
        error(declarator->location,
              "function definition '" + name + "' does not have a function type");
        return;
    }
    if (name.empty()) {
        error(declarator->location, "function definition has no name");
        return;
    }
    if (name == "main" && type->return_type &&
        type->return_type->kind == TypeKind::Void) {
        error(declarator->location, "main must return int, not void");
    }
    if (name.find("::") == std::string::npos) {
        remember_free_function_defaults(name, type, parameters_of(*declarator));
    }
    const bool is_constexpr_definition =
        std::find(specifiers->labels.begin(), specifiers->labels.end(),
                  "constexpr") != specifiers->labels.end();
    // A qualified out-of-line definition is a member, not a free overload: the
    // class declaration owns its overload set and IRGen keys it by signature.
    const bool qualified_member = name.find("::") != std::string::npos;
    if (is_constexpr_definition && !qualified_member) {
        constexpr_functions_[name].push_back(&definition);
    }
    Symbol symbol{SymbolKind::Function, name, type, declarator->location, true, 0};
    symbol.is_constexpr_function = is_constexpr_definition;
    // Overloaded constexpr free functions share a source name but need distinct
    // symbols: the first keeps the source name, later signatures get a suffix
    // and calls record the selected link name. Non-constexpr redefinitions keep
    // the ordinary single-symbol diagnostics.
    auto* previous_function = lookup_ordinary(name);
    const auto has_template_parameters =
        std::any_of(definition.labels.begin(), definition.labels.end(),
                    [](const std::string& label) {
                        return label.rfind("template-param:", 0) == 0 ||
                               label.rfind("template-value-param:", 0) == 0 ||
                               label.rfind("template-pack-param:", 0) == 0;
                    });
    const bool overloadable =
        cxx_mode_ && !qualified_member &&
        (!has_template_parameters || is_constexpr_definition) &&
        (previous_function == nullptr ||
         previous_function->kind == SymbolKind::Function);
    bool registered = false;
    if (overloadable) {
        auto& overloads = function_overloads_[name];
        for (auto& entry : overloads) {
            if (!same_declared_type(entry.type, type)) {
                continue;
            }
            if (entry.defined) {
                error(declarator->location,
                      "redefinition of function '" + name + "'");
                return;
            }
            entry.defined = true;
            entry.definition = &definition;
            entry.is_constexpr =
                entry.is_constexpr || is_constexpr_definition;
            if (entry.link_name.empty()) {
                entry.link_name = name;
            }
            function_link_names_[&definition] = entry.link_name;
            if (previous_function != nullptr &&
                previous_function->kind == SymbolKind::Function &&
                same_declared_type(previous_function->type, type)) {
                previous_function->defined = true;
                previous_function->is_constexpr_function =
                    previous_function->is_constexpr_function ||
                    is_constexpr_definition;
            }
            registered = true;
            break;
        }
        if (!registered) {
            FunctionOverload entry;
            entry.type = type;
            entry.defined = true;
            entry.is_constexpr = is_constexpr_definition;
            entry.definition = &definition;
            entry.location = declarator->location;
            entry.link_name =
                overloads.empty()
                    ? name
                    : name + "__ov" + std::to_string(overloads.size());
            function_link_names_[&definition] = entry.link_name;
            overloads.push_back(std::move(entry));
            if (overloads.size() == 1) {
                declare_ordinary(symbol);
            }
            registered = true;
        }
    }
    if (!registered) {
        declare_ordinary(symbol);
        if (is_constexpr_definition && !qualified_member) {
            function_link_names_[&definition] = name;
        }
    }
    // Code generation collects functions from their declarators, so the
    // definition's link name is also filed under the declarator node.
    if (const auto link = function_link_names_.find(&definition);
        link != function_link_names_.end() && definition.children.size() > 1 &&
        definition.children[1]) {
        function_link_names_[definition.children[1].get()] = link->second;
    }

    const auto saved_function_name = current_function_name_;
    current_function_name_ = name;
    const auto saved_enclosing_record = enclosing_record_;
    enclosing_record_ = nullptr;
    if (const auto separator = name.rfind("::"); separator != std::string::npos) {
        // An out-of-line definition names its class; give the body that class's
        // members and a `this` object, which the body may use unqualified.
        const auto class_name = name.substr(0, separator);
        auto* tag = lookup_tag(class_name);
        if (tag != nullptr && tag->type && tag->type->kind == TypeKind::Record) {
            enclosing_record_ = tag->type->record.get();
        }
    }
    if (enclosing_record_ != nullptr) {
        out_of_line_method_definitions_[enclosing_record_].push_back(&definition);
    }
    const bool saved_auto_return = auto_return_active_;
    auto_return_active_ =
        std::find(specifiers->labels.begin(), specifiers->labels.end(), "auto") !=
            specifiers->labels.end() &&
        !declarator_has_label(*declarator, "trailing-return");
    auto_return_type_ = nullptr;
    // A template pattern whose body depends on a value parameter cannot be
    // analysed: std::array<T, N> is not a record until N is bound, so the
    // pattern is a signature only and every instance is analysed with its own
    // bindings.
    // A pattern whose body depends on a value parameter or on a pack cannot be
    // analysed: neither has a value until a call supplies one. Only the instances
    // are analysed, and code generation asks the same question of the same
    // definition so it does not emit a body that was never built.
    const bool pattern_signature = is_pattern_signature(definition);
    if (!pattern_signature) {
        analyze_function_body(definition, enclosing_record_);
    }
    if (auto_return_active_ && auto_return_type_ && type->return_type) {
        auto updated = std::make_shared<Type>(*type);
        updated->return_type = auto_return_type_;
        type = std::move(updated);
        if (auto* updated_symbol = lookup_ordinary(name)) {
            updated_symbol->type = type;
        }
    }
    auto_return_active_ = saved_auto_return;
    auto_return_type_ = nullptr;
    current_function_name_ = saved_function_name;
    enclosing_record_ = saved_enclosing_record;
}

bool Sema::is_pattern_signature(const AstNode& definition) const {
    // A value parameter or a pack has no value until a call supplies one, and
    // sizeof...(pack) is the instance's arity, so a body that depends on either
    // cannot be analysed as a program. The parser records the declarations as
    // labels on the definition -- including `template-pack-param:` for a pack that
    // never appears as a parameter pack, which is the shape a signature naming a
    // class template has (`arity_of(Tup<T, Rest...>&)`).
    const bool declared_dependent =
        std::any_of(definition.labels.begin(), definition.labels.end(),
                    [](const std::string& label) {
                        return label.rfind("template-value-param:", 0) == 0 ||
                               label.rfind("template-pack-param:", 0) == 0;
                    });
    if (declared_dependent) {
        return true;
    }
    // A parameter pack in the parameter list is the other spelling.
    for (const auto& child : definition.children) {
        if (!child) {
            continue;
        }
        for (const auto& nested : child->children) {
            if (nested && std::find(nested->labels.begin(), nested->labels.end(),
                                    "pack") != nested->labels.end()) {
                return true;
            }
        }
    }
    return false;
}

void Sema::analyze_function_body(const AstNode& definition, RecordInfo* record) {
    const auto* declarator =
        definition.children.size() > 1 ? definition.children[1].get() : nullptr;
    if (declarator == nullptr) {
        return;
    }
    TypePtr declared_function_type;
    if (const auto found = declarator_types_.find(declarator);
        found != declarator_types_.end()) {
        declared_function_type = found->second;
    }
    bool auto_return = false;
    if (definition.children.size() > 0 && definition.children[0]) {
        const auto& labels = definition.children[0]->labels;
        auto_return =
            std::find(labels.begin(), labels.end(), "auto") != labels.end() &&
            !declarator_has_label(*declarator, "trailing-return");
        if (!declared_function_type) {
            bool is_typedef = false;
            bool is_extern = false;
            bool is_static = false;
            auto base = base_type_from_specifiers(*definition.children[0],
                                                  is_typedef, is_extern, is_static);
            declared_function_type = build_declarator_type(*declarator, base);
        }
    }
    const auto saved_return_type = current_return_type_;
    current_return_type_ =
        !auto_return && declared_function_type &&
                declared_function_type->kind == TypeKind::Function
            ? declared_function_type->return_type
            : nullptr;
    // Labels are function-scoped: a body starts a fresh label set, and an
    // enclosing analysis (a lambda body, an instantiated clone) resumes with its
    // own after this one's jumps have been checked.
    auto saved_labels = std::move(function_labels_);
    auto saved_gotos = std::move(function_gotos_);
    function_labels_.clear();
    function_gotos_.clear();
    push_scope();
    if (const auto* function = find_function_declarator(*declarator)) {
        analyze_parameters(*function);
    }
    // An unqualified member call inside the body resolves against `this`, whose
    // constness is the member's.
    const bool saved_member_is_const = current_member_is_const_;
    current_member_is_const_ =
        record != nullptr && function_declarator_is_const(*declarator);
    if (record != nullptr) {
        // A member body sees `this` and its class's members unqualified.
        auto* tag = lookup_tag(record->tag);
        if (tag != nullptr && tag->type) {
            Symbol self;
            self.kind = SymbolKind::Variable;
            self.name = "this";
            self.type = pointer_to(tag->type);
            self.location = declarator->location;
            declare_ordinary(std::move(self));
        }
        // A constructor's member initializer list is part of its body scope.
        if (definition.children.size() > 3 && definition.children[3]) {
            for (const auto& initializer : definition.children[3]->children) {
                if (!initializer) {
                    continue;
                }
                for (const auto& arguments : initializer->children) {
                    if (!arguments) {
                        continue;
                    }
                    for (const auto& argument : arguments->children) {
                        if (argument) {
                            static_cast<void>(analyze_expression(*argument));
                        }
                    }
                }
            }
        }
    }
    if (definition.children.size() > 2 && definition.children[2]) {
        analyze_compound(*definition.children[2]);
    }
    if (cxx_mode_ && !auto_return && !in_template_context() &&
        current_return_type_ && current_return_type_->kind != TypeKind::Void &&
        definition.children.size() > 2 && definition.children[2] &&
        definition.children[2]->kind == AstKind::CompoundStatement) {
        const auto separator = current_function_name_.rfind("::");
        const auto bare_name =
            separator == std::string::npos
                ? current_function_name_
                : current_function_name_.substr(separator + 2);
        const auto scope =
            separator == std::string::npos
                ? std::string{}
                : current_function_name_.substr(0, separator);
        const auto inner_separator = scope.rfind("::");
        const auto class_name =
            inner_separator == std::string::npos
                ? scope
                : scope.substr(inner_separator + 2);
        // Constructors and destructors are typed through the same declarator
        // path but never return a value; only ordinary value-returning
        // functions (and conversion operators) fall under this check.
        const bool constructor_or_destructor =
            !class_name.empty() &&
            (bare_name == class_name || bare_name == "~" + class_name);
        if (bare_name != "main" && !constructor_or_destructor &&
            statement_flow(*definition.children[2]) ==
                StatementFlow::FallsThrough) {
            error(definition.location,
                  "non-void function '" + current_function_name_ +
                      "' may fall off the end without returning a value");
        }
    }
    pop_scope();
    finish_goto_diagnostics();
    current_member_is_const_ = saved_member_is_const;
    function_labels_ = std::move(saved_labels);
    function_gotos_ = std::move(saved_gotos);
    current_return_type_ = saved_return_type;
}

void Sema::analyze_parameters(const AstNode& function_declarator) {
    for (std::size_t index = 1; index < function_declarator.children.size(); ++index) {
        const auto* parameter = function_declarator.children[index].get();
        if (!parameter || parameter->kind != AstKind::ParameterDeclaration) {
            continue;
        }
        const auto name = parameter->children.size() > 1
                              ? declarator_name(*parameter->children[1])
                              : std::string{};
        auto type = parameter_type(*parameter);
        if (name.empty() || (type && type->kind == TypeKind::Void)) {
            continue;
        }
        Symbol symbol{SymbolKind::Variable, name, type, parameter->location, true, 0};
        declare_ordinary(std::move(symbol));
    }
}

void Sema::analyze_compound(const AstNode& compound) {
    push_scope();
    for (const auto& child : compound.children) {
        if (!child) {
            continue;
        }
        if (child->kind == AstKind::Declaration) {
            analyze_declaration(*child);
        } else if (child->kind == AstKind::StaticAssertDeclaration) {
            analyze_static_assert(*child);
        } else {
            analyze_statement(*child);
        }
    }
    pop_scope();
}

void Sema::analyze_statement(const AstNode& statement) {
    if (statement_depth_ >= kMaxStatementNesting || nesting_reported_) {
        if (!nesting_reported_) {
            nesting_reported_ = true;
            error(statement.location, "statement nesting is too deep (limit " +
                                          std::to_string(kMaxStatementNesting) + ")");
        }
        return;
    }
    DepthGuard statement_guard(statement_depth_);
    switch (statement.kind) {
    case AstKind::CompoundStatement:
        analyze_compound(statement);
        break;
    case AstKind::Declaration:
        analyze_declaration(statement);
        break;
    case AstKind::ExpressionStatement:
        if (!statement.children.empty()) {
            analyze_expression(*statement.children.front());
        }
        break;
    case AstKind::IfStatement:
        if (!statement.children.empty()) {
            analyze_expression(*statement.children[0]);
        }
        if (std::find(statement.labels.begin(), statement.labels.end(), "constexpr") !=
            statement.labels.end()) {
            // C++17 [stmt.if]: the condition is a converted constant expression
            // of type bool, so a floating constant is tested for nonzero the
            // same way IRGen does below.
            bool condition = true;
            if (!evaluate_constant_condition(*statement.children[0], condition)) {
                error(statement.children[0]->location,
                      "condition of 'if constexpr' is not an integer constant "
                      "expression");
                condition = true;
            }
            const auto branch = condition ? 1u : 2u;
            if (branch < statement.children.size() && statement.children[branch]) {
                analyze_statement(*statement.children[branch]);
            }
            break;
        }
        for (std::size_t index = 1; index < statement.children.size(); ++index) {
            if (statement.children[index]) {
                analyze_statement(*statement.children[index]);
            }
        }
        break;
    case AstKind::WhileStatement:
    case AstKind::SwitchStatement:
        if (!statement.children.empty()) {
            analyze_expression(*statement.children[0]);
        }
        if (statement.children.size() > 1 && statement.children[1]) {
            analyze_statement(*statement.children[1]);
        }
        break;
    case AstKind::DoStatement:
        if (!statement.children.empty() && statement.children[0]) {
            analyze_statement(*statement.children[0]);
        }
        if (statement.children.size() > 1 && statement.children[1]) {
            analyze_expression(*statement.children[1]);
        }
        break;
    case AstKind::ThrowStatement: {
        if (!exceptions_enabled_) {
            error(statement.location, std::string(kExceptionsDisabled));
            break;
        }
        if (statement.children.empty() || !statement.children.front()) {
            if (handler_depth_ == 0) {
                error(statement.location,
                      "'throw;' outside an exception handler is not allowed");
            }
            break;
        }
        const auto thrown = analyze_expression(*statement.children.front());
        if (!thrown || thrown->kind != TypeKind::Record || !thrown->record) {
            error(statement.location, "throw requires a class type");
        }
        break;
    }
    case AstKind::TryStatement: {
        // A `try` carries its `catch` clauses, so refusing the statement covers
        // both: there is no `catch` outside a `try`.
        if (!exceptions_enabled_) {
            error(statement.location, std::string(kExceptionsDisabled));
            break;
        }
        if (statement.children.empty() || !statement.children.front()) {
            break;
        }
        analyze_statement(*statement.children.front());
        for (std::size_t index = 1; index < statement.children.size(); ++index) {
            const auto* clause = statement.children[index].get();
            if (!clause || clause->kind != AstKind::CatchClause) {
                continue;
            }
            push_scope(true);
            std::size_t body_index = 0;
            if (!clause->children.empty() && clause->children.front() &&
                clause->children.front()->kind == AstKind::ParameterDeclaration) {
                const auto* parameter = clause->children.front().get();
                const auto type = parameter_type(*parameter);
                const auto name =
                    parameter->children.size() > 1 && parameter->children[1]
                        ? declarator_name(*parameter->children[1])
                        : std::string{};
                if (!name.empty() && type) {
                    declare_ordinary(Symbol{SymbolKind::Variable, name, type,
                                            parameter->location, true, 0});
                }
                body_index = 1;
            }
            ++handler_depth_;
            if (body_index < clause->children.size() && clause->children[body_index]) {
                analyze_statement(*clause->children[body_index]);
            }
            --handler_depth_;
            pop_scope();
        }
        break;
    }
    case AstKind::RangeForStatement: {
        push_scope();
        TypePtr range_type;
        bool initializer_range = false;
        if (statement.children.size() > 2 && statement.children[2]) {
            if (statement.children[2]->kind == AstKind::InitializerList) {
                initializer_range = true;
                for (const auto& element : statement.children[2]->children) {
                    if (element) {
                        analyze_expression(*element);
                    }
                }
            } else {
                range_type = decay(analyze_expression(*statement.children[2]));
            }
        }
        TypePtr element = int_type_;
        if (initializer_range) {
            element = int_type_;
        } else if (range_type && range_type->kind == TypeKind::Pointer &&
                   range_type->element) {
            element = range_type->element;
        } else if (range_type && range_type->kind == TypeKind::Array && range_type->element) {
            element = range_type->element;
        }
        if (statement.children.size() > 1 && statement.children[1]) {
            auto type = build_declarator_type(*statement.children[1], element);
            const auto name = declarator_name(*statement.children[1]);
            if (!name.empty()) {
                declare_ordinary(Symbol{SymbolKind::Variable, name, type,
                                        statement.children[1]->location, true, 0});
            }
        }
        if (statement.children.size() > 3 && statement.children[3]) {
            analyze_statement(*statement.children[3]);
        }
        pop_scope();
        break;
    }
    case AstKind::ForStatement: {
        push_scope();
        if (!statement.children.empty() && statement.children[0]) {
            if (statement.children[0]->kind == AstKind::Declaration) {
                analyze_declaration(*statement.children[0]);
            } else {
                analyze_expression(*statement.children[0]);
            }
        }
        if (statement.children.size() > 1 && statement.children[1]) {
            analyze_expression(*statement.children[1]);
        }
        if (statement.children.size() > 2 && statement.children[2]) {
            analyze_expression(*statement.children[2]);
        }
        if (statement.children.size() > 3 && statement.children[3]) {
            analyze_statement(*statement.children[3]);
        }
        pop_scope();
        break;
    }
    case AstKind::CaseStatement:
        if (!statement.children.empty()) {
            analyze_expression(*statement.children[0]);
        }
        if (statement.children.size() > 1 && statement.children[1]) {
            analyze_statement(*statement.children[1]);
        }
        break;
    case AstKind::DefaultStatement:
        if (!statement.children.empty() && statement.children[0]) {
            analyze_statement(*statement.children[0]);
        }
        break;
    case AstKind::LabelStatement:
        // Record the label's lexical position so a jump that enters a scope it
        // does not execute can be diagnosed when the function body finishes.
        function_labels_[statement.text] = LabelScope{capture_jump_scope()};
        if (!statement.children.empty() && statement.children[0]) {
            analyze_statement(*statement.children[0]);
        }
        break;
    case AstKind::ReturnStatement:
        if (!statement.children.empty() && statement.children.front()) {
            const auto returned = analyze_expression(*statement.children.front());
            if (auto_return_active_) {
                if (!auto_return_type_) {
                    auto_return_type_ = returned;
                }
            } else if (current_return_type_ && !in_template_context()) {
                if (current_return_type_->kind == TypeKind::Void) {
                    if (returned && returned->kind != TypeKind::Void) {
                        error(statement.location, "void function should not return a value");
                    }
                } else if (returned &&
                           !braced_list_initializes_target(
                               *statement.children.front(), current_return_type_) &&
                           !implicit_conversion_rank(*statement.children.front(),
                                                     returned,
                                                     current_return_type_)) {
                    if (returned->kind == TypeKind::Record) {
                        // Preserve the historical wording for a record return
                        // with no conversion operator (the regression test
                        // matches this substring).
                        error(statement.location,
                              "the returned record has no conversion to the "
                              "return type '" +
                                  type_name(*current_return_type_) + "'");
                    } else {
                        error(statement.location,
                              "cannot convert '" + type_name(*returned) +
                                  "' to return type '" +
                                  type_name(*current_return_type_) + "'");
                    }
                }
            }
        } else if (!auto_return_active_ && current_return_type_ &&
                   !in_template_context() &&
                   current_return_type_->kind != TypeKind::Void) {
            error(statement.location, "non-void function should return a value");
        }
        break;
    case AstKind::StaticAssertDeclaration:
        analyze_static_assert(statement);
        break;
    case AstKind::BreakStatement:
    case AstKind::ContinueStatement:
    case AstKind::NullStatement:
        break;
    case AstKind::GotoStatement:
        function_gotos_.push_back(
            PendingGoto{statement.text, capture_jump_scope(), statement.location});
        break;
    default:
        break;
    }
}

void Sema::analyze_static_assert(const AstNode& assertion) {
    if (assertion.children.empty() || !assertion.children.front()) {
        return;
    }
    analyze_expression(*assertion.children.front());
    if (cxx_mode_) {
        // C++17 [dcl.dcl]: a static_assert condition is a converted constant
        // expression of type bool, so a floating constant is valid and is
        // tested for nonzero; a C _Static_assert requires an integer constant
        // expression and keeps the integer evaluator.
        bool truth = false;
        if (!evaluate_constant_condition(*assertion.children.front(), truth)) {
            error(assertion.location,
                  "static assertion is not an integer constant expression");
        } else if (!truth) {
            error(assertion.location, "static assertion failed");
        }
        return;
    }
    long long value = 0;
    if (!evaluate_constant(*assertion.children.front(), value)) {
        error(assertion.location, "static assertion is not an integer constant expression");
    } else if (value == 0) {
        error(assertion.location, "static assertion failed");
    }
}

TypePtr Sema::analyze_type_name(const AstNode& type_name) {
    const auto cached = type_name_types_.find(&type_name);
    if (cached != type_name_types_.end()) {
        return cached->second;
    }
    auto type = analyze_type_name_uncached(type_name);
    type_name_types_.emplace(&type_name, type);
    return type;
}

TypePtr Sema::analyze_type_name_uncached(const AstNode& type_name) {
    if (type_name.text == "decltype") {
        if (!type_name.children.empty() && type_name.children.front()) {
            const auto* operand = type_name.children.front().get();
            std::function<TypePtr(const AstNode&)> infer_decltype =
                [&](const AstNode& node) -> TypePtr {
                switch (node.kind) {
                case AstKind::Identifier:
                    if (auto* symbol = lookup_ordinary(node.text)) {
                        return symbol->type ? symbol->type : int_type_;
                    }
                    return int_type_;
                case AstKind::IntegerLiteral: {
                    const auto literal = integer_literal_type(node);
                    if (literal.too_large) {
                        report_integer_literal_too_large(node);
                    }
                    return literal.type ? literal.type : int_type_;
                }
                case AstKind::FloatLiteral:
                    return double_type_;
                case AstKind::CastExpression:
                    return node.children.empty() || !node.children.front()
                               ? int_type_
                               : analyze_type_name(*node.children.front());
                case AstKind::UnaryExpression: {
                    if (const auto type = argument_type(node)) {
                        return type;
                    }
                    if (!node.children.empty() && node.children.front()) {
                        return infer_decltype(*node.children.front());
                    }
                    return int_type_;
                }
                case AstKind::BinaryExpression: {
                    if (node.children.size() < 2) {
                        return int_type_;
                    }
                    const auto& operation = node.text;
                    // `decltype` observes the same arithmetic, bitwise and shift
                    // result types the expression analysis computes. Comparisons
                    // and logical operators keep the historical branch type.
                    const bool comparison =
                        operation == "==" || operation == "!=" ||
                        operation == "<" || operation == ">" ||
                        operation == "<=" || operation == ">=";
                    if (!comparison && operation != "&&" && operation != "||") {
                        if (const auto type = argument_type(node)) {
                            return type;
                        }
                    }
                    const auto left = infer_decltype(*node.children[0]);
                    const auto right = infer_decltype(*node.children[1]);
                    if ((left && left->kind == TypeKind::Double) ||
                        (right && right->kind == TypeKind::Double)) {
                        return double_type_;
                    }
                    if ((left && left->kind == TypeKind::Float) ||
                        (right && right->kind == TypeKind::Float)) {
                        return float_type_;
                    }
                    return left ? left : int_type_;
                }
                case AstKind::ConditionalExpression:
                    if (const auto type = argument_type(node)) {
                        return type;
                    }
                    return int_type_;
                case AstKind::MemberExpression:
                    // `decltype` names the declared member type, not the
                    // value-promoted bit-field type an argument contributes.
                    if (const auto type = member_access_type(node, nullptr)) {
                        return type;
                    }
                    return int_type_;
                case AstKind::SubscriptExpression:
                case AstKind::CommaExpression:
                    if (const auto type = argument_type(node)) {
                        return type;
                    }
                    return int_type_;
                default:
                    return int_type_;
                }
            };
            return infer_decltype(*operand);
        }
        return int_type_;
    }
    if (type_name.children.empty()) {
        if (!type_name.text.empty()) {
            // A bare template parameter names its instantiation's binding while
            // an instance body is analysed; `type_named` would answer with the
            // pattern's stub instead (ADR 0035's subject, for type names).
            if (const auto binding = template_bindings_.find(type_name.text);
                binding != template_bindings_.end()) {
                return binding->second;
            }
            if (auto type = type_named(type_name.text)) {
                return type;
            }
        }
        return int_type_;
    }
    const auto* specifiers = type_name.children.front().get();
    if (!specifiers) {
        return int_type_;
    }
    bool is_typedef = false;
    bool is_extern = false;
    bool is_static = false;
    auto base = base_type_from_specifiers(*specifiers, is_typedef, is_extern, is_static);
    if (type_name.children.size() > 1) {
        if (const auto* declarator = type_name.children[1].get()) {
            base = build_declarator_type(*declarator, base);
        }
    }
    return base;
}

TypePtr Sema::analyze_initializer(const AstNode& initializer, TypePtr target) {
    if (initializer.kind == AstKind::InitializerList) {
        TypePtr element = target;
        if (target) {
            if (target->kind == TypeKind::Array) {
                element = target->element;
            } else if (target->kind == TypeKind::Record && target->record) {
                element = nullptr;
            }
        }
        for (const auto& child : initializer.children) {
            if (!child) {
                continue;
            }
            if (child->kind == AstKind::DesignatedInitializer) {
                if (!child->children.empty()) {
                    analyze_initializer(*child->children.back(), nullptr);
                }
            } else {
                analyze_initializer(*child, element);
            }
        }
        return target ? target : int_type_;
    }
    TypePtr expected_target = target;
    while (expected_target && expected_target->is_reference &&
           expected_target->element) {
        expected_target = expected_target->element;
    }
    const auto saved_expected = expected_member_address_type_;
    if (expected_member_address_type_ == nullptr && expected_target &&
        expected_target->kind == TypeKind::Pointer &&
        (expected_target->is_member_pointer ||
         (expected_target->element &&
          expected_target->element->kind == TypeKind::Function))) {
        expected_member_address_type_ = expected_target;
    }
    auto type = analyze_expression(initializer);
    expected_member_address_type_ = saved_expected;
    if (target && type && !in_template_context()) {
        TypePtr destination = target;
        while (destination && destination->is_reference &&
               destination->element) {
            destination = destination->element;
        }
        // A string literal initialises a character array directly; it is not a
        // pointer-to-array conversion.
        const bool string_to_char_array =
            destination && destination->kind == TypeKind::Array &&
            initializer.kind == AstKind::StringLiteral &&
            destination->element &&
            destination->element->kind == TypeKind::Char;
        if (!string_to_char_array &&
            !implicit_conversion_rank(initializer, type, target)) {
            error(initializer.location,
                  "cannot initialize '" +
                      (destination ? type_name(*destination) : type_name(*target)) +
                      "' from '" + type_name(*type) + "'");
        }
    }
    return target ? target : type;
}

void Sema::check_dynamic_cast(const AstNode& expression, TypePtr target, TypePtr source) {
    // A reference target is checked the same way as a pointer target; the
    // failed case throws std::bad_cast rather than yielding null. Both kinds
    // carry the class as the pointer's element.
    if (!target) {
        error(expression.location, "dynamic_cast requires a target type");
        return;
    }
    const bool reference_target = target->is_reference;
    const TypePtr target_element =
        target->kind == TypeKind::Pointer ? target->element : nullptr;
    // oid* is a valid target for a pointer cast: it names the complete
    // object. With single inheritance that is the address the operand already
    // holds, so the cast is the identity. A reference to void is not valid.
    const bool void_target =
        !reference_target && target_element &&
        target_element->kind == TypeKind::Void;
    if (!target_element ||
        (target_element->kind != TypeKind::Record && !void_target)) {
        error(expression.location,
              reference_target
                  ? "dynamic_cast target must be a reference to a class"
                  : "dynamic_cast target must be a pointer to a class");
        return;
    }
    // The operand is a pointer, a reference, or an lvalue of a class type; the
    // lvalue form is what a reference target usually takes.
    const TypePtr source_element =
        source && source->kind == TypeKind::Pointer
            ? source->element
            : (source && source->kind == TypeKind::Record ? source : nullptr);
    if (!source || !source_element || source_element->kind != TypeKind::Record) {
        error(expression.location,
              "dynamic_cast operand must be a pointer or an lvalue of a class");
        return;
    }
    const auto* source_record = source_element->record.get();
    const auto* target_record = target->element->record.get();
    if (!source_record || !target_record) {
        return;
    }
    if (source_record->polymorphic) {
        return;
    }
    // A non-polymorphic source is only valid when the target is one of its
    // bases, which the compiler can check without a runtime table.
    for (const auto* current = source_record; current != nullptr;
         current = current->base && current->base->record
                       ? current->base->record.get()
                       : nullptr) {
        if (current == target_record) {
            return;
        }
    }
    error(expression.location, "dynamic_cast requires a polymorphic source class");
}

std::optional<int> Sema::conversion_rank(TypePtr argument, TypePtr parameter,
                                         bool null_pointer_constant) const {
    if (!argument || !parameter) {
        return std::nullopt;
    }
    // A reference argument names its referent, and an array or function argument
    // decays at the call exactly as it does here.
    auto from = argument;
    while (from && from->is_reference && from->element) {
        from = from->element;
    }
    if (from && (from->kind == TypeKind::Array || from->kind == TypeKind::Function)) {
        from = decay(from);
    }
    if (!from) {
        return std::nullopt;
    }
    const bool by_reference = parameter->is_reference;
    auto to = by_reference ? parameter->element : parameter;
    if (!to || to->kind == TypeKind::Void) {
        return std::nullopt;
    }
    if (to->kind == TypeKind::Pointer) {
        if (from->kind == TypeKind::Pointer) {
            const auto& from_element = from->element;
            const auto& to_element = to->element;
            if (!from_element || !to_element) {
                return std::nullopt;
            }
            if (same_declared_type(from_element, to_element)) {
                return 0;
            }
            // A qualification conversion only adds const, volatile or atomic
            // to the pointee; removing one is not a valid implicit conversion.
            if (same_declared_type(without_top_qualifiers(from_element),
                                   without_top_qualifiers(to_element))) {
                const bool removes =
                    (from_element->is_const && !to_element->is_const) ||
                    (from_element->is_volatile && !to_element->is_volatile) ||
                    (from_element->is_atomic && !to_element->is_atomic);
                if (removes) {
                    return std::nullopt;
                }
                return 1;
            }
            // A derived class pointer converts to a base class pointer. The
            // conversion may add const/volatile but not remove them.
            if (cxx_mode_ && from_element->kind == TypeKind::Record &&
                to_element->kind == TypeKind::Record && from_element->record &&
                to_element->record &&
                !(from_element->is_const && !to_element->is_const) &&
                !(from_element->is_volatile && !to_element->is_volatile)) {
                for (const auto* level = from_element->record.get(); level != nullptr;
                     level = level->base && level->base->record
                                 ? level->base->record.get()
                                 : nullptr) {
                    if (level == to_element->record.get()) {
                        return 2;
                    }
                }
            }
            if ((from_element->kind == TypeKind::Void ||
                 to_element->kind == TypeKind::Void) &&
                from_element->kind != TypeKind::Function &&
                to_element->kind != TypeKind::Function) {
                // Qualifiers may be added to the pointee but not removed.
                if ((from_element->is_const && !to_element->is_const) ||
                    (from_element->is_volatile && !to_element->is_volatile)) {
                    return std::nullopt;
                }
                // C allows an implicit void* -> T* conversion; C++ requires a
                // cast. T* -> void* is implicit in both languages.
                if (from_element->kind == TypeKind::Void &&
                    to_element->kind != TypeKind::Void && cxx_mode_ &&
                    !in_template_context()) {
                    return std::nullopt;
                }
                return 2;
            }
            return std::nullopt;
        }
        // Only a null pointer constant (an integer constant expression with
        // value zero) converts to a pointer implicitly. The type alone cannot
        // say whether an integer expression is such a constant, so callers pass
        // that fact in.
        if (is_integer(*from)) {
            return (null_pointer_constant || in_template_context())
                       ? std::optional<int>{3}
                       : std::optional<int>{std::nullopt};
        }
        if (from->kind == TypeKind::Record) {
            // A record with a conversion operator to a pointer: `int* p =
            // std::atomic<int*>`. The conversion is user-defined, so rank 4.
            for (const auto* record = from->record.get(); record != nullptr;
                 record = record->base && record->base->record
                              ? record->base->record.get()
                              : nullptr) {
                for (const auto& method : record->methods) {
                    if (method.name.rfind("operator ", 0) != 0 || !method.type ||
                        method.type->kind != TypeKind::Function ||
                        !method.type->return_type ||
                        method.type->return_type->kind != TypeKind::Pointer) {
                        continue;
                    }
                    const auto& result = method.type->return_type;
                    const auto& want = to->element;
                    if (!result->element || !want) {
                        continue;
                    }
                    if (same_declared_type(without_top_qualifiers(result->element),
                                           without_top_qualifiers(want)) ||
                        result->element->kind == TypeKind::Void ||
                        want->kind == TypeKind::Void) {
                        return 4;
                    }
                }
            }
        }
        return std::nullopt;
    }
    if (to->kind == TypeKind::Record) {
        const auto from_record = without_top_qualifiers(from);
        const auto to_record = without_top_qualifiers(to);
        const auto derives_from_record = [](const RecordInfo* derived,
                                            const RecordInfo* base) {
            for (const auto* level = derived; level != nullptr;
                 level = level->base && level->base->record
                             ? level->base->record.get()
                             : nullptr) {
                if (level == base) {
                    return true;
                }
            }
            return false;
        };
        if (from->kind == TypeKind::Record) {
            if (same_declared_type(from_record, to_record)) {
                return 0;
            }
            // Derived-to-base is a standard conversion.
            if (cxx_mode_ && from_record->record && to_record->record &&
                derives_from_record(from_record->record.get(),
                                    to_record->record.get())) {
                return 2;
            }
            // A conversion operator on the source record that names the target
            // record (or one of its bases) is a user-defined conversion.
            if (from_record->record) {
                for (const auto* level = from_record->record.get(); level != nullptr;
                     level = level->base && level->base->record
                                 ? level->base->record.get()
                                 : nullptr) {
                    for (const auto& method : level->methods) {
                        if (method.name.rfind("operator ", 0) != 0 || !method.type ||
                            method.type->kind != TypeKind::Function) {
                            continue;
                        }
                        auto result = method.type->return_type;
                        while (result && result->is_reference && result->element) {
                            result = result->element;
                        }
                        result = without_top_qualifiers(result);
                        if (!result || result->kind != TypeKind::Record ||
                            !result->record) {
                            continue;
                        }
                        if (same_declared_type(result, to_record) ||
                            (to_record->record &&
                             derives_from_record(result->record.get(),
                                                 to_record->record.get()))) {
                            return 4;
                        }
                    }
                }
            }
            // A non-explicit converting constructor on the target record taking
            // the source type is the other user-defined conversion. A source
            // that needs its own user-defined conversion would be two in a row
            // and is not viable.
            if (to_record->record) {
                for (const auto& method : to_record->record->methods) {
                    if (!method.type || method.type->kind != TypeKind::Function ||
                        method.is_deleted) {
                        continue;
                    }
                    const auto& name = method.name;
                    if (name.rfind(to_record->record->tag, 0) != 0) {
                        continue;
                    }
                    if (name.size() != to_record->record->tag.size() &&
                        name[to_record->record->tag.size()] != '#') {
                        continue;
                    }
                    if (name.find(":explicit") != std::string::npos) {
                        continue;
                    }
                    // A constructor with one required parameter and trailing
                    // defaults is a converting constructor too
                    // (`Conv(int a, int b = 2)` accepts `Conv x = 3`).
                    const auto parameter_count = method.type->parameters.size();
                    const auto required_count =
                        parameter_count > method.type->default_argument_count
                            ? parameter_count - method.type->default_argument_count
                            : std::size_t{0};
                    if (parameter_count == 0 || required_count > 1 ||
                        !method.type->parameters.front()) {
                        continue;
                    }
                    auto constructor_parameter =
                        method.type->parameters.front();
                    while (constructor_parameter &&
                           constructor_parameter->is_reference &&
                           constructor_parameter->element) {
                        constructor_parameter =
                            constructor_parameter->element;
                    }
                    constructor_parameter =
                        without_top_qualifiers(constructor_parameter);
                    if (!constructor_parameter ||
                        same_declared_type(constructor_parameter, to_record)) {
                        continue;  // copy/move constructor
                    }
                    std::optional<int> conversion;
                    if (constructor_parameter->kind == TypeKind::Record) {
                        if (same_declared_type(from_record,
                                               constructor_parameter)) {
                            conversion = 0;
                        } else if (from_record->record &&
                                   constructor_parameter->record &&
                                   derives_from_record(from_record->record.get(),
                                                       constructor_parameter
                                                           ->record.get())) {
                            conversion = 2;
                        }
                    } else {
                        conversion = conversion_rank(from_record,
                                                     constructor_parameter, false);
                    }
                    if (conversion && *conversion <= 3) {
                        return 4;
                    }
                }
            }
            if (in_template_context()) {
                // Dependent record parameters are still partially substituted;
                // do not lose the historical permissive ranking inside templates.
                return 4;
            }
            return std::nullopt;
        }
        // A non-record source can still construct the target through a
        // non-explicit converting constructor (for example `B b = 1`).
        if (cxx_mode_ && to_record->record) {
            for (const auto& method : to_record->record->methods) {
                if (!method.type || method.type->kind != TypeKind::Function ||
                    method.is_deleted) {
                    continue;
                }
                const auto& name = method.name;
                if (name.rfind(to_record->record->tag, 0) != 0 ||
                    name.find(":explicit") != std::string::npos) {
                    continue;
                }
                if (name.size() != to_record->record->tag.size() &&
                    name[to_record->record->tag.size()] != '#') {
                    continue;
                }
                const auto parameter_count = method.type->parameters.size();
                const auto required_count =
                    parameter_count > method.type->default_argument_count
                        ? parameter_count - method.type->default_argument_count
                        : std::size_t{0};
                if (parameter_count == 0 || required_count > 1 ||
                    !method.type->parameters.front()) {
                    continue;
                }
                auto constructor_parameter =
                    method.type->parameters.front();
                while (constructor_parameter &&
                       constructor_parameter->is_reference &&
                       constructor_parameter->element) {
                    constructor_parameter = constructor_parameter->element;
                }
                if (!constructor_parameter ||
                    constructor_parameter->kind == TypeKind::Record ||
                    same_declared_type(constructor_parameter, to_record)) {
                    continue;
                }
                const auto conversion =
                    conversion_rank(from_record, constructor_parameter,
                                    null_pointer_constant);
                if (conversion && *conversion <= 3) {
                    return 4;
                }
            }
        }
        return std::nullopt;
    }
    if (to->kind == TypeKind::Enum) {
        if (from->kind == TypeKind::Enum && same_declared_type(from, to)) {
            return 0;
        }
        // Enumerator constants are typed as int by this front end, so an
        // integer argument is the normal spelling for an enum parameter (for
        // example `memory_order_seq_cst` passed to a memory_order parameter).
        if (is_integer(*from)) {
            return 3;
        }
        return std::nullopt;
    }
    if (!is_arithmetic(*to)) {
        return std::nullopt;
    }
    if (from->kind == TypeKind::Record) {
        // A record converts to a scalar through a conversion operator whose
        // result is the target type or a type that converts to it; that is the
        // user-defined rank and must lose to an exact match. The operator is
        // identified by the return type its declaration was given, not by a
        // spelling, so `operator long double` and a template instance's
        // `operator T` both match.
        const auto compatible = [&](const TypePtr& result) {
            if (!result) {
                return false;
            }
            if (same_declared_type(result, to)) {
                return true;
            }
            if (to->kind == TypeKind::Bool) {
                return is_integer(*result);
            }
            if (is_integer(*to)) {
                return is_integer(*result);
            }
            if (is_arithmetic(*to)) {
                return is_arithmetic(*result);
            }
            return false;
        };
        for (const auto* record = from->record.get(); record != nullptr;
             record = record->base && record->base->record
                          ? record->base->record.get()
                          : nullptr) {
            for (const auto& method : record->methods) {
                if (method.name.rfind("operator ", 0) != 0 || !method.type ||
                    method.type->kind != TypeKind::Function) {
                    continue;
                }
                if (compatible(method.type->return_type)) {
                    return 4;
                }
            }
        }
        return std::nullopt;
    }
    // An enum converts only to an integer target here; preserve the historical
    // rejection of enum-to-floating conversions in this ranking.
    if (from->kind == TypeKind::Enum && !is_integer(*to)) {
        return std::nullopt;
    }
    // Any pointer (including a function pointer) converts to _Bool/bool as a
    // standard conversion; C 6.3.1.2 and C++ [conv.bool] both allow the null
    // pointer and every non-null pointer to test truthiness.
    if (to->kind == TypeKind::Bool && from->kind == TypeKind::Pointer) {
        return 2;
    }
    if (!is_arithmetic(*from)) {
        return std::nullopt;
    }
    if (same_declared_type(from, to)) {
        return 0;
    }
    if (to->kind == TypeKind::Bool) {
        return 2;
    }
    // An integral promotion is a promotion only when the destination is the
    // promoted type C11 6.3.1.1 gives this target: unsigned short promotes to
    // unsigned int on KR216 and to int on the 32-bit-int targets, so converting
    // it to the other int type is a general conversion, not a promotion.
    if (is_integer(*from) && is_integer(*to)) {
        const auto promoted = promote(from);
        if (promoted && same_declared_type(promoted, to)) {
            return 1;
        }
        return 2;
    }
    if (from->kind == TypeKind::Float && to->kind == TypeKind::Double) {
        return 1;
    }
    const auto is_floating = [](const Type& type) {
        return type.kind == TypeKind::Float || type.kind == TypeKind::Double ||
               type.kind == TypeKind::LongDouble;
    };
    if (is_floating(*from) && is_floating(*to)) {
        return 2;
    }
    return 3;
}

bool Sema::is_null_pointer_constant(const AstNode& expression) {
    // `false` is parsed as the integer literal 0 with a bool-literal label; it
    // is the bool value, not an integer literal with value zero, and is not a
    // null pointer constant.
    if (std::find(expression.labels.begin(), expression.labels.end(),
                  "bool-literal") != expression.labels.end()) {
        return false;
    }
    long long value = 0;
    return evaluate_constant(expression, value) && value == 0;
}

bool Sema::is_modifiable_lvalue(const AstNode& expression, TypePtr type) {
    if (!type) {
        return false;
    }
    TypePtr value = type;
    while (value && value->is_reference && value->element) {
        value = value->element;
    }
    if (!value || value->is_const || value->kind == TypeKind::Array ||
        value->kind == TypeKind::Function) {
        return false;
    }
    switch (expression.kind) {
    case AstKind::Identifier: {
        if (auto* symbol = lookup_ordinary(expression.text);
            symbol != nullptr && symbol->kind == SymbolKind::EnumConstant) {
            return false;
        }
        return true;
    }
    case AstKind::SubscriptExpression:
    case AstKind::MemberExpression:
        return true;
    case AstKind::UnaryExpression:
        return expression.text == "*" ||
               (cxx_mode_ &&
                (expression.text == "++" || expression.text == "--"));
    case AstKind::BinaryExpression:
        return expression.text == ".*" || expression.text == "->*";
    case AstKind::CallExpression:
    case AstKind::CastExpression:
        return type->is_reference;
    case AstKind::AssignmentExpression:
        return cxx_mode_;
    case AstKind::ConditionalExpression:
        return expression.children.size() >= 3 && expression.children[1] &&
               expression.children[2] &&
               is_modifiable_lvalue(*expression.children[1],
                                    argument_type(*expression.children[1])) &&
               is_modifiable_lvalue(*expression.children[2],
                                    argument_type(*expression.children[2]));
    default:
        return false;
    }
}

std::optional<int> Sema::implicit_conversion_rank(const AstNode& expression,
                                                  TypePtr argument,
                                                  TypePtr parameter) {
    bool null_constant = false;
    if (argument && parameter && is_integer(*argument)) {
        TypePtr target = parameter;
        while (target && target->is_reference && target->element) {
            target = target->element;
        }
        // A null pointer constant can also reach a pointer through a
        // converting constructor (`S s = nullptr` with `S(int*)`); pass the
        // flag through the record-target constructor path as well.
        if (target && (target->kind == TypeKind::Pointer ||
                       target->kind == TypeKind::Record)) {
            null_constant = is_null_pointer_constant(expression);
        }
    }
    return conversion_rank(argument, parameter, null_constant);
}

void Sema::check_argument_conversions(
    const std::vector<std::unique_ptr<AstNode>>& arguments,
    const std::vector<TypePtr>& argument_types, const Type& function,
    std::string_view callee) {
    if (in_template_context()) {
        return;
    }
    const auto count = std::min(arguments.size(), function.parameters.size());
    for (std::size_t index = 0; index < count; ++index) {
        if (!arguments[index] || index >= argument_types.size() ||
            !argument_types[index] || !function.parameters[index]) {
            continue;
        }
        if (braced_list_initializes_target(*arguments[index],
                                           function.parameters[index])) {
            continue;
        }
        if (implicit_conversion_rank(*arguments[index], argument_types[index],
                                     function.parameters[index])) {
            continue;
        }
        error(arguments[index]->location,
              "argument " + std::to_string(index + 1) + " to '" +
                  std::string(callee) + "' has incompatible type '" +
                  type_name(*argument_types[index]) + "'; expected '" +
                  type_name(*function.parameters[index]) + "'");
    }
}

const RecordMethod* Sema::rank_member_overloads(
    const std::vector<const RecordMethod*>& candidates, bool receiver_const,
    const std::vector<TypePtr>& argument_types, bool& ambiguous,
    const std::vector<bool>* null_pointer_constants,
    const std::vector<bool>* braced_arguments) const {
    ambiguous = false;
    struct Scored {
        const RecordMethod* method = nullptr;
        std::vector<int> ranks;
    };
    std::vector<Scored> scored;
    for (const auto* candidate : candidates) {
        if (!candidate || !candidate->type ||
            candidate->type->kind != TypeKind::Function) {
            continue;
        }
        // A const object can only call a const member; a non-const object's
        // non-const overload wins the qualification comparison below.
        if (receiver_const && !candidate->is_const) {
            continue;
        }
        const auto& function = *candidate->type;
        const auto parameter_count = function.parameters.size();
        const auto required =
            parameter_count > function.default_argument_count
                ? parameter_count - function.default_argument_count
                : 0;
        if (argument_types.size() < required) {
            continue;
        }
        if (!function.variadic && argument_types.size() > parameter_count) {
            continue;
        }
        Scored entry;
        entry.method = candidate;
        // The implicit object parameter is the first comparison: a non-const
        // object prefers a non-const member.
        entry.ranks.push_back(!receiver_const && candidate->is_const ? 1 : 0);
        bool viable = true;
        for (std::size_t index = 0; index < argument_types.size(); ++index) {
            if (index >= parameter_count) {
                // A variadic parameter accepts any extra argument.
                entry.ranks.push_back(2);
                continue;
            }
            if (braced_arguments != nullptr && index < braced_arguments->size() &&
                (*braced_arguments)[index]) {
                TypePtr target = function.parameters[index];
                while (target && target->is_reference && target->element) {
                    target = target->element;
                }
                if (target && (target->kind == TypeKind::Record ||
                               target->kind == TypeKind::Array)) {
                    entry.ranks.push_back(2);
                    continue;
                }
            }
            const bool null_constant =
                null_pointer_constants != nullptr &&
                index < null_pointer_constants->size() &&
                (*null_pointer_constants)[index];
            const auto rank = conversion_rank(
                argument_types[index], function.parameters[index], null_constant);
            if (!rank) {
                viable = false;
                break;
            }
            entry.ranks.push_back(*rank);
        }
        if (viable) {
            scored.push_back(std::move(entry));
        }
    }
    if (scored.empty()) {
        return nullptr;
    }
    // A candidate wins only if no other candidate is at least as good on every
    // argument and better on one ([over.match.best]).
    const auto better = [](const std::vector<int>& left,
                           const std::vector<int>& right) {
        bool strictly_better = false;
        for (std::size_t index = 0;
             index < left.size() && index < right.size(); ++index) {
            if (left[index] > right[index]) {
                return false;
            }
            if (left[index] < right[index]) {
                strictly_better = true;
            }
        }
        return strictly_better;
    };
    std::vector<std::size_t> best;
    for (std::size_t index = 0; index < scored.size(); ++index) {
        bool dominated = false;
        for (std::size_t other = 0; other < scored.size(); ++other) {
            if (other != index && better(scored[other].ranks, scored[index].ranks)) {
                dominated = true;
                break;
            }
        }
        if (!dominated) {
            best.push_back(index);
        }
    }
    if (best.size() > 1) {
        ambiguous = true;
    }
    return scored[best.front()].method;
}

TypePtr Sema::resolve_member_operator(const AstNode& expression, TypePtr object,
                                      std::string_view operator_name,
                                      const std::vector<TypePtr>& argument_types,
                                      bool& declared,
                                      const std::vector<bool>* null_pointer_constants,
                                      const std::vector<bool>* braced_arguments) {
    declared = false;
    if (!object || object->kind != TypeKind::Record || !object->record) {
        return nullptr;
    }
    for (const auto* record = object->record.get(); record != nullptr;
         record = record->base && record->base->record
                      ? record->base->record.get()
                      : nullptr) {
        std::vector<const RecordMethod*> candidates;
        for (const auto& method : record->methods) {
            if (method.name == operator_name && method.type &&
                method.type->kind == TypeKind::Function) {
                candidates.push_back(&method);
            }
        }
        if (candidates.empty()) {
            continue;
        }
        declared = true;
        bool ambiguous = false;
        const RecordMethod* selected = rank_member_overloads(
            candidates, object->is_const, argument_types, ambiguous,
            null_pointer_constants, braced_arguments);
        const std::string qualified =
            record->tag + "::" + std::string(operator_name);
        if (selected == nullptr) {
            error(expression.location,
                  "no matching member function for call to '" + qualified + "'");
        } else if (ambiguous) {
            error(expression.location,
                  "call to member function '" + qualified + "' is ambiguous");
        } else {
            if (selected->is_deleted) {
                error(expression.location,
                      "use of deleted function '" + qualified + "'");
            }
            check_member_access(expression.location, *record,
                                std::string(operator_name), selected->access);
            member_call_selections_[&expression] =
                MemberCallSelection{selected->type, selected->is_const};
            return selected->type->return_type;
        }
        return nullptr;
    }
    return nullptr;
}

TypePtr Sema::member_access_type(const AstNode& expression,
                                 std::uint32_t* bit_width) {
    if (bit_width) {
        *bit_width = 0;
    }
    if (expression.kind != AstKind::MemberExpression ||
        expression.children.empty() || !expression.children.front()) {
        return nullptr;
    }
    const auto& base_expression = *expression.children.front();
    TypePtr base;
    if (base_expression.kind == AstKind::Identifier &&
        base_expression.text == "this" && enclosing_record_ != nullptr) {
        base = type_named(enclosing_record_->tag);
    } else if (base_expression.kind == AstKind::MemberExpression) {
        base = member_access_type(base_expression, nullptr);
    } else {
        base = argument_type(base_expression);
    }
    if (!base) {
        return nullptr;
    }
    const bool arrow = !expression.labels.empty() &&
                       expression.labels.front() == "->";
    if (arrow) {
        base = decay(base);
        if (base && base->kind == TypeKind::Pointer) {
            base = base->element;
        }
    } else if (base->kind == TypeKind::Pointer && base->is_reference) {
        base = base->element;
    }
    if (!base || base->kind != TypeKind::Record || !base->record ||
        !base->record->complete) {
        return nullptr;
    }
    for (const auto* record = base->record.get(); record != nullptr;
         record = record->base && record->base->kind == TypeKind::Record &&
                          record->base->record
                      ? record->base->record.get()
                      : nullptr) {
        for (const auto& member : record->members) {
            if (member.name == expression.text) {
                if (bit_width && member.bit_field) {
                    *bit_width = member.bit_width;
                }
                return member.type;
            }
        }
    }
    return nullptr;
}

TypePtr Sema::effective_value_type(const AstNode& expression,
                                   TypePtr analyzed_type) {
    if (!analyzed_type || !is_integer(*analyzed_type) ||
        expression.kind != AstKind::MemberExpression) {
        return analyzed_type;
    }
    std::uint32_t bit_width = 0;
    const auto member_type = member_access_type(expression, &bit_width);
    if (!member_type || bit_width == 0) {
        return analyzed_type;
    }
    return promote_integer_for_width(member_type, bit_width);
}

TypePtr Sema::argument_type(const AstNode& argument) {
    switch (argument.kind) {
    case AstKind::IntegerLiteral:
        // The literal's type follows C11 6.4.4.1 on this target profile, so an
        // unsuffixed hexadecimal value that does not fit int takes the unsigned
        // type of its width (e.g. 0x8000 on KR216 is unsigned int).
        return integer_literal_type(argument).type;
    case AstKind::FloatLiteral: {
        const bool is_float = !argument.text.empty() &&
                              (argument.text.back() == 'f' ||
                               argument.text.back() == 'F');
        return is_float ? float_type_ : double_type_;
    }
    case AstKind::CharLiteral:
        return int_type_;
    case AstKind::SizeofExpression:
    case AstKind::AlignofExpression:
    case AstKind::OffsetofExpression:
        return size_type_;
    case AstKind::StringLiteral:
        return pointer_to(char_type_);
    case AstKind::Identifier: {
        if (argument.text == "this") {
            return nullptr;
        }
        if (auto* symbol = lookup_ordinary(argument.text);
            symbol != nullptr &&
            (symbol->kind == SymbolKind::Variable ||
             symbol->kind == SymbolKind::Function ||
             symbol->kind == SymbolKind::EnumConstant)) {
            return symbol->type;
        }
        return nullptr;
    }
    case AstKind::CastExpression: {
        if (!argument.children.empty() && argument.children.front()) {
            return analyze_type_name(*argument.children.front());
        }
        return nullptr;
    }
    case AstKind::UnaryExpression: {
        if (argument.children.empty() || !argument.children.front()) {
            return nullptr;
        }
        if (argument.text == "&") {
            const auto inner = argument_type(*argument.children.front());
            return inner ? pointer_to(inner) : nullptr;
        }
        if (argument.text == "*") {
            auto inner = decay(argument_type(*argument.children.front()));
            return inner && inner->kind == TypeKind::Pointer ? inner->element : nullptr;
        }
        if (argument.text == "+" || argument.text == "-" || argument.text == "~") {
            // C11 6.5.3.3 applies the integer promotions to the operand before
            // the operator, so the result type is the promoted operand type
            // (target-dependent for unsigned short on KR216, and width-based
            // for a bit-field). argument_type resolves the operand's value type
            // for member, binary and conditional expressions as well.
            const auto inner = argument_type(*argument.children.front());
            return inner ? promote(inner) : nullptr;
        }
        if (argument.text == "!") {
            return bool_type_;
        }
        return nullptr;
    }
    case AstKind::MemberExpression: {
        // A member argument has its declared type, except a bit-field: its
        // width decides the integer promotion, like a unary operand. The
        // declared type alone cannot carry that width into conversion ranking.
        std::uint32_t bit_width = 0;
        const auto member_type = member_access_type(argument, &bit_width);
        if (!member_type) {
            return nullptr;
        }
        return bit_width > 0 ? promote_integer_for_width(member_type, bit_width)
                             : member_type;
    }
    case AstKind::BinaryExpression: {
        if (argument.children.size() < 2 || !argument.children[0] ||
            !argument.children[1]) {
            return nullptr;
        }
        const auto& operation = argument.text;
        const auto left = argument_type(*argument.children[0]);
        const auto right = argument_type(*argument.children[1]);
        if (operation == ",") {
            return right;
        }
        const bool comparison = operation == "==" || operation == "!=" ||
                                operation == "<" || operation == ">" ||
                                operation == "<=" || operation == ">=";
        if (comparison || operation == "&&" || operation == "||") {
            // A record may overload the operator with a non-scalar result; only
            // the built-in scalar operators have a known result type here.
            if ((left && left->kind == TypeKind::Record) ||
                (right && right->kind == TypeKind::Record)) {
                return nullptr;
            }
            return int_type_;
        }
        if (!left || !right) {
            return nullptr;
        }
        if (operation == "+") {
            if (const auto pointer = decay(left);
                pointer && pointer->kind == TypeKind::Pointer) {
                return pointer;
            }
            if (const auto pointer = decay(right);
                pointer && pointer->kind == TypeKind::Pointer) {
                return pointer;
            }
            if (is_arithmetic(*left) && is_arithmetic(*right)) {
                return usual_arithmetic(left, right);
            }
            return nullptr;
        }
        if (operation == "-") {
            if (is_pointer(*left) && is_pointer(*right)) {
                return ptrdiff_type_;
            }
            if (const auto pointer = decay(left);
                pointer && pointer->kind == TypeKind::Pointer) {
                return pointer;
            }
            if (is_arithmetic(*left) && is_arithmetic(*right)) {
                return usual_arithmetic(left, right);
            }
            return nullptr;
        }
        if (operation == "<<" || operation == ">>") {
            if (!is_integer(*left) || !is_integer(*right)) {
                return nullptr;
            }
            return promote(left);
        }
        if (operation == "*" || operation == "/") {
            if (!is_arithmetic(*left) || !is_arithmetic(*right)) {
                return nullptr;
            }
            return usual_arithmetic(left, right);
        }
        if (operation == "%" || operation == "&" || operation == "|" ||
            operation == "^") {
            if (!is_integer(*left) || !is_integer(*right)) {
                return nullptr;
            }
            return usual_arithmetic(left, right);
        }
        return nullptr;
    }
    case AstKind::ConditionalExpression: {
        if (argument.children.size() < 3 || !argument.children[1] ||
            !argument.children[2]) {
            return nullptr;
        }
        const auto when_true = argument_type(*argument.children[1]);
        const auto when_false = argument_type(*argument.children[2]);
        if (!when_true || !when_false) {
            return nullptr;
        }
        if (is_arithmetic(*when_true) && is_arithmetic(*when_false)) {
            return usual_arithmetic(when_true, when_false);
        }
        if (when_true->kind == TypeKind::Void &&
            when_false->kind == TypeKind::Void) {
            return void_type_;
        }
        if (same_declared_type(when_true, when_false)) {
            return when_true;
        }
        // Conditional pointer operands: `void*` wins with an object pointer,
        // and identical pointee types keep the pointer.
        if (when_true->kind == TypeKind::Pointer &&
            when_false->kind == TypeKind::Pointer) {
            if (when_true->element && when_true->element->kind == TypeKind::Void) {
                return when_true;
            }
            if (when_false->element && when_false->element->kind == TypeKind::Void) {
                return when_false;
            }
            if (when_true->element && when_false->element &&
                same_declared_type(when_true->element, when_false->element)) {
                return when_true;
            }
        }
        return nullptr;
    }
    case AstKind::CommaExpression:
        return argument.children.size() >= 2 && argument.children[1]
                   ? argument_type(*argument.children[1])
                   : nullptr;
    case AstKind::SubscriptExpression: {
        if (argument.children.empty() || !argument.children.front()) {
            return nullptr;
        }
        auto base = decay(argument_type(*argument.children.front()));
        if (base && base->kind == TypeKind::Pointer) {
            return base->element;
        }
        return nullptr;
    }
    case AstKind::CallExpression: {
        if (argument.children.empty() || !argument.children.front()) {
            return nullptr;
        }
        const auto& callee = *argument.children.front();
        if (callee.kind != AstKind::Identifier) {
            return nullptr;
        }
        const auto& name = callee.text;
        if (name == "std::move" || name == "move" || name == "std::forward" ||
            name == "forward") {
            if (argument.children.size() > 1 && argument.children[1] &&
                !argument.children[1]->children.empty() &&
                argument.children[1]->children.front()) {
                return argument_type(*argument.children[1]->children.front());
            }
            return nullptr;
        }
        if (auto* symbol = lookup_ordinary(name); symbol != nullptr) {
            if (symbol->kind == SymbolKind::Function && symbol->type &&
                symbol->type->kind == TypeKind::Function) {
                return symbol->type->return_type;
            }
            if (symbol->kind == SymbolKind::Variable && symbol->type) {
                auto type = symbol->type;
                while (type && type->is_reference && type->element) {
                    type = type->element;
                }
                if (type && type->kind == TypeKind::Pointer && type->element &&
                    type->element->kind == TypeKind::Function) {
                    return type->element->return_type;
                }
            }
        }
        return nullptr;
    }
    default:
        return nullptr;
    }
}

bool Sema::argument_is_rvalue(const AstNode& argument) {
    if (argument.kind == AstKind::CastExpression &&
        argument.children.size() > 1 && argument.children.front()) {
        const auto target = type_from_type_name(*argument.children.front());
        return target && target->is_rvalue_reference;
    }
    if (argument.kind == AstKind::CallExpression && !argument.children.empty() &&
        argument.children.front() &&
        argument.children.front()->kind == AstKind::Identifier) {
        const auto& name = argument.children.front()->text;
        return name == "std::move" || name == "move" || name == "std::forward" ||
               name == "forward";
    }
    return false;
}

Sema::ConstructorChoice Sema::choose_constructor(
    const RecordInfo& record, const std::vector<const AstNode*>& arguments) {
    ConstructorChoice choice;
    if (record.methods.empty()) {
        return choice;
    }
    struct Candidate {
        const RecordMethod* method;
        int rank;
        int preference;
    };
    std::vector<Candidate> candidates;
    for (const auto& method : record.methods) {
        if (!method.type || method.type->kind != TypeKind::Function) {
            continue;
        }
        const bool is_constructor =
            method.name == record.tag ||
            method.name.rfind(record.tag + "#", 0) == 0;
        if (!is_constructor ||
            method.type->parameters.size() != arguments.size()) {
            continue;
        }
        int rank = 0;
        int preference = 0;
        bool viable = true;
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const auto& parameter = method.type->parameters[index];
            if (!parameter) {
                viable = false;
                break;
            }
            if (!arguments[index]) {
                continue;
            }
            const auto type = argument_type(*arguments[index]);
            if (!type) {
                // The syntax does not name the argument's type; keep the
                // candidate but let no candidate win on an unknown argument.
                rank += 5;
                continue;
            }
            const auto converted =
                implicit_conversion_rank(*arguments[index], type, parameter);
            if (!converted) {
                viable = false;
                break;
            }
            rank += *converted;
            const bool argument_rvalue = argument_is_rvalue(*arguments[index]);
            const bool parameter_reference = parameter->is_reference;
            const bool parameter_rvalue =
                parameter_reference && parameter->is_rvalue_reference;
            if (argument_rvalue) {
                preference += parameter_rvalue ? 0 : (parameter_reference ? 2 : 1);
            } else {
                preference += parameter_reference ? 0 : 1;
            }
        }
        if (viable) {
            candidates.push_back({&method, rank, preference});
        }
    }
    if (candidates.empty()) {
        return choice;
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& left, const Candidate& right) {
                  if (left.rank != right.rank) {
                      return left.rank < right.rank;
                  }
                  return left.preference < right.preference;
              });
    const auto& best = candidates.front();
    for (std::size_t index = 1; index < candidates.size(); ++index) {
        if (candidates[index].rank == best.rank &&
            candidates[index].preference == best.preference &&
            candidates[index].method != best.method) {
            choice.ambiguous = true;
            return choice;
        }
    }
    choice.method = best.method;
    choice.resolved = true;
    return choice;
}

bool Sema::analyze_member_call(const AstNode& call, const AstNode& member,
                               TypePtr& result) {
    if (member.children.empty() || !member.children.front() ||
        call.children.size() < 2 || !call.children[1]) {
        return false;
    }
    const bool arrow = !member.labels.empty() && member.labels.front() == "->";
    auto base = analyze_expression(*member.children.front());
    if (arrow) {
        base = decay(base);
        if (base && base->kind == TypeKind::Pointer) {
            base = base->element;
        }
    } else if (base && base->kind == TypeKind::Pointer && base->is_reference) {
        base = base->element;
    }
    if (!base || base->kind != TypeKind::Record || !base->record ||
        !base->record->complete) {
        return false;
    }
    // A data member of that name hides base methods and belongs to the ordinary
    // member path. The first class in the chain that declares the name decides
    // the overload set; a base member of the name is hidden.
    const RecordInfo* owning = nullptr;
    for (const auto* level = base->record.get(); level != nullptr;
         level = level->base && level->base->kind == TypeKind::Record &&
                         level->base->record
                     ? level->base->record.get()
                     : nullptr) {
        for (const auto& member_entry : level->members) {
            if (member_entry.name == member.text) {
                return false;
            }
        }
        const bool has_method =
            std::any_of(level->methods.begin(), level->methods.end(),
                        [&](const RecordMethod& method) {
                            return method.name == member.text && method.type;
                        });
        if (has_method) {
            owning = level;
            break;
        }
    }
    if (owning == nullptr) {
        return false;
    }
    std::vector<const RecordMethod*> candidates;
    for (const auto& method : owning->methods) {
        if (method.name == member.text && method.type) {
            candidates.push_back(&method);
        }
    }
    // A lone member keeps the ordinary path: its arity diagnostic and const
    // handling are part of the established behaviour.
    if (candidates.size() < 2) {
        return false;
    }
    const bool receiver_const = base->is_const;
    std::vector<TypePtr> argument_types;
    std::vector<bool> null_pointer_constants;
    std::vector<bool> braced_arguments;
    for (const auto& argument : call.children[1]->children) {
        if (!argument) {
            argument_types.push_back(nullptr);
            null_pointer_constants.push_back(false);
            braced_arguments.push_back(false);
            continue;
        }
        const auto type = analyze_expression(*argument);
        argument_types.push_back(effective_value_type(*argument, type));
        null_pointer_constants.push_back(is_null_pointer_constant(*argument));
        braced_arguments.push_back(argument->kind == AstKind::InitializerList);
    }
    bool ambiguous = false;
    const RecordMethod* selected = rank_member_overloads(
        candidates, receiver_const, argument_types, ambiguous,
        &null_pointer_constants, &braced_arguments);
    const std::string qualified = owning->tag + "::" + member.text;
    if (selected == nullptr) {
        const bool any_const =
            std::any_of(candidates.begin(), candidates.end(),
                        [](const RecordMethod* method) { return method->is_const; });
        if (receiver_const && !any_const) {
            // The ordinary member path reports the const-object diagnostic.
            return false;
        }
        error(call.location, "no matching member function for call to '" +
                                 qualified + "'");
        result = int_type_;
        return true;
    }
    if (ambiguous) {
        error(call.location, "call to member function '" + qualified +
                                 "' is ambiguous");
        result = int_type_;
        return true;
    }
    if (selected->is_deleted) {
        error(call.location, "use of deleted function '" + qualified + "'");
    }
    if (selected->type) {
        check_argument_conversions(call.children[1]->children, argument_types,
                                   *selected->type, qualified);
    }
    check_member_access(call.location, *owning, member.text, selected->access);
    member_call_selections_[&call] =
        MemberCallSelection{selected->type, selected->is_const};
    result = selected->type->return_type ? selected->type->return_type : int_type_;
    return true;
}

std::optional<TypePtr> Sema::analyze_builtin_call(const AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return std::nullopt;
    }
    const auto* callee = expression.children[0].get();
    if (!callee || callee->kind != AstKind::Identifier) {
        return std::nullopt;
    }
    const auto& name = callee->text;
    const bool atomic_builtin = name.rfind("__atomic_", 0) == 0;
    const bool raw_builtin = name == "__builtin_ll" || name == "__builtin_sc" ||
                             name == "__builtin_fence";
    const bool syscall_builtin = name == "__builtin_kr32_syscall";
    if (!atomic_builtin && !raw_builtin && !syscall_builtin) {
        return std::nullopt;
    }

    // The atomic surface exists only where the target profile says the machine
    // can execute it; the syscall builtin is KR32's SYSCALL vector surface.
    if ((atomic_builtin || raw_builtin) && !profile_.has_atomics) {
        error(callee->location, "builtin '" + name + "' is not supported for target '" +
                                    std::string(profile_.name) + "'");
        return int_type_;
    }
    if (syscall_builtin && profile_.id != target::TargetId::Kr32) {
        error(callee->location, "builtin '" + name +
                                    "' is only supported for target 'kr32'");
        return int_type_;
    }

    const auto& arguments = expression.children[1]->children;
    std::vector<TypePtr> argument_types;
    argument_types.reserve(arguments.size());
    for (const auto& argument : arguments) {
        argument_types.push_back(argument ? analyze_expression(*argument) : int_type_);
    }

    const auto is_void_builtin = [&]() {
        return name == "__builtin_fence" || name == "__atomic_load" ||
               name == "__atomic_store" || name == "__atomic_store_n" ||
               name == "__atomic_exchange" || name == "__atomic_clear" ||
               name == "__atomic_thread_fence" || name == "__atomic_signal_fence";
    };
    const auto failure_type = [&]() -> TypePtr {
        return is_void_builtin() ? void_type_ : int_type_;
    };
    const auto arity = [&](std::size_t expected) {
        if (arguments.size() != expected) {
            error(expression.location, "builtin '" + name + "' expects " +
                                           std::to_string(expected) + " argument(s), got " +
                                           std::to_string(arguments.size()));
            return false;
        }
        return true;
    };
    const auto pointer_element = [&](std::size_t index) -> TypePtr {
        if (index >= argument_types.size() || !argument_types[index]) {
            return nullptr;
        }
        const auto decayed = decay(argument_types[index]);
        if (!decayed || decayed->kind != TypeKind::Pointer || !decayed->element) {
            return nullptr;
        }
        return decayed->element;
    };
    const auto value_type = [&](const TypePtr& type) -> TypePtr {
        return without_top_qualifiers(type);
    };
    const auto require_pointer = [&](std::size_t index, const char* what) -> TypePtr {
        const auto element = pointer_element(index);
        if (!element) {
            error(expression.location, "argument " + std::to_string(index + 1) + " to '" +
                                           name + "' must be a pointer to " + what);
            return nullptr;
        }
        return element;
    };
    const auto require_atomic_pointer = [&](std::size_t index) -> TypePtr {
        const auto element = require_pointer(index, "an atomic value");
        if (!element) {
            return nullptr;
        }
        if (!is_supported_atomic_type(*element)) {
            error(expression.location, "atomic builtin '" + name +
                                           "' does not support '" + type_name(*element) +
                                           "'; only 1-, 2-, 4- and 8-byte integers, 4/8-byte "
                                           "floating types, pointers and trivially copyable "
                                           "structs or unions are supported");
            return nullptr;
        }
        return element;
    };
    const auto require_integer = [&](std::size_t index) {
        if (index >= argument_types.size() || !argument_types[index] ||
            !is_integer(*argument_types[index])) {
            error(expression.location, "argument " + std::to_string(index + 1) + " to '" +
                                           name + "' must be an integer");
            return false;
        }
        return true;
    };
    const auto require_convertible = [&](std::size_t index, const TypePtr& target) {
        if (index >= argument_types.size() || !argument_types[index] || !target) {
            return false;
        }
        const auto from = decay(argument_types[index]);
        const bool null_constant =
            index < arguments.size() && arguments[index] &&
            is_null_pointer_constant(*arguments[index]);
        if (!from || !conversion_rank(from, target, null_constant)) {
            error(expression.location, "argument " + std::to_string(index + 1) + " to '" +
                                           name + "' has incompatible type '" +
                                           type_name(*argument_types[index]) + "'");
            return false;
        }
        return true;
    };
    const auto require_same_value_type = [&](std::size_t index, const TypePtr& target) {
        const auto element = pointer_element(index);
        if (!element || !target ||
            !same_declared_type(value_type(element), value_type(target))) {
            error(expression.location, "argument " + std::to_string(index + 1) + " to '" +
                                           name + "' must point to the same type as argument 1");
            return false;
        }
        return true;
    };

    // The GCC fetch family. Each takes (ptr, value, order) and returns the old or
    // the new value. A pointer pointee is accepted for every operation so a
    // generic C++ template body typechecks; fetch_add/sub on it treats an integer
    // argument as a pointer delta.
    const auto is_fetch_op = [](std::string_view op) {
        return op == "add" || op == "sub" || op == "and" || op == "or" ||
               op == "xor" || op == "nand";
    };
    std::string_view fetch_op;
    if (name.rfind("__atomic_fetch_", 0) == 0) {
        fetch_op = std::string_view(name).substr(15);
    } else if (name.rfind("__atomic_", 0) == 0 && name.size() > 7 &&
               name.compare(name.size() - 6, 6, "_fetch") == 0) {
        fetch_op = std::string_view(name).substr(9, name.size() - 9 - 6);
    }
    if (!fetch_op.empty() && is_fetch_op(fetch_op)) {
        if (!arity(3)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element) {
            return failure_type();
        }
        const bool bitwise = fetch_op == "and" || fetch_op == "or" ||
                             fetch_op == "xor" || fetch_op == "nand";
        if (element->kind == TypeKind::Record) {
            // A trivially copyable aggregate has load/store/exchange/CAS only;
            // there is no arithmetic fetch operation on its representation.
            error(expression.location, "atomic fetch builtin '" + name +
                                           "' requires an integer, floating or pointer "
                                           "pointee; aggregate '" +
                                           type_name(*element) + "' is not supported");
            return failure_type();
        }
        if (bitwise && (element->kind == TypeKind::Float ||
                        element->kind == TypeKind::Double ||
                        element->kind == TypeKind::LongDouble)) {
            error(expression.location, "atomic bitwise builtin '" + name +
                                           "' requires an integer or pointer pointee; '" +
                                           type_name(*element) + "' is not supported");
            return failure_type();
        }
        const auto target = value_type(element);
        // C11 7.17.7.5: atomic_fetch_add/sub on an atomic pointer take an
        // integer pointer delta, not a value of the pointer type itself.
        const bool pointer_delta =
            target && target->kind == TypeKind::Pointer &&
            (fetch_op == "add" || fetch_op == "sub");
        if (pointer_delta) {
            if (!require_integer(1) || !require_integer(2)) {
                return failure_type();
            }
        } else {
            if (!require_convertible(1, target) || !require_integer(2)) {
                return failure_type();
            }
        }
        return target;
    }

    if (name == "__atomic_load_n") {
        if (!arity(2) || !require_integer(1)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        return element ? value_type(element) : failure_type();
    }
    if (name == "__atomic_store_n") {
        if (!arity(3)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_convertible(1, value_type(element)) ||
            !require_integer(2)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_exchange_n") {
        if (!arity(3)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_convertible(1, value_type(element)) ||
            !require_integer(2)) {
            return failure_type();
        }
        return value_type(element);
    }
    if (name == "__atomic_compare_exchange_n") {
        if (!arity(6)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_same_value_type(1, element) ||
            !require_convertible(2, value_type(element)) || !require_integer(3) ||
            !require_integer(4) || !require_integer(5)) {
            return failure_type();
        }
        return bool_type_;
    }
    if (name == "__atomic_load") {
        if (!arity(3) || !require_integer(2)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_same_value_type(1, element)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_store") {
        if (!arity(3) || !require_integer(2)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_same_value_type(1, element)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_exchange") {
        if (!arity(4) || !require_integer(3)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_same_value_type(1, element) ||
            !require_same_value_type(2, element)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_compare_exchange") {
        if (!arity(6)) {
            return failure_type();
        }
        const auto element = require_atomic_pointer(0);
        if (!element || !require_same_value_type(1, element) ||
            !require_same_value_type(2, element) || !require_integer(3) ||
            !require_integer(4) || !require_integer(5)) {
            return failure_type();
        }
        return bool_type_;
    }
    const auto one_byte_pointer = [&](std::size_t index) -> bool {
        const auto element = require_pointer(index, "a 1-byte integer");
        if (!element) {
            return false;
        }
        if (!is_integer(*element) || size_of(*element) != 1) {
            error(expression.location, "argument " + std::to_string(index + 1) + " to '" +
                                           name + "' must point to a 1-byte integer");
            return false;
        }
        return true;
    };
    if (name == "__atomic_test_and_set") {
        if (!arity(2) || !require_integer(1) || !one_byte_pointer(0)) {
            return failure_type();
        }
        return bool_type_;
    }
    if (name == "__atomic_clear") {
        if (!arity(2) || !require_integer(1) || !one_byte_pointer(0)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_thread_fence" || name == "__atomic_signal_fence") {
        if (!arity(1) || !require_integer(0)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__atomic_always_lock_free" || name == "__atomic_is_lock_free") {
        if (!arity(2) || !require_integer(0)) {
            return failure_type();
        }
        // The second argument is only a hint in GCC; accept a pointer or an
        // integer (null) and evaluate the first argument in IRGen.
        if (argument_types[1] && !is_pointer(*decay(argument_types[1])) &&
            !is_integer(*argument_types[1])) {
            error(expression.location, "argument 2 to '" + name +
                                           "' must be a pointer or null");
            return failure_type();
        }
        return bool_type_;
    }

    // Raw KR32 LL/SC/FENCE builtins. LL and SC operate on one aligned 4-byte word,
    // so only a 4-byte integer or pointer pointee is accepted.
    if (name == "__builtin_ll" || name == "__builtin_sc") {
        const auto word_pointer = [&](std::size_t index) -> TypePtr {
            const auto element = require_pointer(index, "a 4-byte integer or pointer");
            if (!element) {
                return nullptr;
            }
            const bool is_word = is_pointer(*element) ||
                                 (is_integer(*element) && size_of(*element) == 4);
            if (!is_word) {
                error(expression.location, "builtin '" + name +
                                               "' requires a pointer to a 4-byte integer or "
                                               "pointer; '" +
                                               type_name(*element) + "' is not supported");
                return nullptr;
            }
            return element;
        };
        if (name == "__builtin_ll") {
            if (!arity(1)) {
                return failure_type();
            }
            const auto element = word_pointer(0);
            return element ? value_type(element) : failure_type();
        }
        if (!arity(2)) {
            return failure_type();
        }
        const auto element = word_pointer(0);
        if (!element || !require_convertible(1, value_type(element))) {
            return failure_type();
        }
        return int_type_;
    }
    if (name == "__builtin_fence") {
        if (!arity(0)) {
            return failure_type();
        }
        return void_type_;
    }
    if (name == "__builtin_kr32_syscall") {
        if (!arity(4)) {
            return failure_type();
        }
        for (std::size_t index = 0; index < 4; ++index) {
            if (!require_integer(index)) {
                return failure_type();
            }
        }
        long long vector = 0;
        if (!evaluate_constant_expression(*arguments[0], vector)) {
            error(arguments[0]->location,
                  "the syscall vector argument to '__builtin_kr32_syscall' must be a "
                  "compile-time integer constant");
            return failure_type();
        }
        if (vector < 0 || vector > 255) {
            error(arguments[0]->location,
                  "the syscall vector argument to '__builtin_kr32_syscall' must be in 0..255");
            return failure_type();
        }
        return int_type_;
    }

    return std::nullopt;
}

TypePtr Sema::analyze_expression(const AstNode& expression) {
    if (expression_depth_ >= kMaxExpressionNesting || nesting_reported_) {
        if (!nesting_reported_) {
            nesting_reported_ = true;
            error(expression.location, "expression nesting is too deep (limit " +
                                           std::to_string(kMaxExpressionNesting) + ")");
        }
        return int_type_;
    }
    DepthGuard expression_guard(expression_depth_);
    switch (expression.kind) {
    case AstKind::IntegerLiteral: {
        const auto literal = integer_literal_type(expression);
        if (literal.too_large) {
            report_integer_literal_too_large(expression);
        }
        return literal.type;
    }
    case AstKind::FloatLiteral:
        return !expression.text.empty() &&
                       (expression.text.back() == 'f' || expression.text.back() == 'F')
                   ? float_type_
                   : double_type_;
    case AstKind::CharLiteral:
        // C++ gives a character literal the type char; C gives it int. Typing it int in
        // C++ made `make_tuple(41, 'a')` deduce `tuple<int, int>`, which could not be
        // assigned to the `tuple<int, char>` it was written into.
        return cxx_mode_ ? char_type_ : int_type_;
    case AstKind::StringLiteral:
        return pointer_to(char_type_);
    case AstKind::LambdaExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return pointer_to(function_of(int_type_, {}, false, true));
        }
        const auto& declarator = *expression.children.front();
        TypePtr explicit_return;
        if (std::find(declarator.labels.begin(), declarator.labels.end(),
                      "trailing-return") != declarator.labels.end()) {
            for (std::size_t index = 1; index < declarator.children.size(); ++index) {
                const auto* child = declarator.children[index].get();
                if (child && child->kind == AstKind::TypeName) {
                    explicit_return = analyze_type_name(*child);
                    break;
                }
            }
        }
        std::vector<TypePtr> parameters;
        for (std::size_t index = 1; index < declarator.children.size(); ++index) {
            const auto* parameter = declarator.children[index].get();
            if (parameter && parameter->kind == AstKind::ParameterDeclaration) {
                parameters.push_back(parameter_type(*parameter));
            }
        }
        const auto lambda_type = function_of(int_type_, parameters, false, true);
        const bool saved_auto_return = auto_return_active_;
        auto_return_active_ = explicit_return == nullptr;
        auto_return_type_ = nullptr;
        push_scope();
        std::size_t parameter_index = 0;
        for (std::size_t index = 1; index < declarator.children.size(); ++index) {
            const auto* parameter = declarator.children[index].get();
            if (!parameter || parameter->kind != AstKind::ParameterDeclaration) {
                continue;
            }
            if (parameter->children.size() > 1 && parameter->children[1]) {
                const auto name = declarator_name(*parameter->children[1]);
                if (!name.empty() && parameter_index < parameters.size()) {
                    declare_ordinary(Symbol{SymbolKind::Variable, name,
                                            parameters[parameter_index],
                                            parameter->location, true, 0});
                }
            }
            ++parameter_index;
        }
        for (std::size_t index = 2; index < expression.children.size();
             ++index) {
            const auto* capture = expression.children[index].get();
            if (!capture || capture->kind != AstKind::LambdaCapture ||
                capture->children.empty() || !capture->children.front()) {
                continue;
            }
            const auto capture_type =
                analyze_expression(*capture->children.front());
            expression_types_[capture->children.front().get()] = capture_type;
            declare_ordinary(Symbol{SymbolKind::Variable, capture->text,
                                    capture_type, capture->location, true, 0});
        }
        auto saved_labels = std::move(function_labels_);
        auto saved_gotos = std::move(function_gotos_);
        const auto saved_return_type = current_return_type_;
        current_return_type_ = explicit_return;
        function_labels_.clear();
        function_gotos_.clear();
        if (expression.children.size() > 1 && expression.children[1]) {
            analyze_statement(*expression.children[1]);
        }
        finish_goto_diagnostics();
        function_labels_ = std::move(saved_labels);
        function_gotos_ = std::move(saved_gotos);
        current_return_type_ = saved_return_type;
        pop_scope();
        TypePtr return_type = int_type_;
        if (explicit_return) {
            return_type = explicit_return;
        } else if (auto_return_type_) {
            return_type = auto_return_type_;
        } else if (auto_return_active_) {
            // A lambda with no return statement returns void, not int.
            return_type = void_type_;
        }
        auto_return_active_ = saved_auto_return;
        auto_return_type_ = nullptr;
        auto function_type = std::make_shared<Type>(*lambda_type);
        function_type->return_type = return_type;
        auto result = pointer_to(std::move(function_type));
        expression_types_[&expression] = result;
        return result;
    }
    case AstKind::Identifier:
        // A value parameter used as a value folds here, so code generation can
        // still see the number after the bindings are gone (ADR 0033).
        if (const auto bound = template_value_bindings_.find(expression.text);
            bound != template_value_bindings_.end()) {
            constant_folds_[&expression] = bound->second;
            return int_type_;
        }
        if (expression.text == "__func__") {
            if (current_function_name_.empty()) {
                error(expression.location, "'__func__' is only valid inside a function");
                return pointer_to(char_type_);
            }
            return pointer_to(qualify(char_type_, true, false));
        }
        if (auto* symbol = lookup_ordinary(expression.text)) {
            return symbol->type ? symbol->type : int_type_;
        }
        // Inside a member body an unqualified name may be a member of the
        // defining class or one of its bases, or one of its static members.
        if (enclosing_record_ != nullptr) {
            if (auto* statics = lookup_ordinary(enclosing_record_->tag + "::" +
                                                expression.text)) {
                return statics->type ? statics->type : int_type_;
            }
        }
        for (const auto* record = enclosing_record_; record != nullptr;
             record = record->base && record->base->record
                          ? record->base->record.get()
                          : nullptr) {
            for (const auto& member : record->members) {
                if (member.name == expression.text) {
                    check_member_access(expression.location, *record, member.name,
                                        member.access);
                    return member.type;
                }
            }
            for (const auto& method : record->methods) {
                if (method.name == expression.text) {
                    return method.type;
                }
            }
        }
        error(expression.location, "use of undeclared identifier '" + expression.text + "'");
        return int_type_;
    case AstKind::UnaryExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return int_type_;
        }
        const auto& operation = expression.text;
        if (operation == "placement_new") {
            if (expression.children.size() > 1 && expression.children[1] &&
                expression.children[1]->kind == AstKind::TypeName) {
                const bool saved_runtime_bound = allow_runtime_array_bound_;
                allow_runtime_array_bound_ = true;
                const auto type = analyze_type_name(*expression.children[1]);
                allow_runtime_array_bound_ = saved_runtime_bound;
                if (type) {
                    return pointer_to(type);
                }
            }
            return pointer_to(int_type_);
        }
        if (operation == "new") {
            if (expression.children.front()->kind == AstKind::TypeName) {
                const bool saved_runtime_bound = allow_runtime_array_bound_;
                allow_runtime_array_bound_ = true;
                const auto type = analyze_type_name(*expression.children.front());
                allow_runtime_array_bound_ = saved_runtime_bound;
                if (type) {
                    // `new T[n]` yields a pointer to the element T, not a
                    // pointer to the array type `T[n]` used to build it.
                    if (type->kind == TypeKind::Array && type->element) {
                        return pointer_to(type->element);
                    }
                    return pointer_to(type);
                }
            }
            return pointer_to(int_type_);
        }
        if (operation == "&" &&
            std::find(expression.labels.begin(), expression.labels.end(),
                      "member-address") != expression.labels.end()) {
            TypePtr member_pointer;
            if (resolve_member_address(expression, member_pointer)) {
                // Lowering matches the selected overload against this target
                // member-pointer type; keep it on the node.
                expression_types_[&expression] = member_pointer;
                return member_pointer;
            }
            return pointer_to(void_type_);
        }
        if (operation == "&" &&
            expression.children.front()->kind == AstKind::Identifier) {
            const auto& name = expression.children.front()->text;
            const auto overloads = function_overloads_.find(name);
            if (overloads != function_overloads_.end() &&
                !overloads->second.empty()) {
                TypePtr target = expected_member_address_type_;
                while (target && target->is_reference && target->element) {
                    target = target->element;
                }
                const bool function_pointer_target =
                    target && target->kind == TypeKind::Pointer &&
                    !target->is_member_pointer && target->element &&
                    target->element->kind == TypeKind::Function;
                const FunctionOverload* selected = nullptr;
                if (function_pointer_target) {
                    int matches = 0;
                    for (const auto& entry : overloads->second) {
                        if (entry.type && entry.type->kind == TypeKind::Function &&
                            same_declared_type(entry.type, target->element)) {
                            selected = &entry;
                            ++matches;
                        }
                    }
                    if (matches != 1) {
                        error(expression.location,
                              matches == 0
                                  ? "no overload of function '" + name +
                                        "' matches the target pointer type"
                                  : "address of overloaded function '" + name +
                                        "' is ambiguous");
                        return pointer_to(void_type_);
                    }
                } else if (overloads->second.size() > 1) {
                    error(expression.location,
                          "address of overloaded function '" + name +
                              "' is ambiguous");
                    return pointer_to(void_type_);
                } else {
                    selected = &overloads->second.front();
                }
                function_address_targets_[&expression] = selected->link_name;
                auto result = pointer_to(selected->type);
                expression_types_[&expression] = result;
                return result;
            }
        }
        auto operand = analyze_expression(*expression.children.front());
        if (operation == "delete" || operation == "delete[]") {
            return void_type_;
        }
        // An overloaded unary operator is a call to a member exactly as a binary
        // one is: rank the class's own overload set so the argument type (or the
        // empty prefix argument list) selects one, and record it for lowering.
        if ((operation == "-" || operation == "!" || operation == "~" ||
             operation == "++" || operation == "--") &&
            operand && operand->kind == TypeKind::Record && operand->record) {
            const auto name = "operator" + operation;
            bool declared = false;
            const auto operator_type = resolve_member_operator(
                expression, operand, name, {}, declared);
            if (declared) {
                return operator_type ? operator_type : int_type_;
            }
        }
        if (operation == "*") {
            // A reference is represented as an `is_reference` pointer whose
            // element is the referent. Dereference the referent, not the
            // reference wrapper: `int*& r; *r` has type int, not int*.
            auto operand_value = operand;
            while (operand_value && operand_value->is_reference &&
                   operand_value->element) {
                operand_value = operand_value->element;
            }
            const auto decayed = decay(operand_value);
            if (decayed && decayed->kind == TypeKind::Pointer && decayed->element) {
                return decayed->element;
            }
            // A class may overload dereference, which *owner uses.
            if (operand && operand->kind == TypeKind::Record && operand->record) {
                for (auto* record = operand->record.get(); record != nullptr;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    for (const auto& method : record->methods) {
                        if (method.name == "operator*" && method.type) {
                            return method.type->return_type;
                        }
                    }
                }
            }
            if (operand && operand->kind == TypeKind::Function) {
                return operand;
            }
            error(expression.location, "cannot dereference a non-pointer value");
            return int_type_;
        }
        if (operation == "&") {
            // The address of a reference variable is the address of its
            // referent, so the pointer's element is the referent's type; taking
            // the reference itself yields ptr<T&> and nothing can use it.
            if (operand && operand->is_reference && operand->element) {
                return pointer_to(operand->element);
            }
            return pointer_to(operand);
        }
        if (operation == "!") {
            return cxx_mode_ ? bool_type_ : int_type_;
        }
        if (operation == "~" || operation == "+" || operation == "-") {
            // The operand of +, - and ~ is integer-promoted; a bit-field's
            // promotion is decided by its width, not just its declared type.
            const auto* operand_node = expression.children.front().get();
            return promote(effective_value_type(*operand_node, operand));
        }
        if (operation == "++" || operation == "--") {
            if (operand && operand->kind != TypeKind::Record &&
                !in_template_context()) {
                const auto value = effective_value_type(*expression.children.front(),
                                                        operand);
                if (!value || (!is_arithmetic(*value) &&
                               value->kind != TypeKind::Pointer &&
                               value->kind != TypeKind::Enum)) {
                    error(expression.location,
                          "cannot apply '" + operation + "' to a value of type '" +
                              (operand ? type_name(*operand) : std::string{"void"}) +
                              "'");
                } else if (!is_modifiable_lvalue(*expression.children.front(),
                                                 operand)) {
                    error(expression.location,
                          "operand of '" + operation +
                              "' is not a modifiable lvalue");
                }
            }
            return operand;
        }
        return operand;
    }
    case AstKind::PostfixExpression:
        if (!expression.children.empty() && expression.children.front()) {
            const auto operand = analyze_expression(*expression.children.front());
            const auto& operation = expression.text;
            if ((operation == "++" || operation == "--") && operand &&
                operand->kind == TypeKind::Record && operand->record &&
                !in_template_context()) {
                // Postfix `record++` calls `operator++(int)`; rank with the
                // dummy int argument so the postfix overload is selected and
                // the expression takes that operator's return type (not the
                // operand record type).
                const std::vector<bool> null_constants = {false};
                const std::vector<bool> braced = {false};
                bool declared = false;
                const auto operator_type = resolve_member_operator(
                    expression, operand, "operator" + operation, {int_type_},
                    declared, &null_constants, &braced);
                if (declared) {
                    return operator_type ? operator_type : int_type_;
                }
            }
            if ((operation == "++" || operation == "--") && operand &&
                operand->kind != TypeKind::Record && !in_template_context()) {
                const auto value = effective_value_type(*expression.children.front(),
                                                        operand);
                if (!value || (!is_arithmetic(*value) &&
                               value->kind != TypeKind::Pointer &&
                               value->kind != TypeKind::Enum)) {
                    error(expression.location,
                          "cannot apply '" + operation + "' to a value of type '" +
                              type_name(*operand) + "'");
                } else if (!is_modifiable_lvalue(*expression.children.front(),
                                                 operand)) {
                    error(expression.location,
                          "operand of '" + operation +
                              "' is not a modifiable lvalue");
                }
            }
            return operand;
        }
        return int_type_;
    case AstKind::BinaryExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return int_type_;
        }
        const auto& operation = expression.text;
        if (operation == ".*" || operation == "->*") {
            auto object = analyze_expression(*expression.children[0]);
            auto member = analyze_expression(*expression.children[1]);
            if (member) {
                // Lowering distinguishes a data member pointer from a function
                // pointer by this operand's type.
                expression_types_[expression.children[1].get()] = member;
            }
            if (!member || !member->is_member_pointer) {
                error(expression.location,
                      "'" + operation + "' requires a pointer to member function");
                return int_type_;
            }
            // A template pattern's `T::*` has no bound class yet; the member
            // pointer is a dependent placeholder and the instance analysis
            // checks the real object class.
            if (!member->dependent_member_pointer) {
                TypePtr object_type = object;
                while (object_type && object_type->is_reference &&
                       object_type->element) {
                    object_type = object_type->element;
                }
                if (operation == "->*") {
                    object_type = decay(object_type);
                    if (object_type && object_type->kind == TypeKind::Pointer) {
                        object_type = object_type->element;
                    } else {
                        object_type = nullptr;
                    }
                }
                if (!object_type || object_type->kind != TypeKind::Record ||
                    !object_type->record) {
                    error(expression.location,
                          "'" + operation + "' requires a class object or pointer");
                    return int_type_;
                }
                bool compatible = member->member_class == nullptr;
                for (const RecordInfo* level = object_type->record.get();
                     level != nullptr && !compatible;
                     level = level->base && level->base->record
                                 ? level->base->record.get()
                                 : nullptr) {
                    if (member->member_class &&
                        level == member->member_class.get()) {
                        compatible = true;
                    }
                }
                if (!compatible) {
                    error(expression.location,
                          "pointer to member of class '" +
                              (member->member_class
                                   ? member->member_class->tag
                                   : std::string{}) +
                              "' cannot be applied to '" +
                              object_type->record->tag + "'");
                    return int_type_;
                }
            }
            // The expression denotes an unbound member function; a following
            // call binds the object. A non-call use is a function lvalue. For a
            // data member pointer it is the member's type.
            TypePtr result_type = member->element ? member->element : int_type_;
            expression_types_[&expression] = result_type;
            return result_type;
        }
        auto left = analyze_expression(*expression.children[0]);
        auto right = analyze_expression(*expression.children[1]);
        if (left && left->kind == TypeKind::Record && left->record) {
            const auto name = "operator" + operation;
            bool declared = false;
            const std::vector<bool> null_constants = {
                expression.children[1] &&
                is_null_pointer_constant(*expression.children[1])};
            const std::vector<bool> braced = {
                expression.children[1] &&
                expression.children[1]->kind == AstKind::InitializerList};
            const auto operator_type = resolve_member_operator(
                expression, left, name, {right}, declared, &null_constants,
                &braced);
            if (declared) {
                return operator_type ? operator_type : int_type_;
            }
            if (auto* function = lookup_ordinary(name);
                function && function->type &&
                function->type->kind == TypeKind::Function) {
                return function->type->return_type;
            }
        }
        const bool comparison = operation == "==" || operation == "!=" ||
                                operation == "<" || operation == ">" ||
                                operation == "<=" || operation == ">=";
        // Only when neither side is something a record could convert to: a
        // record beside a scalar compares through its conversion operator.
        if (comparison &&
            (left && left->kind == TypeKind::Record) &&
            (right && right->kind == TypeKind::Record)) {
            // The operator lookup above found nothing on the record, and a record
            // has no scalar form to compare. Reporting it here beats emitting a
            // comparison of aggregate values, which the IR verifier then rejects
            // as a compiler bug.
            const auto& record =
                left && left->kind == TypeKind::Record && left->record
                    ? left->record->tag
                    : (right && right->record ? right->record->tag
                                              : std::string{});
            error(expression.location,
                  "no matching 'operator" + operation +
                      "' for operands of record type '" + record + "'");
            return int_type_;
        }
        // A bit-field operand contributes its width-promoted value type to
        // arithmetic, bitwise and shift typing, matching unary and argument
        // typing and the constant evaluator.
        const auto strip_reference = [](TypePtr type) {
            while (type && type->is_reference && type->element) {
                type = type->element;
            }
            return type;
        };
        left = strip_reference(effective_value_type(*expression.children[0], left));
        right = strip_reference(effective_value_type(*expression.children[1], right));
        if (!left || !right) {
            return int_type_;
        }
        // A record operand beside a scalar can use its conversion operator for
        // built-in arithmetic (`make() + 1` with `operator int()`); IRGen
        // lowers that conversion operator for the arithmetic expression. Pick
        // the declared scalar result type (preferably one matching the other
        // operand) so usual-arithmetic typing sees a scalar on both sides.
        const auto record_conversion_result =
            [&](const TypePtr& record_type,
                const TypePtr& other) -> TypePtr {
            if (!record_type || record_type->kind != TypeKind::Record ||
                !record_type->record || !other) {
                return nullptr;
            }
            if (!is_arithmetic(*other) && other->kind != TypeKind::Pointer) {
                return nullptr;
            }
            TypePtr fallback;
            for (const auto* level = record_type->record.get(); level != nullptr;
                 level = level->base && level->base->record
                             ? level->base->record.get()
                             : nullptr) {
                for (const auto& method : level->methods) {
                    if (method.name.rfind("operator ", 0) != 0 || !method.type ||
                        method.type->kind != TypeKind::Function) {
                        continue;
                    }
                    auto result = method.type->return_type;
                    while (result && result->is_reference && result->element) {
                        result = result->element;
                    }
                    result = without_top_qualifiers(result);
                    if (!result ||
                        (!is_arithmetic(*result) &&
                         result->kind != TypeKind::Pointer)) {
                        continue;
                    }
                    if (same_declared_type(result, other)) {
                        return result;
                    }
                    if (!fallback) {
                        fallback = result;
                    }
                }
            }
            return fallback;
        };
        if (left->kind == TypeKind::Record) {
            if (const auto converted = record_conversion_result(left, right)) {
                left = converted;
            }
        } else if (right->kind == TypeKind::Record) {
            if (const auto converted = record_conversion_result(right, left)) {
                right = converted;
            }
        }
        const auto decayed_left = decay(left);
        const auto decayed_right = decay(right);
        if (operation == "&&" || operation == "||") {
            return cxx_mode_ ? bool_type_ : int_type_;
        }
        if (comparison) {
            return cxx_mode_ ? bool_type_ : int_type_;
        }
        const bool left_pointer =
            decayed_left && decayed_left->kind == TypeKind::Pointer;
        const bool right_pointer =
            decayed_right && decayed_right->kind == TypeKind::Pointer;
        if (in_template_context()) {
            // Preserve the established permissive typing for template bodies
            // whose dependent types are still partially substituted.
            if (operation == "+") {
                if (left_pointer) {
                    return decayed_left;
                }
                if (right_pointer) {
                    return decayed_right;
                }
                return usual_arithmetic(left, right);
            }
            if (operation == "-") {
                if (left_pointer && right_pointer) {
                    return ptrdiff_type_;
                }
                if (left_pointer) {
                    return decayed_left;
                }
                return usual_arithmetic(left, right);
            }
            if (operation == "<<" || operation == ">>") {
                return promote(left);
            }
            return usual_arithmetic(left, right);
        }
        if (operation == "+") {
            // `array + n` has pointer type, not element type: decay first, because
            // is_pointer answers false for an Array and the arithmetic fallback then
            // decayed all the way to the element, so `*(values + 3)` was rejected as
            // a dereference of a non-pointer.
            if (left_pointer && right_pointer) {
                error(expression.location,
                      "invalid operands to binary '+' (pointer + pointer)");
                return int_type_;
            }
            if (left_pointer) {
                if (!is_integer(*right)) {
                    error(expression.location,
                          "invalid operands to binary '+' (pointer + non-integer)");
                    return int_type_;
                }
                return decayed_left;
            }
            if (right_pointer) {
                if (!is_integer(*left)) {
                    error(expression.location,
                          "invalid operands to binary '+' (non-integer + pointer)");
                    return int_type_;
                }
                return decayed_right;
            }
            if (!is_arithmetic(*left) || !is_arithmetic(*right)) {
                error(expression.location, "invalid operands to binary '+'");
                return int_type_;
            }
            return usual_arithmetic(left, right);
        }
        if (operation == "-") {
            if (left_pointer && right_pointer) {
                return ptrdiff_type_;
            }
            if (left_pointer) {
                if (!is_integer(*right)) {
                    error(expression.location,
                          "invalid operands to binary '-' (pointer - non-integer)");
                    return int_type_;
                }
                return decayed_left;
            }
            if (right_pointer) {
                error(expression.location,
                      "invalid operands to binary '-' (non-pointer - pointer)");
                return int_type_;
            }
            if (!is_arithmetic(*left) || !is_arithmetic(*right)) {
                error(expression.location, "invalid operands to binary '-'");
                return int_type_;
            }
            return usual_arithmetic(left, right);
        }
        if (operation == "<<" || operation == ">>") {
            if (!is_integer(*left) || !is_integer(*right)) {
                error(expression.location,
                      "invalid operands to shift operator '" + operation +
                          "' (integer operands required)");
                return int_type_;
            }
            return promote(left);
        }
        // `%`, the bitwise operators and the remaining arithmetic operators
        // all apply the usual arithmetic conversions to both operands.
        if (operation == "%" || operation == "&" || operation == "|" ||
            operation == "^") {
            if (!is_integer(*left) || !is_integer(*right)) {
                error(expression.location,
                      "invalid operands to binary '" + operation +
                          "' (integer operands required)");
                return int_type_;
            }
        } else if (!is_arithmetic(*left) || !is_arithmetic(*right)) {
            error(expression.location,
                  "invalid operands to binary '" + operation + "'");
            return int_type_;
        }
        return usual_arithmetic(left, right);
    }
    case AstKind::AssignmentExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return int_type_;
        }
        auto left = analyze_expression(*expression.children[0]);
        const auto saved_member_address_type = expected_member_address_type_;
        if (expected_member_address_type_ == nullptr && left &&
            left->kind == TypeKind::Pointer &&
            (left->is_member_pointer ||
             (left->element &&
              left->element->kind == TypeKind::Function))) {
            expected_member_address_type_ = left;
        }
        const auto right = analyze_expression(*expression.children[1]);
        expected_member_address_type_ = saved_member_address_type;
        // A compound assignment on a record is a call to an `operator+=` (or the
        // matching name). When the class declares more than one overload, the
        // right operand's type selects one exactly as a member call does.
        if (expression.text != "=" && left && left->kind == TypeKind::Record &&
            left->record) {
            bool declared = false;
            const std::vector<bool> null_constants = {
                expression.children[1] &&
                is_null_pointer_constant(*expression.children[1])};
            const std::vector<bool> braced = {
                expression.children[1] &&
                expression.children[1]->kind == AstKind::InitializerList};
            (void)resolve_member_operator(expression, left,
                                          "operator" + expression.text, {right},
                                          declared, &null_constants, &braced);
        }
        // A plain record assignment is selected from the operand's value
        // category by the lowering path, but that never consults a declared
        // `operator=` whose parameter is not the record itself: `string =
        // "text"` could not reach `operator=(const char*)`. Rank the class's own
        // assignment operators the way a member call is ranked, preferring the
        // operand's value category, and record the choice for lowering; a tie is
        // ambiguous rather than the first declaration.
        if (expression.text == "=" && left && left->kind == TypeKind::Record &&
            left->record && right && expression.children[1]) {
            std::vector<const RecordMethod*> candidates;
            for (const auto& method : left->record->methods) {
                if (method.name == "operator=" && method.type &&
                    method.type->kind == TypeKind::Function &&
                    method.type->parameters.size() == 1 &&
                    method.type->parameters.front()) {
                    candidates.push_back(&method);
                }
            }
            if (!candidates.empty()) {
                bool source_is_rvalue = right->is_rvalue_reference;
                if (expression.children[1]->kind == AstKind::CastExpression &&
                    expression.children[1]->children.size() > 1 &&
                    expression.children[1]->children.front()) {
                    const auto cast_type = analyze_type_name(
                        *expression.children[1]->children.front());
                    source_is_rvalue =
                        cast_type && cast_type->is_rvalue_reference;
                }
                int best_score = 0;
                const RecordMethod* selected = nullptr;
                bool ambiguous = false;
                for (const auto* candidate : candidates) {
                    const auto& parameter = candidate->type->parameters.front();
                    const auto rank = implicit_conversion_rank(
                        *expression.children[1], right, parameter);
                    if (!rank) {
                        continue;
                    }
                    int score = *rank * 10;
                    if (source_is_rvalue) {
                        if (parameter->is_rvalue_reference) {
                            // The operand's value category selects this one.
                        } else if (parameter->is_reference) {
                            // An rvalue binds to a const lvalue reference, one
                            // rank worse than to an rvalue reference.
                            if (!parameter->element || !parameter->element->is_const) {
                                continue;
                            }
                            score += 1;
                        } else {
                            score += 2;
                        }
                    } else if (parameter->is_reference &&
                               !parameter->is_rvalue_reference) {
                        // The operand's value category selects this one.
                    } else if (!parameter->is_reference) {
                        score += 1;
                    } else {
                        // An rvalue reference cannot bind an lvalue.
                        continue;
                    }
                    if (selected == nullptr || score < best_score) {
                        selected = candidate;
                        best_score = score;
                        ambiguous = false;
                    } else if (score == best_score) {
                        ambiguous = true;
                    }
                }
                if (selected != nullptr && ambiguous) {
                    error(expression.location,
                          "call to member function '" + left->record->tag +
                              "::operator=' is ambiguous");
                } else if (selected != nullptr && !selected->is_deleted) {
                    // A deleted assignment is left to the lowering path, which
                    // owns that rule and names it `call to deleted assignment
                    // operator`; recording the selection would step over it.
                    member_call_selections_[&expression] =
                        MemberCallSelection{selected->type, selected->is_const};
                }
            }
        }
        if (left && (left->kind == TypeKind::Array || left->kind == TypeKind::Function ||
                     left->is_const)) {
            error(expression.location, "assignment to a non-modifiable lvalue");
        }
        // A member of a const object is not assignable even though the member's
        // own type carries no qualifier — unless it is declared `mutable`.
        if (expression.children[0]->kind == AstKind::MemberExpression &&
            !expression.children[0]->children.empty() &&
            expression.children[0]->children.front()) {
            auto base = analyze_expression(*expression.children[0]->children.front());
            if (base && base->kind == TypeKind::Pointer) {
                base = base->element;
            }
            if (base && base->kind == TypeKind::Record && base->is_const) {
                bool mutable_member = false;
                for (const auto* record = base->record.get();
                     record != nullptr && !mutable_member;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    for (const auto& member : record->members) {
                        if (member.name == expression.children[0]->text &&
                            member.is_mutable) {
                            mutable_member = true;
                            break;
                        }
                    }
                }
                if (!mutable_member) {
                    error(expression.location, "assignment to a member of a const object");
                }
            }
        }
        const bool already_bad_lvalue =
            left && (left->kind == TypeKind::Array ||
                     left->kind == TypeKind::Function || left->is_const);
        if (!already_bad_lvalue && left && !in_template_context() &&
            !is_modifiable_lvalue(*expression.children[0], left)) {
            error(expression.location, "assignment to a non-modifiable lvalue");
        }
        if (left && right && !already_bad_lvalue && !in_template_context()) {
            if (expression.text == "=") {
                if (left->kind == TypeKind::Record) {
                    // A record assignment may select a declared operator=; the
                    // record-to-record conversion family is still checked here.
                    if (right->kind == TypeKind::Record &&
                        !implicit_conversion_rank(*expression.children[1], right,
                                                  left)) {
                        error(expression.location,
                              "cannot assign '" + type_name(*right) + "' to '" +
                                  type_name(*left) + "'");
                    }
                } else if (!implicit_conversion_rank(*expression.children[1],
                                                     right, left)) {
                    error(expression.location,
                          "cannot assign '" + type_name(*right) + "' to '" +
                              type_name(*left) + "'");
                }
            } else if (left->kind != TypeKind::Record) {
                TypePtr destination = left;
                while (destination && destination->is_reference &&
                       destination->element) {
                    destination = destination->element;
                }
                if (destination && destination->kind == TypeKind::Pointer) {
                    if (!is_integer(*right)) {
                        error(expression.location,
                              "compound assignment to a pointer requires an "
                              "integer operand");
                    }
                } else if (!implicit_conversion_rank(*expression.children[1],
                                                     right, left)) {
                    error(expression.location,
                          "cannot assign '" + type_name(*right) + "' to '" +
                              type_name(*left) + "'");
                }
            }
        }
        return left;
    }
    case AstKind::ConditionalExpression: {
        if (expression.children.size() < 3 || !expression.children[0] ||
            !expression.children[1] || !expression.children[2]) {
            return int_type_;
        }
        analyze_expression(*expression.children[0]);
        auto when_true = analyze_expression(*expression.children[1]);
        auto when_false = analyze_expression(*expression.children[2]);
        // A bit-field branch contributes its width-promoted value type before
        // the conditional's usual arithmetic conversions; a class template's
        // body and lowered code then see the same result type Sema recorded.
        when_true = effective_value_type(*expression.children[1], when_true);
        when_false = effective_value_type(*expression.children[2], when_false);
        // Code generation needs the operator's own type: the branches may be
        // names it cannot infer, and re-analysis is impossible once the
        // function's scopes are gone.
        TypePtr conditional_type;
        if (when_true && when_false) {
            if (is_arithmetic(*when_true) && is_arithmetic(*when_false)) {
                conditional_type = usual_arithmetic(when_true, when_false);
            } else if (when_true->kind == TypeKind::Pointer ||
                       when_true->kind == TypeKind::Array) {
                // A pointer branch with a null-pointer-constant (or another
                // pointer) branch has the pointer type; `cond ? 0 : ptr` must
                // not be typed as int.
                conditional_type = when_true;
            } else if (when_false->kind == TypeKind::Pointer ||
                       when_false->kind == TypeKind::Array) {
                conditional_type = when_false;
            } else {
                conditional_type = when_true;
            }
        } else {
            conditional_type = when_true ? when_true : when_false;
        }
        expression_types_[&expression] = conditional_type;
        return conditional_type;
    }
    case AstKind::CommaExpression:
        if (expression.children.size() >= 2 && expression.children[0] &&
            expression.children[1]) {
            analyze_expression(*expression.children[0]);
            return analyze_expression(*expression.children[1]);
        }
        return int_type_;
    case AstKind::CallExpression: {
        // The analysis has many early returns; compute the result in a lambda
        // and cache it for every call, not only the builtin and constructor
        // paths. Code generation then reads the result type Sema already
        // determined instead of re-deriving it from the callee's shape, so a
        // call through a functor or another non-obvious callee still resolves
        // for atomic-access detection (G-223).
        TypePtr result = [&]() -> TypePtr {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return int_type_;
        }
        TypePtr callee_type;
        const auto* callee = expression.children[0].get();
        if (callee->kind == AstKind::BinaryExpression &&
            (callee->text == ".*" || callee->text == "->*")) {
            // `(obj.*pm)(args)` / `(objp->*pm)(args)`: the callee denotes a
            // method function whose first parameter is the object. Lowering
            // binds the object; arity here counts only the explicit arguments.
            const auto called_type = analyze_expression(*callee);
            if (!called_type) {
                return int_type_;
            }
            const auto& arguments = expression.children[1]->children;
            if (called_type->kind == TypeKind::Pointer &&
                called_type->element &&
                called_type->element->kind == TypeKind::Function) {
                // A data member pointer may name a function-pointer member;
                // `(obj.*pm)()` then calls the loaded function pointer.
                for (const auto& argument : arguments) {
                    if (argument) {
                        static_cast<void>(analyze_expression(*argument));
                    }
                }
                const auto& function = *called_type->element;
                const auto required =
                    function.parameters.size() > function.default_argument_count
                        ? function.parameters.size() -
                              function.default_argument_count
                        : std::size_t{0};
                if (arguments.size() < required ||
                    arguments.size() > function.parameters.size()) {
                    error(expression.location,
                          "wrong number of arguments to function call");
                }
                return function.return_type ? function.return_type
                                            : int_type_;
            }
            if (called_type->kind != TypeKind::Function) {
                return int_type_;
            }
            const auto function_type = called_type;
            for (const auto& argument : arguments) {
                if (argument) {
                    static_cast<void>(analyze_expression(*argument));
                }
            }
            const auto user_parameters =
                function_type->parameters.empty()
                    ? std::size_t{0}
                    : function_type->parameters.size() - 1;
            const auto required =
                user_parameters > function_type->default_argument_count
                    ? user_parameters - function_type->default_argument_count
                    : std::size_t{0};
            if (arguments.size() < required || arguments.size() > user_parameters) {
                error(expression.location,
                      "wrong number of arguments in member-pointer call: got " +
                          std::to_string(arguments.size()) + ", expected " +
                          std::to_string(required) + ".." +
                          std::to_string(user_parameters));
            }
            return function_type->return_type ? function_type->return_type
                                              : int_type_;
        }
        if (callee->kind == AstKind::Identifier) {
            if (auto builtin = analyze_builtin_call(expression)) {
                expression_types_[&expression] = *builtin;
                return *builtin;
            }
            const auto overloads = function_overloads_.find(callee->text);
            if (overloads != function_overloads_.end() &&
                overloads->second.size() > 1) {
                const auto& arguments = expression.children[1]->children;
                std::vector<TypePtr> argument_types;
                std::vector<bool> null_pointer_constants;
                std::vector<bool> braced_arguments;
                for (const auto& argument : arguments) {
                    argument_types.push_back(argument
                                                 ? analyze_expression(*argument)
                                                 : nullptr);
                    null_pointer_constants.push_back(
                        argument && is_null_pointer_constant(*argument));
                    braced_arguments.push_back(
                        argument &&
                        argument->kind == AstKind::InitializerList);
                }
                struct FreeCandidate {
                    const FunctionOverload* entry = nullptr;
                    std::vector<int> ranks;
                };
                std::vector<FreeCandidate> candidates;
                for (const auto& entry : overloads->second) {
                    if (!entry.type || entry.type->kind != TypeKind::Function) {
                        continue;
                    }
                    const auto& parameters = entry.type->parameters;
                    const auto required =
                        parameters.size() > entry.type->default_argument_count
                            ? parameters.size() -
                                  entry.type->default_argument_count
                            : std::size_t{0};
                    if (arguments.size() < required ||
                        arguments.size() > parameters.size()) {
                        continue;
                    }
                    bool viable = true;
                    std::vector<int> ranks;
                    for (std::size_t index = 0; index < arguments.size(); ++index) {
                        if (braced_arguments[index]) {
                            TypePtr target = parameters[index];
                            while (target && target->is_reference &&
                                   target->element) {
                                target = target->element;
                            }
                            if (target &&
                                (target->kind == TypeKind::Record ||
                                 target->kind == TypeKind::Array)) {
                                ranks.push_back(2);
                                continue;
                            }
                        }
                        const auto rank = conversion_rank(
                            argument_types[index], parameters[index],
                            null_pointer_constants[index]);
                        if (!rank) {
                            viable = false;
                            break;
                        }
                        ranks.push_back(*rank);
                    }
                    if (viable) {
                        candidates.push_back({&entry, std::move(ranks)});
                    }
                }
                const FunctionOverload* selected = nullptr;
                bool ambiguous = false;
                if (candidates.empty()) {
                    selected = nullptr;
                } else if (candidates.size() == 1) {
                    selected = candidates.front().entry;
                } else {
                    // C++ [over.match.best]: a candidate is better only when it
                    // is no worse on every argument and better on at least one.
                    // Summing ranks can select a candidate that no per-argument
                    // dominance relation supports.
                    const auto better = [](const FreeCandidate& left,
                                           const FreeCandidate& right) {
                        bool strictly_better = false;
                        for (std::size_t index = 0;
                             index < left.ranks.size() && index < right.ranks.size();
                             ++index) {
                            if (left.ranks[index] > right.ranks[index]) {
                                return false;
                            }
                            if (left.ranks[index] < right.ranks[index]) {
                                strictly_better = true;
                            }
                        }
                        return strictly_better;
                    };
                    std::vector<std::size_t> best;
                    for (std::size_t index = 0; index < candidates.size(); ++index) {
                        bool dominated = false;
                        for (std::size_t other = 0; other < candidates.size(); ++other) {
                            if (other != index &&
                                better(candidates[other], candidates[index])) {
                                dominated = true;
                                break;
                            }
                        }
                        if (!dominated) {
                            best.push_back(index);
                        }
                    }
                    if (best.size() == 1) {
                        selected = candidates[best.front()].entry;
                    } else {
                        ambiguous = true;
                    }
                }
                if (selected == nullptr || ambiguous) {
                    error(expression.location,
                          ambiguous
                              ? "call to overloaded function '" + callee->text +
                                    "' is ambiguous"
                              : "no matching overload for call to '" +
                                    callee->text + "'");
                    return int_type_;
                }
                call_targets_[&expression] = selected->link_name;
                return selected->type->return_type ? selected->type->return_type
                                                   : int_type_;
            }
        }
        // Filled in by the unqualified member branch below, then resolved after
        // the arguments are analysed like the qualified form.
        const RecordInfo* member_owning = nullptr;
        std::vector<const RecordMethod*> member_candidates;
        // A call through a member expression with same-name overloads is
        // resolved by argument count and conversion ranking here; the ordinary
        // member path keeps the lone-member and data-member cases (Sema has the
        // result recorded for code generation).
        if (callee->kind == AstKind::MemberExpression) {
            TypePtr member_result;
            if (analyze_member_call(expression, *callee, member_result)) {
                return member_result;
            }
        }
        if (callee->kind == AstKind::Identifier &&
            (callee->text == "std::min" ||
             callee->text == "std::max")) {
            const auto& arguments = expression.children[1]->children;
            if (arguments.empty() || !arguments.front()) {
                return int_type_;
            }
            std::vector<TypePtr> argument_types;
            argument_types.reserve(arguments.size());
            for (const auto& argument : arguments) {
                argument_types.push_back(argument
                                             ? analyze_expression(*argument)
                                             : nullptr);
            }
            // An explicit template argument fixes the result type:
            // std::min<double>(1, 2.0) is double regardless of the operand
            // spelling.
            for (const auto& label : callee->labels) {
                constexpr std::string_view argument_prefix = "template-arg:";
                if (label.rfind(argument_prefix, 0) == 0) {
                    if (auto explicit_type = template_argument_type(
                            label.substr(argument_prefix.size()))) {
                        return explicit_type;
                    }
                }
            }
            // Otherwise std::min/std::max returns the common arithmetic type
            // of the operands, not the first operand's type: std::min(1, 2.0)
            // has type double.
            TypePtr common = argument_types.front();
            for (std::size_t index = 1; index < argument_types.size(); ++index) {
                const auto& next = argument_types[index];
                if (!next) {
                    continue;
                }
                if (!common) {
                    common = next;
                    continue;
                }
                if (is_arithmetic(*common) && is_arithmetic(*next)) {
                    common = usual_arithmetic(common, next);
                }
            }
            return common ? common : int_type_;
        }
        if (callee->kind == AstKind::Identifier &&
            callee->text == "std::swap") {
            for (const auto& argument : expression.children[1]->children) {
                if (argument) {
                    analyze_expression(*argument);
                }
            }
            return void_type_;
        }
        if (callee->kind == AstKind::Identifier &&
            (callee->text == "std::move" ||
             callee->text == "std::forward")) {
            const auto& arguments = expression.children[1]->children;
            if (arguments.empty() || !arguments.front()) {
                return int_type_;
            }
            auto argument = analyze_expression(*arguments.front());
            auto reference = std::make_shared<Type>(*pointer_to(std::move(argument)));
            reference->is_reference = true;
            reference->is_rvalue_reference = true;
            return reference;
        }
        if (callee->kind == AstKind::Identifier) {
            if (cxx_mode_ && callee->text.find("::") != std::string::npos) {
                const auto separator = callee->text.rfind("::");
                const auto class_name = callee->text.substr(0, separator);
                const auto method_name = callee->text.substr(separator + 2);
                // A qualified template-id is a constructor call, not a method call: the
                // template arguments are labels on the callee, and the pattern is
                // registered under the last component (`tuple`), not the qualified
                // spelling. Instantiating here makes the expression's type the instance;
                // without it `std::tuple<int, int>(3, 4)` was typed as the primary
                // pattern and the IR verifier rejected the return.
                bool is_template_id = false;
                std::vector<std::string> template_arguments;
                for (const auto& label : callee->labels) {
                    constexpr std::string_view argument_prefix = "template-arg:";
                    if (label == "template-id") {
                        is_template_id = true;
                    } else if (label.rfind(argument_prefix, 0) == 0) {
                        template_arguments.push_back(label.substr(argument_prefix.size()));
                    }
                }
                if (is_template_id && !template_arguments.empty()) {
                    for (const auto& argument : expression.children[1]->children) {
                        if (argument) {
                            analyze_expression(*argument);
                        }
                    }
                    if (const auto instance = instantiate_class_template(
                            method_name, template_arguments)) {
                        return instance;
                    }
                }
                auto* tag = lookup_tag(class_name);
                if (tag && tag->type && tag->type->kind == TypeKind::Record &&
                    tag->type->record) {
                    for (const auto& method : tag->type->record->methods) {
                        if (method.name == method_name && method.type) {
                            if (method.is_deleted) {
                                error(callee->location,
                                      "use of deleted function '" + class_name + "::" +
                                          method_name + "'");
                            }
                            check_member_access(callee->location, *tag->type->record,
                                                method.name, method.access);
                            const auto& arguments = expression.children[1]->children;
                            std::vector<TypePtr> argument_types;
                            for (const auto& argument : arguments) {
                                if (argument) {
                                    argument_types.push_back(
                                        analyze_expression(*argument));
                                } else {
                                    argument_types.push_back(nullptr);
                                }
                            }
                            if (method.type->kind == TypeKind::Function) {
                                const auto& function = *method.type;
                                const auto required =
                                    function.parameters.size() >
                                            function.default_argument_count
                                        ? function.parameters.size() -
                                              function.default_argument_count
                                        : std::size_t{0};
                                if (!in_template_context() &&
                                    (arguments.size() < required ||
                                    (!function.variadic &&
                                     arguments.size() > function.parameters.size()))) {
                                    error(expression.location,
                                          "wrong number of arguments to function call");
                                }
                                check_argument_conversions(
                                    arguments, argument_types, function,
                                    class_name + "::" + method_name);
                            }
                            return method.type->return_type;
                        }
                    }
                }
            }
            auto* symbol = lookup_ordinary(callee->text);
            // An unqualified call inside a member body may name a member
            // function of the defining class or one of its bases. The receiver
            // is `this`, so the enclosing body's constness decides.
            TypePtr member_method;
            if (!symbol && enclosing_record_ != nullptr) {
                for (const auto* record = enclosing_record_; record != nullptr;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    for (const auto& method : record->methods) {
                        if (method.name == callee->text && method.type) {
                            member_candidates.push_back(&method);
                        }
                    }
                    if (!member_candidates.empty()) {
                        member_owning = record;
                        member_method = member_candidates.front()->type;
                        break;
                    }
                }
            }
            if (symbol && symbol->type && symbol->type->kind == TypeKind::Record &&
                symbol->type->record) {
                for (auto* record = symbol->type->record.get(); record != nullptr;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    for (const auto& method : record->methods) {
                        if (method.name == "operator()" && method.type) {
                            const auto& arguments = expression.children[1]->children;
                            std::vector<TypePtr> argument_types;
                            for (const auto& argument : arguments) {
                                if (argument) {
                                    argument_types.push_back(
                                        analyze_expression(*argument));
                                } else {
                                    argument_types.push_back(nullptr);
                                }
                            }
                            if (method.type->kind == TypeKind::Function) {
                                check_argument_conversions(
                                    arguments, argument_types, *method.type,
                                    "operator()");
                            }
                            return method.type->return_type;
                        }
                    }
                }
                if (symbol->kind == SymbolKind::RecordTag ||
                    symbol->kind == SymbolKind::Typedef) {
                    const auto& arguments = expression.children[1]->children;
                    std::vector<TypePtr> argument_types;
                    for (const auto& argument : arguments) {
                        if (argument) {
                            argument_types.push_back(
                                analyze_expression(*argument));
                        } else {
                            argument_types.push_back(nullptr);
                        }
                    }
                    // `P<int>()` names a template-id: the parser records the arguments as
                    // labels on the callee. Instantiating here, during analysis, means the
                    // class instantiation exists before code generation collects class
                    // methods; returning the symbol's type gave the pattern instead, so a
                    // member call on the temporary found no member.
                    bool is_template_id = false;
                    std::vector<std::string> template_arguments;
                    for (const auto& label : callee->labels) {
                        constexpr std::string_view argument_prefix = "template-arg:";
                        if (label == "template-id") {
                            is_template_id = true;
                        } else if (label.rfind(argument_prefix, 0) == 0) {
                            template_arguments.push_back(label.substr(argument_prefix.size()));
                        }
                    }
                    if (!(is_template_id && !template_arguments.empty()) &&
                        !in_template_context()) {
                        // A direct class construction is checked against the
                        // constructors the class declares. A class with no
                        // declared constructor keeps the aggregate/functional
                        // path unchanged.
                        std::vector<const RecordMethod*> constructors;
                        for (auto* record = symbol->type->record.get();
                             record != nullptr;
                             record = record->base && record->base->record
                                          ? record->base->record.get()
                                          : nullptr) {
                            for (const auto& method : record->methods) {
                                if (!method.type ||
                                    method.type->kind != TypeKind::Function) {
                                    continue;
                                }
                                const auto& name = method.name;
                                if (name.rfind(record->tag, 0) != 0) {
                                    continue;
                                }
                                if (name.size() != record->tag.size() &&
                                    name[record->tag.size()] != '#') {
                                    continue;
                                }
                                constructors.push_back(&method);
                            }
                        }
                        if (!constructors.empty()) {
                            bool any_viable = false;
                            const RecordMethod* viable = nullptr;
                            for (const auto* constructor : constructors) {
                                const auto& function = *constructor->type;
                                const auto required =
                                    function.parameters.size() >
                                            function.default_argument_count
                                        ? function.parameters.size() -
                                              function.default_argument_count
                                        : std::size_t{0};
                                if (arguments.size() < required ||
                                    arguments.size() > function.parameters.size()) {
                                    continue;
                                }
                                bool viable_candidate = true;
                                for (std::size_t index = 0; index < arguments.size();
                                     ++index) {
                                    if (!arguments[index] ||
                                        !argument_types[index] ||
                                        !function.parameters[index]) {
                                        continue;
                                    }
                                    if (!implicit_conversion_rank(
                                            *arguments[index],
                                            argument_types[index],
                                            function.parameters[index])) {
                                        viable_candidate = false;
                                        break;
                                    }
                                }
                                if (viable_candidate) {
                                    any_viable = true;
                                    viable = constructor;
                                    break;
                                }
                            }
                            if (!any_viable) {
                                error(expression.location,
                                      "no matching constructor for construction of '" +
                                          symbol->type->record->tag + "'");
                            } else if (viable != nullptr) {
                                check_argument_conversions(
                                    arguments, argument_types, *viable->type,
                                    symbol->type->record->tag);
                            }
                        }
                    }
                    if (is_template_id && !template_arguments.empty()) {
                        template_arguments = expand_template_arguments(template_arguments);
                        if (const auto instance = instantiate_class_template(
                                callee->text, template_arguments)) {
                            expression_types_[&expression] = instance;
                            return instance;
                        }
                    }
                    return symbol->type;
                }
                error(expression.location, "called object has no operator()");
                return int_type_;            }
            if (!symbol && callee->text == "__builtin_expect") {
                callee_type = function_of(long_type_, {long_type_, long_type_}, false, true);
            } else if (!symbol && callee->text == "__builtin_constant_p") {
                callee_type = function_of(int_type_, {int_type_}, false, true);
            } else if (!symbol && callee->text == "__builtin_unreachable") {
                callee_type = function_of(void_type_, {}, false, true);
            } else if (!symbol && member_method) {
                callee_type = member_method;
            } else if (!symbol) {
                error(callee->location,
                      "implicit declaration of function '" + callee->text + "'");
                auto function_type = function_of(int_type_, {}, false, false);
                scopes_.front().ordinary.emplace(
                    callee->text,
                    Symbol{SymbolKind::Function, callee->text, function_type,
                           callee->location, true, 0});
                callee_type = function_type;
            } else {
                callee_type = symbol->type;
            }
        } else {
            callee_type = analyze_expression(*callee);
        }

        std::vector<TypePtr> argument_types;
        std::vector<bool> argument_null_constants;
        std::vector<bool> argument_braced;
        // Member overload ranking uses the value type a direct bit-field member
        // contributes (width-promoted); template deduction and arity checks keep
        // the analysed expression type.
        std::vector<TypePtr> member_ranking_types;
        TypePtr call_parameter_source = callee_type;
        while (call_parameter_source &&
               call_parameter_source->kind == TypeKind::Pointer &&
               call_parameter_source->element &&
               call_parameter_source->element->kind == TypeKind::Function) {
            call_parameter_source = call_parameter_source->element;
        }
        std::size_t argument_index = 0;
        for (const auto& argument : expression.children[1]->children) {
            if (argument) {
                const auto saved_member_address_type =
                    expected_member_address_type_;
                if (expected_member_address_type_ == nullptr &&
                    call_parameter_source &&
                    call_parameter_source->kind == TypeKind::Function &&
                    argument_index <
                        call_parameter_source->parameters.size()) {
                    TypePtr parameter =
                        call_parameter_source->parameters[argument_index];
                    while (parameter && parameter->is_reference &&
                           parameter->element) {
                        parameter = parameter->element;
                    }
                    if (parameter && parameter->kind == TypeKind::Pointer &&
                        (parameter->is_member_pointer ||
                         (parameter->element &&
                          parameter->element->kind == TypeKind::Function))) {
                        expected_member_address_type_ = parameter;
                    }
                }
                const auto type = analyze_expression(*argument);
                expected_member_address_type_ = saved_member_address_type;
                argument_types.push_back(type);
                member_ranking_types.push_back(
                    effective_value_type(*argument, type));
                argument_null_constants.push_back(
                    is_null_pointer_constant(*argument));
                argument_braced.push_back(argument->kind ==
                                          AstKind::InitializerList);
            }
            if (!argument) {
                argument_null_constants.push_back(false);
                argument_braced.push_back(false);
            }
            ++argument_index;
        }
        // An unqualified call to a name the defining class declares more than
        // once resolves against `this` by the same ranking the qualified form
        // uses. A call nothing matches keeps the first declaration's type, which
        // is the ordinary single-member path's behaviour.
        if (member_owning != nullptr && member_candidates.size() > 1) {
            bool member_ambiguous = false;
            const RecordMethod* selected = rank_member_overloads(
                member_candidates, current_member_is_const_, member_ranking_types,
                member_ambiguous, &argument_null_constants, &argument_braced);
            if (selected != nullptr) {
                if (member_ambiguous) {
                    error(expression.location, "call to member function '" +
                                                   member_owning->tag + "::" +
                                                   callee->text +
                                                   "' is ambiguous");
                } else {
                    callee_type = selected->type;
                    member_call_selections_[&expression] =
                        MemberCallSelection{selected->type, selected->is_const};
                }
            }
        }
        // A template callee with a non-int deduction instantiates its pattern
        // and the call targets that definition (ADR 0031).
        bool template_instantiated = false;
        if (callee && callee->kind == AstKind::Identifier) {
            const auto separator = callee->text.rfind("::");
            const auto base_name =
                separator == std::string::npos
                    ? callee->text
                    : callee->text.substr(separator + 2);
            if (templates_.find(callee->text) != templates_.end() ||
                templates_.find(base_name) != templates_.end()) {
                // Even when deduction kept the int-stub pattern, its signature
                // is not a real parameter list to compare against.
                template_instantiated = true;
            }
            std::vector<std::string> explicit_arguments;
            for (const auto& label : callee->labels) {
                constexpr std::string_view prefix = "template-arg:";
                if (label.rfind(prefix, 0) == 0) {
                    explicit_arguments.push_back(label.substr(prefix.size()));
                }
            }
            const auto instantiated =
                instantiate_template_call(*callee, explicit_arguments, argument_types);
            if (!instantiated.empty()) {
                template_instantiated = true;
                call_targets_[&expression] = instantiated;
                if (const auto* instantiated_symbol = lookup_ordinary(instantiated)) {
                    callee_type = instantiated_symbol->type;
                }
            }
        }

        TypePtr function = callee_type;
        if (function && function->kind == TypeKind::Pointer && function->element &&
            function->element->kind == TypeKind::Function) {
            function = function->element;
        }
        if (!function || function->kind != TypeKind::Function) {
            error(expression.location, "called object is not a function");
            return int_type_;
        }
        if (function->has_prototype) {
            if (function->variadic) {
                if (argument_types.size() < function->parameters.size()) {
                    error(expression.location, "too few arguments to function call");
                }
            } else if (argument_types.size() != function->parameters.size()) {
                const auto required =
                    function->parameters.size() > function->default_argument_count
                        ? function->parameters.size() - function->default_argument_count
                        : 0;
                if (argument_types.size() < required ||
                    argument_types.size() > function->parameters.size()) {
                    error(expression.location, "wrong number of arguments to function call");
                }
            }
        }
        {
            std::string callee_name = "function call";
            if (callee && callee->kind == AstKind::Identifier &&
                !callee->text.empty()) {
                callee_name = callee->text;
            } else if (callee && callee->kind == AstKind::MemberExpression &&
                       !callee->text.empty()) {
                callee_name = callee->text;
            }
            // Template parameter substitution for reference and member-pointer
            // parameters is not complete yet; a substituted signature can name
            // a stub type for a parameter the call legitimately matches. Keep
            // the established template call path, and check ordinary calls.
            if (!template_instantiated) {
                check_argument_conversions(expression.children[1]->children,
                                           argument_types, *function, callee_name);
            }
        }
        return function->return_type ? function->return_type : int_type_;
        }();
        if (result) {
            expression_types_[&expression] = result;
        }
        return result;
    }
    case AstKind::SubscriptExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return int_type_;
        }
        auto base = decay(analyze_expression(*expression.children[0]));
        analyze_expression(*expression.children[1]);
        if (base && base->kind == TypeKind::Record && base->record) {
            for (auto* record = base->record.get(); record != nullptr;
                 record = record->base && record->base->record
                              ? record->base->record.get()
                              : nullptr) {
                for (const auto& method : record->methods) {
                    if (method.name == "operator[]" && method.type) {
                        return method.type->return_type;
                    }
                }
            }
        }
        if (base && base->kind == TypeKind::Pointer && base->element) {
            return base->element;
        }
        error(expression.location, "subscripted value is not an array or pointer");
        return int_type_;
    }
    case AstKind::MemberExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return int_type_;
        }
        auto base = analyze_expression(*expression.children.front());
        const bool arrow = !expression.labels.empty() && expression.labels.front() == "->";
        if (arrow) {
            base = decay(base);
            // A class may overload the arrow; the member then lives in the
            // record the operator returns.
            if (base && base->kind == TypeKind::Record && base->record) {
                for (const auto* record = base->record.get(); record != nullptr;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    bool found = false;
                    for (const auto& method : record->methods) {
                        if (method.name != "operator->" || !method.type ||
                            !method.type->return_type) {
                            continue;
                        }
                        const auto returned = method.type->return_type;
                        base = returned->kind == TypeKind::Pointer && returned->element
                                   ? returned->element
                                   : returned;
                        found = true;
                        break;
                    }
                    if (found) {
                        break;
                    }
                }
            }
            if (base && base->kind == TypeKind::Pointer) {
                base = base->element;
            }
        }
        if (base && base->kind == TypeKind::Pointer && base->is_reference) {
            base = base->element;
        }
        if (!base || base->kind != TypeKind::Record || !base->record) {
            error(expression.location, "member access on a non-record value");
            return int_type_;
        }
        if (!base->record->complete) {
            error(expression.location, "member access on an incomplete record");
            return int_type_;
        }
        for (const auto* record = base->record.get(); record != nullptr;
             record = record->base && record->base->record
                          ? record->base->record.get()
                          : nullptr) {
            for (const auto& member : record->members) {
                if (member.name == expression.text) {
                    check_member_access(expression.location, *record, member.name,
                                        member.access);
                    return member.type;
                }
            }
            // Two overloads may differ only in constness, so a const object
            // prefers the const one instead of taking whichever came first.
            for (const auto& method : record->methods) {
                if (method.name == expression.text) {
                    if (base->is_const && !method.is_const) {
                        bool has_const_overload = false;
                        for (const auto& candidate : record->methods) {
                            if (candidate.name == expression.text &&
                                candidate.is_const) {
                                has_const_overload = true;
                                break;
                            }
                        }
                        if (has_const_overload) {
                            continue;
                        }
                    }
                    if (method.is_deleted) {
                        error(expression.location, "use of deleted function '" +
                                                       record->tag + "::" + method.name + "'");
                    }
                    // A const object may only call members that promise not to
                    // modify it.
                    if (!method.is_const && base->is_const) {
                        error(expression.location, "call to non-const member function '" +
                                                       record->tag + "::" + method.name +
                                                       "' on a const object");
                    }
                    check_member_access(expression.location, *record, method.name,
                                        method.access);
                    return method.type;
                }
            }
        }
        error(expression.location, "no member named '" + expression.text + "'");
        return int_type_;
    }
    case AstKind::CastExpression:
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return int_type_;
        }
        {
            const auto target = analyze_type_name(*expression.children[0]);
            TypePtr expected_target = target;
            while (expected_target && expected_target->is_reference &&
                   expected_target->element) {
                expected_target = expected_target->element;
            }
            const auto saved_member_address_type = expected_member_address_type_;
            if (expected_member_address_type_ == nullptr && expected_target &&
                expected_target->kind == TypeKind::Pointer &&
                (expected_target->is_member_pointer ||
                 (expected_target->element &&
                  expected_target->element->kind == TypeKind::Function))) {
                expected_member_address_type_ = expected_target;
            }
            const auto operand_type = analyze_expression(*expression.children[1]);
            expected_member_address_type_ = saved_member_address_type;
            const bool functional = !expression.labels.empty() &&
                                    expression.labels.front() == "functional-cast";
            if (target && target->kind == TypeKind::Array) {
                error(expression.location,
                      functional ? "functional cast to array type is not allowed"
                                 : "cast to array type is not allowed");
            } else if (target && target->kind == TypeKind::Function) {
                error(expression.location, "invalid cast to function type");
            } else if (functional && target && operand_type) {
                // A functional cast uses a direct-initialisation conversion,
                // unlike a C-style cast. Scalar targets accept arithmetic
                // operands; bool also accepts pointers; pointers accept
                // integers and pointers; a record is only accepted when it
                // declares a conversion operator to the target type.
                const bool arithmetic_operand =
                    is_integer(*operand_type) ||
                    operand_type->kind == TypeKind::Float ||
                    operand_type->kind == TypeKind::Double ||
                    operand_type->kind == TypeKind::LongDouble;
                const bool pointerish_operand =
                    operand_type->kind == TypeKind::Pointer ||
                    operand_type->kind == TypeKind::Array ||
                    operand_type->kind == TypeKind::Function;
                const bool record_operand = operand_type->kind == TypeKind::Record;
                const auto record_converts_to = [&](const TypePtr& wanted) {
                    if (!record_operand || !operand_type->record || !wanted) {
                        return false;
                    }
                    for (const auto* record = operand_type->record.get();
                         record != nullptr;
                         record = record->base && record->base->record
                                      ? record->base->record.get()
                                      : nullptr) {
                        for (const auto& method : record->methods) {
                            if (method.type && method.type->kind == TypeKind::Function &&
                                method.type->return_type &&
                                method.name.rfind("operator ", 0) == 0 &&
                                same_declared_type(method.type->return_type, wanted)) {
                                return true;
                            }
                        }
                    }
                    return false;
                };
                const bool scalar_target =
                    is_integer(*target) || target->kind == TypeKind::Float ||
                    target->kind == TypeKind::Double ||
                    target->kind == TypeKind::LongDouble ||
                    target->kind == TypeKind::Enum;
                if (target->kind == TypeKind::Enum) {
                    if (!arithmetic_operand && !record_converts_to(target)) {
                        error(expression.location, "invalid cast to enum type");
                    }
                } else if (scalar_target) {
                    if (record_operand) {
                        if (!record_converts_to(target)) {
                            error(expression.location, "invalid cast to scalar type");
                        }
                    } else if (target->kind == TypeKind::Bool) {
                        if (!arithmetic_operand && !pointerish_operand) {
                            error(expression.location, "invalid cast to bool type");
                        }
                    } else if (!arithmetic_operand) {
                        error(expression.location,
                              "invalid cast from pointer to arithmetic type");
                    }
                } else if (target->kind == TypeKind::Pointer) {
                    if (record_operand) {
                        if (!record_converts_to(target)) {
                            error(expression.location, "invalid cast to pointer type");
                        }
                    } else if (!arithmetic_operand && !pointerish_operand) {
                        error(expression.location, "invalid cast to pointer type");
                    } else if (operand_type->kind == TypeKind::Float ||
                               operand_type->kind == TypeKind::Double ||
                               operand_type->kind == TypeKind::LongDouble) {
                        error(expression.location, "invalid cast to pointer type");
                    }
                }
            }
            if (!expression.labels.empty() &&
                expression.labels.front() == "dynamic_cast") {
                if (!rtti_enabled_) {
                    error(expression.location, std::string(kRttiDisabled));
                    return target;
                }
                check_dynamic_cast(expression, target, operand_type);
                // IR generation cannot re-analyse after the scopes are gone.
                cast_targets_[&expression] = target;
                cast_operands_[&expression] = operand_type;
            }
            return target;
        }
    case AstKind::TypeIdExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            error(expression.location, "typeid has no operand");
            return int_type_;
        }
        const auto& operand = *expression.children.front();
        TypePtr operand_type = nullptr;
        if (operand.kind == AstKind::TypeName) {
            operand_type = analyze_type_name(operand);
        } else {
            operand_type = analyze_expression(operand);
        }
        typeid_operands_[&expression] = operand_type;
        // `-fno-rtti` rejects the construct after the operand is analysed so the
        // surrounding expression still has its type and one diagnostic names the
        // flag. Code generation is not reached once an error is reported.
        if (!rtti_enabled_) {
            error(expression.location, std::string(kRttiDisabled));
        }
        if (const auto info = type_named("std::type_info")) {
            return info;
        }
        if (const auto info = type_named("type_info")) {
            return info;
        }
        error(expression.location, "typeid requires <typeinfo>");
        return int_type_;
    }
    case AstKind::SizeofExpression:
    case AstKind::AlignofExpression:
    case AstKind::OffsetofExpression: {
        // sizeof...(pack) is the instance's arity, not a type's size.
        if (expression.text == "sizeof..." && !expression.children.empty() &&
            expression.children.front()) {
            const auto* operand = expression.children.front().get();
            const auto arity = template_pack_arities_.find(operand->text);
            if (arity != template_pack_arities_.end()) {
                constant_folds_[&expression] =
                    static_cast<long long>(arity->second);
                return size_type_;
            }
            error(expression.location,
                  "sizeof... names something that is not a parameter pack");
            return size_type_;
        }
        if (!expression.children.empty() && expression.children.front()) {
            const auto* operand = expression.children.front().get();
            if (operand->kind == AstKind::TypeName) {
                static_cast<void>(analyze_type_name(*operand));
            } else {
                // Keep the operand's un-decayed type for code generation. An array
                // member measured by sizeof must stay an array here; IRGen cannot
                // re-analyze the expression after local scopes have been popped.
                const auto operand_type = analyze_expression(*operand);
                if (operand_type) {
                    expression_types_[operand] = operand_type;
                }
            }
        }
        return size_type_;
    }
    case AstKind::CompoundLiteral:
        if (expression.children.empty() || !expression.children.front()) {
            return int_type_;
        }
        if (expression.children.size() > 1 && expression.children[1]) {
            analyze_initializer(*expression.children[1], nullptr);
        }
        return analyze_type_name(*expression.children.front());
    case AstKind::GenericSelection: {
        if (expression.children.empty() || !expression.children.front()) {
            return int_type_;
        }
        const auto control_type = analyze_expression(*expression.children.front());
        TypePtr result;
        TypePtr default_result;
        bool has_default = false;
        for (std::size_t index = 1; index < expression.children.size();) {
            const AstNode* type_node = nullptr;
            if (expression.children[index] &&
                expression.children[index]->kind == AstKind::TypeName) {
                type_node = expression.children[index].get();
                ++index;
            }
            if (index >= expression.children.size()) {
                break;
            }
            const auto* association = expression.children[index].get();
            ++index;
            const auto association_type =
                association ? analyze_expression(*association) : nullptr;
            if (type_node == nullptr) {
                has_default = true;
                default_result = association_type;
                continue;
            }
            const auto wanted = analyze_type_name(*type_node);
            if (control_type && wanted &&
                same_declared_type(without_top_qualifiers(control_type),
                                   without_top_qualifiers(wanted))) {
                result = association_type;
            }
        }
        if (!result) {
            result = has_default ? default_result : nullptr;
        }
        if (!result && !has_default) {
            error(expression.location,
                  "no association in '_Generic' matches the controlling expression");
        }
        return result ? result : int_type_;
    }
    case AstKind::InitializerList:
        for (const auto& child : expression.children) {
            if (child) {
                analyze_initializer(*child, nullptr);
            }
        }
        return int_type_;
    default:
        error(expression.location, "unsupported expression in semantic analysis");
        return int_type_;
    }
}

bool Sema::evaluate_constexpr_body(const AstNode& statement, ConstantValue& value) {
    switch (statement.kind) {
    case AstKind::CompoundStatement:
        for (const auto& child : statement.children) {
            if (!child) {
                continue;
            }
            ConstantValue result;
            if (evaluate_constexpr_body(*child, result)) {
                value = result;
                return true;
            }
        }
        return false;
    case AstKind::ReturnStatement:
        if (statement.children.empty() || !statement.children.front()) {
            return false;
        }
        return evaluate_constant_value(*statement.children.front(), value);
    case AstKind::ExpressionStatement:
        // An expression statement runs for its side effects on constexpr
        // locals (assignment, increment) and produces no return value.
        if (!statement.children.empty() && statement.children.front()) {
            ConstantValue ignored;
            static_cast<void>(
                evaluate_constant_value(*statement.children.front(), ignored));
        }
        return false;
    case AstKind::IfStatement: {
        if (statement.children.empty() || !statement.children.front()) {
            return false;
        }
        bool condition = false;
        if (!evaluate_constant_condition(*statement.children.front(), condition)) {
            return false;
        }
        const auto branch = condition ? 1u : 2u;
        if (branch < statement.children.size() && statement.children[branch]) {
            return evaluate_constexpr_body(*statement.children[branch], value);
        }
        return false;
    }
    case AstKind::WhileStatement: {
        if (statement.children.size() < 2 || !statement.children[0] ||
            !statement.children[1]) {
            return false;
        }
        for (int iteration = 0; iteration < 128; ++iteration) {
            bool condition = false;
            if (!evaluate_constant_condition(*statement.children[0], condition) ||
                !condition) {
                break;
            }
            ConstantValue result;
            if (evaluate_constexpr_body(*statement.children[1], result)) {
                value = result;
                return true;
            }
        }
        return false;
    }
    case AstKind::DoStatement: {
        if (statement.children.size() < 2 || !statement.children[0] ||
            !statement.children[1]) {
            return false;
        }
        for (int iteration = 0; iteration < 128; ++iteration) {
            ConstantValue result;
            if (evaluate_constexpr_body(*statement.children[0], result)) {
                value = result;
                return true;
            }
            bool condition = false;
            if (!evaluate_constant_condition(*statement.children[1], condition) ||
                !condition) {
                break;
            }
        }
        return false;
    }
    case AstKind::ForStatement: {
        if (!statement.children.empty() && statement.children[0]) {
            ConstantValue ignored;
            static_cast<void>(
                evaluate_constexpr_body(*statement.children[0], ignored));
        }
        for (int iteration = 0; iteration < 128; ++iteration) {
            if (statement.children.size() > 1 && statement.children[1]) {
                bool condition = false;
                if (!evaluate_constant_condition(*statement.children[1], condition) ||
                    !condition) {
                    break;
                }
            }
            if (statement.children.size() > 3 && statement.children[3]) {
                ConstantValue result;
                if (evaluate_constexpr_body(*statement.children[3], result)) {
                    value = result;
                    return true;
                }
            }
            if (statement.children.size() > 2 && statement.children[2]) {
                ConstantValue ignored;
                static_cast<void>(
                    evaluate_constant_value(*statement.children[2], ignored));
            }
        }
        return false;
    }
    case AstKind::Declaration: {
        for (std::size_t index = 1; index < statement.children.size(); ++index) {
            const auto* init = statement.children[index].get();
            if (!init || init->kind != AstKind::InitDeclarator ||
                init->children.size() < 2 || !init->children[1]) {
                continue;
            }
            TypePtr declared;
            if (!statement.children.empty() && statement.children.front() &&
                !init->children.empty() && init->children.front()) {
                if (const auto recorded =
                        declarator_types_.find(init->children.front().get());
                    recorded != declarator_types_.end()) {
                    declared = recorded->second;
                }
                if (!declared) {
                    declared = declaration_type(*statement.children.front(),
                                                init->children.front().get());
                }
            }
            ConstantValue initial;
            const bool evaluated =
                evaluate_initializer_value(declared, init->children[1].get(),
                                           initial);
            if (!evaluated) {
                continue;
            }
            if (declared && !convert_constant_value(initial, declared)) {
                continue;
            }
            constant_locals_[init->text] = initial;
        }
        return false;
    }
    default:
        return false;
    }
}

Sema::ParsedIntegerLiteral Sema::parse_integer_literal(
    std::string_view text) const {
    ParsedIntegerLiteral result;
    while (!text.empty()) {
        const char last = text.back();
        if (last == 'u' || last == 'U' || last == 'l' || last == 'L') {
            text.remove_suffix(1);
        } else {
            break;
        }
    }
    if (text.empty()) {
        return result;
    }
    int base = 10;
    std::size_t index = 0;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        index = 2;
    } else if (text.size() > 1 && text[0] == '0') {
        base = 8;
        index = 1;
    }
    std::uint64_t magnitude = 0;
    bool saw_digit = false;
    bool overflow = false;
    for (; index < text.size(); ++index) {
        const char c = text[index];
        unsigned digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<unsigned>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = static_cast<unsigned>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<unsigned>(c - 'A' + 10);
        } else {
            return ParsedIntegerLiteral{};
        }
        if (digit >= static_cast<unsigned>(base)) {
            return ParsedIntegerLiteral{};
        }
        if (!overflow) {
            const auto limit = std::numeric_limits<std::uint64_t>::max();
            if (magnitude > (limit - digit) / static_cast<unsigned>(base)) {
                overflow = true;
            } else {
                magnitude = magnitude * static_cast<unsigned>(base) + digit;
            }
        }
        saw_digit = true;
    }
    if (!saw_digit) {
        return ParsedIntegerLiteral{};
    }
    result.magnitude = magnitude;
    result.overflow = overflow;
    result.valid = true;
    return result;
}

Sema::IntegerLiteralType Sema::integer_literal_type(
    const AstNode& expression) const {
    IntegerLiteralType result;
    result.type = int_type_;
    if (std::find(expression.labels.begin(), expression.labels.end(),
                  "bool-literal") != expression.labels.end()) {
        // C++ true/false keep the literal 1/0 spelling for constant evaluation
        // but have type bool.
        result.type = bool_type_;
        return result;
    }
    bool is_unsigned = false;
    int long_count = 0;
    for (auto index = expression.text.size(); index > 0; --index) {
        const char c = expression.text[index - 1];
        if (c == 'u' || c == 'U') {
            is_unsigned = true;
        } else if (c == 'l' || c == 'L') {
            ++long_count;
        } else {
            break;
        }
    }
    // C11 6.4.4.1: an unsuffixed literal takes the first type that holds it,
    // and a hexadecimal or octal literal may take the unsigned type of the
    // same width. A suffixed literal must fit the type its suffix names.
    const auto width_of = [&](TypeKind candidate) -> std::uint32_t {
        switch (candidate) {
        case TypeKind::Int:
            return profile_.int_bits;
        case TypeKind::Long:
            return profile_.long_bits;
        case TypeKind::LongLong:
            return profile_.long_long_bits;
        default:
            return 0;
        }
    };
    const auto parsed = parse_integer_literal(expression.text);
    if (!parsed.valid) {
        return result;
    }
    const auto fits = [&](TypeKind candidate, bool candidate_unsigned) -> bool {
        if (parsed.overflow) {
            return false;
        }
        const auto bits = width_of(candidate);
        if (bits == 0) {
            return false;
        }
        const auto maximum =
            candidate_unsigned
                ? (bits >= 64
                       ? std::numeric_limits<std::uint64_t>::max()
                       : (std::uint64_t{1} << bits) - 1)
                : (bits >= 64
                       ? static_cast<std::uint64_t>(
                             std::numeric_limits<std::int64_t>::max())
                       : (std::uint64_t{1} << (bits - 1)) - 1);
        return parsed.magnitude <= maximum;
    };
    const bool prefixed_base =
        expression.text.size() > 1 && expression.text.front() == '0';
    if (long_count > 0 || is_unsigned) {
        const auto chosen = long_count >= 2   ? TypeKind::LongLong
                            : long_count == 1 ? TypeKind::Long
                                              : TypeKind::Int;
        result.too_large = !fits(chosen, is_unsigned);
        result.type = make_builtin(chosen, is_unsigned);
        return result;
    }
    for (const auto candidate : {TypeKind::Int, TypeKind::Long,
                                 TypeKind::LongLong}) {
        if (fits(candidate, false)) {
            result.type = make_builtin(candidate, false);
            return result;
        }
        if (prefixed_base && fits(candidate, true)) {
            result.type = make_builtin(candidate, true);
            return result;
        }
    }
    result.too_large = true;
    // No candidate type holds the value and the diagnostic fails the translation
    // unit. Keep the widest conceptual unsigned type so later folding keeps the
    // magnitude's low bits instead of introducing a narrower bogus value; it is
    // error recovery only and never reaches code generation.
    result.type = make_builtin(TypeKind::LongLong, true);
    return result;
}

void Sema::report_integer_literal_too_large(const AstNode& expression) {
    if (!reported_literal_overflows_.insert(&expression).second) {
        return;
    }
    error(expression.location, "integer constant is too large for its type");
}

std::optional<long long> Sema::parse_character_literal(std::string_view text) const {
    if (text.size() < 3 || text.front() != '\'') {
        return std::nullopt;
    }
    std::size_t index = 1;
    long long value = 0;
    if (text[index] == '\\') {
        ++index;
        if (index >= text.size()) {
            return std::nullopt;
        }
        const char escape = text[index++];
        switch (escape) {
        case 'n':
            value = '\n';
            break;
        case 't':
            value = '\t';
            break;
        case 'r':
            value = '\r';
            break;
        case 'a':
            value = 7;
            break;
        case 'b':
            value = 8;
            break;
        case 'f':
            value = 12;
            break;
        case 'v':
            value = 11;
            break;
        case '?':
            value = '?';
            break;
        case '\\':
            value = '\\';
            break;
        case '\'':
            value = '\'';
            break;
        case '"':
            value = '"';
            break;
        case 'x': {
            value = 0;
            int digits = 0;
            while (index < text.size()) {
                const char character = text[index];
                int digit = -1;
                if (character >= '0' && character <= '9') {
                    digit = character - '0';
                } else if (character >= 'a' && character <= 'f') {
                    digit = character - 'a' + 10;
                } else if (character >= 'A' && character <= 'F') {
                    digit = character - 'A' + 10;
                }
                if (digit < 0) {
                    break;
                }
                value = value * 16 + digit;
                digits++;
                index++;
            }
            if (digits == 0) {
                return std::nullopt;
            }
            break;
        }
        default:
            if (escape >= '0' && escape <= '7') {
                value = escape - '0';
                for (int i = 0; i < 2 && index < text.size() && text[index] >= '0' &&
                                text[index] <= '7';
                     ++i) {
                    value = value * 8 + (text[index++] - '0');
                }
            } else {
                return std::nullopt;
            }
            break;
        }
    } else {
        value = static_cast<unsigned char>(text[index++]);
    }
    if (index >= text.size() || text[index] != '\'') {
        return std::nullopt;
    }
    return value;
}

bool Sema::evaluate_constant_condition(const AstNode& expression, bool& truth) {
    ConstantValue constant;
    if (!evaluate_constant_value(expression, constant)) {
        return false;
    }
    truth = constant.truthy();
    return true;
}

bool Sema::evaluate_constant(const AstNode& expression, long long& value) {
    ConstantValue constant;
    if (!evaluate_constant_value(expression, constant) || constant.is_floating ||
        constant.is_pointer) {
        return false;
    }
    value = constant.integer;
    return true;
}

std::optional<double> Sema::parse_float_literal(std::string_view text) const {
    while (!text.empty()) {
        const char last = text.back();
        if (last == 'f' || last == 'F' || last == 'l' || last == 'L') {
            text.remove_suffix(1);
        } else {
            break;
        }
    }
    if (text.empty()) {
        return std::nullopt;
    }
    const std::string spelling(text);
    char* end = nullptr;
    const double parsed = std::strtod(spelling.c_str(), &end);
    if (end != spelling.c_str() + spelling.size()) {
        return std::nullopt;
    }
    // A value outside the host double's range is kept as its IEEE infinity:
    // GCC and Clang accept an out-of-range floating constant in a constant
    // expression (with a warning), and `_Bool` conversion of it is defined.
    return parsed;
}

bool Sema::evaluate_constant_value(const AstNode& expression, ConstantValue& value) {
    switch (expression.kind) {
    case AstKind::IntegerLiteral: {
        const auto parsed = parse_integer_literal(expression.text);
        if (!parsed.valid) {
            return false;
        }
        const auto literal = integer_literal_type(expression);
        if (!literal.type) {
            return false;
        }
        if (literal.too_large) {
            report_integer_literal_too_large(expression);
        }
        value = ConstantValue{};
        value.integer_type = literal.type;
        value.integer = normalize_integer_value(
            static_cast<long long>(parsed.magnitude), *literal.type);
        return true;
    }
    case AstKind::StringLiteral: {
        // A string literal decays to the non-null address of its first byte;
        // that address and its truth value are constant expressions. The empty
        // string is still an object with a non-null address.
        value = ConstantValue{};
        value.is_pointer = true;
        value.pointer_nonnull = true;
        value.pointer_key = "str:" + expression.text;
        value.integer_type = pointer_to(char_type_);
        return true;
    }
    case AstKind::CharLiteral: {
        const auto parsed = parse_character_literal(expression.text);
        if (!parsed) {
            return false;
        }
        value = ConstantValue{};
        value.integer_type = cxx_mode_ ? char_type_ : int_type_;
        value.integer = normalize_integer_value(*parsed, *value.integer_type);
        return true;
    }
    case AstKind::FloatLiteral: {
        const auto parsed = parse_float_literal(expression.text);
        if (!parsed) {
            return false;
        }
        value = ConstantValue{};
        value.is_floating = true;
        value.float_bits = profile_.double_bits == 0 ? 64 : profile_.double_bits;
        value.integer_type = double_type_;
        if (!expression.text.empty()) {
            const char last = expression.text.back();
            if (last == 'f' || last == 'F') {
                // The target's `float` is binary32 where it is narrower than
                // `double`, and binary64 on KR232 where the two are one format.
                value.float_bits = profile_.float_bits == 0 ? 32 : profile_.float_bits;
                value.integer_type = float_type_;
            } else if (last == 'l' || last == 'L') {
                value.float_bits =
                    profile_.long_double_bits == 0 ? 64 : profile_.long_double_bits;
                value.integer_type = long_double_type_;
            }
        }
        value.real = round_to_float_width(*parsed, value.float_bits);
        return true;
    }
    case AstKind::Identifier:
        if (expression.text == "this" && active_record_ != nullptr) {
            value = ConstantValue{};
            value.is_record = true;
            value.record_value = std::make_shared<RecordConstant>(*active_record_);
            value.integer_type = active_record_->type;
            return true;
        }
        if (const auto bound = template_value_bindings_.find(expression.text);
            bound != template_value_bindings_.end()) {
            constant_folds_[&expression] = bound->second;
            value = ConstantValue{};
            value.integer_type = int_type_;
            value.integer = bound->second;
            return true;
        }
        if (const auto local = constant_locals_.find(expression.text);
            local != constant_locals_.end()) {
            value = local->second;
            return true;
        }
        if (active_record_ != nullptr) {
            for (const auto& field : active_record_->fields) {
                if (field.first == expression.text) {
                    value = field.second;
                    return true;
                }
            }
        }
        if (auto* symbol = lookup_ordinary(expression.text);
            symbol && (symbol->kind == SymbolKind::EnumConstant ||
                       symbol->is_constant_value)) {
            value = ConstantValue{};
            if (symbol->is_array_constant && symbol->array_constant) {
                value.is_array = true;
                value.array_value = symbol->array_constant;
                value.integer_type = symbol->type;
                return true;
            }
            if (symbol->is_record_constant && symbol->record_constant) {
                value.is_record = true;
                value.record_value = symbol->record_constant;
                value.integer_type = symbol->type;
                return true;
            }
            if (symbol->is_pointer_constant) {
                value.is_pointer = true;
                value.pointer_nonnull = symbol->pointer_is_nonnull;
                value.pointer_key = symbol->pointer_key;
                value.pointer_array = symbol->pointer_array_constant;
                value.pointer_array_index = symbol->pointer_array_index;
                value.integer_type = symbol->type;
                return true;
            }
            if (symbol->is_floating_constant) {
                value.is_floating = true;
                value.real = symbol->constant_real;
                value.float_bits = symbol->constant_float_bits;
                value.integer_type = symbol->type;
                return true;
            }
            value.integer_type =
                symbol->type && is_integer(*symbol->type) ? symbol->type : int_type_;
            value.integer =
                normalize_integer_value(symbol->constant_value, *value.integer_type);
            return true;
        }
        return false;
    case AstKind::CallExpression: {
        if (constant_depth_ <= 32 && expression.children.size() >= 2 &&
            expression.children[0] && expression.children[1]) {
            if (expression.children[0]->kind == AstKind::MemberExpression) {
                const auto& member = *expression.children[0];
                ConstantValue receiver;
                if (member.children.empty() || !member.children.front() ||
                    !evaluate_constant_value(*member.children.front(), receiver)) {
                    return false;
                }
                return evaluate_record_method(member, *expression.children[1],
                                              receiver, value);
            }
            if (expression.children[0]->kind == AstKind::Identifier) {
                // Inside a constexpr member body, an unqualified call resolves
                // to a method of the active object before any free function.
                if (active_record_ != nullptr && active_record_->type &&
                    active_record_->type->record &&
                    expression.children[0]->text !=
                        active_record_->type->record->tag) {
                    bool member_constexpr = false;
                    const AstNode* member_definition = find_method_definition(
                        *active_record_->type->record,
                        expression.children[0]->text,
                        expression.children[1]->children.size(),
                        member_constexpr);
                    if (member_definition != nullptr) {
                        ConstantValue self;
                        self.is_record = true;
                        self.record_value =
                            std::make_shared<RecordConstant>(*active_record_);
                        self.integer_type = active_record_->type;
                        AstNode member;
                        member.kind = AstKind::MemberExpression;
                        member.location = expression.children[0]->location;
                        member.text = expression.children[0]->text;
                        return evaluate_record_method(
                            member, *expression.children[1], self, value);
                    }
                }
                if (auto record_type =
                        record_type_for_name(expression.children[0]->text)) {
                    std::vector<const AstNode*> arguments;
                    for (const auto& argument : expression.children[1]->children) {
                        if (argument) {
                            arguments.push_back(argument.get());
                        }
                    }
                    return evaluate_record_constructor(record_type, arguments,
                                                       value);
                }
            }
        }
        if (constant_depth_ > 32 || expression.children.size() < 2 ||
            !expression.children[0] ||
            expression.children[0]->kind != AstKind::Identifier) {
            return false;
        }
        // `__atomic_always_lock_free` and `__atomic_is_lock_free` are constant on
        // this family: a supported 1-, 2- or 4-byte object is lock-free, and the
        // second argument is only a hint. Folding them lets a header use them in
        // a static_assert or a static constexpr bool.
        const auto& builtin_name = expression.children[0]->text;
        if ((builtin_name == "__atomic_always_lock_free" ||
             builtin_name == "__atomic_is_lock_free") &&
            expression.children[1] &&
            expression.children[1]->children.size() == 2 &&
            expression.children[1]->children[0]) {
            long long size = 0;
            if (evaluate_constant(*expression.children[1]->children[0], size)) {
                value = ConstantValue{};
                value.integer_type = int_type_;
                value.integer =
                    profile_.has_atomics && (size == 1 || size == 2 || size == 4)
                        ? 1
                        : 0;
                return true;
            }
            return false;
        }
        const auto functions =
            constexpr_functions_.find(expression.children[0]->text);
        if (functions == constexpr_functions_.end() ||
            functions->second.empty()) {
            return false;
        }
        const auto& arguments = expression.children[1]->children;
        // Evaluate the arguments once in the caller's scope so overload
        // selection can rank them by the value types they produced.
        std::vector<ConstantValue> argument_values;
        std::vector<TypePtr> argument_types;
        for (const auto& argument : arguments) {
            if (!argument) {
                return false;
            }
            ConstantValue evaluated;
            if (!evaluate_constant_value(*argument, evaluated)) {
                return false;
            }
            argument_types.push_back(evaluated.integer_type);
            argument_values.push_back(std::move(evaluated));
        }
        const AstNode* selected = nullptr;
        int best_score = std::numeric_limits<int>::max();
        bool ambiguous = false;
        for (const auto* definition : functions->second) {
            if (!definition || definition->children.size() < 3 ||
                !definition->children[1] || !definition->children[2]) {
                continue;
            }
            auto parameters = parameters_of(*definition->children[1]);
            std::vector<const AstNode*> defaults(parameters.size(), nullptr);
            for (std::size_t index = 0; index < parameters.size(); ++index) {
                defaults[index] = parameters[index].default_value;
            }
            TypePtr candidate_type;
            if (const auto found = declarator_types_.find(
                    definition->children[1].get());
                found != declarator_types_.end()) {
                candidate_type = found->second;
            }
            const auto declared_defaults =
                free_function_defaults_for(definition->text, candidate_type);
            for (std::size_t index = 0;
                 index < declared_defaults.size() && index < defaults.size();
                 ++index) {
                if (defaults[index] == nullptr) {
                    defaults[index] = declared_defaults[index];
                }
            }
            const auto required = required_parameter_count(parameters, defaults);
            if (arguments.size() < required ||
                arguments.size() > parameters.size()) {
                continue;
            }
            bool viable = true;
            int score = 0;
            for (std::size_t index = 0; index < arguments.size(); ++index) {
                ConstantValue converted = argument_values[index];
                if (!parameters[index].type ||
                    !convert_constant_value(converted, parameters[index].type)) {
                    viable = false;
                    break;
                }
                const auto& raw_value = argument_values[index];
                const bool null_constant =
                    !raw_value.is_floating && !raw_value.is_pointer &&
                    raw_value.integer == 0;
                const auto rank = conversion_rank(argument_types[index],
                                                  parameters[index].type,
                                                  null_constant);
                score += rank.value_or(4);
            }
            if (!viable) {
                continue;
            }
            if (score < best_score) {
                best_score = score;
                selected = definition;
                ambiguous = false;
            } else if (score == best_score) {
                ambiguous = true;
            }
        }
        if (selected == nullptr || ambiguous) {
            return false;
        }
        std::vector<const AstNode*> argument_nodes;
        for (const auto& argument : arguments) {
            if (argument) {
                argument_nodes.push_back(argument.get());
            }
        }
        return evaluate_constexpr_function(*selected, argument_nodes, value);
    }
    case AstKind::UnaryExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return false;
        }
        if (expression.text == "++" || expression.text == "--") {
            ConstantValue* target = nullptr;
            if (expression.children.front()->kind == AstKind::Identifier) {
                const auto local = constant_locals_.find(
                    expression.children.front()->text);
                if (local != constant_locals_.end()) {
                    target = &local->second;
                }
            }
            if (target == nullptr) {
                target = resolve_constant_lvalue(*expression.children.front());
            }
            if (target == nullptr) {
                return false;
            }
            if (target->is_floating) {
                target->real += expression.text == "++" ? 1.0 : -1.0;
                value = *target;
                return true;
            }
            if (target->is_pointer || target->is_array || target->is_record) {
                return false;
            }
            target->integer += expression.text == "++" ? 1 : -1;
            value = *target;
            return true;
        }
        if (expression.text == "&") {
            // Taking the address of a string literal, object, member, element
            // or function is an address constant. It is non-null for every
            // valid operand; the operand itself need not be a constant value.
            // A stable key identifies the object for pointer equality, so
            // `&x == &x` and `"abc" == "abc"` fold while distinct objects do
            // not compare equal.
            std::function<std::string(const AstNode&)> address_key =
                [&](const AstNode& node) -> std::string {
                switch (node.kind) {
                case AstKind::StringLiteral:
                    return "str:" + node.text;
                case AstKind::Identifier:
                    return "&" + node.text;
                case AstKind::MemberExpression: {
                    if (node.children.empty() || !node.children.front()) {
                        return {};
                    }
                    const auto base = address_key(*node.children.front());
                    if (base.empty()) {
                        return {};
                    }
                    return base + "." + node.text;
                }
                case AstKind::SubscriptExpression: {
                    if (node.children.size() < 2 || !node.children[0] ||
                        !node.children[1]) {
                        return {};
                    }
                    const auto base = address_key(*node.children[0]);
                    if (base.empty()) {
                        return {};
                    }
                    ConstantValue index;
                    if (!evaluate_constant_value(*node.children[1], index) ||
                        index.is_floating || index.is_pointer || index.integer < 0) {
                        return {};
                    }
                    // A string literal and its element zero are the same address.
                    if (node.children[0]->kind == AstKind::StringLiteral &&
                        index.integer == 0) {
                        return base;
                    }
                    return base + "[" + std::to_string(index.integer) + "]";
                }
                case AstKind::UnaryExpression:
                    if (node.text == "*" && !node.children.empty() &&
                        node.children.front()) {
                        ConstantValue inner;
                        if (evaluate_constant_value(*node.children.front(), inner) &&
                            inner.is_pointer) {
                            return inner.pointer_key;
                        }
                    }
                    return {};
                default:
                    return {};
                }
            };
            value = ConstantValue{};
            value.is_pointer = true;
            value.pointer_nonnull = true;
            value.pointer_key = address_key(*expression.children.front());
            value.integer_type = pointer_to(void_type_);
            return true;
        }
        if (expression.text == "*") {
            ConstantValue operand;
            if (!evaluate_constant_value(*expression.children.front(),
                                         operand)) {
                return false;
            }
            if (operand.is_array && operand.array_value &&
                !operand.array_value->elements.empty()) {
                value = operand.array_value->elements.front();
                return true;
            }
            if (operand.is_pointer && operand.pointer_array) {
                const auto position = operand.pointer_array_index;
                if (position < 0 ||
                    static_cast<std::size_t>(position) >=
                        operand.pointer_array->elements.size()) {
                    return false;
                }
                value = operand.pointer_array->elements[static_cast<std::size_t>(
                    position)];
                return true;
            }
            return false;
        }
        ConstantValue operand;
        if (!evaluate_constant_value(*expression.children.front(), operand)) {
            return false;
        }
        if (expression.text == "!") {
            value = ConstantValue{};
            value.integer_type = int_type_;
            value.integer = operand.truthy() ? 0 : 1;
            return true;
        }
        if (expression.text != "+" && expression.text != "-" &&
            expression.text != "~") {
            return false;
        }
        if (operand.is_floating) {
            if (expression.text == "~") {
                return false;
            }
            value = operand;
            if (expression.text == "-") {
                value.real = -operand.real;
            }
            return true;
        }
        // C11 6.5.3.3 applies the integer promotions before +, - and ~, so the
        // result has the promoted type. The promoted type matters for unsigned
        // operands: unsigned short is unsigned int on KR216 and int on the
        // 32-bit-int targets, and unsigned int wraps at its own width.
        const TypePtr operand_type =
            operand.integer_type ? operand.integer_type : int_type_;
        if (!is_integer(*operand_type)) {
            return false;
        }
        const TypePtr promoted = promote(operand_type);
        if (!promoted || !is_integer(*promoted)) {
            return false;
        }
        const long long promoted_value =
            convert_integer_value(operand.integer, *promoted);
        value = ConstantValue{};
        value.integer_type = promoted;
        if (expression.text == "+") {
            value.integer = normalize_integer_value(promoted_value, *promoted);
            return true;
        }
        if (expression.text == "~") {
            if (promoted->is_unsigned) {
                const auto bits = static_cast<unsigned>(integer_bits_of(*promoted));
                auto result = ~static_cast<unsigned long long>(promoted_value);
                if (bits > 0 && bits < 64) {
                    result &= (1ull << bits) - 1;
                }
                value.integer = static_cast<long long>(result);
            } else {
                value.integer =
                    normalize_integer_value(~promoted_value, *promoted);
            }
            return true;
        }
        if (promoted->is_unsigned) {
            const auto bits = static_cast<unsigned>(integer_bits_of(*promoted));
            auto result = 0ull - static_cast<unsigned long long>(promoted_value);
            if (bits > 0 && bits < 64) {
                result &= (1ull << bits) - 1;
            }
            value.integer = static_cast<long long>(result);
            return true;
        }
        const auto bits = static_cast<unsigned>(integer_bits_of(*promoted));
        if (bits > 0 && bits <= 64) {
            const long long minimum =
                bits == 64 ? std::numeric_limits<long long>::min()
                           : -(1ll << (bits - 1));
            if (promoted_value == minimum) {
                // Negating the most negative signed value is undefined, so the
                // expression is not a constant expression.
                return false;
            }
        }
        value.integer = normalize_integer_value(-promoted_value, *promoted);
        return true;
    }
    case AstKind::AssignmentExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return false;
        }
        if (expression.text != "=") {
            const auto& op = expression.text;
            const bool compound =
                op == "+=" || op == "-=" || op == "*=" || op == "/=" ||
                op == "%=" || op == "&=" || op == "|=" || op == "^=" ||
                op == "<<=" || op == ">>=";
            if (!compound) {
                return false;
            }
            ConstantValue* target =
                resolve_constant_lvalue(*expression.children[0]);
            if (target == nullptr) {
                return false;
            }
            ConstantValue left = *target;
            ConstantValue right;
            if (!evaluate_constant_value(*expression.children[1], right)) {
                return false;
            }
            ConstantValue result;
            if (left.is_floating || right.is_floating) {
                const double l = left.is_floating
                                     ? left.real
                                     : static_cast<double>(left.integer);
                const double r = right.is_floating
                                     ? right.real
                                     : static_cast<double>(right.integer);
                double computed = 0.0;
                if (op == "+=") {
                    computed = l + r;
                } else if (op == "-=") {
                    computed = l - r;
                } else if (op == "*=") {
                    computed = l * r;
                } else if (op == "/=") {
                    if (r == 0.0) {
                        return false;
                    }
                    computed = l / r;
                } else {
                    return false;
                }
                result = ConstantValue{};
                result.is_floating = true;
                result.real = computed;
                result.float_bits = left.float_bits;
                result.integer_type =
                    left.integer_type ? left.integer_type : double_type_;
            } else {
                if (left.is_pointer || right.is_pointer || left.is_array ||
                    right.is_array || left.is_record || right.is_record) {
                    return false;
                }
                long long computed = 0;
                if (op == "+=") {
                    computed = left.integer + right.integer;
                } else if (op == "-=") {
                    computed = left.integer - right.integer;
                } else if (op == "*=") {
                    computed = left.integer * right.integer;
                } else if (op == "/=") {
                    if (right.integer == 0) {
                        return false;
                    }
                    computed = left.integer / right.integer;
                } else if (op == "%=") {
                    if (right.integer == 0) {
                        return false;
                    }
                    computed = left.integer % right.integer;
                } else if (op == "&=") {
                    computed = left.integer & right.integer;
                } else if (op == "|=") {
                    computed = left.integer | right.integer;
                } else if (op == "^=") {
                    computed = left.integer ^ right.integer;
                } else if (op == "<<=") {
                    if (right.integer < 0 || right.integer >= 64) {
                        return false;
                    }
                    computed = static_cast<long long>(
                        static_cast<unsigned long long>(left.integer)
                        << right.integer);
                } else {
                    if (right.integer < 0 || right.integer >= 64) {
                        return false;
                    }
                    computed = left.integer >> right.integer;
                }
                result = ConstantValue{};
                result.integer = computed;
                result.integer_type =
                    left.integer_type ? left.integer_type : int_type_;
            }
            if (result.integer_type &&
                !convert_constant_value(result, result.integer_type)) {
                return false;
            }
            *target = result;
            value = result;
            return true;
        }
        ConstantValue assigned;
        if (!evaluate_constant_value(*expression.children[1], assigned)) {
            return false;
        }
        if (expression.children[0]->kind != AstKind::Identifier) {
            ConstantValue* target =
                resolve_constant_lvalue(*expression.children[0]);
            if (target == nullptr) {
                return false;
            }
            if (target->integer_type &&
                !convert_constant_value(assigned, target->integer_type)) {
                return false;
            }
            *target = assigned;
            value = assigned;
            return true;
        }
        if (active_record_ != nullptr) {
            for (auto& field : active_record_->fields) {
                if (field.first == expression.children[0]->text) {
                    if (field.second.integer_type &&
                        !convert_constant_value(assigned, field.second.integer_type)) {
                        return false;
                    }
                    field.second = assigned;
                    value = assigned;
                    return true;
                }
            }
        }
        TypePtr assigned_type = int_type_;
        if (const auto local =
                constant_locals_.find(expression.children[0]->text);
            local != constant_locals_.end() && local->second.integer_type) {
            assigned_type = local->second.integer_type;
        } else if (auto* symbol = lookup_ordinary(expression.children[0]->text);
                   symbol && symbol->type) {
            assigned_type = symbol->type;
        }
        if (assigned_type && !convert_constant_value(assigned, assigned_type)) {
            return false;
        }
        constant_locals_[expression.children[0]->text] = assigned;
        value = assigned;
        return true;
    }
    case AstKind::BinaryExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return false;
        }
        ConstantValue left;
        ConstantValue right;
        if (!evaluate_constant_value(*expression.children[0], left) ||
            !evaluate_constant_value(*expression.children[1], right)) {
            return false;
        }
        const auto& operation = expression.text;
        const bool floating = left.is_floating || right.is_floating;
        const bool left_integer =
            !left.is_floating && left.integer_type && is_integer(*left.integer_type);
        const bool right_integer =
            !right.is_floating && right.integer_type && is_integer(*right.integer_type);
        const bool typed_integers = left_integer && right_integer;
        // Arrays decay to pointers for arithmetic and comparison.
        if ((left.is_array || right.is_array) &&
            (operation == "+" || operation == "-" || operation == "==" ||
             operation == "!=" || operation == "<" || operation == ">" ||
             operation == "<=" || operation == ">=")) {
            const auto decay = [&](ConstantValue& operand) {
                if (!operand.is_array || !operand.array_value) {
                    return;
                }
                const auto key =
                    "array:" +
                    std::to_string(reinterpret_cast<std::uintptr_t>(
                        operand.array_value.get()));
                operand.is_pointer = true;
                operand.is_array = false;
                operand.pointer_nonnull = true;
                operand.pointer_array = std::move(operand.array_value);
                operand.pointer_array_index = 0;
                operand.pointer_key = key;
            };
            decay(left);
            decay(right);
        }
        if (left.is_pointer || right.is_pointer) {
            if (operation == "&&" || operation == "||") {
                value = ConstantValue{};
                value.integer_type = int_type_;
                value.integer = operation == "&&"
                                    ? (left.truthy() && right.truthy())
                                    : (left.truthy() || right.truthy());
                return true;
            }
            if (operation == "+" || operation == "-") {
                const auto integer_operand = [](const ConstantValue& operand) {
                    return !operand.is_floating && !operand.is_pointer &&
                           !operand.is_array && !operand.is_record &&
                           operand.integer_type &&
                           is_integer(*operand.integer_type);
                };
                if (left.is_pointer && left.pointer_array &&
                    integer_operand(right)) {
                    left.pointer_array_index +=
                        operation == "+" ? right.integer : -right.integer;
                    value = std::move(left);
                    return true;
                }
                if (operation == "+" && right.is_pointer &&
                    right.pointer_array && integer_operand(left)) {
                    right.pointer_array_index += left.integer;
                    value = std::move(right);
                    return true;
                }
                if (operation == "-" && left.is_pointer && right.is_pointer &&
                    left.pointer_array &&
                    left.pointer_array == right.pointer_array) {
                    value = ConstantValue{};
                    value.integer_type = ptrdiff_type_;
                    value.integer = normalize_integer_value(
                        left.pointer_array_index - right.pointer_array_index,
                        *ptrdiff_type_);
                    return true;
                }
                return false;
            }
            if (operation != "==" && operation != "!=") {
                return false;
            }
            bool equal = false;
            if (left.is_pointer && right.is_pointer) {
                if (left.pointer_nonnull != right.pointer_nonnull) {
                    equal = false;
                } else if (!left.pointer_nonnull) {
                    equal = true;
                } else if (left.pointer_array && right.pointer_array &&
                           left.pointer_array == right.pointer_array) {
                    equal = left.pointer_array_index ==
                            right.pointer_array_index;
                } else if (!left.pointer_key.empty() &&
                           !right.pointer_key.empty()) {
                    // Two known addresses: equality is well defined for any two
                    // object/function addresses, including the same literal.
                    equal = left.pointer_key == right.pointer_key;
                } else {
                    // One or both non-null addresses are unknown; their
                    // ordering or equality cannot be folded.
                    return false;
                }
            } else {
                // A pointer may only be compared with a null pointer constant;
                // `nullptr` arrives as integer zero, and a non-zero integer is
                // not a null pointer constant.
                const ConstantValue& integer = left.is_pointer ? right : left;
                const ConstantValue& pointer = left.is_pointer ? left : right;
                if (integer.is_pointer || integer.is_floating ||
                    integer.integer != 0) {
                    return false;
                }
                equal = !pointer.pointer_nonnull;
            }
            value = ConstantValue{};
            value.integer_type = int_type_;
            value.integer = (operation == "==") == equal ? 1 : 0;
            return true;
        }
        if (operation == "+" || operation == "-" || operation == "*" ||
            operation == "/") {
            if (floating) {
                // C 6.5.5: the second operand of `/` may not be zero. GCC and
                // Clang both reject a floating division by zero in a constant
                // expression; the resulting infinity is not a constant.
                const double divisor =
                    right.is_floating ? right.real
                                      : static_cast<double>(right.integer);
                if (operation == "/" && divisor == 0.0) {
                    return false;
                }
                const std::uint32_t width =
                    std::max(left.is_floating ? left.float_bits : 0u,
                             right.is_floating ? right.float_bits : 0u);
                const auto as_floating = [&](const ConstantValue& operand) {
                    if (operand.is_floating) {
                        return operand.real;
                    }
                    if (width == 32) {
                        return static_cast<double>(static_cast<float>(operand.integer));
                    }
                    return static_cast<double>(operand.integer);
                };
                const double left_value = as_floating(left);
                const double right_value = as_floating(right);
                double result = 0.0;
                if (operation == "+") {
                    result = left_value + right_value;
                } else if (operation == "-") {
                    result = left_value - right_value;
                } else if (operation == "*") {
                    result = left_value * right_value;
                } else {
                    result = left_value / right_value;
                }
                // A NaN arithmetic result is not a constant expression (GCC and
                // Clang agree, e.g. `inf - inf` or `0.0 / 0.0`). Infinities are
                // representable values and stay constants.
                if (std::isnan(result)) {
                    return false;
                }
                value = ConstantValue{};
                value.is_floating = true;
                value.float_bits = width;
                value.real = round_to_float_width(result, width);
                return !std::isnan(value.real);
            }
            if (typed_integers) {
                const auto common = integer_common_type(left.integer_type,
                                                        right.integer_type);
                if (!common || !is_integer(*common)) {
                    return false;
                }
                const auto left_value =
                    convert_integer_value(left.integer, *common);
                const auto right_value =
                    convert_integer_value(right.integer, *common);
                const auto bits =
                    static_cast<unsigned>(integer_bits_of(*common));
                long long result = 0;
                if (operation == "/") {
                    if (right_value == 0) {
                        return false;
                    }
                    if (common->is_unsigned) {
                        result = static_cast<long long>(
                            static_cast<unsigned long long>(left_value) /
                            static_cast<unsigned long long>(right_value));
                    } else {
                        if (left_value == std::numeric_limits<long long>::min() &&
                            right_value == -1) {
                            return false;
                        }
                        result = left_value / right_value;
                    }
                } else if (common->is_unsigned) {
                    auto result_bits =
                        static_cast<unsigned long long>(left_value);
                    const auto right_bits =
                        static_cast<unsigned long long>(right_value);
                    if (operation == "+") {
                        result_bits += right_bits;
                    } else if (operation == "-") {
                        result_bits -= right_bits;
                    } else {
                        result_bits *= right_bits;
                    }
                    if (bits > 0 && bits < 64) {
                        result_bits &= (1ull << bits) - 1;
                    }
                    result = static_cast<long long>(result_bits);
                } else {
                    long long checked = 0;
                    const bool fits =
                        operation == "+"
                            ? checked_signed_add(left_value, right_value, checked)
                            : operation == "-"
                                  ? checked_signed_sub(left_value, right_value,
                                                       checked)
                                  : checked_signed_mul(left_value, right_value,
                                                       checked);
                    if (!fits || checked < signed_min_value(bits) ||
                        checked > signed_max_value(bits)) {
                        return false;
                    }
                    result = checked;
                }
                value = ConstantValue{};
                value.integer_type = common;
                value.integer = normalize_integer_value(result, *common);
                return true;
            }
            value = ConstantValue{};
            value.integer_type = int_type_;
            const auto bits =
                static_cast<unsigned>(integer_bits_of(*int_type_));
            long long computed = 0;
            if (operation == "+") {
                if (!checked_signed_add(left.integer, right.integer, computed)) {
                    return false;
                }
            } else if (operation == "-") {
                if (!checked_signed_sub(left.integer, right.integer, computed)) {
                    return false;
                }
            } else if (operation == "*") {
                if (!checked_signed_mul(left.integer, right.integer, computed)) {
                    return false;
                }
            } else {
                if (right.integer == 0 ||
                    (left.integer == std::numeric_limits<long long>::min() &&
                     right.integer == -1)) {
                    return false;
                }
                computed = left.integer / right.integer;
            }
            if (computed < signed_min_value(bits) ||
                computed > signed_max_value(bits)) {
                return false;
            }
            value.integer = normalize_integer_value(computed, *int_type_);
            return true;
        }
        if (operation == "==" || operation == "!=" || operation == "<" ||
            operation == ">" || operation == "<=" || operation == ">=") {
            value = ConstantValue{};
            if (floating) {
                const std::uint32_t width =
                    std::max(left.is_floating ? left.float_bits : 0u,
                             right.is_floating ? right.float_bits : 0u);
                const auto as_floating = [&](const ConstantValue& operand) {
                    if (operand.is_floating) {
                        return operand.real;
                    }
                    if (width == 32) {
                        return static_cast<double>(static_cast<float>(operand.integer));
                    }
                    return static_cast<double>(operand.integer);
                };
                const double left_value = as_floating(left);
                const double right_value = as_floating(right);
                if (operation == "==") {
                    value.integer = left_value == right_value;
                } else if (operation == "!=") {
                    value.integer = left_value != right_value;
                } else if (operation == "<") {
                    value.integer = left_value < right_value;
                } else if (operation == ">") {
                    value.integer = left_value > right_value;
                } else if (operation == "<=") {
                    value.integer = left_value <= right_value;
                } else {
                    value.integer = left_value >= right_value;
                }
                return true;
            }
            value.integer_type = int_type_;
            if (typed_integers) {
                // Relational and equality operators apply the usual arithmetic
                // conversions first, so an unsigned sum compares as unsigned:
                // `~(unsigned short)0` equals -1 on KR216 where it is an
                // unsigned int, but not on the 32-bit-int targets where it is
                // the signed int -1.
                const auto common = integer_common_type(left.integer_type,
                                                        right.integer_type);
                if (!common || !is_integer(*common)) {
                    return false;
                }
                const auto left_value =
                    convert_integer_value(left.integer, *common);
                const auto right_value =
                    convert_integer_value(right.integer, *common);
                const bool unsigned_compare = common->is_unsigned;
                const auto unsigned_left =
                    static_cast<unsigned long long>(left_value);
                const auto unsigned_right =
                    static_cast<unsigned long long>(right_value);
                const auto equal = [&]() {
                    return unsigned_compare ? unsigned_left == unsigned_right
                                            : left_value == right_value;
                };
                const auto less = [&]() {
                    return unsigned_compare ? unsigned_left < unsigned_right
                                            : left_value < right_value;
                };
                const auto greater = [&]() {
                    return unsigned_compare ? unsigned_left > unsigned_right
                                            : left_value > right_value;
                };
                if (operation == "==") {
                    value.integer = equal();
                } else if (operation == "!=") {
                    value.integer = !equal();
                } else if (operation == "<") {
                    value.integer = less();
                } else if (operation == ">") {
                    value.integer = greater();
                } else if (operation == "<=") {
                    value.integer = less() || equal();
                } else {
                    value.integer = greater() || equal();
                }
                return true;
            }
            if (operation == "==") {
                value.integer = left.integer == right.integer;
            } else if (operation == "!=") {
                value.integer = left.integer != right.integer;
            } else if (operation == "<") {
                value.integer = left.integer < right.integer;
            } else if (operation == ">") {
                value.integer = left.integer > right.integer;
            } else if (operation == "<=") {
                value.integer = left.integer <= right.integer;
            } else {
                value.integer = left.integer >= right.integer;
            }
            return true;
        }
        if (operation == "&&" || operation == "||") {
            value = ConstantValue{};
            value.integer_type = int_type_;
            value.integer = operation == "&&"
                                ? (left.truthy() && right.truthy())
                                : (left.truthy() || right.truthy());
            return true;
        }
        // `%`, shifts and bitwise operators require integer operands.
        if (floating) {
            return false;
        }
        value = ConstantValue{};
        if (typed_integers) {
            if (operation == "%") {
                const auto common = integer_common_type(left.integer_type,
                                                        right.integer_type);
                if (!common || !is_integer(*common)) {
                    return false;
                }
                const auto left_value =
                    convert_integer_value(left.integer, *common);
                const auto right_value =
                    convert_integer_value(right.integer, *common);
                if (right_value == 0) {
                    return false;
                }
                long long result = 0;
                if (common->is_unsigned) {
                    result = static_cast<long long>(
                        static_cast<unsigned long long>(left_value) %
                        static_cast<unsigned long long>(right_value));
                } else {
                    if (left_value == std::numeric_limits<long long>::min() &&
                        right_value == -1) {
                        return false;
                    }
                    result = left_value % right_value;
                }
                value.integer_type = common;
                value.integer = normalize_integer_value(result, *common);
                return true;
            }
            if (operation == "&" || operation == "|" || operation == "^") {
                const auto common = integer_common_type(left.integer_type,
                                                        right.integer_type);
                if (!common || !is_integer(*common)) {
                    return false;
                }
                const auto left_value =
                    convert_integer_value(left.integer, *common);
                const auto right_value =
                    convert_integer_value(right.integer, *common);
                long long result = 0;
                if (common->is_unsigned) {
                    const auto u_left = static_cast<unsigned long long>(left_value);
                    const auto u_right = static_cast<unsigned long long>(right_value);
                    const auto bits = static_cast<unsigned>(integer_bits_of(*common));
                    auto bits_result = operation == "&" ? (u_left & u_right)
                                       : operation == "|" ? (u_left | u_right)
                                                          : (u_left ^ u_right);
                    if (bits > 0 && bits < 64) {
                        bits_result &= (1ull << bits) - 1;
                    }
                    result = static_cast<long long>(bits_result);
                } else if (operation == "&") {
                    result = left_value & right_value;
                } else if (operation == "|") {
                    result = left_value | right_value;
                } else {
                    result = left_value ^ right_value;
                }
                value.integer_type = common;
                value.integer = normalize_integer_value(result, *common);
                return true;
            }
            if (operation == "<<" || operation == ">>") {
                const auto left_type = promote(left.integer_type);
                const auto right_type = promote(right.integer_type);
                if (!left_type || !right_type || !is_integer(*left_type) ||
                    !is_integer(*right_type)) {
                    return false;
                }
                const auto bits = static_cast<unsigned>(integer_bits_of(*left_type));
                const auto count = convert_integer_value(right.integer, *right_type);
                if (bits == 0 || count < 0 ||
                    static_cast<unsigned long long>(count) >= bits) {
                    return false;
                }
                const auto left_value =
                    convert_integer_value(left.integer, *left_type);
                long long result = 0;
                if (left_type->is_unsigned) {
                    auto u_left = static_cast<unsigned long long>(left_value);
                    if (bits < 64) {
                        u_left &= (1ull << bits) - 1;
                    }
                    u_left = operation == "<<" ? (u_left << count)
                                               : (u_left >> count);
                    result = static_cast<long long>(u_left);
                } else if (operation == "<<") {
                    // Shift in the unsigned domain so a signed shift cannot be
                    // host undefined behaviour; the result is then normalized
                    // to the promoted signed type.
                    auto u_left = static_cast<unsigned long long>(left_value);
                    if (bits < 64) {
                        u_left &= (1ull << bits) - 1;
                    }
                    result = static_cast<long long>(u_left << count);
                } else {
                    result = left_value >> count;
                }
                value.integer_type = left_type;
                value.integer = normalize_integer_value(result, *left_type);
                return true;
            }
        }
        value.integer_type = int_type_;
        if (operation == "%") {
            if (right.integer == 0) {
                return false;
            }
            value.integer = left.integer % right.integer;
        } else if (operation == "<<") {
            const auto bits =
                static_cast<unsigned>(integer_bits_of(*int_type_));
            if (right.integer < 0 ||
                static_cast<unsigned long long>(right.integer) >= bits) {
                return false;
            }
            value.integer = static_cast<long long>(
                static_cast<unsigned long long>(left.integer)
                << static_cast<unsigned>(right.integer));
        } else if (operation == ">>") {
            const auto bits =
                static_cast<unsigned>(integer_bits_of(*int_type_));
            if (right.integer < 0 ||
                static_cast<unsigned long long>(right.integer) >= bits) {
                return false;
            }
            value.integer = left.integer >> right.integer;
        } else if (operation == "&") {
            value.integer = left.integer & right.integer;
        } else if (operation == "|") {
            value.integer = left.integer | right.integer;
        } else if (operation == "^") {
            value.integer = left.integer ^ right.integer;
        } else {
            return false;
        }
        return true;
    }
    case AstKind::ConditionalExpression: {
        if (expression.children.size() < 3 || !expression.children[0] ||
            !expression.children[1] || !expression.children[2]) {
            return false;
        }
        ConstantValue condition;
        if (!evaluate_constant_value(*expression.children[0], condition)) {
            return false;
        }
        return evaluate_constant_value(
            *expression.children[condition.truthy() ? 1 : 2], value);
    }
    case AstKind::SubscriptExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return false;
        }
        ConstantValue first;
        ConstantValue second;
        if (!evaluate_constant_value(*expression.children[0], first) ||
            !evaluate_constant_value(*expression.children[1], second)) {
            return false;
        }
        const auto select = [&](const ConstantValue& base,
                                const ConstantValue& index,
                                ConstantValue& out) -> bool {
            if (index.is_floating || index.is_pointer || index.is_array ||
                index.is_record) {
                return false;
            }
            if (base.is_array && base.array_value) {
                if (index.integer < 0 ||
                    static_cast<std::size_t>(index.integer) >=
                        base.array_value->elements.size()) {
                    return false;
                }
                out = base.array_value->elements[static_cast<std::size_t>(
                    index.integer)];
                return true;
            }
            if (base.is_pointer && base.pointer_array) {
                const auto position = base.pointer_array_index + index.integer;
                if (position < 0 ||
                    static_cast<std::size_t>(position) >=
                        base.pointer_array->elements.size()) {
                    return false;
                }
                out = base.pointer_array->elements[static_cast<std::size_t>(
                    position)];
                return true;
            }
            return false;
        };
        if (first.is_array ||
            (first.is_pointer && first.pointer_array)) {
            return select(first, second, value);
        }
        if (second.is_array ||
            (second.is_pointer && second.pointer_array)) {
            return select(second, first, value);
        }
        return false;
    }
    case AstKind::MemberExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return false;
        }
        ConstantValue receiver;
        if (!evaluate_constant_value(*expression.children.front(), receiver)) {
            return false;
        }
        if (auto* field = find_record_field(receiver, expression.text)) {
            value = *field;
            return true;
        }
        return false;
    }
    case AstKind::CastExpression: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return false;
        }
        const auto cast_type = analyze_type_name(*expression.children[0]);
        if (!cast_type) {
            return false;
        }
        ConstantValue operand;
        if (!evaluate_constant_value(*expression.children[1], operand)) {
            return false;
        }
        if (cast_type->kind == TypeKind::Bool) {
            // C 6.3.1.2: converting to _Bool yields 0 for zero and 1 for every
            // other value; NaN is nonzero, and it is not an 8-bit narrowing.
            value = ConstantValue{};
            value.integer_type = bool_type_;
            value.integer = operand.truthy() ? 1 : 0;
            return true;
        }
        if (is_integer(*cast_type)) {
            if (operand.is_pointer) {
                return false;
            }
            if (operand.is_floating) {
                // C 6.3.1.4: a non-finite value or one whose integral part
                // cannot be represented has undefined behaviour, so it is not a
                // constant expression. The in-range value truncates toward zero;
                // the integer narrowing below then applies to the target width.
                if (!std::isfinite(operand.real)) {
                    return false;
                }
                const double truncated = std::trunc(operand.real);
                if (truncated < -9223372036854775808.0 ||
                    truncated >= 9223372036854775808.0) {
                    return false;
                }
                operand = ConstantValue{};
                operand.integer = static_cast<long long>(truncated);
            }
            value = ConstantValue{};
            value.integer_type = cast_type;
            value.integer = normalize_integer_value(operand.integer, *cast_type);
            return true;
        }
        if (cast_type->kind == TypeKind::Float ||
            cast_type->kind == TypeKind::Double ||
            cast_type->kind == TypeKind::LongDouble) {
            if (operand.is_pointer) {
                return false;
            }
            std::uint32_t width = 64;
            if (cast_type->kind == TypeKind::Float) {
                width = profile_.float_bits == 0 ? 32 : profile_.float_bits;
            } else if (cast_type->kind == TypeKind::Double) {
                width = profile_.double_bits == 0 ? 64 : profile_.double_bits;
            } else {
                width =
                    profile_.long_double_bits == 0 ? 64 : profile_.long_double_bits;
            }
            value = ConstantValue{};
            value.is_floating = true;
            value.float_bits = width;
            if (operand.is_floating) {
                value.real = round_to_float_width(operand.real, width);
            } else if (width == 32) {
                value.real = static_cast<double>(static_cast<float>(operand.integer));
            } else {
                value.real = static_cast<double>(operand.integer);
            }
            return true;
        }
        // A pointer target keeps an address operand as a pointer constant; an
        // integer operand becomes a null or non-null pointer for the bool and
        // null-pointer tests. Non-arithmetic non-pointer targets keep the
        // operand's integer value for the historical casts.
        if (operand.is_floating) {
            return false;
        }
        if (cast_type->kind == TypeKind::Pointer) {
            value = operand;
            if (!value.is_pointer) {
                const bool nonnull = value.integer != 0;
                const auto integer_bits = value.integer;
                value.is_pointer = true;
                value.pointer_nonnull = nonnull;
                value.pointer_key =
                    nonnull ? "intptr:" + std::to_string(integer_bits)
                            : std::string{};
                value.integer = 0;
            }
            value.integer_type = cast_type;
            return true;
        }
        if (operand.is_pointer) {
            return false;
        }
        value = operand;
        value.integer_type = int_type_;
        return true;
    }
    case AstKind::SizeofExpression:
    case AstKind::AlignofExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return false;
        }
        const auto* operand = expression.children.front().get();
        TypePtr type;
        if (operand->kind == AstKind::TypeName) {
            type = analyze_type_name(*operand);
        } else {
            type = analyze_expression(*operand);
        }
        if (!type) {
            return false;
        }
        expression_types_[operand] = type;
        const auto result = expression.kind == AstKind::SizeofExpression
                                ? static_cast<long long>(size_of(*type))
                                : static_cast<long long>(align_of(*type));
        value = ConstantValue{};
        value.integer_type = size_type_;
        value.integer = normalize_integer_value(result, *size_type_);
        return true;
    }
    case AstKind::OffsetofExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return false;
        }
        const auto* type_node = expression.children.front().get();
        if (type_node->kind != AstKind::TypeName) {
            return false;
        }
        auto type = analyze_type_name(*type_node);
        std::vector<std::string> path;
        for (std::size_t index = 1; index < expression.children.size(); ++index) {
            const auto* child = expression.children[index].get();
            if (!child || child->kind != AstKind::Identifier) {
                return false;
            }
            path.push_back(child->text);
        }
        const auto offset = offset_of(*type, path);
        if (!offset) {
            return false;
        }
        value = ConstantValue{};
        value.integer_type = size_type_;
        value.integer =
            normalize_integer_value(static_cast<long long>(*offset), *size_type_);
        return true;
    }
    case AstKind::CommaExpression:
        return expression.children.size() >= 2 && expression.children[1] &&
               evaluate_constant_value(*expression.children[1], value);
    default:
        return false;
    }
}

std::uint64_t Sema::size_of(const Type& type) const {
    const auto bytes = [](std::uint32_t bits) {
        return static_cast<std::uint64_t>(bits == 0 ? 1 : bits / 8);
    };
    switch (type.kind) {
    case TypeKind::Void:
        return 1;
    case TypeKind::Bool:
    case TypeKind::Char:
        return 1;
    case TypeKind::Short:
        return bytes(profile_.short_bits);
    case TypeKind::Int:
        return bytes(profile_.int_bits);
    case TypeKind::Long:
        return bytes(profile_.long_bits);
    case TypeKind::LongLong:
        return bytes(profile_.long_long_bits);
    case TypeKind::Float:
        return bytes(profile_.float_bits);
    case TypeKind::Double:
        return bytes(profile_.double_bits);
    case TypeKind::LongDouble:
        return bytes(profile_.long_double_bits);
    case TypeKind::Pointer:
        return bytes(profile_.pointer_bits);
    case TypeKind::Enum:
        return bytes(profile_.int_bits);
    case TypeKind::Array:
        if (!type.element || !type.array_has_count) {
            return 0;
        }
        return size_of(*type.element) * type.array_count;
    case TypeKind::Record: {
        if (!type.record || !type.record->complete) {
            return 0;
        }
        if (type.record->is_union) {
            std::uint64_t maximum = type.record->base ? size_of(*type.record->base) : 0;
            std::uint64_t alignment = type.record->base ? align_of(*type.record->base) : 1;
            for (const auto& member : type.record->members) {
                if (!member.type) {
                    continue;
                }
                maximum = std::max(maximum, size_of(*member.type));
                alignment = std::max(alignment, align_of(*member.type));
                alignment = std::max(alignment, member.alignment);
            }
            return round_up(maximum, alignment);
        }
        const auto offsets = member_offsets(*type.record);
        const auto pointer_bytes =
            static_cast<std::uint64_t>(profile_.pointer_bits / 8);
        std::uint64_t end = type.record->base ? size_of(*type.record->base) : 0;
        if (!type.record->base && type.record->polymorphic) {
            end = pointer_bytes;
        }
        for (std::size_t index = 0; index < type.record->members.size(); ++index) {
            const auto& member = type.record->members[index];
            if (member.type) {
                end = std::max(end, offsets[index] + size_of(*member.type));
            }
        }
        return round_up(end, align_of(type));
    }
    case TypeKind::Function:
        return 1;
    }
    return 1;
}

std::vector<std::uint64_t> Sema::member_offsets(const RecordInfo& record) const {
    std::vector<std::uint64_t> offsets(record.members.size(), 0);
    if (record.is_union) {
        return offsets;
    }

    const auto pointer_bytes =
        static_cast<std::uint64_t>(profile_.pointer_bits / 8);
    std::uint64_t offset =
        record.base ? round_up(size_of(*record.base), align_of(*record.base))
                    : (record.polymorphic ? pointer_bytes : 0);
    std::uint64_t bit_used = 0;
    std::uint64_t unit_size = 0;
    std::uint64_t unit_start = 0;
    bool have_unit = false;

    for (std::size_t index = 0; index < record.members.size(); ++index) {
        const auto& member = record.members[index];
        if (!member.type) {
            continue;
        }
        const auto alignment = std::max(align_of(*member.type), member.alignment);
        if (member.bit_field) {
            if (member.bit_width == 0) {
                offset = round_up(offset, alignment);
                have_unit = false;
                offsets[index] = offset;
                continue;
            }
            const auto width = size_of(*member.type);
            if (!have_unit || unit_size != width || bit_used + member.bit_width > width * 8) {
                offset = round_up(offset, alignment);
                unit_size = width == 0 ? 1 : width;
                unit_start = offset;
                bit_used = 0;
                have_unit = true;
                offset += unit_size;
            }
            offsets[index] = unit_start;
            bit_used += member.bit_width;
            continue;
        }

        offset = round_up(offset, alignment);
        offsets[index] = offset;
        offset += size_of(*member.type);
        have_unit = false;
    }
    return offsets;
}

std::optional<std::uint64_t> Sema::offset_of(
    const Type& type, const std::vector<std::string>& path) const {
    if (path.empty() || type.kind != TypeKind::Record || !type.record ||
        !type.record->complete) {
        return std::nullopt;
    }
    const auto offsets = member_offsets(*type.record);
    for (std::size_t index = 0; index < type.record->members.size(); ++index) {
        const auto& member = type.record->members[index];
        if (member.name != path.front() || !member.type) {
            continue;
        }
        if (member.bit_field) {
            return std::nullopt;
        }
        if (path.size() == 1) {
            return offsets[index];
        }
        const std::vector<std::string> nested_path(path.begin() + 1, path.end());
        const auto nested = offset_of(*member.type, nested_path);
        if (nested) {
            return offsets[index] + *nested;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::uint64_t Sema::align_of(const Type& type) const {
    if (type.kind == TypeKind::Array && type.element) {
        return align_of(*type.element);
    }
    if (type.kind == TypeKind::Record) {
        if (!type.record || !type.record->complete) {
            return 1;
        }
        std::uint64_t alignment =
            type.record->base ? align_of(*type.record->base) : 1;
        if (!type.record->base && type.record->polymorphic) {
            alignment = std::max<std::uint64_t>(
                alignment, static_cast<std::uint64_t>(profile_.pointer_bits / 8));
        }
        for (const auto& member : type.record->members) {
            if (member.type) {
                alignment = std::max(alignment, align_of(*member.type));
                alignment = std::max(alignment, member.alignment);
            }
        }
        return alignment;
    }
    if (type.kind == TypeKind::Function) {
        return 1;
    }
    return std::min<std::uint64_t>(size_of(type), 8);
}

}  // namespace krc::frontend
