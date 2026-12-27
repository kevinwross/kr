#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "krc/frontend/ast.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/source_manager.h"
#include "krc/frontend/types.h"
#include "krc/target/target.h"

namespace krc::frontend {

class Sema {
public:
    // `exceptions` is false when the translation unit is compiled with
    // `-fno-exceptions`: a `throw` or `try` statement is then rejected rather
    // than lowered, so the diagnostic comes from the front end and not from a
    // backend that cannot unwind. `rtti` is false under `-fno-rtti`: a `typeid`
    // expression or a `dynamic_cast` is rejected for the same reason.
    Sema(DiagnosticEngine& diagnostics, const target::TargetProfile& profile,
         bool cxx_mode = false, bool exceptions = true, bool rtti = true);
    ~Sema();

    void analyze(const AstNode& translation_unit);
    // The definitions produced by instantiation, for code generation.
    [[nodiscard]] const std::vector<const AstNode*>& instantiations() const {
        return instantiations_;
    }
    // The instantiated class specifiers, for code generation.
    [[nodiscard]] const std::vector<const AstNode*>& class_instantiations() const {
        return class_instantiations_;
    }
    // True when the tag names an instantiated class template.
    [[nodiscard]] bool is_class_instance(std::string_view tag) const {
        return class_instances_.count(std::string(tag)) != 0;
    }
    // True when a function definition is a template pattern with no analysable
    // body: its body depends on a value parameter, on a parameter pack, or on a
    // pack in the signature (`arity_of(Tup<T, Rest...>&)`), none of which has a
    // value until a call supplies one. Such a pattern is a signature only, so it
    // has no body to analyse and none to emit -- the instances are the definitions.
    // Sema and code generation must ask this one question, or one of them skips a
    // pattern the other still builds.
    [[nodiscard]] bool is_pattern_signature(const AstNode& definition) const;
    // The value a sizeof...(pack) folded to, for code generation.
    [[nodiscard]] bool folded_constant(const AstNode& expression,
                                      long long& value) const {
        const auto found = constant_folds_.find(&expression);
        if (found == constant_folds_.end()) {
            return false;
        }
        value = found->second;
        return true;
    }
    // The name a call resolved to when its callee was a template, or empty.
    [[nodiscard]] std::string call_target(const AstNode& call) const {
        const auto found = call_targets_.find(&call);
        return found == call_targets_.end() ? std::string{} : found->second;
    }
    // The member overload a call resolved to, by argument count and conversion
    // ranking. Code generation calls this exact method rather than merely one
    // with the same name and constness ([over.match]). A call that named a lone
    // member is not recorded: the ordinary member-expression path selects it.
    struct MemberCallSelection {
        TypePtr type;
        bool is_const = false;
    };
    [[nodiscard]] const MemberCallSelection* member_call_selection(
        const AstNode& call) const {
        const auto found = member_call_selections_.find(&call);
        return found == member_call_selections_.end() ? nullptr : &found->second;
    }
    void break_cycles();
    [[nodiscard]] bool had_error() const { return had_error_; }

    struct GlobalSymbol {
        enum class Kind {
            Variable,
            Function,
            Typedef,
        };

        Kind kind = Kind::Variable;
        TypePtr type;
        bool defined = false;
    };

    [[nodiscard]] std::optional<GlobalSymbol> global_symbol(std::string_view name) const;
    [[nodiscard]] TypePtr declaration_type(const AstNode& specifiers,
                                           const AstNode* declarator);
    [[nodiscard]] TypePtr type_from_specifiers(const AstNode& specifiers);
    [[nodiscard]] TypePtr type_from_type_name_node(const AstNode& type_name);
    [[nodiscard]] std::uint64_t size_of_type(TypePtr type) const;
    [[nodiscard]] std::uint64_t align_of_type(TypePtr type) const;
    [[nodiscard]] bool evaluate_constant_expression(const AstNode& expression,
                                                    long long& value);
    // Evaluates an arithmetic constant expression to its target-rounded double
    // value. Used by IRGen to emit non-foldable floating initializers without
    // duplicating Sema's floating arithmetic, comparisons, casts and constexpr
    // calls. Integer constants convert to double; pointer constants and
    // non-constant expressions return false.
    [[nodiscard]] bool evaluate_float_constant(const AstNode& expression,
                                               double& value);
    // Evaluates an expression whose value the language contextually converts to
    // bool: `static_assert` in C++ and `if constexpr`. Integer and floating
    // constants are both accepted and tested for nonzero (NaN is true); false
    // means the expression is not a constant expression.
    [[nodiscard]] bool evaluate_constant_condition(const AstNode& expression,
                                                   bool& truth);

