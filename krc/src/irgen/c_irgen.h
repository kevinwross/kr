#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ir/ir.h"
#include "krc/frontend/ast.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/sema.h"
#include "krc/frontend/types.h"
#include "krc/target/target.h"

namespace krc::irgen {

class CIRGen {
public:
    // `exceptions` is false under `-fno-exceptions`: no cleanup landing pad is
    // created, so a translation unit that never throws carries no `.cpp_except`
    // section even when it has objects with destructors. `rtti` is false under
    // `-fno-rtti`: the vtable's reserved RTTI word is cleared and the class
    // typeinfo that nothing else names is not emitted.
    CIRGen(frontend::Sema& sema, const frontend::AstNode& translation_unit,
           const target::TargetProfile& profile, frontend::DiagnosticEngine& diagnostics,
           bool exceptions = true, bool rtti = true);

    [[nodiscard]] std::unique_ptr<ir::Module> generate();
    [[nodiscard]] bool had_error() const { return had_error_; }

private:
    struct LocalBinding {
        ir::Value* address = nullptr;
        ir::TypePtr type = nullptr;
        frontend::TypePtr frontend_type;
    };

    struct Expression {
        ir::Value* value = nullptr;
        ir::TypePtr type = nullptr;
        bool bit_field = false;
        bool reference_member = false;
        bool is_volatile = false;
        // The source lvalue is `_Atomic`-qualified (or is an atomic pointer's
        // pointee), so a load or store of it is an atomic IR operation.
        bool is_atomic = false;
        std::uint32_t bit_offset = 0;
        std::uint32_t bit_width = 0;
        // The value was read from a bit-field: keep its width so an immediate
        // unary or binary promotion uses the width-based bit-field promotion.
        bool bit_field_value = false;
    };

    void collect_declarations();
    void collect_function(const frontend::AstNode& specifiers,
                          const frontend::AstNode& declarator, bool definition,
                          const frontend::AstNode* body);
    void collect_global(const frontend::AstNode& specifiers,
                        const frontend::AstNode& declarator,
                        const frontend::AstNode* initializer);
    // The function a constant-address initialiser names: a function identifier,
    // `&function`, or either wrapped in a cast to the pointer type. Null when the
    // initialiser is not a compile-time function address.
    [[nodiscard]] ir::Value* constant_function_address(
        const frontend::AstNode& expression);
    // An external IR declaration for a function named by a link name Sema
    // selected (an overload's suffixed symbol in a translation unit that only
    // saw the prototype), or null when the front-end type is not a function.
    [[nodiscard]] ir::Function* declaration_for_function(
        std::string_view name, frontend::TypePtr type);
    void collect_class_methods(const frontend::AstNode& specifiers);
    void collect_out_of_line_method(const frontend::AstNode& definition);
    void record_defaults(ir::Function* function, const frontend::AstNode& declarator);
    // The trailing default-argument expressions a call to `function` must
    // supply, aligned with its explicit parameters (a method's implicit `this`
    // is excluded). A definition's declarator and the declaration defaults Sema
    // recorded on the class are merged: an out-of-line definition cannot repeat
    // the defaults its class declared.
    [[nodiscard]] std::vector<const frontend::AstNode*> call_defaults(
        ir::Function* function) const;
    // Emits the omitted trailing arguments of a direct call, evaluating each
    // default at this call site with the earlier parameters in scope, so the
    // caller passes the full parameter list the IR verifier requires.
    void append_default_arguments(ir::Function* function,
                                  std::vector<ir::Value*>& arguments);
    [[nodiscard]] ir::Function* select_constructor(
        const std::string& tag, std::size_t argument_count,
        int reference_mode = 0,
        const std::vector<const frontend::AstNode*>* arguments = nullptr) const;
    [[nodiscard]] ir::Function* select_constructor(
        const std::string& tag,
        const std::vector<const frontend::AstNode*>& arguments,
        int reference_mode = 0) const;
    // Whether two constructors of `record` with the same parameter count and
    // emitted value-category spelling would share a symbol, so the parameter
    // signature must be appended to the constructor key and symbol. The
    // declaration and out-of-line paths spell every constructor `value`; the
    // inline path uses the first parameter's value category.
    [[nodiscard]] bool constructor_needs_signature(
        const frontend::RecordInfo& record,
        const frontend::TypePtr& function_type,
        bool vary_by_reference_kind) const;
    // The record's user-declared copy constructor: one parameter that is an
    // lvalue reference to this very record. A one-argument constructor from any
    // other type is a converting constructor and is not selected here.
    [[nodiscard]] ir::Function* select_copy_constructor(
        const frontend::RecordInfo& record) const;
    // The record's user-declared assignment operator selected for an lvalue
    // (reference_mode 1), an rvalue (2), or a by-value record parameter (0). A
    // mode-0 candidate is only accepted when its parameter is this very record
    // by value, so `operator=(int)` is never called with a record argument.
    [[nodiscard]] ir::Function* select_assignment(const std::string& tag,
                                                  int reference_mode) const;
    // Whether the record declares a *deleted* assignment operator matching
    // `reference_mode`, which makes an assignment to it ill-formed.
    [[nodiscard]] bool assignment_is_deleted(const frontend::RecordInfo& record,
                                             int reference_mode) const;
    // Whether the record declares any assignment operator taking an lvalue or an
    // rvalue reference. A declaration that selects nothing is deleted, and its
    // presence stops the by-value assignment operator from being chosen instead.
    [[nodiscard]] bool record_declares_reference_assignment(
        const frontend::RecordInfo& record, bool rvalue) const;
    // Whether the record declares a move constructor (a one-parameter
    // constructor whose parameter is an rvalue reference to the record). Such a
    // declaration makes the implicitly declared copy assignment operator
    // deleted ([class.copy.assign]).
    [[nodiscard]] bool record_declares_move_constructor(
        const frontend::RecordInfo& record) const;
    // Whether the record declares a copy assignment operator for this very
    // record explicitly defaulted (`S& operator=(const S&) = default;`). Beside a
    // user-declared move constructor it is defined as deleted
    // ([class.copy.assign]), so the assignment must be diagnosed rather than
    // lowered member-wise.
    [[nodiscard]] bool record_declares_defaulted_copy_assignment(
        const frontend::RecordInfo& record) const;
    void clone_inherited_methods();
    void generate_function(const frontend::AstNode& definition,
                           ir::Function* method_function = nullptr);

    [[nodiscard]] ir::TypePtr map_type(frontend::TypePtr type);
    [[nodiscard]] ir::TypePtr map_function_type(frontend::TypePtr type);
    [[nodiscard]] ir::TypePtr map_record(const frontend::RecordInfo& record);

    void push_scope();
    void pop_scope();
    [[nodiscard]] LocalBinding* lookup_local(std::string_view name);
    // Whether `*operand` is a volatile access. The qualifier is on the declared
    // pointee type and the IR type carries none, so it is read from the binding.
    [[nodiscard]] bool dereference_is_volatile(const frontend::AstNode& operand);
    // The same question for `_Atomic`: true when `*operand` (or `operand[i]`)
    // names an atomic object, either because the declared pointee is atomic or
    // because the expression is an array/pointer with an atomic element.
    [[nodiscard]] bool dereference_is_atomic(const frontend::AstNode& operand);
    // The declared type of an expression, recovered from the bindings and
    // declarations IRGen already holds. The AST carries no types and IRGen runs
    // after Sema has dropped the scopes, so atomic-access detection asks these
    // instead of re-analysing: a call through a function pointer or a member
    // call on a call-result base needs the callee's return type.
    [[nodiscard]] frontend::TypePtr expression_frontend_type(
        const frontend::AstNode& expression);
    [[nodiscard]] frontend::TypePtr call_result_frontend_type(
        const frontend::AstNode& call);
    // The return type of a callable type: a function, a pointer to function,
    // or a reference to either.
    [[nodiscard]] frontend::TypePtr function_return_type(
        frontend::TypePtr callee_type) const;
    // The record a member access or member call is based on, resolved through
    // declared bindings, call results, casts, dereferences and `this`.
    [[nodiscard]] const frontend::RecordInfo* record_of_expression(
        const frontend::AstNode* base_node, bool arrow);
    [[nodiscard]] ir::Function* lookup_function(std::string_view name) const;
    [[nodiscard]] ir::GlobalVariable* lookup_global(std::string_view name) const;
    void declare_local(std::string name, LocalBinding binding);

    void emit_statement(const frontend::AstNode& statement);
    void emit_declaration(const frontend::AstNode& declaration);
    void emit_compound(const frontend::AstNode& compound);
    void emit_initializer(const frontend::AstNode& initializer, ir::Value* address,
                          ir::TypePtr type, bool is_volatile = false);
    // The bit offset of member `index` inside its allocation unit: the sum of
    // earlier positive-width bit-fields sharing Sema's base byte offset. A union
    // member (including a bit-field) starts at bit zero.
    [[nodiscard]] std::uint32_t bitfield_member_bit_offset(
        const frontend::RecordInfo& record, std::size_t index) const;
    // Initializes one member through its field address with the same rules as
    // aggregate initialization: a bit-field member writes only its width/bits
    // instead of storing the whole declared type over its neighbours.
    void emit_member_initializer(ir::Value* address, ir::TypePtr type,
                                 const frontend::RecordInfo& record,
                                 std::size_t index,
                                 const frontend::AstNode& initializer);
    // Whether a value of `type` has a floating-point scalar anywhere in it: the
    // scalar itself, an array element, or a record member. Such a constant
    // initializer is emitted as a target-width byte image rather than being
    // zero-filled and written by a run-time store (ADR 0072). A union's IR type
    // is a byte-coverage field, so its members are read from the record mapping
    // rather than from the IR fields.
    [[nodiscard]] bool type_holds_float(ir::TypePtr type) const;
    // The same question for a _Bool scalar, including a union member. i1 is a
    // one-byte storage type, so a constant bool aggregate is an ordinary byte
    // image (ADR 0082).
    [[nodiscard]] bool type_holds_bool(ir::TypePtr type) const;
    // Evaluates a compile-time floating-point expression through Sema's typed
    // constant evaluator: literals, integer constants converted to floating,
    // arithmetic, comparisons, conditionals, casts and target-width rounding.
    // Null when the expression is not a floating constant, which leaves the
    // initializer on the run-time path.
    [[nodiscard]] std::optional<double> evaluate_float_constant(
        const frontend::AstNode& expression);
    // Folds a scalar constant initialiser into an integer-typed object with C's
    // conversion rules: a value converted to _Bool is its truth (zero and either
    // sign of zero are false, every other value including NaN is true; C11
    // 6.3.1.2), a floating value for any other integer type truncates toward
    // zero (C11 6.3.1.4), and an integer value is reduced to the target width in
    // the target's signedness (C11 6.3.1.3). Answers false when the initializer
    // is not an arithmetic constant, which leaves the existing run-time store in
    // place.
    [[nodiscard]] bool fold_scalar_to_integer(const frontend::AstNode& expression,
                                              ir::TypePtr type,
                                              std::int64_t& value);
    // Writes `initializer` into `bytes` as the data-section image of `type` at
    // `offset`; a _Bool field or element takes one byte and its truth value
    // (ADR 0082), and an integer field or element follows C's conversion rules
    // as in fold_scalar_to_integer. A record's omitted members and an array's
    // omitted elements take their default member initializer or zero value.
    // Answers false when any part of the initializer is not a compile-time
    // constant, or when the shape is one the image builder does not cover (a
    // record with a base subobject or a constructor, or a type that names a
    // pointer), so the caller keeps the existing run-time store.
    [[nodiscard]] bool fold_constant_initializer(
        const frontend::AstNode& initializer, ir::TypePtr type,
        std::uint64_t offset, std::vector<std::uint8_t>& bytes);
    // Writes the static-storage default initialization of `type` into `bytes`:
    // zero for scalars, and default member initializers (recursively) where a
    // record declares them. Answers false when default initialization would run
    // a constructor or destructor, so the caller keeps the constructor path.
    [[nodiscard]] bool fold_default_constant(ir::TypePtr type,
                                             std::uint64_t offset,
                                             std::vector<std::uint8_t>& bytes);
    // Builds a pointer-free constant data image for a record, union or array
    // global whose initializer is an aggregate brace list (including C++ brace
    // initialization without `=`) or whose default initialization is constant
    // default member initializers. Answers false to leave the constructor or
    // run-time path in place.
    bool try_emit_record_data_image(const frontend::AstNode* initializer,
                                    ir::GlobalVariable* global,
                                    const frontend::TypePtr& frontend_type);
    // Builds a constant initializer for a global whose elements are all
    // literals or string literals, so no runtime __krc_init_globals is needed.
    bool emit_constant_global_initializer(const frontend::AstNode& initializer,
                                          ir::GlobalVariable* global);
    void emit_zero_initializer(ir::Value* address, ir::TypePtr type);
    void emit_vtable_init(ir::Value* object, ir::TypePtr type);
    // One word of a class's vtable. The member's name and signature identify the
    // virtual function, so two same-name virtual overloads get two slots and a
    // derived same-name function with a different signature cannot take the slot
    // of the base virtual it does not override. The destructor slot is the one
    // canonical entry named "~" with an empty signature: a class has one
    // destructor slot whatever its destructor is called.
    struct VirtualSlot {
        std::string name;
        bool is_const = false;
        std::string signature;
        bool operator==(const VirtualSlot&) const = default;
    };
    [[nodiscard]] std::vector<VirtualSlot> virtual_slots(
        const frontend::RecordInfo& record) const;
    [[nodiscard]] int virtual_slot(const frontend::RecordInfo& record,
                                   const VirtualSlot& slot) const;
    // The slot a call to `method` dispatches through in `record`'s vtable, or -1
    // when the selected function is not one of its virtual slots (a same-name
    // function that hides rather than overrides a base virtual is called
    // statically). `is_const_mode` is 1 or 0 when Sema chose the overload and
    // knows its constness, and -1 for a lone method whose key carries none.
    [[nodiscard]] int virtual_slot_for_method(const frontend::RecordInfo& record,
                                              ir::Function* method,
                                              std::string_view name,
                                              int is_const_mode) const;
    [[nodiscard]] bool method_is_virtual(const frontend::RecordInfo& record,
                                         std::string_view name) const;