    [[nodiscard]] TypePtr expression_type(const AstNode& expression) {
        const auto cached = expression_types_.find(&expression);
        if (cached != expression_types_.end()) {
            return cached->second;
        }
        return analyze_expression(expression);
    }
    [[nodiscard]] TypePtr cached_expression_type(const AstNode& expression) const {
        const auto found = expression_types_.find(&expression);
        return found == expression_types_.end() ? nullptr : found->second;
    }
    struct MemberAddressTarget {
        std::string class_name;
        std::string method_name;
        bool is_const = false;
        // A data member address is an offset-based pointer-to-member; the
        // method fields above are unused for it.
        bool is_data = false;
        std::uint64_t data_offset = 0;
        TypePtr data_type;
        // A static member function address is an ordinary function pointer,
        // not a member pointer; no object is prepended at the call.
        bool is_static = false;
        // A virtual member address needs a dispatch thunk over the dynamic
        // object's vtable slot, not the address of one implementation.
        bool is_virtual = false;
    };
    // The class/method an `&Class::method` node resolved to, for IR generation.
    [[nodiscard]] std::optional<MemberAddressTarget> member_address_target(
        const AstNode& expression) const {
        const auto found = member_address_targets_.find(&expression);
        return found == member_address_targets_.end()
                   ? std::nullopt
                   : std::optional<MemberAddressTarget>(found->second);
    }
    // The symbol a function definition is emitted under. Overloaded constexpr
    // free functions get distinct link names; every other definition keeps its
    // source name.
    [[nodiscard]] std::string function_link_name(
        const AstNode& definition) const {
        const auto found = function_link_names_.find(&definition);
        return found == function_link_names_.end() ? definition.text
                                                   : found->second;
    }
    // The declared function type of an overload entry emitted under `link_name`.
    // Lets IR generation declare an external overload in a translation unit that
    // only saw the prototype.
    [[nodiscard]] TypePtr function_overload_type(std::string_view link_name) const;
    // The link name selected for an `&overloaded_free_function` expression.
    [[nodiscard]] std::string function_address_target(
        const AstNode& expression) const {
        const auto found = function_address_targets_.find(&expression);
        return found == function_address_targets_.end() ? std::string{}
                                                        : found->second;
    }
    [[nodiscard]] TypePtr typeid_operand_type(const AstNode& expression) const {
        const auto found = typeid_operands_.find(&expression);
        return found == typeid_operands_.end() ? nullptr : found->second;
    }
    [[nodiscard]] TypePtr cast_target_type(const AstNode& expression) const {
        const auto found = cast_targets_.find(&expression);
        return found == cast_targets_.end() ? nullptr : found->second;
    }
    [[nodiscard]] TypePtr cast_operand_type(const AstNode& expression) const {
        const auto found = cast_operands_.find(&expression);
        return found == cast_operands_.end() ? nullptr : found->second;
    }
    [[nodiscard]] TypePtr bool_type() const { return bool_type_; }
    // Resolves a name node that may carry template arguments, as a constructor
    // call does: `Box<T>(value)` names `Box` with a template-arg label, and a
    // plain spelling lookup would answer with the unparameterised record. Callers
    // that have a node rather than a string must use this, not type_named.
    [[nodiscard]] TypePtr type_of_name(const AstNode& node);
    // Resolves a type spelling such as `long double`, `unsigned int` or
    // `int *` to a type. A conversion operator repeats its target type as
    // text, and the IR generator needs the type that name denotes.
    [[nodiscard]] TypePtr type_from_spelling(const std::string& spelling) {
        return template_argument_type(spelling);
    }
    [[nodiscard]] TypePtr type_named(std::string_view name) {
        if (name == "bool" || name == "_Bool") {
            return bool_type_;
        }
        if (name == "int") {
            return int_type_;
        }
        if (name == "char") {
            return char_type_;
        }
        if (name == "short") {
            return short_type_;
        }
        if (name == "long") {
            return long_type_;
        }
        if (name == "float") {
            return float_type_;
        }
        if (name == "double") {
            return double_type_;
        }
        if (auto* symbol = lookup_tag(name)) {
            return symbol->type;
        }
        if (auto* symbol = lookup_ordinary(name)) {
            return symbol->type;
        }
        return nullptr;
    }
    [[nodiscard]] TypePtr type_from_type_name(const AstNode& type_name) {
        return analyze_type_name(type_name);
    }
    [[nodiscard]] std::vector<std::uint64_t> record_member_offsets(const RecordInfo& record) const {
        return member_offsets(record);
    }
    // The constructor an argument list selects among a record's declared
    // constructors, ranked by argument type and value category. Public so
    // lowering can pick the same constructor overload Sema ranked for a call.
    struct ConstructorChoice {
        const RecordMethod* method = nullptr;
        bool resolved = false;
        bool ambiguous = false;
    };
    [[nodiscard]] ConstructorChoice choose_constructor(
        const RecordInfo& record, const std::vector<const AstNode*>& arguments);

private:
    enum class SymbolKind {
        Variable,
        Function,
        Typedef,
        EnumConstant,
        RecordTag,
        EnumTag,
    };

    struct ConstantValue;
    struct RecordConstant;
    struct ArrayConstant;