    // Every call goes through here so that a call inside a `try` becomes an
    // invoke: the unwinder enters the landing pad instead of returning, and the
    // new normal block carries on where the call site left off.
    ir::Instruction* create_call_instruction(ir::Value* callee,
                                             std::vector<ir::Value*> arguments,
                                             ir::TypePtr result_type,
                                             const std::string& name,
                                             const ir::Function* noexcept_contract = nullptr);
    // Copy-assigns `type`'s object at `destination` from the object at `source`.
    // A user-declared assignment operator runs with the record-boundary argument
    // lowering ADR 0066 provides; otherwise the implicit assignment recurses
    // into bases, members and array elements, calling their own user assignment
    // operators. `reference_mode` is 1 for an lvalue source (copy) and 2 for an
    // rvalue source (move); a move request falls back to copy assignment. A
    // declared-but-deleted assignment operator is diagnosed at `location`.
    void emit_copy_assign(ir::Value* destination, ir::Value* source, ir::TypePtr type,
                          int reference_mode, const frontend::SourceLocation& location);
    // Emits one argument whose parameter may be a hidden-pointer aggregate
    // (ADR 0066). For such a parameter it builds the parameter object in the
    // caller's frame: an lvalue argument is copy-constructed into it exactly
    // once, and a prvalue argument is materialised there directly (the
    // guaranteed elision C++17 requires when a parameter is initialised from a
    // prvalue, so no copy constructor runs for it). The callee owns the object
    // and destroys it on exit, so no caller cleanup is registered for it.
    // Answers the ordinary expression for every other parameter, including a
    // reference-to-record parameter, which names the caller's object.
    [[nodiscard]] Expression emit_by_value_argument(
        const frontend::AstNode& node, frontend::TypePtr frontend_parameter,
        ir::TypePtr ir_parameter);
    // An aggregate larger than eight bytes (or an FP-only aggregate larger than
    // sixteen) is memory class: it travels as a pointer to the parameter object
    // (docs/abi.md, KR32 aggregate convention). A record that is non-trivial for
    // the purposes of a call is memory class whatever its size, because C++ passes
    // it by invisible reference so a copy constructor runs at the call site and a
    // destructor runs for the callee's object (ADR 0066).
    [[nodiscard]] bool is_memory_class_argument(ir::TypePtr type) const;
    // A record is non-trivial for a call when a user-declared copy or move
    // constructor, or a destructor, has to run for the parameter object. The
    // answer comes from the front end's record metadata, which every caller and
    // callee of the type shares, so a declaration and its definition cannot
    // disagree about whether the parameter is hidden or a value. Copy
    // construction recurses into bases and member subobjects; destruction
    // mirrors `ensure_member_destructor`, which is what the callee can call.
    [[nodiscard]] bool record_is_nontrivial_for_calls(
        const frontend::RecordInfo& record) const;
    [[nodiscard]] bool record_has_user_copy_constructor(
        const frontend::RecordInfo& record) const;
    [[nodiscard]] bool record_needs_destructor(const frontend::RecordInfo& record) const;
    // Whether `record` can be aggregate-initialized: no declared constructor,
    // no virtual dispatch, and every direct base is itself an aggregate.
    // A destructor does not stop aggregate initialization.
    [[nodiscard]] bool is_aggregate_record(const frontend::RecordInfo& record) const;
    // The front-end type of `callee`'s parameter `index`, or null when the callee
    // has no recorded declaration type (an external or synthesized entry).
    [[nodiscard]] frontend::TypePtr frontend_parameter_type(ir::Function* callee,
                                                            std::size_t index) const;
    // The function type of a direct or indirect callee, or null.
    [[nodiscard]] ir::TypePtr call_signature(ir::Value* callee) const;
    // The IR parameter type: a memory-class aggregate parameter becomes a
    // hidden pointer, matching what map_function_type put in the signature.
    [[nodiscard]] ir::TypePtr parameter_ir_type(ir::TypePtr mapped) const;
    // An external runtime entry point, declared on first use.
    ir::Function* ensure_runtime_function(std::string_view name, ir::TypePtr result,
                                          const std::vector<ir::TypePtr>& parameters);
    void emit_try(const frontend::AstNode& statement);
    void emit_throw(const frontend::AstNode& statement);
    // Copy-initialises a by-value catch parameter from the exception object and
    // answers its storage: the class's copy constructor when one is declared,
    // the implicit field-wise copy otherwise. A polymorphic object is sliced to
    // the handler's static type by installing that type's vptr, not by carrying
    // the thrown object's table across.
    ir::Value* emit_catch_value_copy(const frontend::RecordInfo& record,
                                     ir::TypePtr type, ir::Value* exception);
    // The landing pad of the `try` currently being lowered, or null. Set for
    // the protected body and cleared while the handler itself is emitted.
    ir::BasicBlock* current_landing_pad_ = nullptr;
    // Destructor cleanup on propagation (ADR 0027): one cleanup landing pad per
    // lexical scope that owns a destructible automatic object. The pad runs
    // that scope's destructors and continues unwinding into the enclosing pad.
    struct LocalCleanup;
    struct ScopePad {
        std::size_t mark = 0;
        ir::BasicBlock* enclosing = nullptr;
    };
    std::vector<ScopePad> scope_pads_;
    // One pad per point that can unwind, each with the cleanups active at that
    // point. A single pad per scope cannot work: it is created before the later
    // locals exist and would destroy them from a block they do not dominate.
    struct CleanupPad {
        ir::BasicBlock* block = nullptr;
        std::vector<LocalCleanup> cleanups;
        ir::BasicBlock* enclosing = nullptr;
        // How many entries of local_cleanups_ this pad and its chain cover,
        // so a later pad destroys only what the chain has not covered yet.
        std::size_t covered = 0;
    };
    std::vector<CleanupPad> cleanup_pads_;
    // A `try` body's pad chains to its catch pad, so the catch pad is the
    // enclosing pad of every body cleanup pad. The chain outside the catch pad
    // already destroys the objects that were live when the `try` was entered;
    // recording that mark here lets a body pad start from it instead of from
    // zero, which would destroy those objects early and again on the way out
    // (ADR 0027 errata). It also lets `note_scope_cleanup` leave a call that
    // unwinds with nothing of its own to clean targeted at the catch pad
    // directly rather than at an empty pad in between.
    struct CatchPadCoverage {
        ir::BasicBlock* block = nullptr;
        std::size_t covered = 0;
    };
    std::vector<CatchPadCoverage> catch_pad_coverages_;
    // Minimal implicit `noexcept` (ADR 0068): a destructor and a copy or move
    // constructor are non-throwing unless declared `noexcept(false)`, and an
    // exception that escapes a direct call to one terminates. The two sets are
    // the classified callees and the destructors among them, which must also
    // terminate when they throw during unwinding whatever they declared.
    std::unordered_set<const ir::Function*> noexcept_functions_;
    std::unordered_set<const ir::Function*> destructor_functions_;
    // Classifies one member function from its declared name, type, and
    // declarator. Called wherever a member function's IR function is created.
    void note_exception_specification(ir::Function* function,
                                      std::string_view declared_name,
                                      const frontend::RecordInfo* record,
                                      frontend::TypePtr type,
                                      const frontend::AstNode* declarator);
    // The function being generated by `generate_function`, which owns the
    // `noexcept.pad` it creates; outside it (a synthesized destructor, a global
    // constructor, a lambda body) the pad does not exist and the call stays
    // plain, as documented in ADR 0068.
    ir::Function* noexcept_pad_function_ = nullptr;
    ir::BasicBlock* noexcept_pad_ = nullptr;
    // Whether the cleanup sequence being emitted runs because the frame is
    // unwinding. A destructor that throws there terminates even when declared
    // `noexcept(false)` (ADR 0068).
    bool unwinding_cleanup_ = false;
    // The pad every non-throwing direct call in this function unwinds into.
    [[nodiscard]] ir::BasicBlock* ensure_noexcept_pad();
    // The terminating landing pad's block, emitted with the other pads.
    void emit_noexcept_pad();
    // The function an indirect call's callee value provably names, when the
    // compiler can follow it: the value may be a bitcast of a function (the IR
    // shape of a cast call like `((Hook)target)()`), or a load from a constant
    // global whose initializer is exactly one function address. A genuinely
    // dynamic value answers null.
    [[nodiscard]] const ir::Function* known_callee(ir::Value* callee) const;
    // A synthesized body (a member destructor, a default constructor, a global
    // constructor or destructor wrapper) is built while another function's
    // lowering context is live. It calls the same destructors and copy
    // constructors a written body would, so it must own a `noexcept.pad` of its
    // own for the duration of its emission: the calls terminate there instead of
    // unwinding into the function whose context happened to be current (ADR 0068
    // amendment). `begin_` saves the enclosing noexcept state and makes the
    // synthesized function the owner; `end_` emits the pad and restores it.
    void begin_synthesized_body(ir::Function* function);
    void end_synthesized_body();
    struct NoexceptBodyState {
        ir::Function* function = nullptr;
        ir::BasicBlock* pad = nullptr;
        ir::BasicBlock* landing_pad = nullptr;
        bool unwinding_cleanup = false;
    };
    std::vector<NoexceptBodyState> noexcept_body_stack_;
    // A catch handler that leaves by a new exception must end its own catch
    // (`__cxa_end_catch`, which destroys the exception object) after the
    // handler's automatic objects have been destroyed and before the new
    // exception propagates. A `throw;` rethrow must not: the same exception
    // object continues to the outer handler, which destroys it (ADR 0065
    // errata item 4). Each catch handler owns one exit pad, reached from the
    // cleanup pads of its body; the pad compares the unwinding object with the
    // handler's own (saved at entry) to tell the two exits apart.
    struct CatchExitPad {
        ir::BasicBlock* block = nullptr;
        ir::BasicBlock* enclosing = nullptr;
        // The exception object the handler caught, saved at handler entry.
        ir::Value* saved_exception = nullptr;
        // How many entries of local_cleanups_ the chain outside this pad
        // covers: the objects alive before the handler was entered. A pad whose
        // enclosing pad is this one starts from here, so the handler's exit pad
        // does not make a body pad take the enclosing scopes' objects.
        std::size_t covered = 0;
    };
    std::vector<CatchExitPad> catch_exit_pads_;
    // A by-value handler initialises its parameter by copying the thrown object
    // under a pad of its own: a copy constructor that throws there terminates
    // instead of propagating the new exception past the handler's catch (the
    // standard calls std::terminate, and every target exits with the
    // uncaught-exception status). The pad ends the old catch first, so the
    // exception object the handler had caught is still destroyed once.
    struct CatchCopyPad {
        ir::BasicBlock* block = nullptr;
        ir::BasicBlock* enclosing = nullptr;
        // The exception object the handler caught, saved at handler entry.
        ir::Value* saved_exception = nullptr;
    };
    std::vector<CatchCopyPad> catch_copy_pads_;
    // One entry per catch handler whose body is being emitted, innermost last:
    // where its parameter and locals start in local_cleanups_ and the pad its
    // unwinding continues into. A `return` inside a handler destroys those
    // locals and then ends the catch before the function returns.
    struct CatchHandler {
        std::size_t mark = 0;
        ir::BasicBlock* enclosing = nullptr;
    };
    std::vector<CatchHandler> catch_handlers_;
    // Emits every pad's landing pad, its destructors, and its resume, once the
    // function's blocks are known.
    void emit_cleanup_pads();
    // Emits each catch exit pad: end the old catch for a new exception, or
    // continue the same exception for a rethrow of it.
    void emit_catch_exit_pads(
        const std::unordered_set<const ir::BasicBlock*>& targeted);
    // Emits each by-value handler's copy pad: end the catch the handler had
    // begun and terminate with the uncaught-exception status.
    void emit_catch_copy_pads(
        const std::unordered_set<const ir::BasicBlock*>& targeted);
    // A return out of catch handlers destroys the handler's automatic objects
    // (reverse construction order) and then ends each catch, innermost first.
    void emit_return_cleanups();
    // Creates the current scope's pad on its first destructible local, so a
    // call before that point is still protected by the enclosing pad.
    void note_scope_cleanup();
    // A pad only protects calls in its own function: synthetic constructors and
    // destructors are generated while another function's state is live, so the
    // pad is ignored when it belongs to a different function.
    [[nodiscard]] ir::BasicBlock* owned_landing_pad(ir::BasicBlock* pad) const;
    // Runs a list of cleanups in the given (already reverse-declaration) order.
    void emit_cleanup_sequence(const std::vector<LocalCleanup>& cleanups);
    // Flattens a possibly nested array of records to its leaf record type and
    // total element count (zero when the array does not contain records).
    [[nodiscard]] bool flatten_record_array(ir::TypePtr type,
                                            ir::TypePtr& element,
                                            std::uint64_t& count) const;
    // Constructs every flattened element through a flat array view of `base`.
    void emit_array_constructors(ir::Value* base, ir::TypePtr type,
                                 ir::TypePtr element, std::uint64_t count,
                                 ir::Function* constructor,
                                 const std::string& name);
    // Registers `wrapper` in the per-translation-unit reverse-order static-local
    // cleanup list; emitted only where the declaration executes.
    void emit_static_cleanup_registration(ir::Function* wrapper);
    // Destroys the function's parameter objects, last-declared first. They are
    // the outermost automatic objects, so they are destroyed after every local
    // and with the caller's landing pad, never a pad in this frame: a destructor
    // that throws while they are being destroyed would otherwise unwind into a
    // copy of the same parameter list and destroy the objects twice.
    void emit_parameter_cleanups();
    // Emits the cleanups from mark to the end without consuming them: a
    // return path destroys what is live but leaves the list for the fall-through
    // path, which still reaches the scope's exit.
    void emit_cleanups_for_exit(std::size_t mark);
    // Continues unwinding from a pad: into the enclosing pad when there is one,
    // otherwise out of the frame.
    void emit_resume(ir::Value* exception);
    [[nodiscard]] Expression emit_expression(const frontend::AstNode& expression);    [[nodiscard]] Expression emit_lvalue(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_condition_expression(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_lambda(const frontend::AstNode& expression);
    void emit_cleanups();
    void emit_cleanups_to(std::size_t mark);
    void emit_copy(ir::Value* destination, ir::Value* source, ir::TypePtr type);
    // Copy-initialises the object at `destination` from the object at `source`
    // as C++ defines it: a subobject whose record declares a copy constructor
    // gets it called, and every other subobject is copied field by field. The
    // scalar leaf is a load and a store, so a trivial record stays byte-exact.
    // Used for `T b = a;` without a copy constructor and for a by-value catch
    // parameter, so the two agree.
    void emit_copy_construct(ir::Value* destination, ir::Value* source,
                             ir::TypePtr type);
    [[nodiscard]] Expression emit_integer_literal(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_string_literal(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_binary(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_unary(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_assignment(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_call(const frontend::AstNode& expression);
    // A call whose declared return type is a reference yields the referent, not
    // the address it returns: rray.at(0) == 5 compares values.
    // The address a reference-returning call answered with, so an assignment
    // through `front()` can write the element rather than a temporary.
    ir::Value* last_reference_address_ = nullptr;
    // The object a reference-returning call named is `_Atomic`-qualified, so
    // the lvalue path must use an atomic load or store for it.
    bool last_reference_atomic_ = false;
    [[nodiscard]] Expression reference_result(ir::Value* call,
                                                 ir::Function* callee,
                                                 ir::TypePtr result_type);
    [[nodiscard]] Expression emit_matrix_intrinsic(const frontend::AstNode& expression,
                                                   const ir::Function& callee,
                                                   ir::Intrinsic intrinsic);
    // Atomic lvalue operations, used both by `_Atomic` source access and by the
    // GCC `__atomic_*` / `__builtin_ll/sc/fence` builtins.
    [[nodiscard]] bool is_atomic_ir_type(ir::TypePtr type) const;
    // 8-byte integer and 8-byte floating atomic objects use the runtime hash
    // lock plus ordinary loads/stores; 1/2/4-byte integers and pointers keep the
    // LL/SC path, and a 4-byte float is bitcast to i32 and uses that path too.
    [[nodiscard]] bool atomic_uses_lock(ir::TypePtr type) const;
    [[nodiscard]] bool is_float_atomic_ir_type(ir::TypePtr type) const;
    // An aggregate atomic (a record or union) is a byte image: load, store,
    // exchange and compare-exchange lower to the runtime byte helpers under the
    // shared hash lock, and the width is the record's true object size.
    [[nodiscard]] bool is_aggregate_atomic_ir_type(ir::TypePtr type) const;
    // Calls one of the `__krc_atomic_*_bytes` runtime helpers with the given
    // object pointers (bitcast to byte pointers) and the object's size.
    [[nodiscard]] ir::Value* emit_atomic_byte_call(
        std::string_view helper, const std::vector<ir::Value*>& pointers,
        std::uint64_t size, ir::TypePtr result, std::string_view name);
    // Materialises a record value (or copies a record address) into a frame
    // slot so a byte helper can read the image.
    [[nodiscard]] ir::Value* atomic_value_address(ir::Value* value,
                                                  ir::TypePtr type,
                                                  std::string_view name);
    // Compare-exchange compares value bits only. The mask has one byte per
    // object byte with a 1 bit for every bit that belongs to the value
    // representation (whole padding bytes, bit-field padding and a union's
    // trailing alignment padding are cleared). The mask is emitted once per
    // distinct image as a read-only global and passed to the byte helper.
    [[nodiscard]] ir::GlobalVariable* atomic_compare_mask(ir::TypePtr type);
    void mark_atomic_record_bits(const frontend::RecordInfo& record,
                                 std::uint64_t bit_offset,
                                 std::uint64_t object_bits,
                                 std::vector<std::uint8_t>& mask) const;
    void mark_atomic_type_bits(const frontend::TypePtr& type,
                               std::uint64_t bit_offset,
                               std::vector<std::uint8_t>& mask) const;
    // Reinterpret a float value as its integer bit pattern through a frame slot:
    // the KR32 backend materialises a constant float to zero when it is the
    // operand of an integer BitCast, and a load can be folded to a constant.
    [[nodiscard]] ir::Value* atomic_float_bits(ir::Value* value, ir::TypePtr bits_type,
                                               std::string_view name);
    [[nodiscard]] Expression emit_atomic_load(const Expression& address,
                                               const frontend::SourceLocation& location);
    [[nodiscard]] Expression emit_atomic_store(const Expression& address, ir::Value* value,
                                               ir::TypePtr value_type,
                                               const frontend::SourceLocation& location);
    [[nodiscard]] ir::Value* emit_atomic_fetch(ir::Intrinsic intrinsic,
                                               const Expression& address, ir::Value* value,
                                               ir::TypePtr value_type,
                                               const frontend::SourceLocation& location);
    [[nodiscard]] ir::Value* emit_atomic_binary(ir::Value* left, ir::Value* right,
                                                ir::TypePtr type, std::string_view operation,
                                                const frontend::SourceLocation& location);
    // An atomic read-modify-write for an 8-byte integer or 4/8-byte floating
    // object. `operation` is the binary operator without `=`, or ignored when
    // `exchange` is set. The result is the old value, or the new value when
    // `return_new` is set (exchange always returns the old value).
    [[nodiscard]] ir::Value* emit_atomic_rmw_value(
        const Expression& address, std::string_view operation, ir::Value* rhs,
        ir::TypePtr rhs_type, bool return_new, bool exchange,
        const frontend::SourceLocation& location);
    // Compare-exchange for any supported atomic object. Handles the 8-byte and
    // floating lock/bitcast paths, including writing the observed value through
    // `expected` on failure.
    [[nodiscard]] Expression emit_atomic_compare_exchange_value(
        const Expression& address, ir::Value* expected, ir::Value* desired,
        ir::TypePtr desired_type, const frontend::SourceLocation& location);
    [[nodiscard]] ir::Value* emit_atomic_cas_update(
        const Expression& address, std::string_view operation, ir::Value* rhs,
        ir::TypePtr rhs_type, bool return_new, const frontend::SourceLocation& location);
    [[nodiscard]] ir::Value* emit_atomic_update(
        const Expression& address, std::string_view operation, ir::Value* rhs,
        ir::TypePtr rhs_type, bool return_new, const frontend::SourceLocation& location);
    [[nodiscard]] Expression emit_atomic_builtin_call(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_subscript(const frontend::AstNode& expression);
    // The begin()/end() form of a range-for over a class.
    bool emit_range_for_class(const frontend::AstNode& statement,
                              ir::Function& begin_method,
                              ir::Function& end_method,
                              const std::string& value_name,
                              bool bound_by_reference,
                              ir::TypePtr element_ir,
                              frontend::TypePtr element_type);
    // Calls a record's operator[] with an already-emitted object address, so
    // s[i] and (*this)[i] share one path.
    [[nodiscard]] Expression unary_operator_call(ir::Function* method_function,
                                              Expression self,
                                              bool as_address);
    [[nodiscard]] ir::Function* arrow_overload(const Expression& object);
    [[nodiscard]] Expression arrow_base(const frontend::AstNode& operand,
                                      ir::TypePtr& record_type);
    [[nodiscard]] ir::Function* dereference_overload(const Expression& object);
    [[nodiscard]] Expression binary_operator_call(ir::Function* method_function,
                                                 Expression self,
                                                 const frontend::AstNode& right);
    [[nodiscard]] Expression subscript_operator(ir::Function* function,
                                                 Expression self,
                                                 const frontend::AstNode& index_node,
                                                 bool as_address = false);
    // A member of a class template instance is emitted when something calls it:
    // a body nothing uses must not be able to reject the program (ADR 0039).
    std::unordered_set<ir::Function*> instance_members_;
    // Declared order, not an address-keyed map: the fixed-point loop below
    // generates every body it can reach in one pass, so this order decides the
    // order the bodies are appended to `.text`. Iterating an unordered_map of
    // `Function*` visits hash buckets in pointer order, which changes with the
    // allocator's addresses and made otherwise identical compiles emit
    // differently laid-out objects.
    std::vector<std::pair<ir::Function*, const frontend::AstNode*>> pending_bodies_;
    std::unordered_set<ir::Function*> generated_pending_;
    [[nodiscard]] bool is_referenced(ir::Function* target) const;
    // The conversion operator of a record whose return type best matches the
    // target: an exact type first, then a compatible scalar, pointer or record.
    // The operator's return type is the one recorded for the member, so an
    // instance's `operator T` is selected without knowing T's name, and a
    // multi-word target such as `long double` is not looked up by spelling.
    [[nodiscard]] ir::Function* find_conversion_method(const std::string& tag,
                                                       ir::TypePtr target) const;
    // A method by name, preferring the const overload when asked. A class that
    // declares the name once resolves either way.
    [[nodiscard]] ir::Function* find_method(const std::string& tag,
                                           const std::string& name,
                                           bool want_const) const;
    // Whether the record declares `name` at more than one parameter signature,
    // so the signature is part of the method's identity and of its symbol.
    [[nodiscard]] bool method_name_has_distinct_signatures(
        const frontend::RecordInfo& record, std::string_view name) const;
    // Whether the record declares `name` more than once, so a constness suffix
    // is part of the method key (the const-overload pair).
    [[nodiscard]] bool method_name_is_declared_twice(
        const frontend::RecordInfo& record, std::string_view name) const;
    // The method table key and emitted symbol for one member function. A name
    // with one signature keeps its historical key and symbol; a true overload
    // set gains the signature so each overload is distinct.
    [[nodiscard]] std::string method_registration_key(
        const frontend::RecordInfo& record, std::string_view name, bool is_const,
        const frontend::TypePtr& function_type) const;
    [[nodiscard]] std::string method_registration_symbol(
        const frontend::RecordInfo& record, std::string_view name, bool is_const,
        const frontend::TypePtr& function_type) const;
    // Records a method in the overload table so a member call the front end
    // resolved can find the exact function.
    void register_method_overload(const frontend::RecordInfo& record,
                                  std::string_view name, bool is_const,
                                  const frontend::TypePtr& function_type,
                                  ir::Function* function);
    // The function the front end selected for a member call, by name, constness
    // and parameter signature. Null when the call did not go through overload
    // selection or the registration does not exist.
    [[nodiscard]] ir::Function* find_method_overload(
        const std::string& tag, const std::string& name, bool is_const,
        const frontend::TypePtr& function_type) const;
    [[nodiscard]] Expression emit_member(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_member_lvalue(const frontend::AstNode& expression);
    // `object.*pointer` / `pointer->*pointer` for a data member pointer; empty
    // for a member-function pointer, which the call path handles.
    [[nodiscard]] Expression emit_member_pointer_data(
        const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_implicit_member(std::string_view name,
                                                  const frontend::SourceLocation& location);
    [[nodiscard]] Expression emit_implicit_member_lvalue(std::string_view name);
    [[nodiscard]] Expression emit_cast(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_dynamic_cast(const frontend::AstNode& expression);
    // Allocates and default-constructs a class object, then throws it. Used by
    // a reference dynamic_cast, which throws std::bad_cast when it fails.
    void throw_object(const frontend::RecordInfo& record,
                      const frontend::SourceLocation& location);
    // `typeid` yields an lvalue of the type_info record: the address of the
    // object's dynamic typeinfo for a polymorphic operand, or of the static
    // typeinfo otherwise.
    [[nodiscard]] Expression emit_typeid_reference(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_typeid(const frontend::AstNode& expression);
    [[nodiscard]] Expression emit_sizeof(const frontend::AstNode& expression);

    // The `this` object for a conversion operator applied to a record-valued
    // operand that has already been emitted. An address-valued result is reused
    // as it is, a record load keeps the address it read from (so a conversion
    // operator still acts on the original object), and any other record value
    // is materialised into a temporary. The operand is never emitted a second
    // time: re-emitting a record-returning call ran its side effects twice
    // (H-09).
    [[nodiscard]] Expression record_conversion_self(const Expression& value,
                                                    const char* temp_name);

    [[nodiscard]] ir::Value* emit_condition(const frontend::AstNode& expression);
    void emit_branch(ir::BasicBlock* target);
    // Emits a two-way branch on `condition`, or a one-way branch to `else_block` when
    // the condition is null because the expression it came from already failed. A null
    // operand is not valid IR and a back end faults on it, so the recovery belongs
    // here rather than in each back end.
    void emit_conditional_branch(ir::Value* condition, ir::BasicBlock* then_block,
                                 ir::BasicBlock* else_block);
    void emit_return(const frontend::AstNode& statement);

    [[nodiscard]] ir::Value* promote(ir::Value* value, ir::TypePtr from, ir::TypePtr to);
    // C integer promotions (6.3.1.1): a bool, char or short operand becomes int
    // when int can represent all its values, and unsigned int otherwise. An
    // already-int-or-wider integer keeps its type.
    [[nodiscard]] ir::TypePtr integer_promoted_type(ir::TypePtr type) const;
    // The usual arithmetic conversions of two integer operands after their
    // integer promotions: equal rank with mixed signedness becomes unsigned;
    // otherwise the wider (higher-rank) type wins.
    [[nodiscard]] ir::TypePtr common_integer_type(ir::TypePtr left, ir::TypePtr right) const;
    // C and C++ conversion of an integer, pointer or floating scalar to bool:
    // zero, the null pointer and either sign of zero are false; every other
    // value, including NaN, is true. Constant operands fold to an i1 literal.
    [[nodiscard]] ir::Value* convert_to_bool(ir::Value* value, ir::TypePtr from);
    // C 6.3.1.1 and C++ [conv.prom]: a bit-field promotes by its width as well
    // as its declared type. A signed field up to int width and an unsigned field
    // narrower than int promote to int; an unsigned field exactly int-wide
    // promotes to unsigned int; a wider field keeps its declared type.
    [[nodiscard]] ir::TypePtr bitfield_promoted_type(ir::TypePtr type,
                                                     std::uint32_t width) const;
    // The type an integer operand takes after the integer promotions; a value
    // read from a bit-field promotes by its width, not only its declared type.
    [[nodiscard]] ir::TypePtr promoted_operand_type(const Expression& operand) const;
    // Applies prefix or postfix ++/-- to an integer, bit-field or floating
    // lvalue; returns the old value for postfix or the updated value for
    // prefix. _Bool and bit-fields convert the incremented/decremented result
    // back like a compound assignment; floating lvalues add/subtract 1.0 in
    // their own type.
    [[nodiscard]] ir::Value* emit_increment(const Expression& address,
                                            bool increment, bool postfix);
    // Reads a bit-field from its storage unit and sign-extends a signed field
    // to the declared type.
    [[nodiscard]] ir::Value* read_bitfield(const Expression& address);
    // Writes a value already converted to the field's declared type into its
    // storage unit and returns the value the field actually holds afterwards.
    [[nodiscard]] ir::Value* write_bitfield(const Expression& address,
                                            ir::Value* value);
    // Sign-extends a `width`-bit value of `type` to the full declared type.
    // Narrow declared types sign-extend through int so the arithmetic shift
    // does not depend on sub-word shift lowering.
    [[nodiscard]] ir::Value* sign_extend_bitfield_value(ir::Value* value,
                                                        ir::TypePtr type,
                                                        std::uint32_t width);
    [[nodiscard]] ir::Value* constant_int(ir::TypePtr type, std::int64_t value);
    [[nodiscard]] ir::TypePtr type_for_integer_literal(std::string_view text,
                                                       std::int64_t value);
    [[nodiscard]] std::string decode_string(std::string_view text) const;
    [[nodiscard]] std::string declarator_name(const frontend::AstNode& declarator) const;
    [[nodiscard]] const frontend::AstNode* find_function_declarator(
        const frontend::AstNode& declarator) const;
    [[nodiscard]] std::string parameter_name(const frontend::AstNode& parameter,
                                             std::size_t index) const;
    [[nodiscard]] bool has_label(const frontend::AstNode& specifiers,
                                 std::string_view label) const;
    [[nodiscard]] ir::TypePtr size_type() const;
    [[nodiscard]] ir::TypePtr int_type() const;
    [[nodiscard]] std::uint64_t ir_size_of(ir::TypePtr type) const;
    // The alignment a field of this IR type is laid out with, which is what
    // ir_size_of pads and rounds by. Pointers ask the target's width (ADR 0037),
    // never a literal.
    [[nodiscard]] std::uint64_t ir_align_of(ir::TypePtr type) const;
    [[nodiscard]] std::uint32_t alignment_of(frontend::TypePtr type) const;
    [[nodiscard]] std::uint32_t alignment_of(const frontend::AstNode& specifiers,
                                            frontend::TypePtr type) const;

    void error(const frontend::SourceLocation& location, std::string message);

    frontend::Sema& sema_;
    const frontend::AstNode& unit_;
    const target::TargetProfile& profile_;
    frontend::DiagnosticEngine& diagnostics_;
    bool exceptions_enabled_ = true;
    bool rtti_enabled_ = true;
    std::unique_ptr<ir::Module> module_;
    std::unordered_map<std::string, ir::Function*> functions_;
    std::unordered_map<std::string, std::vector<ir::Function*>> class_constructors_;
    std::unordered_map<std::string, std::vector<ir::Function*>> class_assignments_;
    std::unordered_map<std::string, std::vector<ir::Function*>> class_incdec_;
    std::unordered_map<ir::Function*, std::vector<const frontend::AstNode*>> function_defaults_;
    std::unordered_map<ir::Function*, frontend::TypePtr> function_ast_types_;
    std::unordered_map<ir::Function*, std::string> function_source_names_;
    std::size_t lambda_counter_ = 0;
    std::size_t static_local_counter_ = 0;
    struct LambdaInfo {
        ir::TypePtr closure;
        ir::TypePtr function;
    };
    std::unordered_map<const frontend::AstNode*, LambdaInfo> lambda_metadata_;
    std::unordered_map<std::string, LambdaInfo> lambda_locals_;
    std::unordered_map<std::string, ir::GlobalVariable*> globals_;
    std::unordered_map<ir::GlobalVariable*, frontend::TypePtr>
        global_frontend_types_;
    std::unordered_set<ir::GlobalVariable*> volatile_globals_;
    struct GlobalCtorInfo {
        ir::GlobalVariable* global = nullptr;
        const frontend::RecordInfo* record = nullptr;
        std::vector<const frontend::AstNode*> arguments;
        bool default_construct = false;
        // `S copy(source);` is copy-initialisation from an lvalue of the same
        // record type, so the copy constructor runs instead of a constructor
        // selected by argument count (which cannot tell a copy initialiser from
        // a converting constructor).
        bool copy_construct = false;
        // An aggregate record with default member initializers but no selected
        // constructor still needs its explicit brace elements written at run
        // time: the default-construct path would replace them with the member
        // defaults. This names that brace initializer.
        const frontend::AstNode* aggregate_initializer = nullptr;
        // Declaration order among file-scope dynamic initialization and
        // destruction actions.
        std::uint64_t order = 0;
    };
    std::vector<GlobalCtorInfo> global_ctors_;
    struct GlobalInitInfo {
        ir::GlobalVariable* global = nullptr;
        const frontend::AstNode* expression = nullptr;
        std::uint64_t order = 0;
    };
    std::vector<GlobalInitInfo> global_initializers_;
    std::uint64_t next_global_order_ = 0;
    // A file-scope array of class records whose elements need construction or
    // destruction at run time. `default_constructor` is null when the elements
    // need no construction (zero fill, or an initializer constructs them), and
    // `destructor` is null when no element cleanup is needed.
    struct GlobalArrayInfo {
        ir::GlobalVariable* global = nullptr;
        ir::Function* default_constructor = nullptr;
        ir::Function* destructor = nullptr;
        ir::TypePtr element;
        std::uint64_t count = 0;
        std::uint64_t order = 0;
    };
    std::vector<GlobalArrayInfo> global_arrays_;
    // Block-scope static objects/arrays whose destructor is registered when
    // control first passes their declaration. The synthesized wrapper runs the
    // element destructor (or reverse array cleanup); the runtime linked list
    // invokes wrappers in reverse construction order at exit.
    struct StaticLocalCleanupInfo {
        ir::GlobalVariable* global = nullptr;
        ir::Function* destructor = nullptr;
        ir::TypePtr element;
        std::uint64_t count = 1;
        ir::Function* wrapper = nullptr;
    };
    std::vector<StaticLocalCleanupInfo> static_local_cleanups_;
    std::uint64_t static_array_dtor_counter_ = 0;
    std::uint64_t static_local_dtor_counter_ = 0;
    ir::GlobalVariable* static_cleanup_head_ = nullptr;
    std::uint64_t static_cleanup_node_counter_ = 0;
    void generate_global_constructors();
    // Read-only class metadata: _ZTS<tag> holds the name, _ZTI<tag> the
    // type_info, and _ZTV<tag> the vtable with the typeinfo address at word 0
    // so a vptr points at word 1 (RTTI at vptr - 4, virtual slot k at
    // vptr + 4*k).
    // One descriptor per scalar spelling, so 	ypeid(int) has an object to
    // refer to and compares equal to itself.
    [[nodiscard]] ir::GlobalVariable* ensure_scalar_typeinfo(std::string_view name);
    std::unordered_map<std::string, ir::GlobalVariable*> scalar_typeinfos_;
    std::uint64_t atomic_mask_counter_ = 0;
    std::unordered_map<std::string, ir::GlobalVariable*> atomic_compare_masks_;
    [[nodiscard]] ir::GlobalVariable* ensure_typeinfo(
        const frontend::RecordInfo& record);
    [[nodiscard]] ir::GlobalVariable* ensure_vtable(
        const frontend::RecordInfo& record);
    [[nodiscard]] ir::Function* vtable_slot_implementation(
        const frontend::RecordInfo& record, const VirtualSlot& slot);
    void finalize_vtables();
    // `-fno-rtti`'s code-generation half: clear the reserved RTTI word of every
    // vtable (the word stays, so the layout and the vptr offset do not move) and
    // drop the `_ZTI`/`_ZTS` globals that no `throw`/`catch` metadata names.
    void suppress_rtti_metadata();
    struct PendingVtable {
        const frontend::RecordInfo* record = nullptr;
        ir::GlobalVariable* table = nullptr;
    };
    std::vector<PendingVtable> pending_vtables_;
    std::unordered_map<const frontend::RecordInfo*, ir::GlobalVariable*>
        typeinfo_globals_;
    std::unordered_map<const frontend::RecordInfo*, ir::GlobalVariable*>
        vtable_globals_;
    ir::Function* ensure_member_destructor(
        const frontend::RecordInfo* record);
    ir::Function* ensure_default_constructor(
        const frontend::RecordInfo* record);
    std::unordered_map<const frontend::RecordInfo*, ir::Function*>
        member_destructors_;
    std::unordered_map<const frontend::RecordInfo*, ir::Function*>
        default_constructors_;
    std::unordered_map<const frontend::RecordInfo*, ir::TypePtr> record_types_;
    std::unordered_map<const ir::Type*, const frontend::RecordInfo*> ir_records_;
    // The mapping order of `ir_records_`, which is declaration order. A pass that
    // iterates the records to decide what to emit must walk this instead of the
    // pointer-keyed map: bucket order varies with the addresses the allocator
    // hands out, so two identical compiles used to clone inherited methods into
    // the module in a different order and lay out `.text` differently.
    std::vector<const frontend::RecordInfo*> record_order_;
    std::unordered_map<std::string, std::unordered_map<std::string, ir::Function*>>
        class_methods_;
    // The same methods keyed by overload identity (name, constness, parameter
    // signature), so a member call resolves to the exact overload the front end
    // selected.
    std::unordered_map<std::string, std::unordered_map<std::string, ir::Function*>>
        class_method_signatures_;
    std::unordered_map<const ir::Function*, const frontend::RecordInfo*> function_classes_;
    std::unordered_set<const ir::Function*> static_methods_;
    std::vector<std::pair<ir::Function*, const frontend::AstNode*>> method_bodies_;
    struct LocalCleanup {
        ir::Value* address = nullptr;
        ir::Function* destructor = nullptr;
        std::uint64_t count = 1;
        ir::TypePtr element;
    };
    std::vector<LocalCleanup> local_cleanups_;    std::vector<std::size_t> cleanup_marks_;
    // How many entries at the front of `local_cleanups_` are the parameter
    // objects. They exist before the body (and before the constructor's member
    // initialisers), so every exit path destroys them after the locals.
    std::size_t parameter_cleanup_count_ = 0;
    const frontend::RecordInfo* current_class_ = nullptr;
    // The immutable `this` pointer, loaded once in the entry block and reused
    // for every member lvalue.
    ir::Value* current_this_ = nullptr;
    ir::Value* current_this_byte_ = nullptr;
    bool in_static_method_ = false;
    bool in_destructor_ = false;
    bool in_constructor_ = false;
    std::vector<const frontend::AstNode*> definitions_;
    std::vector<std::unordered_map<std::string, LocalBinding>> scopes_;
    // A jump target also names the cleanup count at the loop it leaves, so a
    // break or continue destroys the objects of the scopes it exits.
    struct JumpTarget {
        ir::BasicBlock* block = nullptr;
        std::size_t mark = 0;
    };
    std::vector<JumpTarget> break_targets_;
    std::vector<JumpTarget> continue_targets_;
    std::unordered_map<std::string, ir::BasicBlock*> labels_;
    // Case and default labels of the switch whose body is being emitted. The
    // labels are collected recursively before the body, so a nested block or
    // conditional can reach its already-created target block when emitted.
    std::unordered_map<const frontend::AstNode*, ir::BasicBlock*>
        switch_label_blocks_;
    // A `goto` that leaves a scope runs that scope's destructors and ends any
    // catch handler it leaves, exactly as `return` does (ADR 0027's exit
    // machinery). The label's position in the cleanup chain is known only when
    // the label is emitted, so a forward jump branches through a block filled
    // in then; a backward jump already knows it.
    struct LabelState {
        bool emitted = false;
        // local_cleanups_.size() and catch_handlers_.size() when the label was
        // emitted: the transfer target's state.
        std::size_t mark = 0;
        std::size_t handler_depth = 0;
        // The innermost destructible object in scope at the label. A jump whose
        // cleanup list is shorter than `mark` would enter that object's scope
        // without constructing it, so the diagnostic names it.
        std::string scope_name;
    };
    std::unordered_map<const ir::BasicBlock*, LabelState> label_states_;
    struct PendingGoto {
        // The block the jump branches through, filled in when its label is
        // emitted. Its cleanups are the list as it stood at the jump.
        ir::BasicBlock* cleanup = nullptr;
        std::vector<LocalCleanup> cleanups;
        std::vector<CatchHandler> handlers;
        std::size_t mark = 0;
        ir::BasicBlock* landing_pad = nullptr;
        // The jump's own source location, for a diagnostic emitted when its
        // label turns out to be inside a scope the jump does not enter.
        frontend::SourceLocation location;
    };
    std::unordered_map<ir::BasicBlock*, std::vector<PendingGoto>>
        pending_gotos_;
    // Runs the destructors of `cleanups` above `first` and ends the catch
    // handlers `handlers` from `handler_first` on, innermost first, interleaved
    // the way a return does. A goto and a return share this.
    void emit_exit_cleanups(const std::vector<LocalCleanup>& cleanups,
                            std::size_t first,
                            const std::vector<CatchHandler>& handlers,
                            std::size_t handler_first);
    ir::Function* current_function_ = nullptr;
    ir::IRBuilder builder_;
    std::uint64_t string_counter_ = 0;
    std::uint64_t record_counter_ = 0;
    bool had_error_ = false;
};

}  // namespace krc::irgen