    struct Symbol {
        SymbolKind kind = SymbolKind::Variable;
        std::string name;
        TypePtr type;
        SourceLocation location;
        bool defined = false;
        long long constant_value = 0;
        bool is_constant_value = false;
        bool is_floating_constant = false;
        double constant_real = 0.0;
        std::uint32_t constant_float_bits = 64;
        bool is_pointer_constant = false;
        bool pointer_is_nonnull = false;
        std::string pointer_key = {};
        std::shared_ptr<ArrayConstant> pointer_array_constant = nullptr;
        std::int64_t pointer_array_index = 0;
        bool is_record_constant = false;
        std::shared_ptr<RecordConstant> record_constant = nullptr;
        bool is_array_constant = false;
        std::shared_ptr<ArrayConstant> array_constant = nullptr;
        bool is_constexpr_function = false;
    };

    struct FunctionDefaults {
        TypePtr type;
        std::vector<const AstNode*> defaults;
    };

    // One overload of a constexpr free function. `link_name` is the symbol the
    // definition is emitted under; `defined` distinguishes a definition from a
    // declaration when a redefinition is diagnosed.
    struct FunctionOverload {
        TypePtr type;
        std::string link_name;
        bool defined = false;
        bool is_constexpr = false;
        const AstNode* definition = nullptr;
        SourceLocation location;
    };

    struct Scope {
        std::unordered_map<std::string, Symbol> ordinary;
        std::unordered_map<std::string, Symbol> tags;
        // Lexical identity and the variables declared in this scope so far, for
        // the goto-transfer analysis below. `declared_variables` keeps
        // declaration order so a diagnostic names an object deterministically
        // (the symbol map is unordered).
        std::uint64_t id = 0;
        bool catch_scope = false;
        std::vector<std::string> declared_variables;
    };

    // The lexical state at a `goto` or a label: the chain of scopes, the scopes
    // that already hold a declared variable, and the catch handlers among them.
    // A jump into a scope in the label's chain that the jump's chain does not
    // share enters a scope it never executes; the label records the scope and
    // the variable so the diagnostic can name them.
    struct JumpScope {
        std::vector<std::uint64_t> path;
        std::vector<std::uint64_t> with_variables;
        std::vector<std::uint64_t> catch_scopes;
        // The name of the last variable declared in each scope that has one, in
        // path order.
        std::vector<std::pair<std::uint64_t, std::string>> variable_names;
    };
    struct LabelScope {
        JumpScope scope;
    };
    struct PendingGoto {
        std::string label;
        JumpScope scope;
        SourceLocation location;
    };
    [[nodiscard]] JumpScope capture_jump_scope() const;
    void finish_goto_diagnostics();

    void push_scope(bool catch_scope = false);
    void pop_scope();
    [[nodiscard]] bool at_global_scope() const;
    [[nodiscard]] Symbol* lookup_ordinary(std::string_view name);
    [[nodiscard]] Symbol* lookup_tag(std::string_view name);
    bool declare_ordinary(Symbol symbol);
    bool declare_tag(Symbol symbol);

    [[nodiscard]] TypePtr make_builtin(TypeKind kind, bool is_unsigned = false) const;
    [[nodiscard]] TypePtr pointer_to(TypePtr element) const;
    [[nodiscard]] TypePtr array_of(TypePtr element, std::uint64_t count,
                                   bool has_count) const;
    [[nodiscard]] TypePtr function_of(TypePtr result, std::vector<TypePtr> parameters,
                                      bool variadic, bool has_prototype) const;
    [[nodiscard]] TypePtr qualify(TypePtr type, bool is_const, bool is_volatile,
                                  bool is_atomic = false) const;
    // An atomic object an IR atomic operation can represent: a 1-, 2- or 4-byte
    // integer or a pointer. Wider integers, floating types and aggregates are
    // diagnosed rather than lowered to a word operation.
    [[nodiscard]] bool is_supported_atomic_type(const Type& type) const;
    [[nodiscard]] TypePtr decay(TypePtr type) const;
    // Bit width of an integer type on this target profile (1 for `_Bool`, 0 for
    // a non-integer type).
    [[nodiscard]] std::uint32_t integer_bits_of(const Type& type) const;
    [[nodiscard]] TypePtr promote(TypePtr type) const;
    // C11 6.3.1.1p2 integer promotions for a bit-field of `bit_width` bits: an
    // int represents every value of a signed field up to int width and every
    // value of an unsigned field narrower than int; an unsigned field exactly
    // int-wide promotes to unsigned int, and a wider field keeps its type.
    [[nodiscard]] TypePtr promote_integer_for_width(TypePtr type,
                                                     std::uint32_t bit_width) const;
    // Normalizes a bit pattern to the signed or unsigned range of `type`.
    [[nodiscard]] long long normalize_integer_value(long long value,
                                                    const Type& type) const;
    // Converts an already-normalized integer value to `to` under the C
    // integer-conversion rules.
    [[nodiscard]] long long convert_integer_value(long long value,
                                                  const Type& to) const;
    // Usual arithmetic conversions (C11 6.3.1.8) for two integer types, after
    // their integer promotions. The result is a promoted integer type.
    [[nodiscard]] TypePtr integer_common_type(TypePtr left, TypePtr right) const;
    [[nodiscard]] TypePtr usual_arithmetic(TypePtr left, TypePtr right) const;
    [[nodiscard]] int rank(const Type& type) const;
    // Resolves `base.member` / `base->member` for a best-effort argument type,
    // returning the member's declared type and, for a bit-field, its width.
    // Returns null when the syntax does not name a known member.
    [[nodiscard]] TypePtr member_access_type(const AstNode& expression,
                                             std::uint32_t* bit_width);
    // The type an expression contributes as a value to an operator or an
    // argument: a bit-field member expression promotes by its width, every
    // other expression contributes `analyzed_type` unchanged.
    [[nodiscard]] TypePtr effective_value_type(const AstNode& expression,
                                               TypePtr analyzed_type);
    // C11 6.4.4.1 type of an integer literal on this target profile. `too_large`
    // is set when no candidate type holds the value, matching the diagnostic
    // analyze_expression reports; the type is still the fallback chosen there.
    struct IntegerLiteralType {
        TypePtr type;
        bool too_large = false;
    };
    [[nodiscard]] IntegerLiteralType integer_literal_type(
        const AstNode& expression) const;
    // Reports the literal-too-large diagnostic at most once for an AST node;
    // analysis and constant evaluation can both reach the same literal.
    void report_integer_literal_too_large(const AstNode& expression);
    // A literal's unsigned magnitude, parsed without wrapping so values above
    // INT64_MAX keep the sign information needed for C11 6.4.4.1 typing.
    struct ParsedIntegerLiteral {
        std::uint64_t magnitude = 0;
        bool overflow = false;
        bool valid = false;
    };
    [[nodiscard]] ParsedIntegerLiteral parse_integer_literal(
        std::string_view text) const;

    [[nodiscard]] TypePtr base_type_from_specifiers(const AstNode& specifiers,
                                                    bool& is_typedef, bool& is_extern,
                                                    bool& is_static);
    [[nodiscard]] TypePtr record_type(const AstNode& specifier, bool is_union);
    [[nodiscard]] TypePtr enum_type(const AstNode& specifier);
    void analyze_member_declaration(const AstNode& member, RecordInfo& record);

    void collect_declarator(const AstNode& declarator,
                            std::vector<const AstNode*>& operations, std::string& name) const;
    [[nodiscard]] TypePtr build_declarator_type(const AstNode& declarator, TypePtr base);
    // A conversion operator declares its return type by naming it after
    // `operator`; the declaration specifiers are empty (void), so replace the
    // return type with the named type. `operator T` in a class template is
    // resolved here too, while its parameter binding is active.
    [[nodiscard]] TypePtr adjust_conversion_return_type(TypePtr type,
                                                        const std::string& name);
    [[nodiscard]] TypePtr apply_declarator_operations(
        const std::vector<const AstNode*>& operations, TypePtr base);
    [[nodiscard]] TypePtr parameter_type(const AstNode& parameter);
    struct ParameterView {
        std::string name;
        TypePtr type;
        const AstNode* default_value = nullptr;
    };
    [[nodiscard]] std::vector<ParameterView> parameters_of(
        const AstNode& function_declarator);
    [[nodiscard]] std::size_t required_parameter_count(
        const std::vector<ParameterView>& parameters,
        const std::vector<const AstNode*>& defaults) const;
    [[nodiscard]] bool evaluate_argument_values(
        const std::vector<const AstNode*>& arguments,
        std::vector<ConstantValue>& values);
    [[nodiscard]] bool convert_provided_arguments(
        const std::vector<ConstantValue>& raw,
        const std::vector<ParameterView>& parameters,
        std::vector<ConstantValue>& values);
    [[nodiscard]] bool evaluate_provided_arguments(
        const std::vector<const AstNode*>& arguments,
        const std::vector<ParameterView>& parameters,
        std::vector<ConstantValue>& values);
    [[nodiscard]] bool apply_default_arguments(
        const std::vector<ParameterView>& parameters,
        const std::vector<const AstNode*>& defaults,
        std::size_t provided_count);
    void remember_free_function_defaults(
        std::string_view name, const TypePtr& type,
        const std::vector<ParameterView>& parameters);
    [[nodiscard]] std::vector<const AstNode*> free_function_defaults_for(
        std::string_view name, const TypePtr& type) const;
    [[nodiscard]] const AstNode* find_function_declarator(const AstNode& declarator) const;
    [[nodiscard]] std::string declarator_name(const AstNode& declarator) const;
    // Gives a class member's signature one parameter per pack element and rewrites
    // the arguments that forward the pack to match. See the definition for why both
    // halves are needed together.
    void expand_member_packs(
        AstNode& specifier,
        const std::unordered_map<std::string, std::size_t>& arities);

    void analyze_declaration(const AstNode& declaration);
    void analyze_function_definition(const AstNode& definition);
    // Analyses the parameters and body of a function definition in a fresh
    // scope. A record gives the body class scope, `this`, and its member
    // initializers.
    void analyze_function_body(const AstNode& definition, RecordInfo* record);
    void analyze_compound(const AstNode& compound);
    void analyze_statement(const AstNode& statement);
    void analyze_static_assert(const AstNode& assertion);
    void analyze_parameters(const AstNode& function_declarator);

    TypePtr analyze_expression(const AstNode& expression);
    // Types the atomic/target builtins that are recognized by name at the call
    // site: `__atomic_*`, `__builtin_ll/sc/fence`, and
    // `__builtin_kr32_syscall`. Returns nullopt when the callee names something
    // else, leaving the ordinary call path in charge.
    [[nodiscard]] std::optional<TypePtr> analyze_builtin_call(const AstNode& expression);
    TypePtr analyze_initializer(const AstNode& initializer, TypePtr target);
    // A best-effort type for one constructor argument from its syntax and the
    // names in scope; null when it cannot be known at declaration analysis.
    [[nodiscard]] TypePtr argument_type(const AstNode& argument);
    [[nodiscard]] bool argument_is_rvalue(const AstNode& argument);
    // Resolves a call whose callee is a member expression when the name denotes
    // more than one member overload. Returns false for a call the ordinary
    // member-expression path still owns (a data member, a lone method, or a
    // receiver the ordinary path diagnoses).
    bool analyze_member_call(const AstNode& call, const AstNode& member,
                             TypePtr& result);
    // The conversion sequence rank from `argument` to `parameter`: 0 is an exact
    // match and larger ranks are worse. Null when the argument is not implicitly
    // convertible to the parameter, which makes the candidate not viable. An
    // integer argument converts to a pointer only when it is a null pointer
    // constant, which the type alone cannot say.
    [[nodiscard]] std::optional<int> conversion_rank(TypePtr argument,
                                                     TypePtr parameter,
                                                     bool null_pointer_constant = false) const;
    // Whether `expression` is an integer constant expression with value zero.
    [[nodiscard]] bool is_null_pointer_constant(const AstNode& expression);
    // Whether `expression` names a modifiable object of an assignable type;
    // `type` is its already-resolved type. Used for assignment and ++/--.
    [[nodiscard]] bool is_modifiable_lvalue(const AstNode& expression,
                                            TypePtr type);
    // conversion_rank for a concrete expression, supplying the null-pointer-
    // constant fact when the destination is a pointer.
    [[nodiscard]] std::optional<int> implicit_conversion_rank(
        const AstNode& expression, TypePtr argument, TypePtr parameter);
    // Diagnoses each supplied argument that cannot implicitly convert to the
    // corresponding parameter type.
    void check_argument_conversions(
        const std::vector<std::unique_ptr<AstNode>>& arguments,
        const std::vector<TypePtr>& argument_types, const Type& function,
        std::string_view callee);
    // The best candidate for `argument_types`, or null when none is viable or two
    // candidates are equally good; `ambiguous` distinguishes the two.
    [[nodiscard]] const RecordMethod* rank_member_overloads(
        const std::vector<const RecordMethod*>& candidates, bool receiver_const,
        const std::vector<TypePtr>& argument_types, bool& ambiguous,
        const std::vector<bool>* null_pointer_constants = nullptr,
        const std::vector<bool>* braced_arguments = nullptr) const;
    // Ranks the overloads of `operator<op>` declared in `object`'s class chain
    // against `argument_types` and records the selection for code generation,
    // which lowers the operator expression to that exact function. `declared`
    // answers whether any class in the chain declares the operator, so a caller
    // falls back to a free function only when the record has none. Returns the
    // selected function's type, or null when none is viable or two are equally
    // good (the diagnostic is reported here).
    [[nodiscard]] TypePtr resolve_member_operator(
        const AstNode& expression, TypePtr object, std::string_view operator_name,
        const std::vector<TypePtr>& argument_types, bool& declared,
        const std::vector<bool>* null_pointer_constants = nullptr,
        const std::vector<bool>* braced_arguments = nullptr);
    // The type a type-name node resolved to while its template bindings were
    // active. A class-template instance's body is analysed then, and IR
    // generation re-analyses the node later to lower a cast, `new`, `sizeof` or
    // `typeid`; re-deriving it would resolve a parameter to the pattern's stub
    // exactly as `declarator_types_` exists to prevent for declarations.
    [[nodiscard]] TypePtr analyze_type_name(const AstNode& type_name);
    [[nodiscard]] TypePtr analyze_type_name_uncached(const AstNode& type_name);

    // A constant expression's value as the evaluator computes it. Floating
    // values carry the precision of their source type so an operation on a
    // `float` rounds the way the target's floating type does. Integer values
    // keep the evaluator's long-standing `long long` representation as a bit
    // pattern and carry their C type so integer promotions and the usual
    // arithmetic conversions can be applied; an integer result with no known
    // type (a pointer-valued cast or a constexpr body local) falls back to int.
    struct ConstantValue {
        bool is_floating = false;
        bool is_pointer = false;
        bool is_record = false;
        bool is_array = false;
        bool pointer_nonnull = false;
        std::shared_ptr<RecordConstant> record_value;
        std::shared_ptr<ArrayConstant> array_value;
        // A pointer that addresses the first element of a known constant array,
        // so `p[i]`, `*(p + i)` and array decay stay evaluable.
        std::shared_ptr<ArrayConstant> pointer_array;
        std::int64_t pointer_array_index = 0;
        // Identity of a known address constant (object, element, function or
        // string literal). Empty when non-null but not a known object.
        std::string pointer_key;
        long long integer = 0;
        double real = 0.0;
        std::uint32_t float_bits = 64;
        TypePtr integer_type;
        [[nodiscard]] bool truthy() const {
            if (is_pointer) {
                return pointer_nonnull;
            }
            if (is_array) {
                return true;
            }
            return is_floating ? real != 0.0 : integer != 0;
        }
    };
    // The fields of a constexpr class value. Defined after ConstantValue so a
    // field can itself be a record, floating value or address constant.
    struct RecordConstant {
        TypePtr type;
        std::vector<std::pair<std::string, ConstantValue>> fields;
    };
    struct ArrayConstant {
        TypePtr type;
        std::vector<ConstantValue> elements;
    };
    [[nodiscard]] bool evaluate_constant_value(const AstNode& expression,
                                               ConstantValue& value);
    [[nodiscard]] bool evaluate_initializer_value(const TypePtr& target,
                                                  const AstNode* initializer,
                                                  ConstantValue& value);
    [[nodiscard]] bool evaluate_array_initializer(const TypePtr& array_type,
                                                  const AstNode* initializer,
                                                  ConstantValue& value);
    [[nodiscard]] bool resolve_member_address(const AstNode& expression,
                                              TypePtr& result);
    [[nodiscard]] bool evaluate_record_constructor(
        const TypePtr& record_type, const std::vector<const AstNode*>& arguments,
        ConstantValue& value);
    [[nodiscard]] bool evaluate_constexpr_function(
        const AstNode& definition, const std::vector<const AstNode*>& arguments,
        ConstantValue& value);
    [[nodiscard]] bool evaluate_record_method(const AstNode& member,
                                              const AstNode& arguments,
                                              const ConstantValue& object,
                                              ConstantValue& value);
    [[nodiscard]] ConstantValue zero_constant_for(TypePtr type);
    [[nodiscard]] ConstantValue* find_record_field(ConstantValue& record,
                                                   std::string_view name);
    [[nodiscard]] ConstantValue* resolve_constant_lvalue(
        const AstNode& expression);
    [[nodiscard]] TypePtr record_type_for_name(std::string_view name);
    // Resolves a class spelling that may be a template-id (`Box<int>`) to the
    // record type, instantiating the template when needed.
    [[nodiscard]] TypePtr type_from_class_spelling(std::string_view spelling);
    [[nodiscard]] const AstNode* find_method_definition(
        const RecordInfo& record, std::string_view name, std::size_t arity,
        bool& is_constexpr) const;
    [[nodiscard]] std::vector<const AstNode*> method_definitions(
        const RecordInfo& record, std::string_view name) const;
    [[nodiscard]] std::vector<const AstNode*> method_defaults(
        const RecordInfo& record, std::string_view name,
        const std::vector<ParameterView>& parameters) const;
    [[nodiscard]] bool evaluate_constant(const AstNode& expression, long long& value);
    [[nodiscard]] bool convert_constant_value(ConstantValue& value, TypePtr target);
    [[nodiscard]] bool evaluate_constexpr_body(const AstNode& statement,
                                               ConstantValue& value);
    std::unordered_map<std::string, std::vector<const AstNode*>>
        constexpr_functions_;
    std::unordered_map<std::string, std::vector<FunctionOverload>>
        function_overloads_;
    std::unordered_map<std::string, std::vector<FunctionDefaults>>
        free_function_defaults_;
    std::unordered_map<const AstNode*, std::string> function_link_names_;
    // Out-of-line member definitions, keyed by the record they define. Inline
    // bodies live in the record's StructSpecifier; constant evaluation searches
    // both.
    std::unordered_map<const RecordInfo*, std::vector<const AstNode*>>
        out_of_line_method_definitions_;
    std::unordered_map<std::string, ConstantValue> constant_locals_;
    // Fields of the constexpr object whose constructor or method body is being
    // evaluated; unqualified member names resolve here.
    RecordConstant* active_record_ = nullptr;
    // Inside `new T[n]` the array bound may be a run-time value; lowering reads
    // the same bound from the TypeName's ArrayDeclarator.
    bool allow_runtime_array_bound_ = false;
    // The target type of an initializer/assignment/cast, so an overloaded
    // `&Class::method` can select the matching member-function pointer.
    TypePtr expected_member_address_type_;
    std::size_t constant_depth_ = 0;
    bool auto_return_active_ = false;
    TypePtr auto_return_type_;
    std::unordered_map<const AstNode*, TypePtr> expression_types_;
    // Literal nodes already diagnosed as too large, so constant evaluation
    // after an analysed expression does not report a second error.
    std::unordered_set<const AstNode*> reported_literal_overflows_;
    // The type a type-name node resolved to while its bindings were active.
    // Recorded for the same reason as `declarator_types_`: a class-template
    // instance's body is analysed with its `T` bound, and IR generation runs
    // later with the bindings gone.
    std::unordered_map<const AstNode*, TypePtr> type_name_types_;
    // The type a declaration resolved to while its bindings were active. A
    // class-template instance's body is analysed then, so re-deriving the type
    // later would resolve a parameter to the pattern's stub (ADR 0035).
    std::unordered_map<const AstNode*, TypePtr> declarator_types_;
    // The type each `typeid` operand was analysed with. IR generation runs
    // after the function's scopes are gone, so it cannot re-analyse the
    // operand and must read the recorded type.
    std::unordered_map<const AstNode*, TypePtr> typeid_operands_;
    // The target and operand types of a `dynamic_cast`, recorded for the same
    // reason. Other named casts lower from the AST directly.
    std::unordered_map<const AstNode*, TypePtr> cast_targets_;
    std::unordered_map<const AstNode*, TypePtr> cast_operands_;
    // A function template pattern: its parameter names and the definition the
    // parser recorded. The definition is also analyzed with the int
    // substitution the parser installs, so an all-int call needs no
    // instantiation. (ADR 0031)
    struct TemplateInfo {
        std::vector<std::string> parameters;
        const AstNode* definition = nullptr;
        std::string name;
        // A class template's definition is its StructSpecifier; a function
        // template's is its FunctionDefinition.
        bool is_class = false;
        // Parameters written with a type before the name (int N) stand for a
        // number, and are substituted by a literal in the instance (ADR 0033).
        std::unordered_set<std::string> value_parameters;
    };
    std::unordered_map<std::string, TemplateInfo> templates_;
    // Partial specializations, keyed by the primary's name and described by the
    // parameters they fix before their pack: `Tuple<T, Rest...>` fixes one, so it
    // matches any arity of at least one and the primary keeps arity zero. That is
    // the whole of the ordering this slice supports -- argument count, not a
    // general partial order.
    std::unordered_map<std::string, std::vector<TemplateInfo>> specializations_;
    // Template parameter bindings active while an instantiation is analyzed.
    std::unordered_map<std::string, TypePtr> template_bindings_;
    // Type parameters of the template pattern currently being analysed before
    // its instances exist, so `T::*` can be represented as a dependent member
    // pointer instead of failing the pattern pass.
    std::unordered_set<std::string> active_template_parameters_;
    // Value parameters bound while a pattern's fallback or an instance is
    // analysed, so a bound name folds to its number (ADR 0033).
    std::unordered_map<std::string, long long> template_value_bindings_;
    // A constant an expression folded to, keyed by its node: code generation
    // runs after the bindings are gone and reads the value here (ADR 0033).
    std::unordered_map<const AstNode*, long long> constant_folds_;
    // A pack's arity while its instance is analysed, so sizeof...(pack) folds
    // to the count the call supplied.
    std::unordered_map<std::string, std::size_t> template_pack_arities_;
    // Definitions created by instantiation, in the order they were created.
    std::vector<const AstNode*> instantiations_;
    // The function a call resolves to when the callee is a template name.
    std::unordered_map<const AstNode*, std::string> call_targets_;
    std::unordered_map<const AstNode*, std::string> function_address_targets_;
    // Recursion budgets for hostile ASTs. Parser limits normally stop deep
    // source first; these are defense in depth for instantiated or hand-built
    // trees, and keep Sema from overflowing the host stack.
    int expression_depth_ = 0;
    int statement_depth_ = 0;
    bool nesting_reported_ = false;
    // True while a template pattern or an instantiated template body is being
    // analysed. Substitution for some dependent types (notably T* and member
    // pointers) is still limited, so the new conversion diagnostics must not
    // reject a valid instantiation whose analysed parameter still names a stub.
    [[nodiscard]] bool in_template_context() const {
        return !active_template_parameters_.empty() ||
               !template_bindings_.empty();
    }
    // The overload each member call resolved to, keyed by the call node.
    std::unordered_map<const AstNode*, MemberCallSelection> member_call_selections_;
    std::unordered_map<const AstNode*, MemberAddressTarget> member_address_targets_;
    // Instantiated names, so a repeated call reuses one definition.
    std::unordered_set<std::string> instantiated_names_;
    // Keeps each instantiated definition alive for the lifetime of Sema.
    std::vector<std::unique_ptr<AstNode>> instantiation_storage_;
    // Instantiated class specifiers, kept alive for code generation, and the
    // (tag, arguments) to type map that makes a repeat reference reuse one.
    std::vector<const AstNode*> class_instantiations_;
    std::vector<std::unique_ptr<AstNode>> class_instantiation_storage_;
    std::unordered_map<std::string, TypePtr> class_instances_;
    // The argument list each class instance was built from, keyed by its tag. A
    // function template can name a class template in its signature
    // (`arity_of(Tup<T, Rest...>&)`), and the only place the argument types exist
    // is here: the instance's own tag is a serialized name, not a list.
    std::unordered_map<std::string, std::vector<TypePtr>> class_instance_arguments_;
    // Builds (or finds) the record for 	ag<arguments> from the class template
    // pattern, or returns null when the pattern or an argument is unusable.
    [[nodiscard]] TypePtr instantiate_class_template(
        const std::string& tag, const std::vector<std::string>& arguments);
    // Analyzes a clone of the named template with the deduced bindings and
    // returns the instantiated function's name, or empty when the callee is not
    // a template or the pattern is outside the supported subset (ADR 0031).
    [[nodiscard]] std::string instantiate_template_call(
        const AstNode& callee, const std::vector<std::string>& explicit_arguments,
        const std::vector<TypePtr>& arguments);
    // Binds a function template's parameters from an argument whose type is an
    // instance of the class template its parameter's specifier names, which is
    // what `arity_of(Tup<T, Rest...>&)` needs. The match is positional against the
    // instance's recorded argument list: the specifier's i-th `template-arg:`
    // spelling names the parameter the instance's i-th argument supplies, and a
    // trailing `Name...` takes the remainder as a pack. Returns false when the
    // shape does not apply, leaving ordinary deduction in charge.
    [[nodiscard]] bool deduce_class_template_arguments(
        const AstNode& specifier, const TypePtr& argument,
        const std::vector<std::string>& parameters,
        std::unordered_map<std::string, TypePtr>& bindings,
        std::unordered_map<std::string, std::size_t>& pack_arities) const;
    // Resolves the spelling of an explicit template argument (double) to a
    // type, or null when it is not a type this front end knows.
    [[nodiscard]] TypePtr template_argument_type(const std::string& spelling) const;
    // Replaces a pack-expansion argument (`Rest...`) with one argument per element
    // of the enclosing instance's pack, named the way instantiation binds them
    // (`Rest0`, `Rest1`). An argument list carrying no expansion is returned
    // unchanged, and a pack of arity zero expands to nothing.
    [[nodiscard]] std::vector<std::string> expand_template_arguments(
        const std::vector<std::string>& arguments) const;
    // Non-zero while a catch body is being analysed; `throw;` needs a handler.
    int handler_depth_ = 0;
    void check_dynamic_cast(const AstNode& expression, TypePtr target, TypePtr source);
    [[nodiscard]] std::optional<double> parse_float_literal(std::string_view text) const;
    [[nodiscard]] std::optional<long long> parse_character_literal(
        std::string_view text) const;
    [[nodiscard]] std::uint64_t size_of(const Type& type) const;
    [[nodiscard]] std::uint64_t align_of(const Type& type) const;
    [[nodiscard]] std::vector<std::uint64_t> member_offsets(const RecordInfo& record) const;
    [[nodiscard]] std::optional<std::uint64_t> offset_of(
        const Type& type, const std::vector<std::string>& path) const;

    void error(const SourceLocation& location, std::string message);
    void warning(const SourceLocation& location, std::string message);
    // Reports a non-public member reached from outside the declaring record
    // unless the enclosing function is one of its friends.
    void check_member_access(const SourceLocation& location, const RecordInfo& record,
                             const std::string& name, AccessLevel access);

    DiagnosticEngine& diagnostics_;
    const target::TargetProfile& profile_;
    bool cxx_mode_ = false;
    // True unless `-fno-exceptions` selected this translation unit.
    bool exceptions_enabled_ = true;
    // True unless `-fno-rtti` selected this translation unit.
    bool rtti_enabled_ = true;

    TypePtr void_type_;
    TypePtr bool_type_;
    TypePtr char_type_;
    TypePtr short_type_;
    TypePtr int_type_;
    TypePtr long_type_;
    TypePtr long_long_type_;
    TypePtr float_type_;
    TypePtr double_type_;
    TypePtr long_double_type_;
    TypePtr size_type_;
    TypePtr ptrdiff_type_;
    TypePtr intmax_type_;

    std::vector<Scope> scopes_;
    std::vector<std::weak_ptr<RecordInfo>> record_infos_;
    // Function-scoped label bookkeeping for the goto-transfer analysis. Both are
    // cleared when a function body finishes, and saved and restored around a
    // lambda body, which is its own function for label resolution.
    std::unordered_map<std::string, LabelScope> function_labels_;
    std::vector<PendingGoto> function_gotos_;
    std::uint64_t next_scope_id_ = 1;
    std::string current_function_name_;
    // The declared return type of the function body being analysed, for
    // return-statement checking. Null in contexts without a known return type
    // (for example a lambda, whose return type is deduced).
    TypePtr current_return_type_;
    // Whether the member body being analysed is `const`, so an unqualified call
    // resolves against a const `this`.
    bool current_member_is_const_ = false;
    // The class named by an out-of-line member definition (`S::get`), null in a
    // free function. It gives the body class scope and `this`, and lets the
    // access check recognize the defining class.
    RecordInfo* enclosing_record_ = nullptr;
    bool had_error_ = false;
};

}  // namespace krc::frontend
