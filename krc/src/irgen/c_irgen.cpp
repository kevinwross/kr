#include "irgen/c_irgen.h"

#include <algorithm>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "irgen/c_irgen_internal.h"

namespace krc::irgen {

namespace {

// The name a goto diagnostic uses for the scope a jump fails to enter. The
// recorded name is the destructor's debug spelling (`S::~S`), which is the
// class the skipped object belongs to; the fallback keeps a synthesized helper
// from producing an empty scope name.
std::string skipped_scope_name(const std::string& recorded) {
    if (recorded.empty()) {
        return "a nested scope";
    }
    return "'" + recorded + "'";
}

// The spelling of a classified destructor, for the same diagnostic.
std::string destructor_scope_name(const ir::Function& destructor) {
    return destructor.debug_name.empty() ? destructor.name : destructor.debug_name;
}

// A union's IR type is one byte-coverage field, so its member types are only in
// the frontend record. These ask the source type whether an object can hold a
// bool or floating scalar anywhere inside it; a pointer member does not recurse
// into the pointee, so a recursive record terminates.
bool frontend_type_holds_bool(const frontend::TypePtr& type) {
    if (!type) {
        return false;
    }
    switch (type->kind) {
    case frontend::TypeKind::Bool:
        return true;
    case frontend::TypeKind::Array:
        return frontend_type_holds_bool(type->element);
    case frontend::TypeKind::Record: {
        if (!type->record) {
            return false;
        }
        for (const auto& member : type->record->members) {
            if (frontend_type_holds_bool(member.type)) {
                return true;
            }
        }
        return false;
    }
    default:
        return false;
    }
}

bool frontend_type_holds_float(const frontend::TypePtr& type) {
    if (!type) {
        return false;
    }
    switch (type->kind) {
    case frontend::TypeKind::Float:
    case frontend::TypeKind::Double:
    case frontend::TypeKind::LongDouble:
        return true;
    case frontend::TypeKind::Array:
        return frontend_type_holds_float(type->element);
    case frontend::TypeKind::Record: {
        if (!type->record) {
            return false;
        }
        for (const auto& member : type->record->members) {
            if (frontend_type_holds_float(member.type)) {
                return true;
            }
        }
        return false;
    }
    default:
        return false;
    }
}

// True when an object of this type names a pointer anywhere in it. A byte
// image carries no relocation, so the verifier rejects a data-array image whose
// type holds a pointer; such an object keeps the run-time initialisation path
// (or the address-array form, where the caller emits relocated words).
bool type_contains_pointer(const ir::TypePtr& type) {
    if (!type) {
        return false;
    }
    switch (type->kind) {
    case ir::TypeKind::Pointer:
        return true;
    case ir::TypeKind::Array:
        return type_contains_pointer(type->element);
    case ir::TypeKind::Struct:
    case ir::TypeKind::Union:
        for (const auto& field : type->fields) {
            if (type_contains_pointer(field)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

// The frontend-aware pointer check for a constant data image. A record with
// bit-fields may have a byte-coverage IR type whose fields hide its members,
// and a union's coverage field hides every member, so asking the mapped IR
// type alone would miss a pointer inside. References need a relocation too.
bool frontend_type_contains_pointer(const frontend::TypePtr& type) {
    if (!type) {
        return false;
    }
    if (type->is_reference || type->is_rvalue_reference) {
        return true;
    }
    switch (type->kind) {
    case frontend::TypeKind::Pointer:
        return true;
    case frontend::TypeKind::Array:
        return frontend_type_contains_pointer(type->element);
    case frontend::TypeKind::Record: {
        if (!type->record) {
            return false;
        }
        if (type->record->base &&
            frontend_type_contains_pointer(type->record->base)) {
            return true;
        }
        for (const auto& member : type->record->members) {
            if (frontend_type_contains_pointer(member.type)) {
                return true;
            }
        }
        return false;
    }
    default:
        return false;
    }
}

}  // namespace

void CIRGen::generate_function(const frontend::AstNode& definition,
                               ir::Function* method_function) {
    if (definition.children.size() < 3) {
        return;
    }
    const auto* declarator = definition.children[1].get();
    const auto* body = definition.children[2].get();
    if (!declarator || !body) {
        return;
    }
    const auto name = declarator_name(*declarator);
    ir::Function* function = method_function;
    if (!function) {
        const auto mapped_link_name = sema_.function_link_name(definition);
        const auto lookup_name =
            mapped_link_name.empty() ? name : mapped_link_name;
        const auto found = functions_.find(lookup_name);
        if (found == functions_.end()) {
            return;
        }
        function = found->second;
    }
    function->declaration = false;
    // The definition's own line is front-end knowledge; the backends cannot
    // recover it from the first statement, which is a later line. A synthesized
    // body has no location and leaves the field empty (ADR 0061).
    if (definition.location.valid()) {
        const auto location =
            diagnostics_.source_manager().line_column(definition.location);
        function->definition.file =
            diagnostics_.source_manager().recorded_file_name(definition.location);
        function->definition.line = location.line;
        function->definition.column = location.column;
    }
    if (!function->blocks.empty()) {
        error(definition.location, "function '" + name + "' already has a body");
        return;
    }

    const auto previous_class = current_class_;
    const auto previous_destructor = in_destructor_;
    const auto previous_constructor = in_constructor_;
    const auto previous_static_method = in_static_method_;
    const auto previous_this = current_this_;
    const auto previous_this_byte = current_this_byte_;
    current_this_ = nullptr;
    current_this_byte_ = nullptr;
    const auto class_found = function_classes_.find(function);
    current_class_ = class_found == function_classes_.end() ? nullptr : class_found->second;
    in_static_method_ = static_methods_.contains(function);
    in_destructor_ =
        function->name.starts_with("~") || function->name.ends_with("_dtor");
    const bool emitting_constructor =
        function->name.find("_ctor_") != std::string::npos;
    in_constructor_ = emitting_constructor;
    current_function_ = function;
    auto* entry = function->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(entry);
    // The builder keeps the previous function's last debug location. Reset it
    // to this function's definition before parameter stores and implicit
    // member/base initializer calls are emitted: they belong to this
    // constructor's entry, not to whatever inline body was generated last. The
    // observed bug was Game::Game's member initializers attributed to
    // weapons.hpp:13 (the previous inline destructor).
    builder_.set_debug_location(function->definition);
    scopes_.clear();
    push_scope();
    local_cleanups_.clear();
    cleanup_marks_.clear();
    scope_pads_.clear();
    cleanup_pads_.clear();
    catch_pad_coverages_.clear();
    catch_exit_pads_.clear();
    catch_copy_pads_.clear();
    catch_handlers_.clear();
    current_landing_pad_ = nullptr;
    // `noexcept.pad` belongs to the function being generated: a synthesized
    // destructor or constructor built while this body is lowered must not route
    // its calls into a block of this function (ADR 0068).
    noexcept_pad_function_ = function;
    noexcept_pad_ = nullptr;
    unwinding_cleanup_ = false;

    frontend::TypePtr frontend_function_type;
    // A template instance's body is generated from the pattern's AST, so the
    // declaration type on that AST is the pattern's and may not describe the
    // instance. The type recorded when the instance was created is authoritative
    // when it exists (audit A2: without it a hidden-pointer aggregate parameter
    // is mistaken for a plain pointer and the verifier rejects the store).
    const auto recorded_type = function_ast_types_.find(function);
    if (recorded_type != function_ast_types_.end() && recorded_type->second) {
        frontend_function_type = recorded_type->second;
    } else if (definition.children.size() > 1 && definition.children[0] &&
               definition.children[1]) {
        frontend_function_type =
            sema_.declaration_type(*definition.children[0], definition.children[1].get());
    }

    for (std::size_t index = 0; index < function->parameters.size(); ++index) {
        const auto& parameter = function->parameters[index];
        frontend::TypePtr parameter_type;
        if (frontend_function_type &&
            frontend_function_type->kind == frontend::TypeKind::Function) {
            const auto frontend_index = current_class_ ? index - 1 : index;
            if (!current_class_ || index > 0) {
                if (frontend_index < frontend_function_type->parameters.size()) {
                    parameter_type = frontend_function_type->parameters[frontend_index];
                }
            }
        }
        // A memory-class aggregate arrives as a pointer to the parameter object
        // the caller built and copy-initialised (ADR 0066). The callee owns that
        // object for its whole body and destroys it at exit, so it is used in
        // place: another copy here would run no constructor for a second object
        // and would split the caller's copy-construction from the destruction
        // that must balance it.
        const bool indirect =
            parameter_type && parameter_type->kind == frontend::TypeKind::Record &&
            parameter->type && parameter->type->kind == ir::TypeKind::Pointer &&
            parameter->type->element;
        auto* storage_type = indirect ? parameter->type->element : parameter->type;
        ir::Value* address = nullptr;
        if (indirect) {
            address = parameter.get();
            // The debugger reads a variable at a frame offset and cannot follow a
            // hidden pointer, so spill the address to a compiler-private frame slot
            // the KDBG bridge records as an indirect variable (ADR 0067). The slot
            // is volatile so no optimisation removes a store no IR load reads: it
            // is the debugger's home for the parameter, not a value the program
            // uses. No copy of the record is made.
            auto* debug_home =
                builder_.create_alloca(parameter->type, 0, parameter->name + ".indirect");
            debug_home->is_volatile = true;
            builder_.create_store(parameter.get(), debug_home);
        } else {
            address = builder_.create_alloca(storage_type, 0, parameter->name + ".addr");
            builder_.create_store(parameter.get(), address);
        }
        declare_local(parameter->name,
                      LocalBinding{address, storage_type, parameter_type});
        // The parameter object's destructor is the callee's exit cleanup. It is
        // destroyed after every local, in reverse parameter order, on the normal
        // path and while unwinding (ADR 0066).
        if (indirect && parameter_type->record) {
            if (auto* destructor = ensure_member_destructor(parameter_type->record.get())) {
                local_cleanups_.push_back({address, destructor, 1, nullptr});
            }
        }
    }
    parameter_cleanup_count_ = local_cleanups_.size();
    // Parameters exist before the body, so a throw anywhere in it must run their
    // destructors. The pad is the function's outermost cleanup chain: every body
    // pad resumes into it, and its own destructor calls unwind out of the frame
    // to the caller rather than into a copy of the same list.
    if (parameter_cleanup_count_ > 0 && profile_.has_eh && exceptions_enabled_) {
        CleanupPad pad;
        pad.block = current_function_->add_block("parameter.cleanup.pad");
        pad.enclosing = nullptr;
        for (std::size_t index = parameter_cleanup_count_; index > 0; --index) {
            pad.cleanups.push_back(local_cleanups_[index - 1]);
        }
        pad.covered = parameter_cleanup_count_;
        current_landing_pad_ = pad.block;
        cleanup_pads_.push_back(std::move(pad));
    }
    if (current_class_) {
        if (auto* self = lookup_local("this");
            self && self->type && self->type->kind == ir::TypeKind::Pointer) {
            current_this_ = builder_.create_load(self->type, self->address, false, 0,
                                                 "this.value");
            if (current_this_) {
                auto* byte_type = module_->types().int_type(8, false);
                current_this_byte_ = builder_.create(
                    ir::Opcode::BitCast, module_->types().pointer_type(byte_type),
                    {current_this_}, "this.byte.value");
            }
        }
    }

    std::unordered_set<std::string> explicit_member_initializers;
    if (definition.children.size() > 3 && definition.children[3] &&
        definition.children[3]->kind ==
            frontend::AstKind::MemberInitializerList) {
        for (const auto& initializer : definition.children[3]->children) {
            if (initializer) {
                explicit_member_initializers.insert(initializer->text);
            }
        }
    }
    if (emitting_constructor && current_class_) {
        if (current_class_->base &&
            current_class_->base->kind == frontend::TypeKind::Record &&
            current_class_->base->record &&
            !explicit_member_initializers.contains(
                current_class_->base->record->tag)) {
            auto* base_constructor = select_constructor(
                current_class_->base->record->tag, 0);
            auto* self = lookup_local("this");
            if (base_constructor && self && self->type &&
                self->type->kind == ir::TypeKind::Pointer) {
                auto* self_value = builder_.create_load(
                    self->type, self->address, false, 0, "ctor.base.this");
                if (self_value->type !=
                    base_constructor->type->parameters[0]) {
                    self_value = builder_.create(
                        ir::Opcode::BitCast,
                        base_constructor->type->parameters[0],
                        {self_value}, "ctor.base.cast");
                }
                create_call_instruction(base_constructor, {self_value},
                                     nullptr, "ctor.base.default");
            }
        }
        for (std::size_t member_index = 0;
             member_index < current_class_->members.size(); ++member_index) {
            const auto& member = current_class_->members[member_index];
            if (explicit_member_initializers.contains(member.name)) {
                continue;
            }
            if (member.default_initializer &&
                !member.default_initializer->children.empty() &&
                member.default_initializer->children.front()) {
                auto address = emit_implicit_member_lvalue(member.name);
                if (!address.value || !address.type) {
                    continue;
                }
                emit_member_initializer(
                    address.value, address.type, *current_class_,
                    member_index,
                    *member.default_initializer->children.front());
                continue;
            }
            // Only a class-type member needs a constructor call here. Emitting
            // its address for a scalar member first left a dead `load this` in
            // the constructor for every int, bool and array field.
            if (!member.type || member.type->kind != frontend::TypeKind::Record ||
                !member.type->record) {
                continue;
            }
            auto address = emit_implicit_member_lvalue(member.name);
            if (!address.value || !address.type ||
                address.type->kind != ir::TypeKind::Struct) {
                continue;
            }
            const auto record = ir_records_.find(address.type);
            if (record == ir_records_.end() || !record->second) {
                continue;
            }
            auto* constructor = select_constructor(record->second->tag, 0);
            if (!constructor) {
                constructor = ensure_default_constructor(record->second);
            }
            if (!constructor) {
                continue;
            }
            auto* self = address.value;
            if (self->type != constructor->type->parameters[0]) {
                self = builder_.create(
                    ir::Opcode::BitCast,
                    constructor->type->parameters[0], {self},
                    "ctor.member.this");
            }
            create_call_instruction(constructor, {self}, nullptr,
                                 "ctor.member.default");
        }
    }

    if (definition.children.size() > 3 && definition.children[3] &&
        definition.children[3]->kind == frontend::AstKind::MemberInitializerList) {
        for (const auto& initializer : definition.children[3]->children) {
            if (!initializer || initializer->text.empty()) {
                continue;
            }
            bool delegated = false;
            for (auto* record = current_class_; record != nullptr;
                 record = record->base && record->base->record
                              ? record->base->record.get()
                              : nullptr) {
                if (record->tag != initializer->text) {
                    continue;
                }
                const frontend::AstNode* delegated_arguments =
                    initializer->children.empty() || !initializer->children.front()
                        ? nullptr
                        : initializer->children.front().get();
                static const std::vector<std::unique_ptr<frontend::AstNode>>
                    no_arguments;
                const auto& argument_nodes =
                    delegated_arguments ? delegated_arguments->children : no_arguments;
                std::vector<const frontend::AstNode*> constructor_arguments;
                for (const auto& argument : argument_nodes) {
                    constructor_arguments.push_back(argument.get());
                }
                auto* constructor =
                    select_constructor(record->tag, constructor_arguments);
                auto* self = lookup_local("this");
                if (constructor && self) {
                    auto* self_value =
                        builder_.create_load(self->type, self->address, false, 0,
                                             "delegate.this");
                    if (self_value->type != constructor->type->parameters[0]) {
                        self_value = builder_.create(
                            ir::Opcode::BitCast, constructor->type->parameters[0],
                            {self_value}, "delegate.cast");
                    }
                    std::vector<ir::Value*> arguments{self_value};
                    for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                        if (!argument_nodes[index]) {
                            continue;
                        }
                        auto argument = emit_by_value_argument(
                            *argument_nodes[index],
                            frontend_parameter_type(constructor, index),
                            index + 1 < constructor->type->parameters.size()
                                ? constructor->type->parameters[index + 1]
                                : nullptr);
                        if (!argument.value) {
                            break;
                        }
                        const auto parameter_index = index + 1;
                        if (parameter_index < constructor->type->parameters.size()) {
                            argument.value = promote(
                                argument.value, argument.type,
                                constructor->type->parameters[parameter_index]);
                        }
                        arguments.push_back(argument.value);
                    }
                    create_call_instruction(constructor, std::move(arguments), nullptr,
                                         "delegate.ctor");
                } else {
                    error(initializer->location,
                          "delegating constructor '" + initializer->text +
                              "' has no matching constructor");
                }
                delegated = true;
                break;
            }
            if (delegated) {
                continue;
            }
            auto address = emit_implicit_member_lvalue(initializer->text);
            if (!address.value || !address.type) {
                error(initializer->location,
                      "unknown member initializer '" + initializer->text + "'");
                continue;
            }
            const frontend::AstNode* argument_list =
                initializer->children.empty() || !initializer->children.front()
                    ? nullptr
                    : initializer->children.front().get();
            static const std::vector<std::unique_ptr<frontend::AstNode>>
                empty_arguments;
            const auto& argument_nodes =
                argument_list ? argument_list->children : empty_arguments;
            if (address.type->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(address.type);
                // C++17 guarantees the elision of a member-initialiser's prvalue:
                // `outer() : inner(Inner(5))` initialises `inner` directly with
                // `Inner(5)`'s constructor, so no temporary is materialised and no
                // copy or move constructor runs. The argument list of the prvalue's
                // own constructor is lowered against the member's address, exactly
                // as a local `Inner inner(5)` declaration constructs in place.
                if (record != ir_records_.end() && record->second &&
                    argument_nodes.size() == 1 && argument_nodes.front() &&
                    argument_nodes.front()->kind ==
                        frontend::AstKind::CallExpression) {
                    const auto& construction = *argument_nodes.front();
                    const frontend::AstNode* construction_arguments = nullptr;
                    if (construction.children.size() > 1 &&
                        construction.children.front() &&
                        construction.children.front()->kind ==
                            frontend::AstKind::Identifier &&
                        construction.children[1] &&
                        construction.children[1]->kind ==
                            frontend::AstKind::ExpressionStatement) {
                        const auto constructed = sema_.type_of_name(
                            *construction.children.front());
                        if (constructed &&
                            constructed->kind == frontend::TypeKind::Record &&
                            constructed->record.get() == record->second) {
                            construction_arguments =
                                construction.children[1].get();
                        }
                    }
                    if (construction_arguments) {
                        const auto& inner_arguments =
                            construction_arguments->children;
                        std::vector<const frontend::AstNode*> inner_argument_ptrs;
                        for (const auto& argument : inner_arguments) {
                            inner_argument_ptrs.push_back(argument.get());
                        }
                        ir::Function* constructor = select_constructor(
                            record->second->tag, inner_argument_ptrs, 0);
                        // The same empty-record guard the prvalue path uses: a
                        // declaration-only constructor on a member-less class has
                        // no body to call (ADR 0032).
                        if (constructor && constructor->declaration &&
                            record->second->members.empty()) {
                            constructor = nullptr;
                        }
                        if (constructor) {
                            std::vector<ir::Value*> arguments{address.value};
                            bool complete = true;
                            for (std::size_t index = 0;
                                 index < inner_arguments.size(); ++index) {
                                if (!inner_arguments[index]) {
                                    continue;
                                }
                                auto argument = emit_by_value_argument(
                                    *inner_arguments[index],
                                    frontend_parameter_type(constructor, index),
                                    index + 1 < constructor->type->parameters.size()
                                        ? constructor->type->parameters[index + 1]
                                        : nullptr);
                                if (!argument.value) {
                                    complete = false;
                                    break;
                                }
                                if (index + 1 < constructor->type->parameters.size()) {
                                    argument.value = promote(
                                        argument.value, argument.type,
                                        constructor->type->parameters[index + 1]);
                                }
                                arguments.push_back(argument.value);
                            }
                            if (complete) {
                                create_call_instruction(constructor,
                                                        std::move(arguments), nullptr,
                                                        "member.ctor");
                                continue;
                            }
                        } else if (inner_arguments.empty()) {
                            // A class with no declared constructor is still
                            // constructible; zero-initialising it is what the
                            // prvalue would have produced, without a temporary.
                            emit_zero_initializer(address.value, address.type);
                            continue;
                        }
                    }
                }
                // `member(expression)` where the expression names an object of
                // the member's own record type copy- or move-initialises the
                // member from that object; it is not a one-argument converting
                // constructor. Passing the record to a selected constructor's
                // scalar parameter was the `call argument type mismatch` the IR
                // verifier reported for `Outer(const Outer& o) : inner(o.inner)`.
                // The front end does not analyse a member-initialiser's
                // arguments, so the shape is measured by lowering the argument
                // to an address once and reading its IR type, never by asking
                // Sema to analyse an expression outside its scope.
                const auto unwrap_source = [&](const frontend::AstNode& node) {
                    const frontend::AstNode* source_node = &node;
                    if (is_move_call(*source_node)) {
                        const auto& move_arguments =
                            source_node->children[1]->children;
                        if (!move_arguments.empty() && move_arguments.front()) {
                            source_node = move_arguments.front().get();
                        }
                    } else if (source_node->kind ==
                                   frontend::AstKind::CastExpression &&
                               source_node->children.size() > 1 &&
                               source_node->children.front() &&
                               source_node->children[1]) {
                        const auto cast_type = sema_.type_from_type_name(
                            *source_node->children.front());
                        if (cast_type && cast_type->is_reference) {
                            source_node = source_node->children[1].get();
                        }
                    }
                    return source_node;
                };
                Expression probed;
                bool probed_same_record = false;
                // C++17 also elides a prvalue that a call returns into the
                // member it initialises: `inner(make_inner())` initialises
                // `inner` with the object the call returns, so no copy
                // constructor runs. The call is lowered once and its returned
                // record is written into the member's storage; the probe below
                // would instead materialise the record into a temporary and
                // then copy-construct the member from it.
                if (record != ir_records_.end() && record->second &&
                    argument_nodes.size() == 1 && argument_nodes.front() &&
                    argument_nodes.front()->kind ==
                        frontend::AstKind::CallExpression &&
                    !is_move_call(*argument_nodes.front())) {
                    auto call = emit_expression(*argument_nodes.front());
                    if (!call.value || !call.type ||
                        call.type->kind == ir::TypeKind::Void ||
                        call.type->kind == ir::TypeKind::Function) {
                        continue;
                    }
                    if (call.type->kind == ir::TypeKind::Struct) {
                        const auto returned = ir_records_.find(call.type);
                        const bool same_record =
                            returned != ir_records_.end()
                                ? returned->second != nullptr &&
                                      returned->second->tag ==
                                          record->second->tag
                                : ir::same_type(call.type, address.type);
                        if (same_record) {
                            builder_.create_store(call.value, address.value);
                            continue;
                        }
                    }
                    // The call is not the member's record; keep its one
                    // evaluation for the conversion paths below by probing it
                    // through storage, exactly as an lvalue probe would.
                    if (call.type->kind == ir::TypeKind::Pointer &&
                        call.type->element) {
                        // A reference-returning call names its referent.
                        probed = {call.value, call.type->element};
                    } else {
                        auto* storage = builder_.create_alloca(
                            call.type, 0, "member.call.value");
                        builder_.create_store(call.value, storage);
                        probed = {storage, call.type};
                    }
                }
                if (!probed.value && record != ir_records_.end() &&
                    record->second && argument_nodes.size() == 1 &&
                    argument_nodes.front()) {
                    const frontend::AstNode* source_node =
                        unwrap_source(*argument_nodes.front());
                    const auto kind = source_node->kind;
                    const bool addressable =
                        kind == frontend::AstKind::Identifier ||
                        kind == frontend::AstKind::MemberExpression ||
                        kind == frontend::AstKind::SubscriptExpression ||
                        kind == frontend::AstKind::CallExpression ||
                        (kind == frontend::AstKind::UnaryExpression &&
                         source_node->text == "*");
                    if (addressable) {
                        probed = emit_lvalue(*source_node);
                        if (probed.value && probed.type) {
                            const auto probed_record =
                                ir_records_.find(probed.type);
                            // Two distinct records can have identical layouts,
                            // so the tag is the identity when both are known; the
                            // structural test is the fallback for a record
                            // outside the table.
                            probed_same_record =
                                probed.type->kind == ir::TypeKind::Struct &&
                                (probed_record != ir_records_.end()
                                     ? probed_record->second != nullptr &&
                                           probed_record->second->tag ==
                                               record->second->tag
                                     : ir::same_type(probed.type,
                                                     address.type));
                        }
                        if (probed_same_record) {
                            emit_copy_construct(address.value, probed.value,
                                                address.type);
                            continue;
                        }
                    }
                }
                ir::Function* constructor = nullptr;
                int reference_mode = 0;
                if (record != ir_records_.end() && record->second &&
                    argument_nodes.size() == 1 && argument_nodes.front() &&
                    is_move_call(*argument_nodes.front())) {
                    // The argument's value category selects the move
                    // constructor with the same rule an ordinary `T x(move(y))`
                    // uses; a copy is the default.
                    reference_mode = 2;
                }
                if (record != ir_records_.end() && record->second) {
                    std::vector<const frontend::AstNode*> constructor_arguments;
                    for (const auto& argument : argument_nodes) {
                        constructor_arguments.push_back(argument.get());
                    }
                    constructor = select_constructor(
                        record->second->tag, constructor_arguments,
                        reference_mode);
                    if (!constructor) {
                        constructor = select_constructor(
                            record->second->tag, constructor_arguments, 0);
                    }
                }
                if (!constructor) {
                    emit_zero_initializer(address.value, address.type);
                    continue;
                }
                std::vector<ir::Value*> arguments{address.value};
                for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                    if (!argument_nodes[index]) {
                        continue;
                    }
                    const auto declared_parameter =
                        frontend_parameter_type(constructor, index);
                    const bool reference_parameter =
                        declared_parameter && declared_parameter->is_reference;
                    const auto* parameter =
                        index + 1 < constructor->type->parameters.size()
                            ? constructor->type->parameters[index + 1]
                            : nullptr;
                    Expression argument;
                    if (index == 0 && probed.value && probed.type) {
                        // The argument was already lowered to an address to
                        // measure its type; reuse that one evaluation.
                        if (reference_parameter) {
                            argument = probed;
                        } else if (parameter &&
                                   parameter->kind == ir::TypeKind::Pointer &&
                                   parameter->element &&
                                   (parameter->element->kind ==
                                        ir::TypeKind::Struct ||
                                    parameter->element->kind ==
                                        ir::TypeKind::Union)) {
                            // A hidden-pointer record parameter gets a
                            // caller-built parameter object (ADR 0066).
                            auto* parameter_object = builder_.create_alloca(
                                probed.type, 0, "member.argument");
                            emit_copy_construct(parameter_object, probed.value,
                                                probed.type);
                            argument.value = parameter_object;
                            argument.type = parameter_object->type;
                        } else {
                            argument.value = builder_.create_load(
                                probed.type, probed.value, false, 0,
                                "member.argument.load");
                            argument.type = probed.type;
                        }
                    } else if (reference_parameter) {
                        // A reference parameter names the argument object, so it
                        // binds the source's address through a `std::move` or a
                        // `static_cast<T&&>` wrapper, exactly as the
                        // variable-declaration path does.
                        argument = emit_lvalue(
                            *unwrap_source(*argument_nodes[index]));
                    } else {
                        argument = emit_by_value_argument(
                            *argument_nodes[index], declared_parameter,
                            index + 1 < constructor->type->parameters.size()
                                ? constructor->type->parameters[index + 1]
                                : nullptr);
                    }
                    if (!argument.value) {
                        break;
                    }
                    const auto parameter_index = index + 1;
                    if (parameter_index < constructor->type->parameters.size()) {
                        argument.value = promote(
                            argument.value, argument.type,
                            constructor->type->parameters[parameter_index]);
                    }
                    arguments.push_back(argument.value);
                }
                create_call_instruction(constructor, std::move(arguments), nullptr,
                                     "member.ctor");
                continue;
            }
            if (argument_nodes.empty() || !argument_nodes.front()) {
                if (address.bit_field) {
                    static_cast<void>(write_bitfield(
                        address, module_->constant_int(address.type, 0)));
                } else {
                    emit_zero_initializer(address.value, address.type);
                }
                continue;
            }
            const frontend::RecordMember* member_info = nullptr;
            if (current_class_) {
                for (const auto& member : current_class_->members) {
                    if (member.name == initializer->text) {
                        member_info = &member;
                        break;
                    }
                }
            }
            if (member_info && member_info->type &&
                member_info->type->is_reference) {
                auto reference = emit_lvalue(*argument_nodes.front());
                if (!reference.value) {
                    continue;
                }
                auto* stored = reference.value;
                if (stored->type != address.type) {
                    stored = builder_.create(ir::Opcode::BitCast, address.type,
                                             {stored}, "member.reference");
                }
                builder_.create_store(stored, address.value);
                continue;
            }
            auto value = emit_expression(*argument_nodes.front());
            if (!value.value) {
                continue;
            }
            auto* converted = promote(value.value, value.type, address.type);
            if (address.bit_field) {
                static_cast<void>(write_bitfield(address, converted));
            } else {
                builder_.create_store(converted, address.value);
            }
        }
    }

    labels_.clear();
    label_states_.clear();
    pending_gotos_.clear();
    std::function<void(const frontend::AstNode&)> collect_labels =
        [&](const frontend::AstNode& node) {
        if (node.kind == frontend::AstKind::LabelStatement &&
            !node.text.empty()) {
            if (labels_.contains(node.text)) {
                error(node.location,
                      "duplicate label '" + node.text + "'");
            } else {
                labels_[node.text] =
                    function->add_block("label." + node.text);
            }
        }
        for (const auto& child : node.children) {
            if (child) {
                collect_labels(*child);
            }
        }
    };
    collect_labels(*body);

    emit_statement(*body);
    // A label is always emitted even when the code before it is unreachable, so
    // no forward jump should still be waiting. Terminating one anyway keeps the
    // IR valid rather than leaving a block with no terminator if that ever
    // changes.
    for (auto& [target, jumps] : pending_gotos_) {
        for (auto& jump : jumps) {
            if (!jump.cleanup) {
                continue;
            }
            builder_.set_insert_point(jump.cleanup);
            current_landing_pad_ = owned_landing_pad(jump.landing_pad);
            emit_branch(target);
        }
    }
    pending_gotos_.clear();
    if (!builder_.insert_block()->terminated()) {
        emit_cleanups();
        if (function->type && function->type->return_type &&
            !ir::is_void(function->type->return_type)) {
            auto* return_value =
                module_->constant_undef(function->type->return_type);
            builder_.create_ret(return_value);
        } else {
            builder_.create_ret(nullptr);
        }
    }

    // Every pad is emitted now that the body's blocks exist; a pad's cleanups
    // are the objects that existed at the point it was created.
    emit_cleanup_pads();

    pop_scope();
    scopes_.clear();
    current_function_ = nullptr;
    current_class_ = previous_class;
    in_destructor_ = previous_destructor;
    in_constructor_ = previous_constructor;
    in_static_method_ = previous_static_method;
    current_this_ = previous_this;
    current_this_byte_ = previous_this_byte;
}

void CIRGen::emit_statement(const frontend::AstNode& statement) {
    if (statement.location.valid()) {
        const auto line = diagnostics_.source_manager().line_column(statement.location);
        ir::DebugLocation location;
        location.file =
            diagnostics_.source_manager().recorded_file_name(statement.location);
        location.line = line.line;
        location.column = line.column;
        builder_.set_debug_location(std::move(location));
    }
    switch (statement.kind) {
    case frontend::AstKind::CompoundStatement:
        emit_compound(statement);
        break;
    case frontend::AstKind::ThrowStatement:
        emit_throw(statement);
        break;
    case frontend::AstKind::TryStatement:
        emit_try(statement);
        break;
    case frontend::AstKind::Declaration:
        emit_declaration(statement);
        break;
    case frontend::AstKind::ExpressionStatement:
        if (!statement.children.empty() && statement.children.front()) {
            static_cast<void>(emit_expression(*statement.children.front()));
        }
        break;
    case frontend::AstKind::ReturnStatement:
        emit_return(statement);
        break;
    case frontend::AstKind::IfStatement: {
        if (statement.children.size() < 2 || !statement.children[0] ||
            !statement.children[1]) {
            error(statement.location, "malformed if statement");
            return;
        }
        if (std::find(statement.labels.begin(), statement.labels.end(), "constexpr") !=
            statement.labels.end()) {
            bool condition = false;
            if (sema_.evaluate_constant_condition(*statement.children[0], condition)) {
                const auto branch = condition ? 1u : 2u;
                auto* end_block = current_function_->add_block("if.constexpr.end");
                if (branch < statement.children.size() && statement.children[branch]) {
                    emit_statement(*statement.children[branch]);
                }
                if (!builder_.insert_block()->terminated()) {
                    emit_branch(end_block);
                }
                builder_.set_insert_point(end_block);
                return;
            }
        }
        // A statement reached only because it contains a case/goto label can
        // appear after a terminator. Give its prologue an unreachable block of
        // its own: the label's block is still entered directly by the dispatch,
        // and the condition no longer tries to append to a terminated block.
        if (builder_.insert_block() && builder_.insert_block()->terminated()) {
            builder_.set_insert_point(
                current_function_->add_block("if.dead"));
        }
        auto* condition = emit_condition(*statement.children[0]);
        auto* then_block = current_function_->add_block("if.then");
        auto* else_block = current_function_->add_block("if.else");
        auto* end_block = current_function_->add_block("if.end");
        emit_conditional_branch(condition, then_block, else_block);

        builder_.set_insert_point(then_block);
        emit_statement(*statement.children[1]);
        emit_branch(end_block);

        builder_.set_insert_point(else_block);
        if (statement.children.size() > 2 && statement.children[2]) {
            emit_statement(*statement.children[2]);
        }
        emit_branch(end_block);

        builder_.set_insert_point(end_block);
        break;
    }
    case frontend::AstKind::WhileStatement: {
        if (statement.children.size() < 2 || !statement.children[0] ||
            !statement.children[1]) {
            error(statement.location, "malformed while statement");
            return;
        }
        auto* condition_block = current_function_->add_block("while.cond");
        auto* body_block = current_function_->add_block("while.body");
        auto* end_block = current_function_->add_block("while.end");
        emit_branch(condition_block);
        builder_.set_insert_point(condition_block);
        auto* condition = emit_condition(*statement.children[0]);
        emit_conditional_branch(condition, body_block, end_block);
        builder_.set_insert_point(body_block);
        break_targets_.push_back({end_block, local_cleanups_.size()});
        continue_targets_.push_back({condition_block, local_cleanups_.size()});
        emit_statement(*statement.children[1]);
        break_targets_.pop_back();
        continue_targets_.pop_back();
        emit_branch(condition_block);
        builder_.set_insert_point(end_block);
        break;
    }
    case frontend::AstKind::DoStatement: {
        if (statement.children.size() < 2) {
            error(statement.location, "malformed do statement");
            return;
        }
        auto* body_block = current_function_->add_block("do.body");
        auto* condition_block = current_function_->add_block("do.cond");
        auto* end_block = current_function_->add_block("do.end");
        emit_branch(body_block);
        builder_.set_insert_point(body_block);
        break_targets_.push_back({end_block, local_cleanups_.size()});
        continue_targets_.push_back({condition_block, local_cleanups_.size()});
        emit_statement(*statement.children[0]);
        break_targets_.pop_back();
        continue_targets_.pop_back();
        emit_branch(condition_block);
        builder_.set_insert_point(condition_block);
        auto* condition = emit_condition(*statement.children[1]);
        emit_conditional_branch(condition, body_block, end_block);
        builder_.set_insert_point(end_block);
        break;
    }
    case frontend::AstKind::RangeForStatement: {
        if (statement.children.size() < 4 || !statement.children[2] ||
            !statement.children[3]) {
            error(statement.location, "malformed range-for statement");
            return;
        }
        if (builder_.insert_block() && builder_.insert_block()->terminated()) {
            builder_.set_insert_point(
                current_function_->add_block("range.dead"));
        }
        push_scope();
        const auto element_type =
            sema_.declaration_type(*statement.children[0], statement.children[1].get());
        const bool bound_by_reference =
            element_type && element_type->is_reference;
        const auto element_ir = map_type(
            bound_by_reference ? element_type->element : element_type);
        std::uint64_t count = 0;
        Expression range;
        if (statement.children[2]->kind == frontend::AstKind::InitializerList) {
            count = statement.children[2]->children.size();
            if (count > 0 && element_ir) {
                auto* storage = builder_.create_alloca(
                    module_->types().array_type(element_ir, count), 0, "range.list");
                for (std::size_t index = 0; index < count; ++index) {
                    const auto& element = statement.children[2]->children[index];
                    if (!element) {
                        continue;
                    }
                    auto* zero = module_->constant_int(int_type(), 0);
                    auto* slot_index = module_->constant_int(
                        int_type(), static_cast<std::int64_t>(index));
                    auto* slot = builder_.create_gep(
                        module_->types().array_type(element_ir, count), storage,
                        {zero, slot_index}, false, "range.slot");
                    slot->type = module_->types().pointer_type(element_ir);
                    emit_initializer(*element, slot, element_ir);
                }
                auto* zero = module_->constant_int(int_type(), 0);
                auto* first = builder_.create_gep(
                    module_->types().array_type(element_ir, count), storage,
                    {zero, zero}, false, "range.first");
                first->type = module_->types().pointer_type(element_ir);
                range = {first, module_->types().pointer_type(element_ir)};
            }
        } else {
            range = emit_expression(*statement.children[2]);
            if (statement.children[2]->kind == frontend::AstKind::Identifier) {
                if (auto* local = lookup_local(statement.children[2]->text)) {
                    if (local->type && local->type->kind == ir::TypeKind::Array) {
                        count = local->type->count;
                    }
                }
            }
        }
        const auto value_name = declarator_name(*statement.children[1]);
        // A class with begin() and end() is iterated through them: the two
        // calls give a cursor and a limit, and the loop advances the cursor.
        if (statement.children[2]->kind == frontend::AstKind::Identifier) {
            if (auto* local = lookup_local(statement.children[2]->text)) {
                if (local->frontend_type &&
                    local->frontend_type->kind == frontend::TypeKind::Record &&
                    local->frontend_type->record) {
                    const auto methods =
                        class_methods_.find(local->frontend_type->record->tag);
                    if (methods != class_methods_.end()) {
                        const auto begin_method = methods->second.find("begin");
                        const auto end_method = methods->second.find("end");
                        if (begin_method != methods->second.end() &&
                            end_method != methods->second.end() &&
                            begin_method->second->type->return_type &&
                            begin_method->second->type->return_type->kind ==
                                ir::TypeKind::Pointer) {
                            if (emit_range_for_class(statement, *begin_method->second,
                                                     *end_method->second, value_name,
                                                     bound_by_reference, element_ir,
                                                     element_type)) {
                                pop_scope();
                                break;
                            }
                        }
                    }
                }
            }
        }
        if (!range.value || count == 0) {
            error(statement.location, "range-for requires a bounded array");
            pop_scope();
            return;
        }
        auto* value_address = builder_.create_alloca(
            bound_by_reference ? module_->types().pointer_type(element_ir)
                               : element_ir,
            0, value_name + ".range");
        declare_local(
            value_name,
            LocalBinding{value_address,
                         bound_by_reference
                             ? module_->types().pointer_type(element_ir)
                             : element_ir,
                         element_type});
        auto* index = builder_.create_alloca(int_type(), 0, "range.index");
        builder_.create_store(module_->constant_int(int_type(), 0), index);

        auto* condition_block = current_function_->add_block("range.cond");
        auto* body_block = current_function_->add_block("range.body");
        auto* increment_block = current_function_->add_block("range.inc");
        auto* end_block = current_function_->add_block("range.end");
        emit_branch(condition_block);
        builder_.set_insert_point(condition_block);
        auto* index_value = builder_.create_load(int_type(), index, false, 0, "range.i");
        auto* limit = module_->constant_int(int_type(), static_cast<std::int64_t>(count));
        auto* condition =
            builder_.create_icmp(ir::ICmpPredicate::Ult, index_value, limit, "range.cmp");
        emit_conditional_branch(condition, body_block, end_block);

        builder_.set_insert_point(body_block);
        auto* element = builder_.create_gep(element_ir, range.value, {index_value}, false,
                                            "range.element");
        element->type = module_->types().pointer_type(element_ir);
        if (bound_by_reference) {
            builder_.create_store(element, value_address);
        } else {
            auto* loaded =
                builder_.create_load(element_ir, element, false, 0, "range.load");
            builder_.create_store(loaded, value_address);
        }
        break_targets_.push_back({end_block, local_cleanups_.size()});
        continue_targets_.push_back({increment_block, local_cleanups_.size()});
        emit_statement(*statement.children[3]);
        break_targets_.pop_back();
        continue_targets_.pop_back();
        emit_branch(increment_block);

        builder_.set_insert_point(increment_block);
        auto* current = builder_.create_load(int_type(), index, false, 0, "range.old");
        auto* next = builder_.create_add(current, module_->constant_int(int_type(), 1),
                                         "range.next");
        builder_.create_store(next, index);
        emit_branch(condition_block);
        builder_.set_insert_point(end_block);
        pop_scope();
        break;
    }
    case frontend::AstKind::ForStatement: {
        if (statement.children.size() < 4) {
            error(statement.location, "malformed for statement");
            return;
        }
        if (builder_.insert_block() && builder_.insert_block()->terminated()) {
            builder_.set_insert_point(
                current_function_->add_block("for.dead"));
        }
        push_scope();
        if (statement.children[0]) {
            if (statement.children[0]->kind == frontend::AstKind::Declaration) {
                emit_declaration(*statement.children[0]);
            } else {
                static_cast<void>(emit_expression(*statement.children[0]));
            }
        }
        auto* condition_block = current_function_->add_block("for.cond");
        auto* body_block = current_function_->add_block("for.body");
        auto* increment_block = current_function_->add_block("for.inc");
        auto* end_block = current_function_->add_block("for.end");
        emit_branch(condition_block);
        builder_.set_insert_point(condition_block);
        if (statement.children[1]) {
            auto* condition = emit_condition(*statement.children[1]);
            emit_conditional_branch(condition, body_block, end_block);
        } else {
            builder_.create_br(body_block);
        }
        builder_.set_insert_point(body_block);
        break_targets_.push_back({end_block, local_cleanups_.size()});
        continue_targets_.push_back({increment_block, local_cleanups_.size()});
        emit_statement(*statement.children[3]);
        break_targets_.pop_back();
        continue_targets_.pop_back();
        emit_branch(increment_block);
        builder_.set_insert_point(increment_block);
        if (statement.children[2]) {
            static_cast<void>(emit_expression(*statement.children[2]));
        }
        emit_branch(condition_block);
        builder_.set_insert_point(end_block);
        pop_scope();
        break;
    }
    case frontend::AstKind::BreakStatement:
        if (break_targets_.empty()) {
            error(statement.location, "break outside a loop");
        } else {
            emit_cleanups_for_exit(break_targets_.back().mark);
            emit_branch(break_targets_.back().block);
        }
        break;
    case frontend::AstKind::ContinueStatement:
        if (continue_targets_.empty()) {
            error(statement.location, "continue outside a loop");
        } else {
            emit_cleanups_for_exit(continue_targets_.back().mark);
            emit_branch(continue_targets_.back().block);
        }
        break;
    case frontend::AstKind::NullStatement:
        break;
    case frontend::AstKind::StaticAssertDeclaration:
        break;
    case frontend::AstKind::SwitchStatement: {
        if (statement.children.size() < 2 || !statement.children[0] ||
            !statement.children[1]) {
            error(statement.location, "malformed switch statement");
            break;
        }
        if (builder_.insert_block() && builder_.insert_block()->terminated()) {
            builder_.set_insert_point(
                current_function_->add_block("switch.dead"));
        }
        auto condition = emit_expression(*statement.children[0]);
        if (condition.value && condition.type &&
            condition.type->kind == ir::TypeKind::Struct &&
            statement.children[0]->kind ==
                frontend::AstKind::CallExpression) {
            auto* storage = builder_.create_alloca(condition.type, 0,
                                                       "switch.temp");
            builder_.create_store(condition.value, storage);
            const auto record = ir_records_.find(condition.type);
            if (record != ir_records_.end() && record->second) {
                if (auto* method = find_conversion_method(record->second->tag,
                                                          int_type())) {
                    auto* self = storage;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self}, "switch.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self}, method->type->return_type,
                        "switch.conversion");
                    condition.value = call;
                    condition.type = method->type->return_type;
                }
            }
        }
        if (!condition.value || !ir::is_integer(condition.type)) {
            error(statement.location, "switch condition must be an integer");
            break;
        }
        const auto* body = statement.children[1].get();
        if (!body ||
            body->kind != frontend::AstKind::CompoundStatement) {
            error(statement.location, "switch body must be a block");
            break;
        }
        auto* end_block = current_function_->add_block("switch.end");
        // Collect case/default labels anywhere in the switch body except inside
        // a nested switch, which owns its own labels. A label nested in a block,
        // conditional or loop is still a label of this switch.
        std::vector<const frontend::AstNode*> labels;
        std::function<void(const frontend::AstNode&)> collect_labels =
            [&](const frontend::AstNode& node) {
            if (node.kind == frontend::AstKind::SwitchStatement) {
                return;
            }
            if (node.kind == frontend::AstKind::CaseStatement ||
                node.kind == frontend::AstKind::DefaultStatement) {
                labels.push_back(&node);
            }
            for (const auto& child : node.children) {
                if (child) {
                    collect_labels(*child);
                }
            }
        };
        collect_labels(*body);
        std::vector<std::pair<const frontend::AstNode*, ir::BasicBlock*>>
            case_entries;
        ir::BasicBlock* default_block = end_block;
        bool saw_default = false;
        for (const auto* node : labels) {
            if (node->kind == frontend::AstKind::CaseStatement) {
                auto* block = current_function_->add_block("switch.case");
                switch_label_blocks_[node] = block;
                case_entries.emplace_back(node, block);
            } else if (node->kind == frontend::AstKind::DefaultStatement) {
                if (saw_default) {
                    error(node->location,
                          "multiple default labels in one switch");
                }
                saw_default = true;
                default_block =
                    current_function_->add_block("switch.default");
                switch_label_blocks_[node] = default_block;
                case_entries.emplace_back(node, default_block);
            }
        }
        std::vector<std::pair<ir::ConstantInt*, ir::BasicBlock*>>
            switch_cases;
        std::vector<long long> case_values;
        for (const auto& [node, block] : case_entries) {
            if (node->kind != frontend::AstKind::CaseStatement ||
                node->children.empty() || !node->children.front()) {
                continue;
            }
            long long value = 0;
            if (!sema_.evaluate_constant_expression(
                    *node->children.front(), value)) {
                error(node->location,
                      "case label is not an integer constant");
                continue;
            }
            if (std::find(case_values.begin(), case_values.end(), value) !=
                case_values.end()) {
                error(node->location, "duplicate case value");
                continue;
            }
            case_values.push_back(value);
            switch_cases.push_back(
                {module_->constant_int(condition.type, value), block});
        }
        for (const auto& [value, block] : switch_cases) {
            auto* comparison = builder_.create_icmp(
                ir::ICmpPredicate::Eq, condition.value, value,
                "switch.compare");
            auto* next = current_function_->add_block("switch.check");
            emit_conditional_branch(comparison, block, next);
            builder_.set_insert_point(next);
        }
        emit_branch(default_block);
        break_targets_.push_back({end_block, local_cleanups_.size()});
        // The body is an ordinary compound statement once its labels are known:
        // emit_compound keeps unreachable statements out while still entering
        // any nested statement that carries a case/default label.
        emit_statement(*body);
        if (!builder_.insert_block()->terminated()) {
            emit_branch(end_block);
        }
        builder_.set_insert_point(end_block);
        break_targets_.pop_back();
        for (const auto* node : labels) {
            switch_label_blocks_.erase(node);
        }
        break;
    }
    case frontend::AstKind::GotoStatement: {
        const auto found = labels_.find(statement.text);
        if (found == labels_.end()) {
            error(statement.location,
                  "goto to undefined label '" + statement.text + "'");
            break;
        }
        if (!builder_.insert_block() || builder_.insert_block()->terminated()) {
            break;
        }
        auto* target = found->second;
        const auto known = label_states_.find(target);
        if (known != label_states_.end() && known->second.emitted) {
            // A backward jump knows where the label stands: run the destructors
            // and end the catches of every scope it leaves, then branch.
            // A jump that would land inside a scope it never entered cannot be
            // modelled here: the label's cleanups and catch handlers are not
            // live at the jump, so their objects were never constructed and
            // their catches were never begun. Diagnose it rather than emit a
            // transfer that leaves unconstructed objects to be destroyed.
            if (known->second.mark > local_cleanups_.size()) {
                error(statement.location,
                      "goto to label '" + statement.text + "' enters the scope of " +
                          skipped_scope_name(known->second.scope_name) +
                          " that the jump does not execute");
            } else if (known->second.handler_depth > catch_handlers_.size()) {
                error(statement.location,
                      "goto to label '" + statement.text +
                          "' jumps into a catch handler");
            }
            emit_exit_cleanups(local_cleanups_, known->second.mark,
                               catch_handlers_, known->second.handler_depth);
            emit_branch(target);
            break;
        }
        // A forward jump's target mark is only known when the label is emitted,
        // so the jump branches through a block filled in then.
        PendingGoto pending;
        pending.cleanup = current_function_->add_block("goto.cleanup");
        pending.cleanups = local_cleanups_;
        pending.handlers = catch_handlers_;
        pending.mark = local_cleanups_.size();
        pending.landing_pad = current_landing_pad_;
        pending.location = statement.location;
        auto* cleanup_block = pending.cleanup;
        pending_gotos_[target].push_back(std::move(pending));
        emit_branch(cleanup_block);
        break;
    }
    case frontend::AstKind::LabelStatement: {
        const auto found = labels_.find(statement.text);
        if (found == labels_.end()) {
            break;
        }
        auto* target = found->second;
        if (builder_.insert_block() != target &&
            !builder_.insert_block()->terminated()) {
            emit_branch(target);
        }
        builder_.set_insert_point(target);
        // Record where the label stands in the cleanup chain, then fill in every
        // forward jump that waited for it: the cleanups above this mark are the
        // ones the jump leaves, and the handlers beyond this depth are the
        // catches it ends.
        auto& state = label_states_[target];
        state.emitted = true;
        state.mark = local_cleanups_.size();
        state.handler_depth = catch_handlers_.size();
        // The innermost object in scope at the label names the scope a jump
        // that skipped it would enter. It is recorded here because the entries
        // are popped when the enclosing scope ends.
        state.scope_name.clear();
        if (!local_cleanups_.empty() &&
            local_cleanups_.back().destructor != nullptr) {
            state.scope_name =
                destructor_scope_name(*local_cleanups_.back().destructor);
        }
        const auto pending = pending_gotos_.find(target);
        if (pending != pending_gotos_.end()) {
            const auto jumps = std::move(pending->second);
            pending_gotos_.erase(pending);
            for (const auto& jump : jumps) {
                // A forward jump that does not carry the label's live cleanups
                // enters a scope whose objects it never constructed; a forward
                // jump into the label's catch handler never began that catch.
                // Both transfers are diagnosed rather than emitted.
                if (state.mark > jump.mark) {
                    error(jump.location,
                          "goto to label '" + statement.text +
                              "' enters the scope of " +
                              skipped_scope_name(state.scope_name) +
                              " that the jump does not execute");
                } else if (state.handler_depth > jump.handlers.size()) {
                    error(jump.location,
                          "goto to label '" + statement.text +
                              "' jumps into a catch handler");
                }
                auto* previous_block = builder_.insert_block();
                const auto previous_pad = current_landing_pad_;
                builder_.set_insert_point(jump.cleanup);
                current_landing_pad_ = owned_landing_pad(jump.landing_pad);
                emit_exit_cleanups(jump.cleanups, state.mark, jump.handlers,
                                   state.handler_depth);
                emit_branch(target);
                builder_.set_insert_point(previous_block);
                current_landing_pad_ = previous_pad;
            }
        }
        for (const auto& child : statement.children) {
            if (child) {
                emit_statement(*child);
            }
        }
        break;
    }
    case frontend::AstKind::CaseStatement:
    case frontend::AstKind::DefaultStatement: {
        const auto found = switch_label_blocks_.find(&statement);
        if (found == switch_label_blocks_.end()) {
            error(statement.location,
                  "case or default label is not inside a switch");
            break;
        }
        if (builder_.insert_block() &&
            !builder_.insert_block()->terminated()) {
            emit_branch(found->second);
        }
        builder_.set_insert_point(found->second);
        const frontend::AstNode* inner = nullptr;
        if (statement.kind == frontend::AstKind::CaseStatement) {
            if (statement.children.size() > 1 && statement.children[1]) {
                inner = statement.children[1].get();
            }
        } else if (!statement.children.empty() &&
                   statement.children.front()) {
            inner = statement.children.front().get();
        }
        if (inner) {
            emit_statement(*inner);
        }
        break;
    }
    default:
        error(statement.location,
              "unsupported statement in IRGen: " +
                  std::string(frontend::ast_kind_name(statement.kind)));
        break;
    }
}

void CIRGen::emit_copy(ir::Value* destination, ir::Value* source, ir::TypePtr type) {
    if (!destination || !source || !type) {
        return;
    }
    if (type->kind == ir::TypeKind::Struct) {
        for (std::size_t index = 0; index < type->fields.size(); ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* member_index =
                module_->constant_int(int_type(), static_cast<std::int64_t>(index));
            auto* destination_member =
                builder_.create_gep(type, destination, {zero, member_index}, false,
                                    "copy.dst");
            destination_member->type = module_->types().pointer_type(type->fields[index]);
            auto* source_member =
                builder_.create_gep(type, source, {zero, member_index}, false, "copy.src");
            source_member->type = module_->types().pointer_type(type->fields[index]);
            emit_copy(destination_member, source_member, type->fields[index]);
        }
        return;
    }
    if (type->kind == ir::TypeKind::Array) {
        for (std::size_t index = 0; index < type->count; ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* member_index =
                module_->constant_int(int_type(), static_cast<std::int64_t>(index));
            auto* destination_member =
                builder_.create_gep(type, destination, {zero, member_index}, false,
                                    "copy.dst");
            destination_member->type = module_->types().pointer_type(type->element);
            auto* source_member =
                builder_.create_gep(type, source, {zero, member_index}, false, "copy.src");
            source_member->type = module_->types().pointer_type(type->element);
            emit_copy(destination_member, source_member, type->element);
        }
        return;
    }
    auto* value = builder_.create_load(type, source, false, 0, "copy.load");
    builder_.create_store(value, destination);
}

void CIRGen::emit_copy_assign(ir::Value* destination, ir::Value* source,
                              ir::TypePtr type, int reference_mode,
                              const frontend::SourceLocation& location) {
    if (!destination || !source || !type) {
        return;
    }
    if (type->kind == ir::TypeKind::Array) {
        for (std::uint64_t index = 0; index < type->count; ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* element_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index));
            auto* destination_element = builder_.create_gep(
                type, destination, {zero, element_index}, false, "assign.dst");
            destination_element->type =
                module_->types().pointer_type(type->element);
            auto* source_element = builder_.create_gep(
                type, source, {zero, element_index}, false, "assign.src");
            source_element->type =
                module_->types().pointer_type(type->element);
            emit_copy_assign(destination_element, source_element, type->element,
                             reference_mode, location);
        }
        return;
    }
    if (type->kind == ir::TypeKind::Struct) {
        const auto found = ir_records_.find(type);
        const frontend::RecordInfo* record =
            found == ir_records_.end() ? nullptr : found->second;
        if (record) {
            // A user-declared assignment operator runs for this object. An
            // rvalue source prefers the move assignment and falls back to the
            // copy assignment, which an rvalue can bind to; a by-value parameter
            // takes a caller-built parameter object through the ADR 0066
            // boundary. A declared reference assignment that selects nothing is
            // deleted and must not be stepped over in favour of a by-value
            // operator or the implicit copy.
            const bool copy_declared =
                record_declares_reference_assignment(*record, false);
            const bool move_declared =
                record_declares_reference_assignment(*record, true);
            ir::Function* method = nullptr;
            if (reference_mode == 2) {
                method = select_assignment(record->tag, 2);
                if (!method && !move_declared) {
                    method = select_assignment(record->tag, 1);
                }
            } else {
                method = select_assignment(record->tag, 1);
            }
            if (!method && !copy_declared && !move_declared) {
                method = select_assignment(record->tag, 0);
            }
            if (method && method->type && method->type->parameters.size() > 1) {
                auto* self = destination;
                if (self->type != method->type->parameters[0]) {
                    self = builder_.create(ir::Opcode::BitCast,
                                           method->type->parameters[0], {self},
                                           "assign.this");
                }
                ir::Value* argument = nullptr;
                const auto declared = frontend_parameter_type(method, 0);
                const bool reference_parameter =
                    declared && declared->is_reference;
                if (reference_parameter) {
                    argument = source;
                    if (argument->type != method->type->parameters[1]) {
                        argument = builder_.create(
                            ir::Opcode::BitCast, method->type->parameters[1],
                            {argument}, "assign.source");
                    }
                } else {
                    const bool hidden_pointer =
                        method->type->parameters[1]->kind ==
                            ir::TypeKind::Pointer &&
                        method->type->parameters[1]->element &&
                        (method->type->parameters[1]->element->kind ==
                             ir::TypeKind::Struct ||
                         method->type->parameters[1]->element->kind ==
                             ir::TypeKind::Union);
                    if (hidden_pointer) {
                        // The caller builds the parameter object and
                        // copy-constructs it from the source, so a nested user
                        // copy constructor runs exactly once; the callee owns and
                        // destroys the parameter object (ADR 0066).
                        auto* parameter_object = builder_.create_alloca(
                            type, 0, "assign.parameter");
                        emit_copy_construct(parameter_object, source, type);
                        argument = parameter_object;
                        if (argument->type != method->type->parameters[1]) {
                            argument = builder_.create(
                                ir::Opcode::BitCast,
                                method->type->parameters[1], {argument},
                                "assign.parameter.pointer");
                        }
                    } else {
                        argument = builder_.create_load(
                            type, source, false, 0, "assign.value");
                    }
                }
                create_call_instruction(method, {self, argument}, nullptr,
                                        "assign.copy");
                return;
            }
            // Nothing was selected. A declared-but-deleted assignment is
            // diagnosed; a declaration IRGen never collected (a class defined
            // inside a function is not collected here) falls back to the
            // implicit member-wise assignment instead of being called deleted.
            //
            // A copy assignment explicitly defaulted on its first declaration is
            // defined as deleted when the class declares a move constructor or a
            // move assignment ([class.copy.assign]); it must not be stepped over
            // for the member-wise lowering. An rvalue selects a declared move
            // assignment first, so the rule only decides an rvalue that has no
            // move assignment to select.
            if ((record_declares_move_constructor(*record) || move_declared) &&
                record_declares_defaulted_copy_assignment(*record) &&
                (reference_mode != 2 || !move_declared)) {
                error(location, "call to implicitly deleted assignment operator '" +
                                    record->tag + "::operator='");
                return;
            }
            const bool copy_deleted = assignment_is_deleted(*record, 1);
            const bool move_deleted = assignment_is_deleted(*record, 2);
            const bool by_value_deleted = assignment_is_deleted(*record, 0);
            const bool deleted =
                by_value_deleted ||
                (reference_mode == 2 ? (move_deleted || (!move_declared && copy_deleted))
                                     : copy_deleted);
            // A user-declared move assignment or move constructor makes the
            // implicit copy assignment deleted ([class.copy.assign]). A declared
            // move assignment is selected for an rvalue before this point, so
            // reaching here with one means the assignment is ill-formed too. The
            // move-assignment half is only diagnosed when the class's assignment
            // operators were collected, so a class defined inside a function
            // keeps its previous lowering rather than gaining a misleading
            // diagnostic; the move-constructor half is front-end knowledge and
            // needs no such guard.
            const bool implicitly_deleted =
                !copy_declared && !by_value_deleted &&
                (record_declares_move_constructor(*record) ||
                 (move_declared &&
                  (move_deleted ||
                   class_assignments_.find(record->tag) !=
                       class_assignments_.end())));
            if (deleted) {
                error(location, "call to deleted assignment operator '" +
                                    record->tag + "::operator='");
                return;
            }
            if (implicitly_deleted) {
                error(location, "call to implicitly deleted assignment operator '" +
                                    record->tag + "::operator='");
                return;
            }
            // The implicit assignment assigns the base subobject first, then
            // every member; a member with its own user assignment operator gets
            // it called. `field_offset` is where the record's own members
            // begin, so the base begins at the first field before them.
            std::size_t field_offset = 0;
            ir::Value* base_destination = destination;
            ir::Value* base_source = source;
            if (record->base && record->base->kind == frontend::TypeKind::Record &&
                record->base->record) {
                field_offset = type->fields.size() >= record->members.size()
                                   ? type->fields.size() - record->members.size()
                                   : 0;
                const std::size_t base_fields =
                    type->base_type ? type->base_type->fields.size() : 0;
                const std::size_t base_start =
                    field_offset >= base_fields ? field_offset - base_fields : 0;
                if (base_start != 0 && base_start < type->fields.size()) {
                    auto* zero = module_->constant_int(int_type(), 0);
                    auto* member_index = module_->constant_int(
                        int_type(), static_cast<std::int64_t>(base_start));
                    base_destination = builder_.create_gep(
                        type, destination, {zero, member_index}, false,
                        "assign.base.dst");
                    base_destination->type = module_->types().pointer_type(
                        type->fields[base_start]);
                    base_source = builder_.create_gep(
                        type, source, {zero, member_index}, false,
                        "assign.base.src");
                    base_source->type = module_->types().pointer_type(
                        type->fields[base_start]);
                }
                if (type->base_type) {
                    emit_copy_assign(base_destination, base_source,
                                     type->base_type, reference_mode, location);
                }
            }
            for (std::size_t index = field_offset; index < type->fields.size();
                 ++index) {
                auto* zero = module_->constant_int(int_type(), 0);
                auto* member_index = module_->constant_int(
                    int_type(), static_cast<std::int64_t>(index));
                auto* destination_member = builder_.create_gep(
                    type, destination, {zero, member_index}, false,
                    "assign.dst");
                destination_member->type =
                    module_->types().pointer_type(type->fields[index]);
                auto* source_member = builder_.create_gep(
                    type, source, {zero, member_index}, false, "assign.src");
                source_member->type =
                    module_->types().pointer_type(type->fields[index]);
                emit_copy_assign(destination_member, source_member,
                                 type->fields[index], reference_mode, location);
            }
            return;
        }
    }
    auto* value = builder_.create_load(type, source, false, 0, "assign.load");
    builder_.create_store(value, destination);
}

void CIRGen::emit_copy_construct(ir::Value* destination, ir::Value* source,
                                 ir::TypePtr type) {
    if (!destination || !source || !type) {
        return;
    }
    if (type->kind == ir::TypeKind::Struct) {
        const auto found = ir_records_.find(type);
        const frontend::RecordInfo* record =
            found == ir_records_.end() ? nullptr : found->second;
        // A subobject whose class declares a copy constructor gets it called.
        // The table is installed first: on this compiler the code that
        // materialises an object owns its static table, and a declared
        // constructor does not write the vptr.
        if (record) {
            if (auto* copy_constructor = select_copy_constructor(*record)) {
                emit_vtable_init(destination, type);
                auto* self = destination;
                if (self->type != copy_constructor->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast,
                        copy_constructor->type->parameters[0], {destination},
                        "copy.this");
                }
                auto* from = source;
                if (from->type != copy_constructor->type->parameters[1]) {
                    from = builder_.create(
                        ir::Opcode::BitCast,
                        copy_constructor->type->parameters[1], {source},
                        "copy.source");
                }
                create_call_instruction(copy_constructor, {self, from}, nullptr,
                                        "copy.constructor");
                return;
            }
        }
        // A base class is a subobject too. Its fields are flattened into the
        // record, so it is copied through the base type -- which runs a copy
        // constructor the base declares -- and its fields are skipped below.
        // `field_offset` is where the record's own members begin, so the base
        // begins at the first field before them.
        std::size_t field_offset = 0;
        ir::Value* base_destination = destination;
        ir::Value* base_source = source;
        if (record && record->base &&
            record->base->kind == frontend::TypeKind::Record &&
            record->base->record) {
            field_offset = type->fields.size() - record->members.size();
            const std::size_t base_fields =
                type->base_type ? type->base_type->fields.size() : 0;
            const std::size_t base_start =
                field_offset >= base_fields ? field_offset - base_fields : 0;
            if (base_start != 0 && base_start < type->fields.size()) {
                auto* zero = module_->constant_int(int_type(), 0);
                auto* member_index = module_->constant_int(
                    int_type(), static_cast<std::int64_t>(base_start));
                base_destination = builder_.create_gep(
                    type, destination, {zero, member_index}, false,
                    "copy.base.dst");
                base_destination->type =
                    module_->types().pointer_type(type->fields[base_start]);
                base_source = builder_.create_gep(
                    type, source, {zero, member_index}, false, "copy.base.src");
                base_source->type =
                    module_->types().pointer_type(type->fields[base_start]);
            }
            if (auto* base_copy =
                    select_copy_constructor(*record->base->record)) {
                auto* base_self = base_destination;
                if (base_self->type != base_copy->type->parameters[0]) {
                    base_self = builder_.create(
                        ir::Opcode::BitCast, base_copy->type->parameters[0],
                        {base_destination}, "copy.base.this");
                }
                auto* base_source_value = base_source;
                if (base_source_value->type != base_copy->type->parameters[1]) {
                    base_source_value = builder_.create(
                        ir::Opcode::BitCast, base_copy->type->parameters[1],
                        {base_source}, "copy.base.source");
                }
                create_call_instruction(base_copy,
                                        {base_self, base_source_value},
                                        nullptr, "copy.base.constructor");
            } else if (type->base_type) {
                emit_copy_construct(base_destination, base_source,
                                    type->base_type);
            }
        }
        for (std::size_t index = field_offset; index < type->fields.size();
             ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* member_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index));
            auto* destination_member = builder_.create_gep(
                type, destination, {zero, member_index}, false, "copy.dst");
            destination_member->type =
                module_->types().pointer_type(type->fields[index]);
            auto* source_member = builder_.create_gep(
                type, source, {zero, member_index}, false, "copy.src");
            source_member->type =
                module_->types().pointer_type(type->fields[index]);
            emit_copy_construct(destination_member, source_member,
                                type->fields[index]);
        }
        return;
    }
    if (type->kind == ir::TypeKind::Array) {
        for (std::uint64_t index = 0; index < type->count; ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* element_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index));
            auto* destination_member = builder_.create_gep(
                type, destination, {zero, element_index}, false, "copy.dst");
            destination_member->type =
                module_->types().pointer_type(type->element);
            auto* source_member = builder_.create_gep(
                type, source, {zero, element_index}, false, "copy.src");
            source_member->type = module_->types().pointer_type(type->element);
            emit_copy_construct(destination_member, source_member,
                                type->element);
        }
        return;
    }
    auto* value = builder_.create_load(type, source, false, 0, "copy.load");
    builder_.create_store(value, destination);
}

void CIRGen::emit_cleanups_to(std::size_t mark) {
    std::vector<LocalCleanup> cleanups;
    while (local_cleanups_.size() > mark) {
        cleanups.push_back(local_cleanups_.back());
        local_cleanups_.pop_back();
    }
    emit_cleanup_sequence(cleanups);
}

void CIRGen::emit_cleanups_for_exit(std::size_t mark) {
    std::vector<LocalCleanup> cleanups;
    for (std::size_t index = local_cleanups_.size(); index > mark; --index) {
        cleanups.push_back(local_cleanups_[index - 1]);
    }
    emit_cleanup_sequence(cleanups);
}

void CIRGen::emit_return_cleanups() {
    emit_exit_cleanups(local_cleanups_, 0, catch_handlers_, 0);
}

void CIRGen::emit_exit_cleanups(const std::vector<LocalCleanup>& cleanups,
                                std::size_t first,
                                const std::vector<CatchHandler>& handlers,
                                std::size_t handler_first) {
    // Every handler the transfer exits ends its catch after that handler's own
    // automatic objects have been destroyed, innermost first. Sort the handlers
    // by the point their parameter and locals start, in reverse construction
    // order; a handler with no such objects (a reference handler with a body of
    // scalars) closes before the first destructor runs.
    std::vector<const CatchHandler*> exiting;
    exiting.reserve(handlers.size() - std::min(handler_first, handlers.size()));
    for (std::size_t index = handlers.size(); index > handler_first; --index) {
        exiting.push_back(&handlers[index - 1]);
    }
    // The stack is innermost last and its marks are non-increasing outward; the
    // stable sort keeps the innermost handler first when two handlers start at
    // the same point.
    std::stable_sort(exiting.begin(), exiting.end(),
                     [](const CatchHandler* left, const CatchHandler* right) {
                         return left->mark > right->mark;
                     });
    const auto void_type = module_->types().void_type();
    ir::Function* end_catch = nullptr;
    std::size_t next = 0;
    const auto close_handlers_at = [&](std::size_t index, bool inclusive) {
        while (next < exiting.size() &&
               (inclusive ? exiting[next]->mark == index
                          : exiting[next]->mark >= index)) {
            const auto* handler = exiting[next++];
            // Ending the catch destroys the old exception object. Its call is
            // protected by the pad outside the handler it is ending, because the
            // handler's own pads are about to be left.
            current_landing_pad_ = owned_landing_pad(handler->enclosing);
            if (!end_catch) {
                end_catch = ensure_runtime_function("__cxa_end_catch", void_type, {});
            }
            create_call_instruction(end_catch, {}, void_type, "exit.end_catch");
        }
    };
    // A handler that owns no live object closes before any destructor runs.
    close_handlers_at(cleanups.size(), false);
    for (std::size_t index = cleanups.size(); index > first; --index) {
        // The parameter objects are the outermost cleanups: destroying one is
        // leaving the frame, so its destructor is not protected by a pad in this
        // frame (ADR 0066).
        if (index <= parameter_cleanup_count_) {
            current_landing_pad_ = nullptr;
        }
        emit_cleanup_sequence({cleanups[index - 1]});
        close_handlers_at(index - 1, true);
    }
}

bool CIRGen::flatten_record_array(ir::TypePtr type, ir::TypePtr& element,
                                  std::uint64_t& count) const {
    if (!type || type->kind != ir::TypeKind::Array) {
        return false;
    }
    count = 1;
    auto current = type;
    while (current && current->kind == ir::TypeKind::Array) {
        if (current->count == 0) {
            return false;
        }
        count *= current->count;
        current = current->element;
    }
    if (!current || current->kind != ir::TypeKind::Struct) {
        return false;
    }
    element = current;
    return count > 0;
}

void CIRGen::emit_array_constructors(ir::Value* base, ir::TypePtr type,
                                     ir::TypePtr element, std::uint64_t count,
                                     ir::Function* constructor,
                                     const std::string& name) {
    if (!base || !type || !element || !constructor || count == 0 ||
        constructor->type->parameters.empty()) {
        return;
    }
    const auto flat_type = module_->types().array_type(element, count);
    auto* array_base = base;
    if (!array_base->type ||
        array_base->type->kind != ir::TypeKind::Pointer ||
        !array_base->type->element ||
        !ir::same_type(array_base->type->element, flat_type)) {
        array_base = builder_.create(
            ir::Opcode::BitCast,
            module_->types().pointer_type(flat_type), {base},
            name + ".base");
    }
    const auto zero = module_->constant_int(int_type(), 0);
    const auto construct = [&](ir::Value* slot) {
        auto* self = slot;
        if (self->type != constructor->type->parameters[0]) {
            self = builder_.create(
                ir::Opcode::BitCast,
                constructor->type->parameters[0], {self},
                name + ".this");
        }
        create_call_instruction(constructor, {self}, nullptr, name);
    };
    if (count <= 16) {
        for (std::uint64_t position = 0; position < count; ++position) {
            auto* index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(position));
            auto* slot = builder_.create_gep(
                flat_type, array_base, {zero, index}, false, name + ".element");
            slot->type = module_->types().pointer_type(element);
            construct(slot);
        }
        return;
    }
    auto* index_slot = builder_.create_alloca(int_type(), 0, name + ".index");
    builder_.create_store(zero, index_slot);
    auto* condition = current_function_->add_block(name + ".cond");
    auto* body = current_function_->add_block(name + ".body");
    auto* done = current_function_->add_block(name + ".done");
    emit_branch(condition);
    builder_.set_insert_point(condition);
    auto* index = builder_.create_load(int_type(), index_slot, false, 0,
                                       name + ".index.load");
    auto* limit = module_->constant_int(
        int_type(), static_cast<std::int64_t>(count));
    auto* compare = builder_.create_icmp(
        ir::ICmpPredicate::Ult, index, limit, name + ".cmp");
    emit_conditional_branch(compare, body, done);
    builder_.set_insert_point(body);
    auto* slot = builder_.create_gep(
        flat_type, array_base, {zero, index}, false, name + ".element");
    slot->type = module_->types().pointer_type(element);
    construct(slot);
    auto* next = builder_.create_add(
        index, module_->constant_int(int_type(), 1), name + ".next");
    builder_.create_store(next, index_slot);
    emit_branch(condition);
    builder_.set_insert_point(done);
}

void CIRGen::emit_static_cleanup_registration(ir::Function* wrapper) {
    if (!wrapper) {
        return;
    }
    const auto byte_type = module_->types().int_type(8, false);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    const auto pointer_alignment =
        static_cast<std::uint32_t>(profile_.pointer_bits / 8);
    if (!static_cleanup_head_) {
        static_cleanup_head_ = module_->add_global(
            "__krc_static_cleanup_head", byte_pointer, false,
            pointer_alignment);
        static_cleanup_head_->internal = true;
    }
    const auto node_type = module_->types().array_type(byte_pointer, 2);
    auto* node = module_->add_global(
        "__krc_static_cleanup_node_" +
            std::to_string(static_cleanup_node_counter_++),
        node_type, false, pointer_alignment);
    node->internal = true;
    const auto zero = module_->constant_int(int_type(), 0);
    const auto one = module_->constant_int(int_type(), 1);
    auto* function_slot = builder_.create_gep(
        node_type, node, {zero, zero}, false, "static.cleanup.fn.slot");
    function_slot->type = module_->types().pointer_type(byte_pointer);
    auto* function_bytes = builder_.create(
        ir::Opcode::BitCast, byte_pointer, {wrapper}, "static.cleanup.fn");
    builder_.create_store(function_bytes, function_slot);
    auto* previous_head = builder_.create_load(
        byte_pointer, static_cleanup_head_, false, 0,
        "static.cleanup.head");
    auto* next_slot = builder_.create_gep(
        node_type, node, {zero, one}, false, "static.cleanup.next.slot");
    next_slot->type = module_->types().pointer_type(byte_pointer);
    builder_.create_store(previous_head, next_slot);
    auto* node_bytes = builder_.create(
        ir::Opcode::BitCast, byte_pointer, {node}, "static.cleanup.node");
    builder_.create_store(node_bytes, static_cleanup_head_);
}

void CIRGen::emit_cleanup_sequence(const std::vector<LocalCleanup>& cleanups) {
    for (const auto& cleanup : cleanups) {
        if (!cleanup.address || !cleanup.destructor ||
            cleanup.destructor->type->parameters.empty()) {
            continue;
        }
        if (cleanup.count <= 1 || !cleanup.element) {
            auto* address = cleanup.address;
            if (address->type != cleanup.destructor->type->parameters[0]) {
                address = builder_.create(
                    ir::Opcode::BitCast,
                    cleanup.destructor->type->parameters[0], {address},
                    "dtor.this");
            }
            create_call_instruction(cleanup.destructor, {address}, nullptr,
                                 "dtor.call");
            continue;
        }
        // Every array shape uses a flat leaf-record view: nested arrays have the
        // same contiguous layout, and reverse leaf order is the reverse of
        // forward construction order. Small constant arrays unroll; larger ones
        // run the index loop (KR216 lowers its dynamic GEP index).
        const auto array_type =
            module_->types().array_type(cleanup.element, cleanup.count);
        auto* array_base = cleanup.address;
        if (!array_base->type ||
            array_base->type->kind != ir::TypeKind::Pointer ||
            !array_base->type->element ||
            !ir::same_type(array_base->type->element, array_type)) {
            array_base = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(array_type), {cleanup.address},
                "dtor.array");
        }
        if (cleanup.count <= 16) {
            for (std::uint64_t element_position = cleanup.count;
                 element_position > 0; --element_position) {
                const auto position = element_position - 1;
                auto* zero = module_->constant_int(int_type(), 0);
                auto* element_index = module_->constant_int(
                    int_type(),
                    static_cast<std::int64_t>(position));
                auto* element = builder_.create_gep(
                    array_type, array_base, {zero, element_index}, false,
                    "dtor.element");
                element->type = module_->types().pointer_type(cleanup.element);
                auto* address = element;
                if (address->type !=
                    cleanup.destructor->type->parameters[0]) {
                    address = builder_.create(
                        ir::Opcode::BitCast,
                        cleanup.destructor->type->parameters[0], {address},
                        "dtor.this");
                }
                create_call_instruction(cleanup.destructor, {address}, nullptr,
                                        "dtor.call");
            }
            continue;
        }
        auto* index_slot = builder_.create_alloca(int_type(), 0, "dtor.index");
        builder_.create_store(module_->constant_int(int_type(), 0), index_slot);
        auto* condition = current_function_->add_block("dtor.cond");
        auto* body = current_function_->add_block("dtor.body");
        auto* done = current_function_->add_block("dtor.done");
        emit_branch(condition);
        builder_.set_insert_point(condition);
        auto* index = builder_.create_load(int_type(), index_slot, false, 0,
                                           "dtor.index.load");
        auto* limit = module_->constant_int(
            int_type(), static_cast<std::int64_t>(cleanup.count));
        auto* compare = builder_.create_icmp(ir::ICmpPredicate::Ult, index,
                                             limit, "dtor.cmp");
        emit_conditional_branch(compare, body, done);
        builder_.set_insert_point(body);
        auto* zero = module_->constant_int(int_type(), 0);
        auto* reverse_index = builder_.create_sub(
            limit, index, "dtor.reverse.index");
        auto* element = builder_.create_gep(
            array_type, array_base, {zero, reverse_index},
            false, "dtor.element");
        element->type = module_->types().pointer_type(cleanup.element);
        auto* address = element;
        if (address->type != cleanup.destructor->type->parameters[0]) {
            address = builder_.create(
                ir::Opcode::BitCast, cleanup.destructor->type->parameters[0],
                {address}, "dtor.this");
        }
        create_call_instruction(cleanup.destructor, {address}, nullptr,
                             "dtor.call");
        auto* next = builder_.create_add(
            index, module_->constant_int(int_type(), 1), "dtor.next");
        builder_.create_store(next, index_slot);
        emit_branch(condition);
        builder_.set_insert_point(done);
    }
}

void CIRGen::emit_parameter_cleanups() {
    if (parameter_cleanup_count_ == 0) {
        return;
    }
    std::vector<LocalCleanup> cleanups;
    for (std::size_t index = parameter_cleanup_count_; index > 0; --index) {
        cleanups.push_back(local_cleanups_[index - 1]);
    }
    // The parameter objects belong to this frame but their destruction happens
    // as the frame is left, so a destructor that throws propagates outward: a pad
    // in this frame would destroy the same parameters again while unwinding.
    current_landing_pad_ = nullptr;
    emit_cleanup_sequence(cleanups);
}

void CIRGen::emit_cleanups() {
    if (parameter_cleanup_count_ == 0) {
        emit_cleanups_to(0);
        return;
    }
    // Locals above the parameters are destroyed with the pad in force, then the
    // parameters last, as the frame is left (ADR 0066).
    std::vector<LocalCleanup> locals;
    for (std::size_t index = local_cleanups_.size(); index > parameter_cleanup_count_;
         --index) {
        locals.push_back(local_cleanups_[index - 1]);
    }
    emit_cleanup_sequence(locals);
    emit_parameter_cleanups();
    local_cleanups_.clear();
}

void CIRGen::emit_compound(const frontend::AstNode& compound) {
    push_scope();
    const auto mark = local_cleanups_.size();
    cleanup_marks_.push_back(mark);
    scope_pads_.push_back({mark, owned_landing_pad(current_landing_pad_)});
    std::function<bool(const frontend::AstNode&)> contains_label =
        [&](const frontend::AstNode& node) {
        if (node.kind == frontend::AstKind::LabelStatement) {
            return true;
        }
        if ((node.kind == frontend::AstKind::CaseStatement ||
             node.kind == frontend::AstKind::DefaultStatement) &&
            switch_label_blocks_.count(&node) != 0) {
            return true;
        }
        for (const auto& child : node.children) {
            if (child && contains_label(*child)) {
                return true;
            }
        }
        return false;
    };
    for (const auto& child : compound.children) {
        if (child) {
            if (builder_.insert_block()->terminated() &&
                !contains_label(*child)) {
                continue;
            }
            emit_statement(*child);
        }
    }
    auto& scope = scope_pads_.back();
    // Destructor calls on the normal path are protected by the enclosing pad:
    // this scope's own pad exists for unwinding into, not for the exit path.
    current_landing_pad_ = scope.enclosing;
    if (builder_.insert_block()->terminated()) {
        local_cleanups_.resize(mark);
    } else {
        // A scope exit with live locals is a real source stop: the closing brace
        // is where the user expects to inspect them before the destructor calls
        // run. Attribute the cleanup sequence's entry to that brace.
        if (local_cleanups_.size() > mark && compound.end_location.valid()) {
            const auto line =
                diagnostics_.source_manager().line_column(compound.end_location);
            ir::DebugLocation location;
            location.file = diagnostics_.source_manager().recorded_file_name(
                compound.end_location);
            location.line = line.line;
            location.column = line.column;
            builder_.set_debug_location(std::move(location));
        }
        emit_cleanups_to(mark);
    }
    cleanup_marks_.pop_back();
    scope_pads_.pop_back();
    pop_scope();
}

ir::BasicBlock* CIRGen::owned_landing_pad(ir::BasicBlock* pad) const {
    return pad && current_function_ && pad->parent == current_function_ ? pad
                                                                        : nullptr;
}

void CIRGen::note_scope_cleanup() {
    if (scope_pads_.empty() || !current_function_) {
        return;
    }
    // A target without exceptions, or a unit compiled with -fno-exceptions, has
    // nothing to unwind into, so a cleanup pad would only turn ordinary calls
    // into invokes and emit a `.cpp_except` descriptor for a program that never
    // throws. The destructors still run on every normal exit, through
    // emit_cleanups_for_exit.
    if (!profile_.has_eh || !exceptions_enabled_) {
        return;
    }
    // A pad already in force that covers every live cleanup needs no successor:
    // creating one would leave the call unwinding through an empty pad that
    // resumes into the real pad.
    for (const auto& existing : cleanup_pads_) {
        if (existing.block == current_landing_pad_ &&
            existing.covered >= local_cleanups_.size()) {
            return;
        }
    }
    // A catch pad's chain outside it already covers the objects that were live
    // when its `try` was entered, so a call that unwinds before the body built
    // anything of its own targets the catch pad directly.
    for (const auto& existing : catch_pad_coverages_) {
        if (existing.block == current_landing_pad_ &&
            existing.covered >= local_cleanups_.size()) {
            return;
        }
    }
    // A catch handler's exit pad covers everything alive before the handler
    // was entered, and its own cleanup has none of it to run.
    for (const auto& existing : catch_exit_pads_) {
        if (existing.block == current_landing_pad_ &&
            existing.covered >= local_cleanups_.size()) {
            return;
        }
    }
    // The pad covers the objects that exist now, not the ones the scope will
    // declare later: a construction point can unwind before they exist.
    CleanupPad pad;
    pad.block = current_function_->add_block("cleanup.pad");
    pad.enclosing = owned_landing_pad(current_landing_pad_);
    // The enclosing chain already destroys what it covers, so this pad takes the
    // rest; without that, one object would be destroyed twice.
    std::size_t base = 0;
    for (const auto& existing : cleanup_pads_) {
        if (existing.block == pad.enclosing) {
            base = existing.covered;
            break;
        }
    }
    for (const auto& existing : catch_pad_coverages_) {
        if (existing.block == pad.enclosing) {
            base = existing.covered;
            break;
        }
    }
    for (const auto& existing : catch_exit_pads_) {
        if (existing.block == pad.enclosing) {
            base = existing.covered;
            break;
        }
    }
    for (std::size_t index = local_cleanups_.size(); index > base; --index) {
        pad.cleanups.push_back(local_cleanups_[index - 1]);
    }
    pad.covered = local_cleanups_.size();
    current_landing_pad_ = pad.block;
    cleanup_pads_.push_back(std::move(pad));
}

void CIRGen::emit_cleanup_pads() {
    if (!current_function_) {
        cleanup_pads_.clear();
        catch_exit_pads_.clear();
        catch_copy_pads_.clear();
        return;
    }
    // Every instruction in these blocks is compiler-synthesized exception
    // handling. Keep its source map for stack display, but do not offer it as a
    // line-breakpoint entry: the normal statement or its normal exit cleanup is
    // the location a user sets a breakpoint on.
    const bool previous_breakable = builder_.debug_breakable();
    builder_.set_debug_breakable(false);
    // A pad that no terminator unwinds into is dead: it has no predecessors, so
    // nothing in the function dominates it and its destructor calls would use
    // values from the entry block. It still needs a terminator.
    std::unordered_set<const ir::BasicBlock*> targeted;
    for (const auto& block : current_function_->blocks) {
        const auto* terminator = block->terminator();
        if (!terminator) {
            continue;
        }
        for (const auto* successor : terminator->successors) {
            if (successor) {
                targeted.insert(successor);
            }
        }
        if (terminator->default_successor) {
            targeted.insert(terminator->default_successor);
        }
    }
    // A pad's own resume is an edge into the pad its destructors chain to, so a
    // chain is live when its innermost pad has a call site that unwinds into it:
    // every enclosing pad then has a predecessor too. Close over that before
    // deciding which pads are dead. A chain entered only through the innermost
    // pad's resume used to have its enclosing pads emitted as `unreachable`, so
    // the resume branched into a block that traps instead of running the rest of
    // the destructors. A cleanup chain ends at a catch handler's exit pad, so
    // that pad joins the chain the same way.
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& pad : cleanup_pads_) {
            if (pad.block && pad.enclosing && targeted.count(pad.block) != 0 &&
                targeted.insert(pad.enclosing).second) {
                changed = true;
            }
        }
        for (const auto& pad : catch_exit_pads_) {
            if (pad.block && pad.enclosing && targeted.count(pad.block) != 0 &&
                targeted.insert(pad.enclosing).second) {
                changed = true;
            }
        }
        for (const auto& pad : catch_copy_pads_) {
            if (pad.block && pad.enclosing && targeted.count(pad.block) != 0 &&
                targeted.insert(pad.enclosing).second) {
                changed = true;
            }
        }
    }
    for (auto& pad : cleanup_pads_) {
        if (!pad.block) {
            continue;
        }
        if (targeted.count(pad.block) == 0) {
            auto* previous_block = builder_.insert_block();
            builder_.set_insert_point(pad.block);
            builder_.create_unreachable();
            builder_.set_insert_point(previous_block);
            continue;
        }
        auto* previous_block = builder_.insert_block();
        builder_.set_insert_point(pad.block);
        auto* landing = builder_.create_landingpad("cleanup.exception");
        const auto byte_type = module_->types().int_type(8);
        const auto byte_pointer = module_->types().pointer_type(byte_type);
        auto* object_slot = builder_.create_gep(
            byte_type, landing, {module_->constant_int(int_type(), 0)}, false,
            "cleanup.object.slot");
        object_slot->type = module_->types().pointer_type(byte_pointer);
        auto* exception = builder_.create_load(byte_pointer, object_slot, false, 0,
                                               "cleanup.exception");
        current_landing_pad_ = pad.enclosing;
        // These destructors run because the frame is unwinding: one that throws
        // here terminates even if it is declared `noexcept(false)` (ADR 0068).
        unwinding_cleanup_ = true;
        emit_cleanup_sequence(pad.cleanups);
        unwinding_cleanup_ = false;
        emit_resume(exception);
        builder_.set_insert_point(previous_block);
    }
    cleanup_pads_.clear();
    catch_pad_coverages_.clear();
    emit_catch_exit_pads(targeted);
    catch_exit_pads_.clear();
    emit_catch_copy_pads(targeted);
    catch_copy_pads_.clear();
    emit_noexcept_pad();
    builder_.set_debug_breakable(previous_breakable);
}

void CIRGen::emit_catch_exit_pads(
    const std::unordered_set<const ir::BasicBlock*>& targeted) {
    // A handler whose body cannot leave it by an exception (there is no invoke
    // to its pad) still owns a pad block; it needs a terminator.
    const auto void_type = module_->types().void_type();
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    for (const auto& pad : catch_exit_pads_) {
        if (!pad.block) {
            continue;
        }
        auto* previous_block = builder_.insert_block();
        builder_.set_insert_point(pad.block);
        if (targeted.count(pad.block) == 0) {
            builder_.create_unreachable();
            builder_.set_insert_point(previous_block);
            continue;
        }
        auto* landing = builder_.create_landingpad("catch.exit.exception");
        auto* object_slot = builder_.create_gep(
            byte_type, landing, {module_->constant_int(int_type(), 0)}, false,
            "catch.exit.object.slot");
        object_slot->type = module_->types().pointer_type(byte_pointer);
        auto* exception = builder_.create_load(byte_pointer, object_slot, false, 0,
                                               "catch.exit.exception");
        auto* saved = builder_.create_load(byte_pointer, pad.saved_exception,
                                           true, 0, "catch.exit.saved");
        // `throw;` rethrows the handler's own exception object: that same
        // exception continues outward and the outermost handler that exits
        // destroys it, so this handler must not end its catch. A new `throw`
        // object is a different object, so the handler is leaving for good and
        // its catch ends here.
        auto* same = builder_.create_icmp(ir::ICmpPredicate::Eq, exception, saved,
                                          "catch.exit.rethrow");
        auto* end_block = current_function_->add_block("catch.exit.end");
        auto* resume_block = current_function_->add_block("catch.exit.resume");
        emit_conditional_branch(same, resume_block, end_block);

        // Rethrow: the handler's destructors have already run in the cleanup
        // pads leading here; the exception object is not this handler's to end.
        builder_.set_insert_point(resume_block);
        current_landing_pad_ = pad.enclosing;
        emit_resume(exception);

        // New exception: end the old catch, which destroys the old exception
        // object, then restore the unwinding exception as the current one so the
        // outer handlers see the right object.
        builder_.set_insert_point(end_block);
        current_landing_pad_ = pad.enclosing;
        auto* begin_catch = ensure_runtime_function("__cxa_begin_catch",
                                                    byte_pointer, {byte_pointer});
        auto* end_catch = ensure_runtime_function("__cxa_end_catch", void_type, {});
        static_cast<void>(create_call_instruction(begin_catch, {saved}, byte_pointer,
                                                  "catch.exit.old"));
        create_call_instruction(end_catch, {}, void_type, "catch.exit.end_catch");
        static_cast<void>(create_call_instruction(begin_catch, {exception},
                                                  byte_pointer,
                                                  "catch.exit.new"));
        emit_resume(exception);
        builder_.set_insert_point(previous_block);
    }
}

void CIRGen::emit_catch_copy_pads(
    const std::unordered_set<const ir::BasicBlock*>& targeted) {
    // A handler whose parameter copy cannot raise (no copy constructor runs at
    // all) still owns a pad block; it needs a terminator.
    const auto void_type = module_->types().void_type();
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    for (const auto& pad : catch_copy_pads_) {
        if (!pad.block) {
            continue;
        }
        auto* previous_block = builder_.insert_block();
        builder_.set_insert_point(pad.block);
        if (targeted.count(pad.block) == 0) {
            builder_.create_unreachable();
            builder_.set_insert_point(previous_block);
            continue;
        }
        auto* landing = builder_.create_landingpad("catch.copy.exception");
        auto* object_slot = builder_.create_gep(
            byte_type, landing, {module_->constant_int(int_type(), 0)}, false,
            "catch.copy.object.slot");
        object_slot->type = module_->types().pointer_type(byte_pointer);
        auto* exception = builder_.create_load(byte_pointer, object_slot, false, 0,
                                               "catch.copy.exception");
        auto* saved = builder_.create_load(byte_pointer, pad.saved_exception,
                                           true, 0, "catch.copy.saved");
        // The handler's parameter copy raised, so the handler's catch was begun
        // but never runs. End it before terminating: `__cxa_begin_catch(saved)`
        // restores the caught exception as the current one, `__cxa_end_catch`
        // destroys it, and the begin of the new exception leaves the runtime
        // state naming the object that failed the copy. The new exception must
        // not reach an outer handler, which is what terminating here prevents.
        current_landing_pad_ = pad.enclosing;
        auto* begin_catch = ensure_runtime_function("__cxa_begin_catch",
                                                    byte_pointer, {byte_pointer});
        auto* end_catch = ensure_runtime_function("__cxa_end_catch", void_type, {});
        auto* terminate = ensure_runtime_function("__krc_eh_terminate", void_type,
                                                  {});
        static_cast<void>(create_call_instruction(begin_catch, {saved}, byte_pointer,
                                                  "catch.copy.old"));
        create_call_instruction(end_catch, {}, void_type,
                                "catch.copy.end_catch");
        static_cast<void>(create_call_instruction(begin_catch, {exception},
                                                  byte_pointer,
                                                  "catch.copy.new"));
        create_call_instruction(terminate, {}, void_type, "catch.copy.terminate");
        builder_.create_unreachable();
        builder_.set_insert_point(previous_block);
    }
}

void CIRGen::emit_resume(ir::Value* exception) {
    const auto void_type = module_->types().void_type();
    if (!owned_landing_pad(current_landing_pad_)) {
        builder_.create_resume(exception);
        return;
    }
    const auto byte_pointer = module_->types().pointer_type(module_->types().int_type(8));
    auto* resume = ensure_runtime_function("_Unwind_Resume", void_type, {byte_pointer});
    create_call_instruction(resume, {exception}, void_type, "cleanup.resume");
    builder_.create_unreachable();
}

ir::BasicBlock* CIRGen::ensure_noexcept_pad() {
    if (!noexcept_pad_ && current_function_) {
        noexcept_pad_ = current_function_->add_block("noexcept.pad");
    }
    return noexcept_pad_;
}

void CIRGen::emit_noexcept_pad() {
    if (!noexcept_pad_ || !current_function_) {
        noexcept_pad_ = nullptr;
        return;
    }
    // An exception escaped a context the language declares non-throwing, so the
    // program terminates instead of propagating it (ADR 0068). The runtime entry
    // exits with the uncaught-exception status, 134 on every target that has
    // exception handling. The pad ends the block: there is nothing to resume.
    const auto void_type = module_->types().void_type();
    auto* previous_block = builder_.insert_block();
    builder_.set_insert_point(noexcept_pad_);
    current_landing_pad_ = nullptr;
    builder_.create_landingpad("noexcept.exception");
    auto* terminate = ensure_runtime_function("__krc_eh_terminate", void_type, {});
    create_call_instruction(terminate, {}, void_type, "noexcept.terminate");
    builder_.create_unreachable();
    builder_.set_insert_point(previous_block);
    noexcept_pad_ = nullptr;
}

void CIRGen::begin_synthesized_body(ir::Function* function) {
    noexcept_body_stack_.push_back({noexcept_pad_function_, noexcept_pad_,
                                    current_landing_pad_, unwinding_cleanup_});
    noexcept_pad_function_ = function;
    noexcept_pad_ = nullptr;
    // The synthesized body has no enclosing cleanup pad of its own: a call in it
    // that is not routed to its noexcept pad must stay a plain call. Inheriting
    // the enclosing function's pad would target a block of another function.
    current_landing_pad_ = nullptr;
    // The synthesized body is not itself being emitted from inside an unwinding
    // cleanup sequence: its own calls decide their contract, not the enclosing
    // function's position.
    unwinding_cleanup_ = false;
}

void CIRGen::end_synthesized_body() {
    // The body is complete and `current_function_` still names it, so the pad is
    // created and terminated before the enclosing function's context returns.
    emit_noexcept_pad();
    if (!noexcept_body_stack_.empty()) {
        const auto state = noexcept_body_stack_.back();
        noexcept_body_stack_.pop_back();
        noexcept_pad_function_ = state.function;
        noexcept_pad_ = state.pad;
        current_landing_pad_ = state.landing_pad;
        unwinding_cleanup_ = state.unwinding_cleanup;
    } else {
        noexcept_pad_function_ = nullptr;
        noexcept_pad_ = nullptr;
    }
}

void CIRGen::note_exception_specification(ir::Function* function,
                                          std::string_view declared_name,
                                          const frontend::RecordInfo* record,
                                          frontend::TypePtr type,
                                          const frontend::AstNode* declarator) {
    if (!function || !type || type->kind != frontend::TypeKind::Function) {
        return;
    }
    // A destructor is the method named after `~`; a copy or move constructor is
    // the constructor whose only parameter is a reference to its own record.
    const bool destructor = declared_name.starts_with("~");
    bool copy_or_move = false;
    if (record && declared_name == record->tag && type->parameters.size() == 1) {
        const auto& parameter = type->parameters.front();
        copy_or_move = parameter && parameter->is_reference && parameter->element &&
                       parameter->element->kind == frontend::TypeKind::Record &&
                       parameter->element->record.get() == record;
    }
    // An explicit non-throwing specification is a contract of its own: any
    // function declared `noexcept` terminates when an exception escapes it, so a
    // statically resolvable indirect call to it can enforce the same rule a
    // direct call does. `noexcept(false)` is not a non-throwing specification.
    const bool explicitly_noexcept =
        declarator != nullptr && declarator_declares_noexcept(*declarator) &&
        !declarator_declares_noexcept_false(*declarator);
    if (!destructor && !copy_or_move && !explicitly_noexcept) {
        return;
    }
    if (destructor) {
        // A destructor throwing while the stack is already unwinding terminates
        // whatever it declared, so it stays classified even when it opts out.
        destructor_functions_.insert(function);
    }
    if (declarator && declarator_declares_noexcept_false(*declarator)) {
        return;
    }
    noexcept_functions_.insert(function);
}

void CIRGen::emit_declaration(const frontend::AstNode& declaration) {
    if (declaration.children.empty() || !declaration.children.front()) {
        return;
    }
    const auto& specifiers = *declaration.children.front();
    if (has_label(specifiers, "typedef")) {
        return;
    }
    if (has_label(specifiers, "static") ||
        has_label(specifiers, "thread_local") ||
        has_label(specifiers, "_Thread_local")) {
        // A block-scope thread-local object has static storage on this
        // single-threaded VM, so it takes the same path as a local static and
        // gets a guarded initializer when its initializer is not constant.
        for (std::size_t index = 1; index < declaration.children.size();
             ++index) {
            const auto* init = declaration.children[index].get();
            if (!init || init->kind != frontend::AstKind::InitDeclarator ||
                init->children.empty() || !init->children.front()) {
                continue;
            }
            const auto* declarator = init->children.front().get();
            const auto name = declarator_name(*declarator);
            if (name.empty()) {
                continue;
            }
            auto frontend_type =
                sema_.declaration_type(specifiers, declarator);
            if (!frontend_type) {
                continue;
            }
            if (frontend_type->kind == frontend::TypeKind::Array &&
                !frontend_type->array_has_count &&
                init->children.size() > 1 && init->children[1]) {
                if (init->children[1]->kind ==
                    frontend::AstKind::InitializerList) {
                    auto inferred =
                        std::make_shared<frontend::Type>(*frontend_type);
                    inferred->array_count =
                        init->children[1]->children.size();
                    inferred->array_has_count = true;
                    frontend_type = inferred;
                } else if (init->children[1]->kind ==
                           frontend::AstKind::StringLiteral) {
                    const auto bytes =
                        decode_string(init->children[1]->text);
                    auto inferred =
                        std::make_shared<frontend::Type>(*frontend_type);
                    inferred->array_count = bytes.size() + 1;
                    inferred->array_has_count = true;
                    frontend_type = inferred;
                }
            }
            const auto type = map_type(frontend_type);
            if (!type) {
                continue;
            }
            const auto id = static_local_counter_++;
            auto* global = module_->add_global(
                "__static_" + std::to_string(id) + "_" + name, type, false, 0);
            ir::Function* static_cleanup_wrapper = nullptr;
            ir::Function* static_cleanup_destructor = nullptr;
            ir::TypePtr static_cleanup_element = nullptr;
            std::uint64_t static_cleanup_count = 1;
            if (type->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(type);
                if (record != ir_records_.end() && record->second) {
                    static_cleanup_destructor =
                        ensure_member_destructor(record->second);
                    static_cleanup_element = type;
                }
            } else if (type->kind == ir::TypeKind::Array) {
                ir::TypePtr element;
                std::uint64_t count = 0;
                if (flatten_record_array(type, element, count)) {
                    const auto record = ir_records_.find(element);
                    if (record != ir_records_.end() && record->second) {
                        static_cleanup_destructor =
                            ensure_member_destructor(record->second);
                        static_cleanup_element = element;
                        static_cleanup_count = count;
                    }
                }
            }
            if (static_cleanup_destructor) {
                const auto void_type = module_->types().void_type();
                const auto function_type = module_->types().function_type(
                    void_type, {}, false);
                const auto wrapper_name =
                    type->kind == ir::TypeKind::Array
                        ? "__krc_static_array_dtor_" +
                              std::to_string(static_array_dtor_counter_++)
                        : "__krc_static_dtor_" +
                              std::to_string(static_local_dtor_counter_++);
                static_cleanup_wrapper = module_->add_function(
                    wrapper_name, function_type, ir::Linkage::Internal, false);
                static_local_cleanups_.push_back(
                    {global, static_cleanup_destructor,
                     static_cleanup_element, static_cleanup_count,
                     static_cleanup_wrapper});
            }
            bool static_cleanup_registered_in_guard = false;
            bool initialized_at_runtime = false;
            // A block-scope static whose type holds a floating-point scalar or a
            // Every pointer-free static aggregate whose initializer folds, and
            // every floating scalar, becomes its byte image, with no guard or
            // run-time store: structs, arrays, unions and nested aggregates of
            // integers, bools, floats and bit-fields. A non-floating scalar
            // keeps its scalar constant form below. Pointers (including
            // references and members hidden by a union/bit-field coverage type)
            // are excluded because a byte image carries no relocation; those
            // keep the guarded store below, as does an initializer with a
            // non-constant part.
            global_frontend_types_[global] = frontend_type;
            const bool pointer_initializer =
                frontend_type_contains_pointer(frontend_type) ||
                type_contains_pointer(type);
            const bool aggregate_image =
                type->kind == ir::TypeKind::Struct ||
                type->kind == ir::TypeKind::Array ||
                type->kind == ir::TypeKind::Union;
            bool initialized_by_data = false;
            if (init->children.size() > 1 && init->children[1] &&
                !pointer_initializer &&
                (type_holds_float(type) || aggregate_image)) {
                std::vector<std::uint8_t> image(ir_size_of(type), 0);
                if (fold_constant_initializer(*init->children[1], type, 0,
                                              image)) {
                    global->initializer = module_->constant_data_array(
                        type, std::move(image));
                    initialized_by_data = true;
                }
            }
            const bool aggregate_initializer =
                !initialized_by_data && init->children.size() > 1 &&
                init->children[1] &&
                ((type->kind == ir::TypeKind::Array &&
                  (init->children[1]->kind ==
                       frontend::AstKind::InitializerList ||
                   init->children[1]->kind ==
                       frontend::AstKind::StringLiteral ||
                   init->children[1]->kind ==
                       frontend::AstKind::ExpressionStatement)) ||
                 (type->kind == ir::TypeKind::Struct &&
                  frontend_type->record &&
                  ((init->children[1]->kind ==
                        frontend::AstKind::InitializerList &&
                    !select_constructor(frontend_type->record->tag, 0)) ||
                   (init->children[1]->kind ==
                        frontend::AstKind::ExpressionStatement &&
                    is_aggregate_record(*frontend_type->record) &&
                    !select_constructor(frontend_type->record->tag, 0)))));
            if (aggregate_initializer) {
                auto* guard = module_->add_global(
                    "__static_guard_" + std::to_string(id),
                    module_->types().int_type(8), false, 0);
                guard->initializer =
                    module_->constant_int(module_->types().int_type(8), 0);
                auto* guard_value = builder_.create_load(
                    module_->types().int_type(8), guard, false, 0,
                    "static.guard");
                auto* zero =
                    module_->constant_int(module_->types().int_type(8), 0);
                auto* condition = builder_.create_icmp(
                    ir::ICmpPredicate::Eq, guard_value, zero, "static.cmp");
                auto* init_block = current_function_->add_block(
                    "static.init." + std::to_string(id));
                auto* end_block = current_function_->add_block(
                    "static.end." + std::to_string(id));
                emit_conditional_branch(condition, init_block, end_block);
                builder_.set_insert_point(init_block);
                builder_.create_store(
                    module_->constant_int(module_->types().int_type(8), 1),
                    guard);
                emit_initializer(*init->children[1], global, type);
                if (static_cleanup_wrapper) {
                    emit_static_cleanup_registration(static_cleanup_wrapper);
                    static_cleanup_registered_in_guard = true;
                }
                emit_branch(end_block);
                builder_.set_insert_point(end_block);
            }
            if (!initialized_by_data && init->children.size() > 1 &&
                init->children[1]) {
                bool scalar_initialized = false;
                if (ir::is_integer(type)) {
                    // An integer-typed static scalar takes its data value from the
                    // same C conversion the file-scope path uses, so a _Bool from
                    // a constant float or cast needs no guard and no run-time
                    // store either.
                    std::int64_t value = 0;
                    if (fold_scalar_to_integer(*init->children[1], type,
                                               value)) {
                        global->initializer =
                            module_->constant_int(type, value);
                        scalar_initialized = true;
                    }
                } else if (ir::is_pointer(type)) {
                    long long constant = 0;
                    if (sema_.evaluate_constant_expression(*init->children[1],
                                                           constant)) {
                        global->initializer =
                            module_->constant_int(type, constant);
                        scalar_initialized = true;
                    }
                }
                if (!scalar_initialized &&
                    (ir::is_integer(type) || ir::is_pointer(type) ||
                     ir::is_float(type))) {
                    initialized_at_runtime = true;
                    auto* guard = module_->add_global(
                        "__static_guard_" + std::to_string(id), module_->types().int_type(8),
                        false, 0);
                    guard->initializer =
                        module_->constant_int(module_->types().int_type(8), 0);
                    auto* guard_value = builder_.create_load(
                        module_->types().int_type(8), guard, false, 0, "static.guard");
                    auto* zero = module_->constant_int(module_->types().int_type(8), 0);
                    auto* condition = builder_.create_icmp(
                        ir::ICmpPredicate::Eq, guard_value, zero,
                        "static.cmp");
                    auto* init_block = current_function_->add_block(
                        "static.init." + std::to_string(id));
                    auto* end_block = current_function_->add_block(
                        "static.end." + std::to_string(id));
                    emit_conditional_branch(condition, init_block, end_block);
                    builder_.set_insert_point(init_block);
                    builder_.create_store(
                        module_->constant_int(module_->types().int_type(8), 1), guard);
                    auto value = emit_expression(*init->children[1]);
                    if (value.value) {
                        builder_.create_store(
                            promote(value.value, value.type, type), global);
                    }
                    emit_branch(end_block);
                    builder_.set_insert_point(end_block);
                }
            }
            static_cast<void>(initialized_at_runtime);
            if (!initialized_by_data && type->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(type);
                if (record != ir_records_.end() && record->second) {
                    std::vector<const frontend::AstNode*> argument_nodes;
                    if (init->children.size() > 1 && init->children[1] &&
                        init->children[1]->kind ==
                            frontend::AstKind::ExpressionStatement) {
                        for (const auto& argument :
                             init->children[1]->children) {
                            argument_nodes.push_back(argument.get());
                        }
                    }
                    auto* constructor = select_constructor(
                        record->second->tag, argument_nodes.size());
                    if (!constructor) {
                        constructor =
                            select_constructor(record->second->tag, 0);
                    }
                    if (constructor) {
                        auto* guard = module_->add_global(
                            "__static_guard_" + std::to_string(id),
                            module_->types().int_type(8), false, 0);
                        guard->initializer = module_->constant_int(
                            module_->types().int_type(8), 0);
                        auto* guard_value = builder_.create_load(
                            module_->types().int_type(8), guard, false, 0,
                            "static.guard");
                        auto* zero = module_->constant_int(
                            module_->types().int_type(8), 0);
                        auto* condition = builder_.create_icmp(
                            ir::ICmpPredicate::Eq, guard_value, zero,
                            "static.cmp");
                        auto* init_block = current_function_->add_block(
                            "static.init." + std::to_string(id));
                        auto* end_block = current_function_->add_block(
                            "static.end." + std::to_string(id));
                        emit_conditional_branch(condition, init_block,
                                                end_block);
                        builder_.set_insert_point(init_block);
                        builder_.create_store(
                            module_->constant_int(
                                module_->types().int_type(8), 1),
                            guard);
                        auto* self = static_cast<ir::Value*>(global);
                        if (self->type != constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                constructor->type->parameters[0], {self},
                                "static.this");
                        }
                        std::vector<ir::Value*> arguments{self};
                        for (std::size_t argument_index = 0;
                             argument_index < argument_nodes.size();
                             ++argument_index) {
                            if (!argument_nodes[argument_index]) {
                                continue;
                            }
                            auto argument = emit_by_value_argument(
                                *argument_nodes[argument_index],
                                frontend_parameter_type(constructor,
                                                        argument_index),
                                argument_index + 1 <
                                        constructor->type->parameters.size()
                                    ? constructor
                                          ->type->parameters[argument_index + 1]
                                    : nullptr);
                            if (!argument.value) {
                                continue;
                            }
                            const auto parameter_index = argument_index + 1;
                            if (parameter_index <
                                constructor->type->parameters.size()) {
                                argument.value = promote(
                                    argument.value, argument.type,
                                    constructor->type
                                        ->parameters[parameter_index]);
                            }
                            arguments.push_back(argument.value);
                        }
                        create_call_instruction(constructor,
                                             std::move(arguments), nullptr,
                                             "static.ctor");
                        if (static_cleanup_wrapper) {
                            emit_static_cleanup_registration(
                                static_cleanup_wrapper);
                            static_cleanup_registered_in_guard = true;
                        }
                        emit_branch(end_block);
                        builder_.set_insert_point(end_block);
                    }
                }
            }
            if (!aggregate_initializer && init->children.size() <= 1 &&
                type->kind == ir::TypeKind::Array) {
                ir::TypePtr element;
                std::uint64_t count = 0;
                if (flatten_record_array(type, element, count)) {
                    const auto record = ir_records_.find(element);
                    if (record != ir_records_.end() && record->second) {
                        auto* constructor =
                            ensure_default_constructor(record->second);
                        if (constructor) {
                            auto* guard = module_->add_global(
                                "__static_array_guard_" +
                                    std::to_string(id),
                                module_->types().int_type(8), false, 0);
                            guard->initializer = module_->constant_int(
                                module_->types().int_type(8), 0);
                            auto* guard_value = builder_.create_load(
                                module_->types().int_type(8), guard, false, 0,
                                "static.array.guard");
                            auto* zero = module_->constant_int(
                                module_->types().int_type(8), 0);
                            auto* condition = builder_.create_icmp(
                                ir::ICmpPredicate::Eq, guard_value, zero,
                                "static.array.cmp");
                            auto* init_block = current_function_->add_block(
                                "static.array.init." + std::to_string(id));
                            auto* end_block = current_function_->add_block(
                                "static.array.end." + std::to_string(id));
                            emit_conditional_branch(condition, init_block,
                                                    end_block);
                            builder_.set_insert_point(init_block);
                            builder_.create_store(
                                module_->constant_int(
                                    module_->types().int_type(8), 1),
                                guard);
                            emit_array_constructors(
                                global, type, element, count, constructor,
                                "static.array.ctor");
                            if (static_cleanup_wrapper) {
                                emit_static_cleanup_registration(
                                    static_cleanup_wrapper);
                                static_cleanup_registered_in_guard = true;
                            }
                            emit_branch(end_block);
                            builder_.set_insert_point(end_block);
                        }
                    }
                }
            }
            // A block-scope static object or array with a destructor registers
            // its wrapper only when its declaration executes. A constant data
            // image has no construction guard, so a registration-only guard
            // records the first execution without touching the initialized bytes.
            if (static_cleanup_wrapper &&
                !static_cleanup_registered_in_guard) {
                auto* guard = module_->add_global(
                    "__static_dtor_guard_" + std::to_string(id),
                    module_->types().int_type(8), false, 0);
                guard->initializer = module_->constant_int(
                    module_->types().int_type(8), 0);
                auto* guard_value = builder_.create_load(
                    module_->types().int_type(8), guard, false, 0,
                    "static.dtor.guard");
                auto* zero = module_->constant_int(
                    module_->types().int_type(8), 0);
                auto* condition = builder_.create_icmp(
                    ir::ICmpPredicate::Eq, guard_value, zero,
                    "static.dtor.cmp");
                auto* init_block = current_function_->add_block(
                    "static.dtor.init." + std::to_string(id));
                auto* end_block = current_function_->add_block(
                    "static.dtor.end." + std::to_string(id));
                emit_conditional_branch(condition, init_block, end_block);
                builder_.set_insert_point(init_block);
                builder_.create_store(
                    module_->constant_int(
                        module_->types().int_type(8), 1),
                    guard);
                emit_static_cleanup_registration(static_cleanup_wrapper);
                emit_branch(end_block);
                builder_.set_insert_point(end_block);
            }
            declare_local(name, LocalBinding{global, type, frontend_type});
        }
        return;
    }
    if (has_label(specifiers, "extern")) {
        error(declaration.location,
              "local extern variables are not implemented yet");
        return;
    }
    if (declaration.children.size() > 1 && declaration.children[1] &&
        declaration.children[1]->kind == frontend::AstKind::StructuredBinding) {
        const auto& binding = *declaration.children[1];
        if (binding.children.empty()) {
            return;
        }
        const auto* initializer = binding.children.back().get();
        auto source = initializer ? emit_lvalue(*initializer) : Expression{};
        if (!source.value || !source.type ||
            (source.type->kind != ir::TypeKind::Struct &&
             source.type->kind != ir::TypeKind::Array)) {
            error(declaration.location, "structured binding requires a struct initializer");
            return;
        }
        if (source.type->kind == ir::TypeKind::Array) {
            for (std::size_t index = 0; index + 1 < binding.children.size(); ++index) {
                const auto* name_node = binding.children[index].get();
                if (!name_node || !source.type->element ||
                    index >= source.type->count) {
                    continue;
                }
                auto* zero = module_->constant_int(int_type(), 0);
                auto* element_index = module_->constant_int(
                    int_type(), static_cast<std::int64_t>(index));
                auto* element = builder_.create_gep(
                    source.type, source.value, {zero, element_index}, false,
                    "binding.element");
                element->type =
                    module_->types().pointer_type(source.type->element);
                auto* storage = builder_.create_alloca(
                    source.type->element, 0, name_node->text + ".binding");
                builder_.create_store(
                    builder_.create_load(source.type->element, element, false, 0,
                                         "binding.load"),
                    storage);
                declare_local(name_node->text,
                              LocalBinding{storage, source.type->element, nullptr});
            }
            return;
        }
        const frontend::TypePtr frontend_type =
            initializer && initializer->kind == frontend::AstKind::Identifier
                ? (lookup_local(initializer->text)
                       ? lookup_local(initializer->text)->frontend_type
                       : nullptr)
                : nullptr;
        const frontend::RecordInfo* record = nullptr;
        if (frontend_type && frontend_type->kind == frontend::TypeKind::Record) {
            record = frontend_type->record.get();
        }
        for (std::size_t index = 0; index + 1 < binding.children.size(); ++index) {
            const auto* name_node = binding.children[index].get();
            if (!name_node || index >= source.type->fields.size()) {
                continue;
            }
            auto* zero = module_->constant_int(int_type(), 0);
            auto* field_index =
                module_->constant_int(int_type(), static_cast<std::int64_t>(index));
            auto* field = builder_.create_gep(source.type, source.value,
                                              {zero, field_index}, false,
                                              name_node->text + ".binding");
            field->type = module_->types().pointer_type(source.type->fields[index]);
            frontend::TypePtr field_frontend;
            if (record && index < record->members.size()) {
                field_frontend = record->members[index].type;
            }
            declare_local(name_node->text,
                          LocalBinding{field, source.type->fields[index], field_frontend});
        }
        return;
    }
    for (std::size_t index = 1; index < declaration.children.size(); ++index) {
        const auto* init = declaration.children[index].get();
        if (!init || init->kind != frontend::AstKind::InitDeclarator ||
            init->children.empty()) {
            continue;
        }
        const auto* declarator = init->children.front().get();
        if (!declarator) {
            continue;
        }
        auto frontend_type = sema_.declaration_type(specifiers, declarator);
        if (has_label(specifiers, "auto") && init->children.size() > 1 &&
            init->children[1]) {
            bool inferred_from_local = false;
            if (init->children[1]->kind == frontend::AstKind::Identifier) {
                if (auto* local = lookup_local(init->children[1]->text)) {
                    frontend_type = local->frontend_type;
                    inferred_from_local = true;
                }
            }
            if (!inferred_from_local) {
                frontend_type = sema_.expression_type(*init->children[1]);
            }
        }
        std::function<frontend::TypePtr(const frontend::AstNode&)>
            infer_decltype;
        infer_decltype = [&](const frontend::AstNode& node)
            -> frontend::TypePtr {
            switch (node.kind) {
            case frontend::AstKind::Identifier:
                if (auto* local = lookup_local(node.text)) {
                    return local->frontend_type;
                }
                return nullptr;
            case frontend::AstKind::IntegerLiteral:
                return std::find(node.labels.begin(), node.labels.end(),
                                 "bool-literal") != node.labels.end()
                           ? sema_.type_named("bool")
                           : sema_.type_named("int");
            case frontend::AstKind::FloatLiteral:
                return sema_.type_named("double");
            case frontend::AstKind::CastExpression:
                return node.children.empty() || !node.children.front()
                           ? nullptr
                           : sema_.type_from_type_name(
                                 *node.children.front());
            case frontend::AstKind::BinaryExpression: {
                if (node.children.size() < 2) {
                    return nullptr;
                }
                const auto left = infer_decltype(*node.children[0]);
                const auto right = infer_decltype(*node.children[1]);
                if ((left && left->kind == frontend::TypeKind::Double) ||
                    (right && right->kind == frontend::TypeKind::Double)) {
                    return sema_.type_named("double");
                }
                if ((left && left->kind == frontend::TypeKind::Float) ||
                    (right && right->kind == frontend::TypeKind::Float)) {
                    return sema_.type_named("float");
                }
                return left ? left : right;
            }
            default:
                return nullptr;
            }
        };
        for (const auto& specifier : specifiers.children) {
            if (specifier && specifier->kind == frontend::AstKind::TypeName &&
                specifier->text == "decltype" &&
                !specifier->children.empty() &&
                specifier->children.front()) {
                if (const auto inferred =
                        infer_decltype(*specifier->children.front())) {
                    frontend_type = inferred;
                }
            }
        }
        if (!frontend_type) {
            continue;
        }
        if (frontend_type->kind == frontend::TypeKind::Array &&
            !frontend_type->array_has_count && init->children.size() > 1 &&
            init->children[1] &&
            init->children[1]->kind == frontend::AstKind::StringLiteral) {
            const auto bytes = decode_string(init->children[1]->text);
            auto inferred = std::make_shared<frontend::Type>(*frontend_type);
            inferred->array_count = bytes.size() + 1;
            inferred->array_has_count = true;
            frontend_type = inferred;
        }
        const auto type = map_type(frontend_type);
        const auto name = declarator_name(*declarator);
        if (name.empty()) {
            error(declarator->location, "local declaration has no name");
            continue;
        }
        if (init->children.size() > 1 && init->children[1] &&
            init->children[1]->kind == frontend::AstKind::LambdaExpression &&
            (!init->children[1]->labels.empty() ||
             init->children[1]->children.size() > 2)) {
            auto value = emit_lambda(*init->children[1]);
            if (!value.value) {
                continue;
            }
            auto* storage = builder_.create_alloca(value.type, 0, name + ".closure");
            builder_.create_store(value.value, storage);
            declare_local(name, LocalBinding{storage, value.type, frontend_type});
            const auto metadata = lambda_metadata_.find(init->children[1].get());
            if (metadata != lambda_metadata_.end()) {
                lambda_locals_[name] = metadata->second;
            }
            continue;
        }
        auto* address =
            builder_.create_alloca(type, alignment_of(specifiers, frontend_type),
                                   name + ".addr");
        declare_local(name, LocalBinding{address, type, frontend_type});
        if (type && type->kind == ir::TypeKind::Array &&
            init->children.size() <= 1) {
            ir::TypePtr element;
            std::uint64_t count = 0;
            if (flatten_record_array(type, element, count)) {
                const auto record = ir_records_.find(element);
                if (record != ir_records_.end() && record->second) {
                    // A record whose default member initializers, base or virtual
                    // dispatch need construction has a synthesized default
                    // constructor; every flattened element must run it.
                    auto* constructor =
                        ensure_default_constructor(record->second);
                    if (constructor) {
                        emit_array_constructors(
                            address, type, element, count, constructor,
                            "array.constructor");
                    }
                }
            }
        }
        if (frontend_type && frontend_type->kind == frontend::TypeKind::Record &&
            frontend_type->record && frontend_type->record->polymorphic) {
            emit_vtable_init(address, type);
        }
        if (frontend_type && frontend_type->is_reference) {
            if (init->children.size() > 1 && init->children[1]) {
                Expression target;
                if (is_move_call(*init->children[1])) {
                    // A move names the source object; binding a reference to it
                    // aliases that object, not a temporary copy of its value.
                    target = emit_lvalue(*init->children[1]);
                } else if (init->children[1]->kind ==
                    frontend::AstKind::CallExpression) {
                    // A record value is its address, and a reference-returning
                    // call answers with one, so the binding names the object
                    // rather than a copy of it (ADR 0036).
                    auto value = emit_expression(*init->children[1]);
                    if (value.value && value.type &&
                        (value.type->kind == ir::TypeKind::Struct ||
                         (address->type && address->type->element &&
                          ir::same_type(value.type,
                                         address->type->element)))) {
                        target.value = value.value;
                        target.type = value.type;
                    }
                } else {
                    target = emit_lvalue(*init->children[1]);
                }
                if (target.value) {
                    // The slot is a pointer to the referenced type, so the value
                    // stored into it is compared with the slot's element. Two
                    // structurally identical IR types are the same type even when
                    // the pointers differ (ADR 0036).
                    if (address->type && address->type->element &&
                        !ir::same_type(target.value->type,
                                       address->type->element)) {
                        target.value = builder_.create(
                            ir::Opcode::BitCast, address->type->element,
                            {target.value}, "reference.cast");
                    }
                    builder_.create_store(target.value, address);
                }
            }
            continue;
        }
        if (init->children.size() > 1 && init->children[1] &&
            type && type->kind == ir::TypeKind::Struct &&
            init->children[1]->kind == frontend::AstKind::CallExpression &&
            !init->children[1]->children.empty() &&
            init->children[1]->children.front() &&
            init->children[1]->children.front()->kind ==
                frontend::AstKind::Identifier &&
            functions_.contains(
                init->children[1]->children.front()->text)) {
            auto value = emit_expression(*init->children[1]);
            if (value.value && value.type == type) {
                builder_.create_store(value.value, address);
                continue;
            }
        }
        if (init->children.size() > 1 && init->children[1] &&
            init->children[1]->kind == frontend::AstKind::ExpressionStatement &&
            std::find(init->children[1]->labels.begin(),
                      init->children[1]->labels.end(), "braced") !=
                init->children[1]->labels.end() &&
            type && type->kind == ir::TypeKind::Array) {
            // Direct-list-initialised local array (`T a[N]{...}`): the brace
            // elements are an aggregate list, not a single parenthesised value.
            emit_initializer(*init->children[1], address, type);
            continue;
        }
        if (init->children.size() > 1 && init->children[1] &&
            init->children[1]->kind == frontend::AstKind::ExpressionStatement &&
            type && type->kind != ir::TypeKind::Struct) {
            // `int x(7)` initializes a scalar directly from the single value in
            // the parenthesis.
            const auto& scalar_arguments = init->children[1]->children;
            if (scalar_arguments.empty()) {
                // `T x = T();` value-initialises the scalar: zero for arithmetic
                // and bool, null for a pointer. The parser represents the empty
                // functional cast as an empty ExpressionStatement initializer.
                emit_zero_initializer(address, type);
            } else if (scalar_arguments.size() == 1 && scalar_arguments.front()) {
                auto value = emit_expression(*scalar_arguments.front());
                if (value.value) {
                    value.value = promote(value.value, value.type, type);
                    builder_.create_store(value.value, address);
                }
            } else {
                error(declaration.location,
                      "parenthesized initializer takes exactly one value");
            }
            continue;
        }
        if (init->children.size() > 1 && init->children[1] &&
            init->children[1]->kind == frontend::AstKind::ExpressionStatement &&
            type && type->kind == ir::TypeKind::Struct) {
            const auto record = ir_records_.find(type);
            ir::Function* constructor = nullptr;
            const auto& argument_nodes = init->children[1]->children;
            int reference_mode = 0;
            if (!argument_nodes.empty() && argument_nodes.front()) {
                if (argument_nodes.front()->kind == frontend::AstKind::Identifier) {
                    if (auto* local = lookup_local(argument_nodes.front()->text)) {
                        // A reference mode of 1 asks for a **copy construction**, so it
                        // applies only when the argument is a record of this very type.
                        // Setting it for any record lvalue made `Consumer consumer(large)`
                        // ask for a reference parameter and refuse the by-value
                        // constructor it actually has.
                        const bool same_record =
                            type && type->kind == ir::TypeKind::Struct &&
                            record != ir_records_.end() && record->second &&
                            local->frontend_type &&
                            local->frontend_type->kind == frontend::TypeKind::Record &&
                            local->frontend_type->record &&
                            local->frontend_type->record->tag == record->second->tag;
                        if (same_record) {
                            reference_mode = 1;
                        }
                    }
                } else if (argument_nodes.front()->kind ==
                               frontend::AstKind::CastExpression &&
                           !argument_nodes.front()->children.empty() &&
                           argument_nodes.front()->children.front()) {
                    const auto cast_type = sema_.type_from_type_name(
                        *argument_nodes.front()->children.front());
                    if (cast_type && cast_type->is_rvalue_reference) {
                        reference_mode = 2;
                    }
                } else if (is_move_call(*argument_nodes.front())) {
                    reference_mode = 2;
                }
            }
            if (record != ir_records_.end()) {
                std::vector<const frontend::AstNode*> constructor_arguments;
                constructor_arguments.reserve(argument_nodes.size());
                for (const auto& argument : argument_nodes) {
                    constructor_arguments.push_back(argument.get());
                }
                constructor = select_constructor(
                    record->second->tag, constructor_arguments, reference_mode);
            }
            const auto braced_label =
                std::find(init->children[1]->labels.begin(),
                          init->children[1]->labels.end(), "braced");
            if (!constructor && braced_label != init->children[1]->labels.end() &&
                record != ir_records_.end() && record->second &&
                is_aggregate_record(*record->second)) {
                // A direct-list-initialised aggregate (`T x{...}`) uses the same
                // aggregate lowering as `T x = {...}`: explicit elements are
                // written, omitted members take their DMI (or are value-
                // initialized), and bit-field members go through the packed bit
                // writer. The old field loop here treated a single expression as
                // a copy of a temporary and stored bit-fields as whole fields.
                emit_initializer(*init->children[1], address, type);
                continue;
            }
            if (!constructor) {
            }
            if (!constructor) {
                if (argument_nodes.size() == 1 && argument_nodes.front()) {
                    // A record is copied field by field from its own address. A
                    // whole-record load and store moves only the first word in
                    // the backends, which is why a two-field copy kept its first
                    // field and zeroed the rest. A temporary has no address, so
                    // the value path below still handles it.
                    // Only an expression that names a place can be copied from an
                    // address; mit_lvalue reports an error on anything else, so
                    // the shape is checked first and a literal argument keeps the
                    // value path.
                    const auto argument_kind = argument_nodes.front()->kind;
                    const bool lvalue_shaped =
                        argument_kind == frontend::AstKind::Identifier ||
                        argument_kind == frontend::AstKind::MemberExpression ||
                        argument_kind == frontend::AstKind::CallExpression ||
                        (argument_kind == frontend::AstKind::UnaryExpression &&
                         argument_nodes.front()->text == "*");
                    if (lvalue_shaped &&
                        (type->kind == ir::TypeKind::Struct ||
                         type->kind == ir::TypeKind::Array)) {
                        auto source = emit_lvalue(*argument_nodes.front());
                        if (source.value) {
                            emit_copy_construct(address, source.value, type);
                            // The object now exists, so its destructor has to run at
                            // scope exit exactly as it would had a constructor made it.
                            // Skipping that registration leaked every copy of a class
                            // that declares a destructor: two objects, one destructor.
                            if (type->kind == ir::TypeKind::Struct &&
                                record != ir_records_.end() && record->second) {
                                if (ir::Function* cleanup =
                                        ensure_member_destructor(record->second)) {
                                    local_cleanups_.push_back(
                                        {address, cleanup, 1, nullptr});
                                    note_scope_cleanup();
                                }
                            }
                            continue;
                        }
                    }
                    auto value = emit_expression(*argument_nodes.front());
                    if (value.value && value.type == type) {
                        builder_.create_store(value.value, address);
                        continue;
                    }
                }
                if (record != ir_records_.end() && argument_nodes.empty()) {
                    // `S s = S();` value-initialises the object. A class with a
                    // default constructor (declared or synthesized for bases,
                    // virtual dispatch or default member initializers) runs it; a
                    // trivial aggregate is zero-initialised.
                    ir::Function* default_constructor =
                        select_constructor(record->second->tag, 0, 0);
                    if (!default_constructor) {
                        default_constructor =
                            ensure_default_constructor(record->second);
                    }
                    if (default_constructor) {
                        create_call_instruction(default_constructor, {address},
                                                nullptr, "value.init.ctor");
                    } else {
                        emit_zero_initializer(address, type);
                    }
                    continue;
                }
                if (record != ir_records_.end() && !argument_nodes.empty()) {
                    for (std::size_t field_position = 0;
                         field_position < type->fields.size(); ++field_position) {
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* field_index = module_->constant_int(
                            int_type(), static_cast<std::int64_t>(field_position));
                        auto* field = builder_.create_gep(
                            type, address, {zero, field_index}, false,
                            "brace.field");
                        field->type =
                            module_->types().pointer_type(type->fields[field_position]);
                        if (field_position < argument_nodes.size() &&
                            argument_nodes[field_position]) {
                            emit_initializer(*argument_nodes[field_position], field,
                                             type->fields[field_position]);
                        } else {
                            emit_zero_initializer(field, type->fields[field_position]);
                        }
                    }
                    continue;
                }
                error(declaration.location, "constructor-initialized class has no constructor");
                continue;
            }
            std::vector<ir::Value*> arguments{address};
            for (std::size_t argument_index = 0; argument_index < argument_nodes.size();
                 ++argument_index) {
                if (!argument_nodes[argument_index]) {
                    continue;
                }
                const auto parameter_index = argument_index + 1;
                bool reference_parameter = false;
                if (parameter_index < constructor->type->parameters.size()) {
                    const auto ast_type = function_ast_types_.find(constructor);
                    if (ast_type != function_ast_types_.end() && ast_type->second &&
                        argument_index < ast_type->second->parameters.size() &&
                        ast_type->second->parameters[argument_index] &&
                        ast_type->second->parameters[argument_index]->is_reference) {
                        reference_parameter = true;
                    }
                }
                auto argument = reference_parameter
                                    ? emit_expression(*argument_nodes[argument_index])
                                    : emit_by_value_argument(
                                          *argument_nodes[argument_index],
                                          frontend_parameter_type(constructor,
                                                                  argument_index),
                                          parameter_index <
                                                  constructor->type->parameters.size()
                                              ? constructor->type->parameters[parameter_index]
                                              : nullptr);
                if (!argument.value) {
                    break;
                }
                if (parameter_index < constructor->type->parameters.size()) {
                    if (reference_parameter) {
                        const frontend::AstNode* source = argument_nodes[argument_index].get();
                        if (source && source->kind == frontend::AstKind::CastExpression &&
                            source->children.size() > 1 && source->children[1]) {
                            source = source->children[1].get();
                        } else if (source && is_move_call(*source)) {
                            const auto& move_arguments = source->children[1]->children;
                            if (!move_arguments.empty() && move_arguments.front()) {
                                source = move_arguments.front().get();
                            }
                        }
                        if (source) {
                            auto address_argument = emit_lvalue(*source);
                            if (address_argument.value) {
                                argument = address_argument;
                                argument.type = argument.value->type;
                            }
                        }
                    }
                    argument.value = promote(argument.value, argument.type,
                                             constructor->type->parameters[parameter_index]);
                }
                arguments.push_back(argument.value);
            }
            create_call_instruction(constructor, std::move(arguments), nullptr, "ctor.call");
        } else if (init->children.size() > 1 && init->children[1]) {
            bool copied = false;
            bool move_source = false;
            if (type && type->kind == ir::TypeKind::Struct &&
                init->children[1]->kind == frontend::AstKind::CastExpression &&
                init->children[1]->children.size() > 1 &&
                init->children[1]->children.front()) {
                const auto cast_type = sema_.type_from_type_name(
                    *init->children[1]->children.front());
                move_source = cast_type && cast_type->is_rvalue_reference;
            } else if (is_move_call(*init->children[1])) {
                move_source = true;
            }
            if (type && type->kind == ir::TypeKind::Struct &&
                (init->children[1]->kind == frontend::AstKind::Identifier ||
                 move_source)) {
                const auto record = ir_records_.find(type);
                if (record != ir_records_.end()) {
                    // The source's record type decides whether this is a copy
                    // (`atomic<Pair> b(a)`) or a conversion (`atomic<Pair> a =
                    // pair`, where the value constructor takes the Pair).
                    const frontend::AstNode* source_node = init->children[1].get();
                    if (move_source && is_move_call(*init->children[1]) &&
                        init->children[1]->children.size() > 1 &&
                        init->children[1]->children[1] &&
                        !init->children[1]->children[1]->children.empty()) {
                        source_node =
                            init->children[1]->children[1]->children.front().get();
                    } else if (move_source &&
                               init->children[1]->kind ==
                                   frontend::AstKind::CastExpression &&
                               init->children[1]->children.size() > 1) {
                        source_node = init->children[1]->children[1].get();
                    }
                    auto source_frontend = expression_frontend_type(*source_node);
                    while (source_frontend && source_frontend->is_reference &&
                           source_frontend->element) {
                        source_frontend = source_frontend->element;
                    }
                    const bool same_record_source =
                        !source_frontend ||
                        source_frontend->kind != frontend::TypeKind::Record ||
                        !source_frontend->record ||
                        source_frontend->record->tag == record->second->tag;
                    auto source = emit_lvalue(
                        move_source
                            ? (is_move_call(*init->children[1])
                                   ? *init->children[1]->children[1]->children.front()
                                   : *init->children[1]->children[1])
                            : *init->children[1]);
                    auto* copy_constructor = select_constructor(
                        record->second->tag, 1, move_source ? 2 : 1);
                    if (same_record_source && copy_constructor && source.value) {
                        std::vector<ir::Value*> arguments{address,
                                                          source.value};
                        if (arguments[0]->type !=
                            copy_constructor->type->parameters[0]) {
                            arguments[0] = builder_.create(
                                ir::Opcode::BitCast,
                                copy_constructor->type->parameters[0],
                                {arguments[0]}, "ctor.this");
                        }
                        create_call_instruction(copy_constructor, std::move(arguments),
                                             nullptr, "copy.ctor");
                        copied = true;
                    } else if (!same_record_source && source.value) {
                        // A different record source selects a converting
                        // constructor, not the copy constructor.
                        auto* converting =
                            select_constructor(record->second->tag, 1, 0);
                        if (converting && converting->type &&
                            converting->type->parameters.size() > 1) {
                            auto argument = emit_by_value_argument(
                                *init->children[1],
                                frontend_parameter_type(converting, 0),
                                converting->type->parameters[1]);
                            if (argument.value) {
                                argument.value = promote(
                                    argument.value, argument.type,
                                    converting->type->parameters[1]);
                                auto* self = address;
                                if (self->type !=
                                    converting->type->parameters[0]) {
                                    self = builder_.create(
                                        ir::Opcode::BitCast,
                                        converting->type->parameters[0],
                                        {self}, "ctor.this");
                                }
                                create_call_instruction(
                                    converting, {self, argument.value},
                                    nullptr, "converting.ctor");
                                copied = true;
                            }
                        }
                    }
                }
            }
            // No copy constructor was available and the initializer names an object of
            // the same record type. Copy the fields instead of falling through to the
            // constructor path below, which selected an arity-one **converting**
            // constructor and passed the record where its parameter type belonged --
            // the `call argument type mismatch` the IR verifier reported for
            // `Counter copy(original)` on a class that declares a destructor. The
            // copy is the C++ implicit copy: a nested subobject that declares its own
            // copy constructor still gets it called.
            if (!copied && type && type->kind == ir::TypeKind::Struct &&
                init->children.size() > 1 && init->children[1] &&
                init->children[1]->kind == frontend::AstKind::Identifier) {
                const auto source = emit_lvalue(*init->children[1]);
                if (source.value && source.value->type &&
                    source.value->type->kind == ir::TypeKind::Pointer &&
                    source.value->type->element == type) {
                    emit_copy_construct(address, source.value, type);
                    copied = true;
                }
            }
            if (!copied) {
                emit_initializer(*init->children[1], address, type,
                                 frontend_type && frontend_type->is_volatile);
            }
        } else if (type && type->kind == ir::TypeKind::Struct) {
            const auto record = ir_records_.find(type);
            ir::Function* constructor = nullptr;
            if (record != ir_records_.end()) {
                constructor = select_constructor(record->second->tag, 0);
                if (!constructor) {
                    constructor = ensure_default_constructor(record->second);
                }
            }
            if (!constructor && record != ir_records_.end()) {
                constructor = ensure_default_constructor(record->second);
            }
            // A constructor that exists only as a class template pattern's declaration
            // has no body to call: pattern bodies are written for stub types and are
            // never built (ADR 0032). An instance with no members has nothing to
            // construct, so the call is skipped. Emitting it left `std::tuple<> empty;`
            // bound to the pattern's `tuple_ctor_0_value`, which nothing defines.
            if (constructor && constructor->declaration &&
                record->second->members.empty()) {
                constructor = nullptr;
            }
            if (constructor) {
                auto* constructor_this = address;
                if (constructor_this->type != constructor->type->parameters[0]) {
                    constructor_this = builder_.create(
                        ir::Opcode::BitCast, constructor->type->parameters[0],
                        {constructor_this}, "ctor.this");
                }
                create_call_instruction(constructor, {constructor_this}, nullptr, "ctor.call");
            } else if (record != ir_records_.end()) {
                std::vector<const frontend::RecordInfo*> levels;
                for (auto* current = record->second; current != nullptr;
                     current = current->base && current->base->record
                                   ? current->base->record.get()
                                   : nullptr) {
                    levels.push_back(current);
                }
                if (record->second->base &&
                    record->second->base->kind ==
                        frontend::TypeKind::Record &&
                    record->second->base->record) {
                    auto* base_constructor = select_constructor(
                        record->second->base->record->tag, 0);
                    if (base_constructor) {
                        auto* base_this = address;
                        if (base_this->type !=
                            base_constructor->type->parameters[0]) {
                            base_this = builder_.create(
                                ir::Opcode::BitCast,
                                base_constructor->type->parameters[0],
                                {base_this}, "default.base.this");
                        }
                        create_call_instruction(base_constructor, {base_this},
                                             nullptr, "default.base.ctor");
                    }
                }
                std::reverse(levels.begin(), levels.end());
                for (const auto* level : levels) {
                    const auto level_type = record_types_.find(level);
                    if (level_type == record_types_.end()) {
                        continue;
                    }
                    for (std::size_t member_index = 0;
                         member_index < level->members.size();
                         ++member_index) {
                        const auto& member = level->members[member_index];
                        const auto named = std::find(type->field_names.begin(),
                                                     type->field_names.end(),
                                                     member.name);
                        if (named == type->field_names.end()) {
                            continue;
                        }
                        const auto position = static_cast<std::size_t>(
                            std::distance(type->field_names.begin(), named));
                        if (position >= type->fields.size()) {
                            continue;
                        }
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* field_index = module_->constant_int(
                            int_type(),
                            static_cast<std::int64_t>(position));
                        auto* field = builder_.create_gep(
                            type, address, {zero, field_index}, false,
                            "default.field");
                        field->type = module_->types().pointer_type(
                            type->fields[position]);
                        if (member.default_initializer &&
                            !member.default_initializer->children.empty() &&
                            member.default_initializer->children.front()) {
                            emit_member_initializer(
                                field, type->fields[position], *level,
                                member_index,
                                *member.default_initializer->children.front());
                            continue;
                        }
                        if (member.type &&
                            member.type->kind == frontend::TypeKind::Array &&
                            member.type->element &&
                            member.type->element->record) {
                            const auto element_record = ir_records_.find(
                                type->fields[position]->element);
                            if (element_record != ir_records_.end() &&
                                element_record->second) {
                                auto* element_constructor = select_constructor(
                                    element_record->second->tag, 0);
                                if (element_constructor) {
                                    for (std::uint64_t element_position = 0;
                                         element_position <
                                         type->fields[position]->count;
                                         ++element_position) {
                                        auto* element_index =
                                            module_->constant_int(
                                                int_type(),
                                                static_cast<std::int64_t>(
                                                    element_position));
                                        auto* element =
                                            builder_.create_gep(
                                                type->fields[position], field,
                                                {zero, element_index}, false,
                                                "member.ctor.element");
                                        element->type =
                                            module_->types().pointer_type(
                                                type->fields[position]
                                                    ->element);
                                        auto* self = element;
                                        if (self->type !=
                                            element_constructor->type
                                                ->parameters[0]) {
                                            self = builder_.create(
                                                ir::Opcode::BitCast,
                                                element_constructor->type
                                                    ->parameters[0],
                                                {self}, "member.ctor.this");
                                        }
                                        create_call_instruction(
                                            element_constructor, {self},
                                            nullptr, "member.ctor");
                                    }
                                }
                            }
                            continue;
                        }
                        if (!member.type ||
                            member.type->kind !=
                                frontend::TypeKind::Record ||
                            !member.type->record) {
                            continue;
                        }
                        const auto member_record =
                            ir_records_.find(type->fields[position]);
                        if (member_record == ir_records_.end() ||
                            !member_record->second) {
                            continue;
                        }
                        auto* member_constructor = select_constructor(
                            member_record->second->tag, 0);
                        if (!member_constructor) {
                            continue;
                        }
                        auto* self = field;
                        if (self->type !=
                            member_constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                member_constructor->type->parameters[0],
                                {self}, "member.this");
                        }
                        create_call_instruction(member_constructor, {self},
                                             nullptr, "member.ctor");
                    }
                }
            }
        }
        if (type && type->kind == ir::TypeKind::Struct) {
            const auto record = ir_records_.find(type);
            if (record != ir_records_.end()) {
                ir::Function* cleanup =
                    ensure_member_destructor(record->second);
                if (cleanup) {
                    local_cleanups_.push_back({address, cleanup, 1, nullptr});
                    note_scope_cleanup();
                }
            }
        } else if (type && type->kind == ir::TypeKind::Array) {
            // Register the array's destructor cleanup after initialization,
            // whichever initializer form ran: a default-constructed array and an
            // array initialized from a brace list both own every element, and a
            // nested array owns them at its flattened leaf positions.
            ir::TypePtr element;
            std::uint64_t count = 0;
            if (flatten_record_array(type, element, count)) {
                const auto record = ir_records_.find(element);
                if (record != ir_records_.end() && record->second) {
                    if (ir::Function* cleanup =
                            ensure_member_destructor(record->second)) {
                        local_cleanups_.push_back(
                            {address, cleanup, count, element});
                        note_scope_cleanup();
                    }
                }
            }
        }
    }
}

bool CIRGen::type_holds_float(ir::TypePtr type) const {
    if (!type) {
        return false;
    }
    switch (type->kind) {
    case ir::TypeKind::Float:
        return true;
    case ir::TypeKind::Array:
        return type_holds_float(type->element);
    case ir::TypeKind::Struct:
    case ir::TypeKind::Union: {
        for (const auto& field : type->fields) {
            if (type_holds_float(field)) {
                return true;
            }
        }
        // A C union's members are not IR fields; ask the record mapping.
        const auto record = ir_records_.find(type);
        if (record == ir_records_.end() || !record->second) {
            return false;
        }
        return std::any_of(record->second->members.begin(),
                           record->second->members.end(),
                           [](const frontend::RecordMember& member) {
                               return frontend_type_holds_float(member.type);
                           });
    }
    case ir::TypeKind::Integer:
    case ir::TypeKind::Pointer:
    case ir::TypeKind::Void:
    case ir::TypeKind::Function:
        return false;
    }
    return false;
}

bool CIRGen::type_holds_bool(ir::TypePtr type) const {
    if (!type) {
        return false;
    }
    switch (type->kind) {
    case ir::TypeKind::Integer:
        return type->bits == 1;
    case ir::TypeKind::Array:
        return type_holds_bool(type->element);
    case ir::TypeKind::Struct:
    case ir::TypeKind::Union: {
        for (const auto& field : type->fields) {
            if (type_holds_bool(field)) {
                return true;
            }
        }
        // A C union's members are not IR fields; ask the record mapping.
        const auto record = ir_records_.find(type);
        if (record == ir_records_.end() || !record->second) {
            return false;
        }
        return std::any_of(record->second->members.begin(),
                           record->second->members.end(),
                           [](const frontend::RecordMember& member) {
                               return frontend_type_holds_bool(member.type);
                           });
    }
    default:
        return false;
    }
}

std::optional<double> CIRGen::evaluate_float_constant(
    const frontend::AstNode& expression) {
    // Sema owns the typed constant evaluator: it folds floating arithmetic,
    // comparisons, conditionals, casts and target-width rounding, and parses an
    // out-of-range literal as IEEE infinity. Reusing it keeps a constant data
    // image identical to the value a static_assert or an executable expression
    // sees, and lets 1e400 reach the object instead of hanging or falling back
    // to a runtime initializer that a non-main translation unit never runs.
    double value = 0.0;
    if (!sema_.evaluate_float_constant(expression, value)) {
        return std::nullopt;
    }
    return value;
}

bool CIRGen::fold_scalar_to_integer(const frontend::AstNode& expression,
                                    ir::TypePtr type, std::int64_t& value) {
    if (!type || type->kind != ir::TypeKind::Integer) {
        return false;
    }
    std::int64_t folded = 0;
    bool constant = false;
    // Sema evaluates in `long long`, which is a distinct type from `int64_t`
    // on Linux (long); pass the exact type rather than relying on MSVC's
    // alias, where the second compiler rejects the reference binding.
    long long sema_folded = 0;
    if (sema_.evaluate_constant_expression(expression, sema_folded)) {
        folded = static_cast<std::int64_t>(sema_folded);
        constant = true;
    } else if (const auto floating = evaluate_float_constant(expression)) {
        // C11 6.3.1.2: every scalar converted to _Bool compares against zero,
        // so a fractional value in (-1, 1) is true, not a truncation to zero,
        // and NaN is true. This must run before the truncation below, which is
        // the rule for the other integer types.
        if (type->bits == 1) {
            value = *floating != 0.0 ? 1 : 0;
            return true;
        }
        // C11 6.3.1.4: a finite value in the integer type's range converts by
        // truncating toward zero; a value outside it has undefined behaviour, so
        // the fold declines rather than inventing a number.
        if (*floating >= -9223372036854775808.0 &&
            *floating < 9223372036854775808.0) {
            folded = static_cast<std::int64_t>(*floating);
            constant = true;
        }
    }
    if (!constant) {
        return false;
    }
    // C11 6.3.1.2: a scalar converted to _Bool is 0 when its value is zero
    // and 1 otherwise; it is not a narrowing of the source's low bit.
    if (type->bits == 1) {
        value = folded != 0 ? 1 : 0;
        return true;
    }
    // C11 6.3.1.3: an integer-to-integer conversion keeps the low bits of the
    // target width and reads them back in the target's signedness, so
    // `char c = 300;` is 44 and `unsigned char c = -1;` is 255.
    if (type->bits > 0 && type->bits < 64) {
        const auto mask = (std::uint64_t{1} << type->bits) - 1;
        auto reduced = static_cast<std::uint64_t>(folded) & mask;
        if (type->is_signed && (reduced & (std::uint64_t{1} << (type->bits - 1))) != 0) {
            reduced |= ~mask;
        }
        folded = static_cast<std::int64_t>(reduced);
    }
    value = folded;
    return true;
}

namespace {

// Writes one scalar's bytes into an object image. Every target profile is
// little-endian; the branch keeps the image rule honest if one is not, rather
// than baking the current profiles into the writer.
void write_image_bytes(std::vector<std::uint8_t>& bytes, std::uint64_t offset,
                       std::uint64_t value, std::uint32_t width,
                       bool little_endian) {
    for (std::uint32_t index = 0; index < width; ++index) {
        const auto byte = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
        const auto position = little_endian ? index : width - 1 - index;
        bytes[offset + position] = byte;
    }
}

// A bit-field shares its storage unit with its neighbours and is addressed
// through Sema's bit offsets, not through the IR field layout. The byte image
// writes whole fields, so a record with a bit-field keeps the run-time
// initializer that packs the bits.
bool record_has_bit_field(const frontend::RecordInfo& record) {
    return std::any_of(record.members.begin(), record.members.end(),
                       [](const frontend::RecordMember& member) {
                           return member.bit_field;
                       });
}

const frontend::AstNode* default_member_value(
    const frontend::RecordMember& member) {
    if (member.default_initializer == nullptr ||
        member.default_initializer->children.empty() ||
        !member.default_initializer->children.front()) {
        return nullptr;
    }
    return member.default_initializer->children.front().get();
}

// True when default-initialising `type` writes at least one default member
// initializer, directly or through a nested record or array element. A global
// with no such initializer needs no image: zero-initialisation already covers
// it, and keeping it in the BSS avoids widening every trivial aggregate.
bool frontend_type_has_default_member_initializer(
    const frontend::TypePtr& type) {
    if (!type) {
        return false;
    }
    if (type->kind == frontend::TypeKind::Array) {
        return frontend_type_has_default_member_initializer(type->element);
    }
    if (type->kind != frontend::TypeKind::Record || !type->record) {
        return false;
    }
    if (type->record->base &&
        frontend_type_has_default_member_initializer(type->record->base)) {
        return true;
    }
    for (const auto& member : type->record->members) {
        if (member.default_initializer != nullptr) {
            return true;
        }
        if (frontend_type_has_default_member_initializer(member.type)) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool CIRGen::fold_constant_initializer(const frontend::AstNode& initializer,
                                       ir::TypePtr type, std::uint64_t offset,
                                       std::vector<std::uint8_t>& bytes) {
    if (!type) {
        return false;
    }
    const frontend::AstNode* node = &initializer;
    if (node->kind == frontend::AstKind::CompoundLiteral &&
        node->children.size() > 1 && node->children[1]) {
        node = node->children[1].get();
    }
    const bool little_endian =
        profile_.endianness == target::Endianness::Little;
    // A class with a user-declared constructor is not a plain aggregate: the
    // initializer may select the constructor, whose side effects or member
    // initialization a byte image cannot reproduce. Such a record keeps the
    // constructor/initializer path; only a plain aggregate is folded to data.
    const auto record_has_constructor =
        [this](const frontend::RecordInfo& record) {
            const auto found = class_constructors_.find(record.tag);
            return found != class_constructors_.end() &&
                   !found->second.empty();
        };
    switch (type->kind) {
    case ir::TypeKind::Float: {
        const auto value = evaluate_float_constant(*node);
        if (!value) {
            return false;
        }
        if (type->bits == 64) {
            std::uint64_t raw = 0;
            static_assert(sizeof raw == sizeof(double));
            std::memcpy(&raw, &*value, sizeof raw);
            write_image_bytes(bytes, offset, raw, 8, little_endian);
            return true;
        }
        if (type->bits == 32) {
            const float narrowed = static_cast<float>(*value);
            std::uint32_t raw = 0;
            std::memcpy(&raw, &narrowed, sizeof raw);
            write_image_bytes(bytes, offset, raw, 4, little_endian);
            return true;
        }
        return false;
    }
    case ir::TypeKind::Integer: {
        // The same conversion rules as a scalar initializer: a _Bool takes the
        // truth of its initializer, and the other integer widths take the
        // initializer's low bits (or truncate a floating constant toward zero).
        std::int64_t value = 0;
        if (type->bits == 0 ||
            !fold_scalar_to_integer(*node, type, value)) {
            return false;
        }
        write_image_bytes(bytes, offset, static_cast<std::uint64_t>(value),
                         static_cast<std::uint32_t>(ir_size_of(type)),
                         little_endian);
        return true;
    }
    case ir::TypeKind::Pointer: {
        // Only the null pointer is a data image: any other address needs a
        // relocation, which the address-array form carries and a byte image
        // cannot.
        long long value = 0;
        return sema_.evaluate_constant_expression(*node, value) && value == 0;
    }
    case ir::TypeKind::Array: {
        if (node->kind == frontend::AstKind::StringLiteral &&
            ir::is_integer(type->element) && type->element->bits == 8) {
            const auto text = decode_string(node->text);
            const auto stride = ir_size_of(type->element);
            for (std::size_t index = 0; index < type->count; ++index) {
                bytes[offset + index * stride] =
                    index < text.size()
                        ? static_cast<std::uint8_t>(text[index])
                        : 0;
            }
            return true;
        }
        if (node->kind != frontend::AstKind::InitializerList &&
            node->kind != frontend::AstKind::ExpressionStatement) {
            return false;
        }
        const auto stride = ir_size_of(type->element);
        std::vector<bool> initialized(type->count, false);
        std::size_t positional = 0;
        for (const auto& element : node->children) {
            if (!element) {
                continue;
            }
            std::size_t index = positional;
            const frontend::AstNode* value = element.get();
            if (element->kind == frontend::AstKind::DesignatedInitializer) {
                if (element->children.size() != 2) {
                    return false;
                }
                long long constant = 0;
                if (sema_.evaluate_constant_expression(*element->children.front(),
                                                       constant) &&
                    constant >= 0) {
                    index = static_cast<std::size_t>(constant);
                }
                value = element->children.back().get();
            }
            ++positional;
            if (!value) {
                continue;
            }
            if (index < type->count) {
                initialized[index] = true;
                if (!fold_constant_initializer(*value, type->element,
                                               offset + index * stride,
                                               bytes)) {
                    return false;
                }
            }
        }
        // An omitted element is value-initialised: a record element applies its
        // default member initializers, and a scalar element stays zero.
        for (std::size_t index = 0; index < type->count; ++index) {
            if (!initialized[index] &&
                !fold_default_constant(type->element,
                                       offset + index * stride, bytes)) {
                return false;
            }
        }
        return true;
    }
    case ir::TypeKind::Union: {
        if (node->kind != frontend::AstKind::InitializerList &&
            node->kind != frontend::AstKind::ExpressionStatement) {
            return false;
        }
        const auto found = ir_records_.find(type);
        if (found == ir_records_.end() || !found->second) {
            return false;
        }
        const frontend::RecordInfo& record = *found->second;
        if (record.members.size() != type->fields.size() ||
            record_has_bit_field(record) || record_has_constructor(record)) {
            return false;
        }
        // A union initialises one member, and every member starts at the union's
        // own offset, which is also the whole object; the rest stays zero.
        std::size_t index = 0;
        const frontend::AstNode* value = nullptr;
        if (!node->children.empty() && node->children.front()) {
            const auto& element = *node->children.front();
            value = &element;
            if (element.kind == frontend::AstKind::DesignatedInitializer) {
                if (element.children.size() != 2 ||
                    element.children.front()->kind !=
                        frontend::AstKind::Identifier) {
                    return false;
                }
                for (std::size_t member = 0; member < record.members.size();
                     ++member) {
                    if (record.members[member].name ==
                        element.children.front()->text) {
                        index = member;
                        break;
                    }
                }
                value = element.children.back().get();
            }
        }
        if (value == nullptr) {
            // `union U object = {};` is an all-zero image unless the first member
            // declares a default member initializer, which value-initialisation
            // applies.
            if (!record.members.empty()) {
                if (const auto* dmi =
                        default_member_value(record.members.front())) {
                    return fold_constant_initializer(*dmi, type->fields.front(),
                                                     offset, bytes);
                }
            }
            return true;
        }
        if (index >= type->fields.size()) {
            return false;
        }
        return fold_constant_initializer(*value, type->fields[index], offset,
                                         bytes);
    }
    case ir::TypeKind::Struct: {
        if (node->kind != frontend::AstKind::InitializerList &&
            node->kind != frontend::AstKind::ExpressionStatement) {
            return false;
        }
        const auto found = ir_records_.find(type);
        if (found == ir_records_.end() || !found->second) {
            return false;
        }
        const frontend::RecordInfo& record = *found->second;
        if (record_has_constructor(record)) {
            return false;
        }
        if (record.is_union) {
            // A union image initialises one member at offset 0; the rest of
            // the image stays zero. The IR type carries the bytes in one
            // coverage field, so the member's mapped type gives its width.
            if (node->kind != frontend::AstKind::InitializerList) {
                return false;
            }
            std::size_t index = 0;
            const frontend::AstNode* value = nullptr;
            if (!node->children.empty() && node->children.front()) {
                const auto& element = *node->children.front();
                value = &element;
                if (element.kind == frontend::AstKind::DesignatedInitializer) {
                    if (element.children.size() != 2 ||
                        element.children.front()->kind !=
                            frontend::AstKind::Identifier) {
                        return false;
                    }
                    for (std::size_t member = 0;
                         member < record.members.size(); ++member) {
                        if (record.members[member].name ==
                            element.children.front()->text) {
                            index = member;
                            break;
                        }
                    }
                    value = element.children.back().get();
                }
            }
            if (value == nullptr) {
                return true;
            }
            if (index >= record.members.size() ||
                !record.members[index].type) {
                return false;
            }
            const auto& member = record.members[index];
            const auto member_type = map_type(member.type);
            if (!member_type) {
                return false;
            }
            if (member.bit_field) {
                if (member.bit_width == 0 || ir_size_of(member_type) == 0 ||
                    offset * 8 + member.bit_width > bytes.size() * 8) {
                    return false;
                }
                std::int64_t integer = 0;
                if (!fold_scalar_to_integer(*value, member_type, integer)) {
                    return false;
                }
                for (std::uint32_t bit = 0; bit < member.bit_width; ++bit) {
                    if ((static_cast<std::uint64_t>(integer) >> bit) & 1u) {
                        const std::uint64_t bit_index = offset * 8 + bit;
                        bytes[bit_index / 8] |=
                            static_cast<std::uint8_t>(1u << (bit_index % 8));
                    }
                }
                return true;
            }
            return fold_constant_initializer(*value, member_type, offset,
                                             bytes);
        }
        if (record_has_bit_field(record)) {
            // Pack each bit-field into the byte image at Sema's packed offsets:
            // the IR type is a byte coverage array of Sema's size and alignment,
            // so a constant bit-field record is data rather than a run-time
            // initializer that a non-main translation unit would never execute.
            const bool has_special_member = std::any_of(
                record.methods.begin(), record.methods.end(),
                [&](const frontend::RecordMethod& method) {
                    return method.name.starts_with("~") ||
                           method.name == record.tag ||
                           method.name.starts_with(record.tag + "#");
                });
            if (record.base || record.polymorphic || has_special_member ||
                ir_size_of(type) == 0 ||
                offset + ir_size_of(type) > bytes.size()) {
                return false;
            }
            const auto offsets = sema_.record_member_offsets(record);
            for (const auto& member : record.members) {
                if (member.default_initializer) {
                    return false;
                }
            }
            const auto member_index = [&](std::string_view name) -> std::size_t {
                for (std::size_t index = 0; index < record.members.size(); ++index) {
                    if (record.members[index].name == name) {
                        return index;
                    }
                }
                return record.members.size();
            };
            std::size_t positional = 0;
            for (const auto& element : node->children) {
                if (!element) {
                    continue;
                }
                std::size_t index = positional;
                const frontend::AstNode* value = element.get();
                if (element->kind == frontend::AstKind::DesignatedInitializer) {
                    if (element->children.size() != 2 ||
                        element->children.front()->kind !=
                            frontend::AstKind::Identifier) {
                        return false;
                    }
                    index = member_index(element->children.front()->text);
                    value = element->children.back().get();
                    if (index >= record.members.size()) {
                        return false;
                    }
                }
                ++positional;
                if (!value || index >= record.members.size()) {
                    continue;
                }
                const auto& member = record.members[index];
                if (!member.type) {
                    continue;
                }
                if (member.bit_field) {
                    if (member.bit_width == 0) {
                        continue;
                    }
                    const auto member_type = map_type(member.type);
                    std::int64_t integer = 0;
                    if (!member_type ||
                        !fold_scalar_to_integer(*value, member_type, integer)) {
                        return false;
                    }
                    std::uint32_t bit_offset = 0;
                    for (std::size_t previous = 0; previous < index; ++previous) {
                        if (record.members[previous].bit_field &&
                            offsets[previous] == offsets[index] &&
                            record.members[previous].bit_width > 0) {
                            bit_offset += record.members[previous].bit_width;
                        }
                    }
                    const std::uint64_t first_bit =
                        offsets[index] * 8 + bit_offset;
                    if (first_bit + member.bit_width > ir_size_of(type) * 8) {
                        return false;
                    }
                    for (std::uint32_t bit = 0; bit < member.bit_width; ++bit) {
                        if ((static_cast<std::uint64_t>(integer) >> bit) & 1u) {
                            const std::uint64_t bit_index = first_bit + bit;
                            bytes[offset + bit_index / 8] |=
                                static_cast<std::uint8_t>(1u << (bit_index % 8));
                        }
                    }
                } else {
                    const auto member_type = map_type(member.type);
                    if (!member_type ||
                        !fold_constant_initializer(*value, member_type,
                                                   offset + offsets[index], bytes)) {
                        return false;
                    }
                }
            }
            return true;
        }
        // A base subobject puts fields in front of the members; keep the
        // run-time lowering for that shape.
        if (record.base || record.members.size() != type->fields.size()) {
            return false;
        }
        // The same layout `ir_size_of` reports: explicit offsets when Sema had to
        // override natural layout (explicit member alignment), otherwise a field
        // is rounded to its own alignment and the offsets are cumulative.
        std::vector<std::uint64_t> field_offsets(type->fields.size(), 0);
        if (type->has_explicit_layout() &&
            type->field_offsets.size() == type->fields.size()) {
            for (std::size_t index = 0; index < type->fields.size(); ++index) {
                field_offsets[index] = type->field_offsets[index];
            }
        } else {
            std::uint64_t position = 0;
            for (std::size_t index = 0; index < type->fields.size(); ++index) {
                const auto field_alignment = ir_align_of(type->fields[index]);
                position = (position + field_alignment - 1) / field_alignment *
                           field_alignment;
                field_offsets[index] = position;
                position += ir_size_of(type->fields[index]);
            }
        }
        const auto member_index = [&](std::string_view name) -> std::size_t {
            for (std::size_t index = 0; index < record.members.size(); ++index) {
                if (record.members[index].name == name) {
                    return index;
                }
            }
            return record.members.size();
        };
        std::vector<bool> initialized(type->fields.size(), false);
        std::size_t positional = 0;
        for (const auto& element : node->children) {
            if (!element) {
                continue;
            }
            std::size_t index = positional;
            const frontend::AstNode* value = element.get();
            if (element->kind == frontend::AstKind::DesignatedInitializer) {
                if (element->children.size() != 2 ||
                    element->children.front()->kind !=
                        frontend::AstKind::Identifier) {
                    return false;
                }
                index = member_index(element->children.front()->text);
                value = element->children.back().get();
                if (index >= type->fields.size()) {
                    return false;
                }
            }
            ++positional;
            if (!value) {
                continue;
            }
            if (index < type->fields.size()) {
                initialized[index] = true;
                if (!fold_constant_initializer(*value, type->fields[index],
                                               offset + field_offsets[index],
                                               bytes)) {
                    return false;
                }
            }
        }
        // An omitted member takes its default member initializer when it has
        // one, and otherwise value-initialises (zero for a scalar, recursively
        // default-initialised for a record or array).
        for (std::size_t index = 0; index < type->fields.size(); ++index) {
            if (initialized[index]) {
                continue;
            }
            const auto member_offset = offset + field_offsets[index];
            if (const auto* dmi = default_member_value(record.members[index])) {
                if (!fold_constant_initializer(*dmi, type->fields[index],
                                               member_offset, bytes)) {
                    return false;
                }
            } else if (!fold_default_constant(type->fields[index], member_offset,
                                              bytes)) {
                return false;
            }
        }
        return true;
    }
    case ir::TypeKind::Void:
    case ir::TypeKind::Function:
        return false;
    }
    return false;
}

bool CIRGen::fold_default_constant(ir::TypePtr type, std::uint64_t offset,
                                   std::vector<std::uint8_t>& bytes) {
    if (!type) {
        return false;
    }
    const auto record_has_constructor = [this](
                                            const frontend::RecordInfo& record) {
        const auto found = class_constructors_.find(record.tag);
        return found != class_constructors_.end() && !found->second.empty();
    };
    const auto record_has_special_member = [](const frontend::RecordInfo& record) {
        return std::any_of(
            record.methods.begin(), record.methods.end(),
            [&](const frontend::RecordMethod& method) {
                return method.name.starts_with("~") ||
                       method.name == record.tag ||
                       method.name.starts_with(record.tag + "#");
            });
    };
    switch (type->kind) {
    case ir::TypeKind::Integer:
    case ir::TypeKind::Float:
    case ir::TypeKind::Pointer:
        return true;
    case ir::TypeKind::Array: {
        const auto stride = ir_size_of(type->element);
        for (std::size_t index = 0; index < type->count; ++index) {
            if (!fold_default_constant(type->element,
                                       offset + index * stride, bytes)) {
                return false;
            }
        }
        return true;
    }
    case ir::TypeKind::Union: {
        const auto found = ir_records_.find(type);
        if (found == ir_records_.end() || !found->second) {
            return false;
        }
        const frontend::RecordInfo& record = *found->second;
        if (record.base || record.polymorphic ||
            record_has_constructor(record) ||
            record_has_special_member(record)) {
            return false;
        }
        if (record.members.empty() || record.members.size() != type->fields.size()) {
            return record.members.empty();
        }
        const auto* dmi = default_member_value(record.members.front());
        if (dmi == nullptr) {
            return true;
        }
        if (record.members.front().bit_field) {
            return false;
        }
        return fold_constant_initializer(*dmi, type->fields.front(), offset,
                                         bytes);
    }
    case ir::TypeKind::Struct: {
        const auto found = ir_records_.find(type);
        if (found == ir_records_.end() || !found->second) {
            return false;
        }
        const frontend::RecordInfo& record = *found->second;
        if (record.base || record.polymorphic ||
            record_has_constructor(record) ||
            record_has_special_member(record) ||
            record.members.size() != type->fields.size()) {
            return false;
        }
        if (record_has_bit_field(record)) {
            // The byte image writes whole fields, not packed bit-fields; a
            // bit-field member with a default initializer stays on the
            // constructor path. A bit-field record with no default initializer
            // is an all-zero static image, which the caller already has.
            return std::none_of(
                record.members.begin(), record.members.end(),
                [](const frontend::RecordMember& member) {
                    return member.default_initializer != nullptr;
                });
        }
        std::vector<std::uint64_t> field_offsets(type->fields.size(), 0);
        if (type->has_explicit_layout() &&
            type->field_offsets.size() == type->fields.size()) {
            for (std::size_t index = 0; index < type->fields.size(); ++index) {
                field_offsets[index] = type->field_offsets[index];
            }
        } else {
            std::uint64_t position = 0;
            for (std::size_t index = 0; index < type->fields.size(); ++index) {
                const auto field_alignment = ir_align_of(type->fields[index]);
                position = (position + field_alignment - 1) / field_alignment *
                           field_alignment;
                field_offsets[index] = position;
                position += ir_size_of(type->fields[index]);
            }
        }
        for (std::size_t index = 0; index < record.members.size(); ++index) {
            const auto member_offset = offset + field_offsets[index];
            if (const auto* dmi =
                    default_member_value(record.members[index])) {
                if (!fold_constant_initializer(*dmi, type->fields[index],
                                               member_offset, bytes)) {
                    return false;
                }
            } else if (!fold_default_constant(type->fields[index], member_offset,
                                              bytes)) {
                return false;
            }
        }
        return true;
    }
    case ir::TypeKind::Void:
    case ir::TypeKind::Function:
        return false;
    }
    return false;
}

bool CIRGen::try_emit_record_data_image(const frontend::AstNode* initializer,
                                        ir::GlobalVariable* global,
                                        const frontend::TypePtr& frontend_type) {
    if (!global || !global->element_type || !frontend_type) {
        return false;
    }
    const auto type = global->element_type;
    if (type->kind != ir::TypeKind::Struct &&
        type->kind != ir::TypeKind::Union &&
        type->kind != ir::TypeKind::Array) {
        return false;
    }
    if (type_contains_pointer(type) ||
        frontend_type_contains_pointer(frontend_type)) {
        return false;
    }
    const auto record_has_constructor = [this](
                                            const frontend::RecordInfo& record) {
        const auto found = class_constructors_.find(record.tag);
        return found != class_constructors_.end() && !found->second.empty();
    };
    const auto record_has_special_member = [](const frontend::RecordInfo& record) {
        return std::any_of(
            record.methods.begin(), record.methods.end(),
            [&](const frontend::RecordMethod& method) {
                return method.name.starts_with("~") ||
                       method.name == record.tag ||
                       method.name.starts_with(record.tag + "#");
            });
    };
    // A record with a user constructor, destructor, base or vptr cannot be a
    // static image: its constructor/destructor/vptr initialisation must run.
    // Check array elements recursively as well, so `S g[N]` with a user
    // constructor does not fold its default member initializers while skipping
    // the constructor body.
    const auto contains_unsafe_record = [&](const auto& self,
                                             const ir::TypePtr& checked) -> bool {
        if (!checked) {
            return false;
        }
        if (checked->kind == ir::TypeKind::Array) {
            return self(self, checked->element);
        }
        if (checked->kind != ir::TypeKind::Struct &&
            checked->kind != ir::TypeKind::Union) {
            return false;
        }
        const auto found = ir_records_.find(checked);
        if (found == ir_records_.end() || !found->second) {
            return true;
        }
        const auto& record = *found->second;
        return record.base || record.polymorphic ||
               record_has_constructor(record) ||
               record_has_special_member(record);
    };
    if (contains_unsafe_record(contains_unsafe_record, type)) {
        return false;
    }
    std::vector<std::uint8_t> image(ir_size_of(type), 0);
    if (initializer != nullptr) {
        const bool aggregate_list =
            initializer->kind == frontend::AstKind::InitializerList ||
            (initializer->kind == frontend::AstKind::ExpressionStatement &&
             (type->kind == ir::TypeKind::Struct ||
              type->kind == ir::TypeKind::Union ||
              type->kind == ir::TypeKind::Array));
        if (!aggregate_list ||
            !fold_constant_initializer(*initializer, type, 0, image)) {
            return false;
        }
        global->initializer =
            module_->constant_data_array(type, std::move(image));
        return true;
    }
    // A bare declaration has no initializer AST. Only default member
    // initializers make it more than an all-zero static object; otherwise keep
    // the BSS zero image.
    if (!frontend_type_has_default_member_initializer(frontend_type) ||
        !fold_default_constant(type, 0, image)) {
        return false;
    }
    global->initializer =
        module_->constant_data_array(type, std::move(image));
    return true;
}

bool CIRGen::emit_constant_global_initializer(const frontend::AstNode& initializer,
                                              ir::GlobalVariable* global) {
    if (!global || !global->element_type) {
        return false;
    }
    // Any pointer-free aggregate or scalar initializer that folds becomes the
    // byte image of its type: integer/float/bool scalars, structs, arrays,
    // unions and nested aggregates, including bit-field records (a _Bool is one
    // byte, ADR 0082). A type that names a pointer or reference keeps the
    // run-time path, because a byte image carries no relocation. The check is
    // frontend-aware: a union's or a bit-field coverage type's IR fields hide
    // their members, so an IR-only walk would miss a pointer inside. An
    // initializer with a non-constant part answers false and keeps the store.
    const auto frontend_type = global_frontend_types_.find(global);
    const bool pointer_image =
        type_contains_pointer(global->element_type) ||
        (frontend_type != global_frontend_types_.end() &&
         frontend_type->second &&
         frontend_type_contains_pointer(frontend_type->second));
    if (!pointer_image) {
        std::vector<std::uint8_t> image(ir_size_of(global->element_type), 0);
        if (fold_constant_initializer(initializer, global->element_type, 0,
                                      image)) {
            global->initializer = module_->constant_data_array(
                global->element_type, std::move(image));
            return true;
        }
    }
    if (global->element_type->kind != ir::TypeKind::Array) {
        return false;
    }
    if (initializer.kind != frontend::AstKind::InitializerList) {
        return false;
    }
    const auto array_type = global->element_type;
    const auto element_type = array_type->element;
    if (!element_type) {
        return false;
    }
    const bool pointer_elements = element_type->kind == ir::TypeKind::Pointer;
    const bool integer_elements = ir::is_integer(element_type);
    if (!pointer_elements && !integer_elements) {
        return false;
    }
    std::vector<ir::Value*> addresses;
    std::vector<std::uint8_t> bytes;
    for (std::size_t index = 0; index < array_type->count; ++index) {
        const auto* item = index < initializer.children.size()
                               ? initializer.children[index].get()
                               : nullptr;
        if (pointer_elements) {
            if (item && item->kind == frontend::AstKind::StringLiteral) {
                auto text = decode_string(item->text);
                text.push_back(0);
                const auto string_type = module_->types().array_type(
                    module_->types().int_type(8, true), text.size());
                auto* string_global = module_->add_global(
                    ".str." + std::to_string(string_counter_++), string_type, true, 1);
                string_global->initializer = module_->constant_data_array(
                    string_type,
                    std::vector<std::uint8_t>(text.begin(), text.end()));
                addresses.push_back(string_global);
                continue;
            }
            long long value = 0;
            if (item && !sema_.evaluate_constant_expression(*item, value)) {
                return false;
            }
            if (value != 0) {
                return false;
            }
            addresses.push_back(module_->constant_int(int_type(), 0));
            continue;
        }
        long long value = 0;
        if (item && !sema_.evaluate_constant_expression(*item, value)) {
            return false;
        }
        const auto element_bytes =
            static_cast<std::uint32_t>(ir_size_of(element_type));
        for (std::uint32_t byte = 0; byte < element_bytes; ++byte) {
            bytes.push_back(static_cast<std::uint8_t>(
                (static_cast<unsigned long long>(value) >> (byte * 8)) & 0xFF));
        }
    }
    if (pointer_elements) {
        global->initializer =
            module_->constant_address_array(array_type, std::move(addresses));
    } else {
        global->initializer =
            module_->constant_data_array(array_type, std::move(bytes));
    }
    return true;
}

void CIRGen::emit_initializer(const frontend::AstNode& initializer, ir::Value* address,
                              ir::TypePtr type, bool is_volatile) {
    if (initializer.kind == frontend::AstKind::CompoundLiteral &&
        initializer.children.size() > 1 && initializer.children[1]) {
        emit_initializer(*initializer.children[1], address, type);
        return;
    }
    // Empty or single-element braces value/list-initialise a scalar, pointer or
    // member pointer: `T x{}`/`T x = {}` is zero and `T x{v}` uses the element.
    // Records, unions and arrays keep their aggregate/constructor paths below.
    if (type && type->kind != ir::TypeKind::Struct &&
        type->kind != ir::TypeKind::Union &&
        type->kind != ir::TypeKind::Array &&
        (initializer.kind == frontend::AstKind::InitializerList ||
         initializer.kind == frontend::AstKind::ExpressionStatement)) {
        if (initializer.children.empty()) {
            emit_zero_initializer(address, type);
            return;
        }
        if (initializer.children.size() == 1 &&
            initializer.children.front()) {
            emit_initializer(*initializer.children.front(), address, type,
                             is_volatile);
            return;
        }
        error(initializer.location, "scalar initializer takes at most one value");
        return;
    }
    auto* conversion_local =
        initializer.kind == frontend::AstKind::Identifier
            ? lookup_local(initializer.text)
            : nullptr;
    const bool conversion_call =
        initializer.kind == frontend::AstKind::CallExpression;
    // A record initialising a scalar, pointer or another record through a
    // conversion operator: `std::atomic<Pair>` converts to `Pair`,
    // `std::atomic<int*>` to `int*`, and a scalar atomic to its value type.
    if (type && (ir::is_integer(type) || ir::is_float(type) ||
                 type->kind == ir::TypeKind::Pointer ||
                 type->kind == ir::TypeKind::Struct) &&
        (conversion_call ||
         (conversion_local && conversion_local->frontend_type &&
          conversion_local->frontend_type->kind ==
              frontend::TypeKind::Record))) {
        Expression source;
        if (conversion_call) {
            auto value = emit_expression(initializer);
            if (value.value && value.type &&
                value.type->kind == ir::TypeKind::Struct) {
                // The call was emitted once; store its value directly when it
                // already has the target type, so an atomic `exchange` or a
                // converting call is not run a second time by the struct path.
                if (type->kind == ir::TypeKind::Struct &&
                    ir::same_type(value.type, type)) {
                    builder_.create_store(value.value, address);
                    return;
                }
                auto* storage = builder_.create_alloca(
                    value.type, 0, "init.temp");
                builder_.create_store(value.value, storage);
                source.value = storage;
                source.type = value.type;
            } else if (value.value) {
                auto* converted = promote(value.value, value.type, type);
                if (converted) {
                    builder_.create_store(converted, address);
                    return;
                }
            }
        } else {
            source = emit_lvalue(initializer);
        }
        if (source.value && source.type &&
            source.type->kind == ir::TypeKind::Struct) {
            const auto record = ir_records_.find(source.type);
            if (record != ir_records_.end() && record->second) {
                if (auto* method =
                        find_conversion_method(record->second->tag, type)) {
                    auto self = source;
                    if (self.value->type != method->type->parameters[0]) {
                        self.value = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self.value}, "init.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self.value}, method->type->return_type,
                        "init.conversion");
                    auto* converted =
                        promote(call, method->type->return_type, type);
                    if (converted) {
                        builder_.create_store(converted, address);
                        return;
                    }
                }
            }
        }
        if (source.value && source.type &&
            source.type->kind == ir::TypeKind::Struct &&
            type->kind == ir::TypeKind::Struct) {
            // No conversion operator: copy-initialise the target record from
            // the source image. This is the struct path below without emitting
            // the call a second time.
            emit_copy(address, source.value, type);
            return;
        }
    }

    if (type && type->kind == ir::TypeKind::Array && type->element &&
        ir::is_integer(type->element) && type->element->bits == 8 &&
        initializer.kind == frontend::AstKind::StringLiteral) {
        const auto bytes = decode_string(initializer.text);
        for (std::size_t index = 0; index < type->count; ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* element_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index));
            auto* element = builder_.create_gep(
                type, address, {zero, element_index}, false, "string.byte");
            element->type = module_->types().pointer_type(type->element);
            const auto value =
                index < bytes.size()
                    ? static_cast<unsigned char>(bytes[index])
                    : 0;
            builder_.create_store(
                module_->constant_int(type->element, value), element);
        }
        return;
    }
    // C++ brace initialization without `=` is an ExpressionStatement whose
    // children are the aggregate elements. It is a list initializer, not a
    // single expression, unless the one element is a same-record lvalue that
    // the copy/constructor path below must handle.
    const bool aggregate_list = [&]() {
        if (!type) {
            return false;
        }
        if (initializer.kind == frontend::AstKind::InitializerList) {
            return true;
        }
        if (initializer.kind != frontend::AstKind::ExpressionStatement) {
            return false;
        }
        if (type->kind == ir::TypeKind::Array) {
            return true;
        }
        if (type->kind != ir::TypeKind::Struct &&
            type->kind != ir::TypeKind::Union) {
            return false;
        }
        const auto record = ir_records_.find(type);
        if (record == ir_records_.end() || !record->second) {
            return false;
        }
        if (record->second->base) {
            if (!is_aggregate_record(*record->second)) {
                return false;
            }
        } else if (class_constructors_.find(record->second->tag) !=
                   class_constructors_.end()) {
            return false;
        }
        if (initializer.children.size() != 1 ||
            !initializer.children.front()) {
            return true;
        }
        const auto& child = *initializer.children.front();
        const bool reference_shaped =
            child.kind == frontend::AstKind::Identifier ||
            child.kind == frontend::AstKind::MemberExpression ||
            child.kind == frontend::AstKind::CallExpression ||
            (child.kind == frontend::AstKind::UnaryExpression &&
             child.text == "*");
        if (!reference_shaped) {
            return true;
        }
        const auto child_type = sema_.cached_expression_type(child);
        if (child_type) {
            if (child_type->kind == frontend::TypeKind::Record) {
                return child_type->record == nullptr ||
                       child_type->record->tag != record->second->tag;
            }
            // A scalar or pointer expression is an aggregate element, not a
            // same-record copy.
            return true;
        }
        return false;
    }();
    if (type && type->kind == ir::TypeKind::Struct && !aggregate_list) {
        const bool scalar_initializer =
            initializer.kind == frontend::AstKind::IntegerLiteral ||
            initializer.kind == frontend::AstKind::FloatLiteral ||
            initializer.kind == frontend::AstKind::CharLiteral ||
            initializer.kind == frontend::AstKind::StringLiteral;
        if (scalar_initializer) {
            const auto record = ir_records_.find(type);
            if (record != ir_records_.end() && record->second) {
                auto* constructor =
                    select_constructor(record->second->tag, 1, 0);
                if (constructor && constructor->type &&
                    constructor->type->parameters.size() >= 2) {
                    auto argument = emit_expression(initializer);
                    if (argument.value) {
                        argument.value = promote(
                            argument.value, argument.type,
                            constructor->type->parameters[1]);
                        auto* self = address;
                        if (self->type != constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                constructor->type->parameters[0], {self},
                                "init.this");
                        }
                        create_call_instruction(
                            constructor, {self, argument.value}, nullptr,
                            "init.constructor");
                        return;
                    }
                }
            }
        }
        if (initializer.kind == frontend::AstKind::PostfixExpression ||
            initializer.kind == frontend::AstKind::CallExpression) {
            auto value = emit_expression(initializer);
            if (value.value && value.type &&
                value.type->kind == ir::TypeKind::Struct) {
                builder_.create_store(value.value, address);
                return;
            }
        }
        auto source = emit_lvalue(initializer);
        if (source.value && source.type && source.type->kind == ir::TypeKind::Struct) {
            emit_copy(address, source.value, type);
            return;
        }
    }
    if (aggregate_list) {
        // A record's aggregate elements flatten its base subobject's members
        // first (brace elision), and its IR fields flatten the base's fields.
        // Resolve a positional index to the record and member that own it so a
        // base member's DMI, type and bit-field layout come from the base
        // record rather than the derived one. A coverage-layout bit-field base
        // has more members than IR fields, so the mapping is by aggregate
        // element count, not by IR field count.
        const auto aggregate_element_count =
            [&](auto&& self, const frontend::RecordInfo& record) -> std::size_t {
            std::size_t count = record.members.size();
            if (record.base && record.base->kind == frontend::TypeKind::Record &&
                record.base->record) {
                count += self(self, *record.base->record);
            }
            return count;
        };
        const auto resolve_record_member =
            [&](auto&& self, ir::TypePtr struct_type,
                std::size_t element_index,
                const frontend::RecordInfo*& owner,
                std::size_t& member_index) -> bool {
            const auto found = ir_records_.find(struct_type);
            if (found == ir_records_.end() || !found->second ||
                found->second->polymorphic) {
                return false;
            }
            const frontend::RecordInfo* record = found->second;
            std::size_t base_elements = 0;
            if (record->base && record->base->kind == frontend::TypeKind::Record &&
                record->base->record) {
                base_elements = aggregate_element_count(
                    aggregate_element_count, *record->base->record);
                if (element_index < base_elements) {
                    if (!struct_type->base_type) {
                        return false;
                    }
                    return self(self, struct_type->base_type, element_index,
                                owner, member_index);
                }
            }
            const std::size_t local = element_index - base_elements;
            if (local >= record->members.size()) {
                return false;
            }
            owner = record;
            member_index = local;
            return true;
        };
        const auto member_address = [&](ir::Value* base, ir::TypePtr aggregate,
                                        std::size_t index,
                                        ir::TypePtr member_type) {
            // A bit-field record's IR layout is a byte coverage array (or, for
            // a shape that keeps the legacy field layout, still only Sema knows
            // the packed member offsets). Address every member through Sema's
            // byte offset so initializer stores land where member reads look.
            const auto record = ir_records_.find(aggregate);
            if (record != ir_records_.end() && record->second) {
                const bool record_has_bitfield =
                    std::any_of(record->second->members.begin(),
                                record->second->members.end(),
                                [](const frontend::RecordMember& member) {
                                    return member.bit_field;
                                });
                const frontend::RecordInfo* owner = record->second;
                std::size_t owner_index = index;
                bool resolved = false;
                if (!record->second->polymorphic) {
                    resolved = resolve_record_member(
                        resolve_record_member, aggregate, index, owner,
                        owner_index);
                }
                const bool owner_is_bitfield =
                    resolved && owner && owner_index < owner->members.size() &&
                    owner->members[owner_index].bit_field;
                if (!resolved) {
                    owner = record->second;
                    owner_index = index;
                }
                if ((resolved &&
                     (owner != record->second || owner_is_bitfield ||
                      record_has_bitfield ||
                      index >= aggregate->fields.size())) ||
                    (!resolved && record_has_bitfield)) {
                    const auto offsets = sema_.record_member_offsets(*owner);
                    if (owner_index < offsets.size()) {
                        auto* byte_type = module_->types().int_type(8, false);
                        auto* byte_pointer = builder_.create(
                            ir::Opcode::BitCast,
                            module_->types().pointer_type(byte_type), {base},
                            "init.member.byte");
                        auto* offset = module_->constant_int(
                            int_type(),
                            static_cast<std::int64_t>(offsets[owner_index]));
                        auto* member = builder_.create_gep(
                            byte_type, byte_pointer, {offset}, false,
                            "init.member");
                        member->type =
                            module_->types().pointer_type(member_type);
                        return member;
                    }
                }
            }
            auto* zero = module_->constant_int(int_type(), 0);
            auto* member_index = module_->constant_int(int_type(),
                                                       static_cast<std::int64_t>(index));
            auto* member = builder_.create_gep(aggregate, base, {zero, member_index},
                                               false, "init.member");
            member->type = module_->types().pointer_type(member_type);
            return member;
        };
        if (type && type->kind == ir::TypeKind::Struct) {
            const auto* init_record =
                ir_records_.find(type) == ir_records_.end()
                    ? nullptr
                    : ir_records_.find(type)->second;
            if (init_record && init_record->is_union) {
                // The union's IR type carries its bytes in one coverage field;
                // a member initialiser writes the selected member at offset 0
                // over a zeroed image, and every other member reads those bytes.
                emit_zero_initializer(address, type);
                const frontend::AstNode* value = nullptr;
                std::size_t index = 0;
                if (!initializer.children.empty() && initializer.children.front()) {
                    const auto& element = *initializer.children.front();
                    value = &element;
                    if (element.kind == frontend::AstKind::DesignatedInitializer &&
                        element.children.size() >= 2 && element.children.front() &&
                        element.children.front()->kind == frontend::AstKind::Identifier) {
                        value = element.children.back().get();
                        for (std::size_t member = 0;
                             member < init_record->members.size(); ++member) {
                            if (init_record->members[member].name ==
                                element.children.front()->text) {
                                index = member;
                                break;
                            }
                        }
                    }
                }
                if (value != nullptr && index < init_record->members.size() &&
                    init_record->members[index].type) {
                    const auto& selected = init_record->members[index];
                    const auto member_type = map_type(selected.type);
                    if (member_type) {
                        auto* byte_type = module_->types().int_type(8, false);
                        auto* byte_pointer = builder_.create(
                            ir::Opcode::BitCast,
                            module_->types().pointer_type(byte_type), {address},
                            "init.union.byte");
                        auto* member = builder_.create_gep(
                            byte_type, byte_pointer,
                            {module_->constant_int(int_type(), 0)}, false,
                            "init.union.member");
                        member->type = module_->types().pointer_type(member_type);
                        if (selected.bit_field && selected.bit_width > 0) {
                            // A union's bit-field member sets only its own bits
                            // over the zeroed union image; writing the whole
                            // declared type would leak sign bits into neighbours.
                            auto value_expression = emit_expression(*value);
                            if (!value_expression.value) {
                                return;
                            }
                            Expression bitfield;
                            bitfield.value = member;
                            bitfield.type = member_type;
                            bitfield.bit_field = true;
                            bitfield.bit_offset = 0;
                            bitfield.bit_width = selected.bit_width;
                            static_cast<void>(write_bitfield(
                                bitfield,
                                promote(value_expression.value,
                                        value_expression.type, member_type)));
                        } else {
                            emit_initializer(*value, member, member_type);
                        }
                    }
                }
                return;
            }
            if (init_record && initializer.children.empty()) {
                // `T t = {};` value-initialises the object: run the declared or
                // synthesized default constructor (default member initializers,
                // bases, virtual dispatch and user constructors), or zero a
                // trivial aggregate.
                ir::Function* default_constructor =
                    ensure_default_constructor(init_record);
                if (default_constructor) {
                    auto* self = address;
                    if (self->type !=
                        default_constructor->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            default_constructor->type->parameters[0], {self},
                            "init.this");
                    }
                    create_call_instruction(default_constructor, {self},
                                            nullptr, "init.ctor");
                } else {
                    emit_zero_initializer(address, type);
                }
                return;
            }
            const auto store_member =
                [&](ir::Value* base, ir::TypePtr struct_type,
                    std::size_t index, const frontend::AstNode& value) {
                const frontend::RecordInfo* member_record = nullptr;
                std::size_t member_index = index;
                const bool resolved = resolve_record_member(
                    resolve_record_member, struct_type, index,
                    member_record, member_index);
                if (!resolved) {
                    if (const auto found = ir_records_.find(struct_type);
                        found != ir_records_.end()) {
                        member_record = found->second;
                    }
                }
                const bool bitfield_member =
                    member_record &&
                    member_index < member_record->members.size() &&
                    member_record->members[member_index].bit_field &&
                    member_record->members[member_index].bit_width > 0;
                ir::TypePtr member_type = nullptr;
                if (resolved && member_record &&
                    member_index < member_record->members.size() &&
                    member_record->members[member_index].type) {
                    member_type = map_type(
                        member_record->members[member_index].type);
                } else if (bitfield_member) {
                    if (member_record->members[member_index].type) {
                        member_type = map_type(
                            member_record->members[member_index].type);
                    }
                } else if (index < struct_type->fields.size()) {
                    member_type = struct_type->fields[index];
                }
                if (!member_type) {
                    return;
                }
                if (bitfield_member) {
                    const auto offsets =
                        sema_.record_member_offsets(*member_record);
                    const auto byte_offset = offsets[member_index];
                    std::uint32_t bit_offset = 0;
                    for (std::size_t previous = 0; previous < member_index;
                         ++previous) {
                        if (member_record->members[previous].bit_field &&
                            offsets[previous] == byte_offset &&
                            member_record->members[previous].bit_width > 0) {
                            bit_offset +=
                                member_record->members[previous].bit_width;
                        }
                    }
                    auto* byte_type = module_->types().int_type(8, false);
                    auto* byte_pointer = builder_.create(
                        ir::Opcode::BitCast,
                        module_->types().pointer_type(byte_type), {base},
                        "init.bitfield.byte");
                    auto* offset = module_->constant_int(
                        int_type(),
                        static_cast<std::int64_t>(byte_offset));
                    auto* slot = builder_.create_gep(
                        byte_type, byte_pointer, {offset}, false,
                        "init.bitfield");
                    slot->type = module_->types().pointer_type(member_type);
                    auto value_expression = emit_expression(value);
                    if (!value_expression.value) {
                        return;
                    }
                    auto* converted = promote(value_expression.value,
                                              value_expression.type,
                                              member_type);
                    Expression bitfield;
                    bitfield.value = slot;
                    bitfield.type = member_type;
                    bitfield.bit_field = true;
                    bitfield.bit_offset = bit_offset;
                    bitfield.bit_width =
                        member_record->members[member_index].bit_width;
                    static_cast<void>(write_bitfield(bitfield, converted));
                    return;
                }
                auto* member = member_address(base, struct_type, index, member_type);
                emit_initializer(value, member, member_type);
            };
            const std::size_t base_element_count =
                init_record && init_record->base &&
                        init_record->base->record
                    ? aggregate_element_count(
                          aggregate_element_count,
                          *init_record->base->record)
                    : 0;
            const std::size_t positional_count =
                init_record && !init_record->polymorphic
                    ? aggregate_element_count(aggregate_element_count,
                                              *init_record)
                    : (init_record
                           ? std::max(type->fields.size(),
                                      init_record->members.size())
                           : type->fields.size());
            const std::size_t top_base_fields = base_element_count;
            std::vector<bool> member_initialized(positional_count, false);
            const auto member_index_named =
                [&](std::string_view name) -> std::size_t {
                if (!init_record) {
                    return positional_count;
                }
                for (std::size_t index = 0;
                     index < init_record->members.size(); ++index) {
                    if (init_record->members[index].name == name) {
                        const auto top = top_base_fields + index;
                        return top < positional_count ? top : positional_count;
                    }
                }
                return positional_count;
            };
            const bool designated = std::any_of(
                initializer.children.begin(), initializer.children.end(),
                [](const std::unique_ptr<frontend::AstNode>& child) {
                    return child && child->kind == frontend::AstKind::DesignatedInitializer;
                });
            if (designated) {
                emit_zero_initializer(address, type);
            }
            // A base subobject is the first aggregate element: an explicitly
            // braced base (`Derived d{{1,2},3}`) contributes its own elements in
            // order, which flatten onto the derived record's leading base
            // fields exactly as brace elision does for `Derived d{1,2,3}`.
            std::vector<const frontend::AstNode*> elements;
            elements.reserve(initializer.children.size());
            for (const auto& child : initializer.children) {
                if (child) {
                    elements.push_back(child.get());
                }
            }
            if (init_record && init_record->base &&
                init_record->base->record && !elements.empty() &&
                elements.front() &&
                elements.front()->kind == frontend::AstKind::InitializerList) {
                const auto* base_initializer = elements.front();
                elements.clear();
                std::size_t base_elements = 0;
                for (const auto& child : base_initializer->children) {
                    if (!child || base_elements >= top_base_fields) {
                        continue;
                    }
                    elements.push_back(child.get());
                    ++base_elements;
                }
                while (elements.size() < top_base_fields) {
                    elements.push_back(nullptr);
                }
                for (std::size_t index = 1;
                     index < initializer.children.size(); ++index) {
                    if (initializer.children[index]) {
                        elements.push_back(initializer.children[index].get());
                    }
                }
            }
            std::size_t positional = 0;
            for (const auto* element : elements) {
                if (!element) {
                    // A short braced base initializer leaves the remaining base
                    // fields uninitialized (their DMI or value-init fills them).
                    ++positional;
                    continue;
                }
                if (element->kind == frontend::AstKind::DesignatedInitializer) {
                    if (element->children.size() < 2 || !element->children.front() ||
                        element->children.front()->kind != frontend::AstKind::Identifier) {
                        continue;
                    }
                    if (const auto named =
                            member_index_named(element->children.front()->text);
                        named < positional_count) {
                        member_initialized[named] = true;
                    }
                    const auto& value = *element->children.back();
                    const std::size_t path_count = element->children.size() - 1;
                    if (path_count == 1 && init_record &&
                        element->children.front()) {
                        if (const auto named = member_index_named(
                                element->children.front()->text);
                            named < positional_count) {
                            store_member(address, type, named, value);
                            member_initialized[named] = true;
                        }
                        continue;
                    }
                    std::function<bool(ir::Value*, ir::TypePtr, std::size_t)> apply =
                        [&](ir::Value* target, ir::TypePtr target_type,
                            std::size_t path) -> bool {
                        if (path >= path_count) {
                            emit_initializer(value, target, target_type);
                            return true;
                        }
                        const auto* designator = element->children[path].get();
                        if (!designator || !target_type ||
                            target_type->kind != ir::TypeKind::Struct) {
                            return false;
                        }
                        const auto record = ir_records_.find(target_type);
                        if (record == ir_records_.end() || !record->second) {
                            return false;
                        }
                        const bool bitfield_record =
                            std::any_of(record->second->members.begin(),
                                        record->second->members.end(),
                                        [](const frontend::RecordMember& member) {
                                            return member.bit_field;
                                        });
                        std::size_t field_index =
                            record->second->members.size();
                        for (std::size_t index = 0;
                             index < record->second->members.size(); ++index) {
                            if (record->second->members[index].name == designator->text) {
                                field_index = index;
                                break;
                            }
                        }
                        const std::size_t field_count =
                            bitfield_record ? record->second->members.size()
                                            : target_type->fields.size();
                        if (field_index >= field_count) {
                            return false;
                        }
                        ir::TypePtr field_type;
                        if (bitfield_record) {
                            if (!record->second->members[field_index].type) {
                                return false;
                            }
                            field_type = map_type(
                                record->second->members[field_index].type);
                        } else {
                            field_type = target_type->fields[field_index];
                        }
                        if (!field_type) {
                            return false;
                        }
                        if (path + 1 == path_count) {
                            store_member(target, target_type, field_index,
                                         value);
                            return true;
                        }
                        ir::Value* member = nullptr;
                        if (bitfield_record) {
                            member = member_address(target, target_type,
                                                    field_index, field_type);
                        } else {
                            auto* zero = module_->constant_int(int_type(), 0);
                            auto* member_index = module_->constant_int(
                                int_type(),
                                static_cast<std::int64_t>(field_index));
                            member = builder_.create_gep(
                                target_type, target, {zero, member_index}, false,
                                "init.designated");
                            member->type =
                                module_->types().pointer_type(field_type);
                        }
                        return apply(member, field_type, path + 1);
                    };
                    static_cast<void>(apply(address, type, 0));
                    continue;
                }
                if (positional < positional_count) {
                    member_initialized[positional] = true;
                    store_member(address, type, positional, *element);
                }
                ++positional;
            }
            // An omitted member with a default member initializer takes that
            // initializer even when another member was brace-initialized
            // explicitly; one without a default is value-initialized. Bit-field
            // members are written through the packed bit writer, not as whole
            // fields.
            frontend::AstNode empty_initializer;
            empty_initializer.kind = frontend::AstKind::InitializerList;
            empty_initializer.location = initializer.location;
            frontend::AstNode zero_initializer;
            zero_initializer.kind = frontend::AstKind::IntegerLiteral;
            zero_initializer.text = "0";
            zero_initializer.location = initializer.location;
            for (std::size_t index = 0; index < positional_count; ++index) {
                if (member_initialized[index]) {
                    continue;
                }
                const frontend::RecordInfo* owner = nullptr;
                std::size_t member_index = index;
                if (resolve_record_member(resolve_record_member, type, index,
                                          owner, member_index) &&
                    owner) {
                    if (const auto* dmi = default_member_value(
                            owner->members[member_index])) {
                        store_member(address, type, index, *dmi);
                        continue;
                    }
                    if (owner->members[member_index].bit_field) {
                        store_member(address, type, index, zero_initializer);
                        continue;
                    }
                }
                store_member(address, type, index, empty_initializer);
            }
            return;
        }
        if (type && type->kind == ir::TypeKind::Array) {
            const bool designated = std::any_of(
                initializer.children.begin(), initializer.children.end(),
                [](const std::unique_ptr<frontend::AstNode>& child) {
                    return child && child->kind == frontend::AstKind::DesignatedInitializer;
                });
            if (designated) {
                emit_zero_initializer(address, type);
            }
            std::vector<bool> initialized(type->count, false);
            std::size_t positional = 0;
            for (const auto& element : initializer.children) {
                if (!element) {
                    continue;
                }
                std::size_t index = positional;
                const frontend::AstNode* value = element.get();
                if (element->kind == frontend::AstKind::DesignatedInitializer) {
                    if (element->children.empty()) {
                        continue;
                    }
                    long long constant = 0;
                    if (element->children.size() > 1 &&
                        sema_.evaluate_constant_expression(*element->children.front(),
                                                           constant) &&
                        constant >= 0) {
                        index = static_cast<std::size_t>(constant);
                    }
                    value = element->children.back().get();
                }
                if (index < type->count && value) {
                    initialized[index] = true;
                    auto* member = member_address(address, type, index, type->element);
                    emit_initializer(*value, member, type->element);
                }
                ++positional;
            }
            // An omitted record element is value-initialised: run its default
            // constructor when it needs one (default member initializers, bases,
            // virtual dispatch or a user constructor), otherwise zero it. This is
            // what `T a[N] = {};` and partial brace lists must do.
            if (type->element->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(type->element);
                for (std::size_t index = 0; index < type->count; ++index) {
                    if (initialized[index]) {
                        continue;
                    }
                    auto* zero = module_->constant_int(int_type(), 0);
                    auto* element_index = module_->constant_int(
                        int_type(), static_cast<std::int64_t>(index));
                    auto* element = builder_.create_gep(
                        type, address, {zero, element_index}, false,
                        "array.default");
                    element->type =
                        module_->types().pointer_type(type->element);
                    ir::Function* constructor = nullptr;
                    if (record != ir_records_.end() && record->second) {
                        constructor =
                            ensure_default_constructor(record->second);
                    }
                    if (constructor) {
                        auto* self = element;
                        if (self->type !=
                            constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                constructor->type->parameters[0], {self},
                                "array.default.this");
                        }
                        create_call_instruction(constructor, {self}, nullptr,
                                                "array.default.ctor");
                    } else {
                        emit_zero_initializer(element, type->element);
                    }
                }
            } else if (type->element->kind == ir::TypeKind::Array) {
                ir::TypePtr leaf;
                std::uint64_t leaf_count = 0;
                if (flatten_record_array(type->element, leaf, leaf_count)) {
                    const auto record = ir_records_.find(leaf);
                    ir::Function* constructor = nullptr;
                    if (record != ir_records_.end() && record->second) {
                        constructor =
                            ensure_default_constructor(record->second);
                    }
                    for (std::size_t index = 0; index < type->count; ++index) {
                        if (initialized[index]) {
                            continue;
                        }
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* element_index = module_->constant_int(
                            int_type(), static_cast<std::int64_t>(index));
                        auto* element = builder_.create_gep(
                            type, address, {zero, element_index}, false,
                            "array.default");
                        element->type =
                            module_->types().pointer_type(type->element);
                        if (constructor) {
                            emit_array_constructors(
                                element, type->element, leaf, leaf_count,
                                constructor, "array.default");
                        } else {
                            emit_zero_initializer(element, type->element);
                        }
                    }
                }
            }
            return;
        }
        error(initializer.location, "aggregate initializer requires an aggregate type");
        return;
    }
    const auto value = emit_expression(initializer);
    auto* converted = promote(value.value, value.type, type);
    if (converted) {
        builder_.create_store(converted, address, is_volatile, 0);
    }
}

std::uint32_t CIRGen::bitfield_member_bit_offset(
    const frontend::RecordInfo& record, std::size_t index) const {
    if (record.is_union || index >= record.members.size()) {
        return 0;
    }
    const auto offsets = sema_.record_member_offsets(record);
    std::uint32_t bit_offset = 0;
    for (std::size_t previous = 0; previous < index; ++previous) {
        if (record.members[previous].bit_field &&
            offsets[previous] == offsets[index] &&
            record.members[previous].bit_width > 0) {
            bit_offset += record.members[previous].bit_width;
        }
    }
    return bit_offset;
}

void CIRGen::emit_member_initializer(ir::Value* address, ir::TypePtr type,
                                     const frontend::RecordInfo& record,
                                     std::size_t index,
                                     const frontend::AstNode& initializer) {
    if (!address || !type) {
        return;
    }
    if (index >= record.members.size() ||
        !record.members[index].bit_field ||
        record.members[index].bit_width == 0) {
        emit_initializer(initializer, address, type);
        return;
    }
    auto value = emit_expression(initializer);
    if (!value.value) {
        return;
    }
    Expression field;
    field.value = address;
    field.type = type;
    field.bit_field = true;
    field.bit_offset = bitfield_member_bit_offset(record, index);
    field.bit_width = record.members[index].bit_width;
    static_cast<void>(
        write_bitfield(field, promote(value.value, value.type, type)));
}

void CIRGen::emit_zero_initializer(ir::Value* address, ir::TypePtr type) {
    if (!type) {
        return;
    }
    if (type->kind == ir::TypeKind::Struct || type->kind == ir::TypeKind::Array) {
        const auto count = type->kind == ir::TypeKind::Struct ? type->fields.size() : type->count;
        for (std::size_t index = 0; index < count; ++index) {
            const auto member_type =
                type->kind == ir::TypeKind::Struct ? type->fields[index] : type->element;
            auto* zero = module_->constant_int(int_type(), 0);
            auto* member_index = module_->constant_int(int_type(),
                                                       static_cast<std::int64_t>(index));
            auto* member = builder_.create_gep(type, address, {zero, member_index}, false,
                                               "zero.member");
            member->type = module_->types().pointer_type(member_type);
            emit_zero_initializer(member, member_type);
        }
        return;
    }
    ir::Value* zero = nullptr;
    if (ir::is_integer(type)) {
        zero = module_->constant_int(type, 0);
    } else if (ir::is_pointer(type)) {
        zero = module_->constant_null(type);
    } else if (ir::is_float(type)) {
        zero = module_->constant_float(type, 0.0);
    }
    if (zero) {
        builder_.create_store(zero, address, false, 0);
    }
}

void CIRGen::emit_branch(ir::BasicBlock* target) {
    if (builder_.insert_block() && !builder_.insert_block()->terminated()) {
        builder_.create_br(target);
    }
}

void CIRGen::emit_conditional_branch(ir::Value* condition, ir::BasicBlock* then_block,
                                     ir::BasicBlock* else_block) {
    if (!builder_.insert_block() || builder_.insert_block()->terminated()) {
        return;
    }
    // A null condition means the expression it came from already reported an error.
    // Branching on it would put a null operand in the IR, which the verifier rejects
    // and the back ends fault on, so the then-branch is skipped instead: the
    // diagnostic is already emitted, and this keeps the rest of the function valid.
    if (condition == nullptr) {
        builder_.create_br(else_block);
        return;
    }
    builder_.create_cond_br(condition, then_block, else_block);
}

void CIRGen::emit_return(const frontend::AstNode& statement) {
    if (statement.children.empty() || !statement.children.front()) {
        builder_.create_ret(nullptr);
        return;
    }
    if (statement.children.size() == 1 && statement.children.front() &&
        statement.children.front()->kind == frontend::AstKind::UnaryExpression &&
        statement.children.front()->text == "*" &&
        !statement.children.front()->children.empty() &&
        statement.children.front()->children.front() &&
        statement.children.front()->children.front()->kind ==
            frontend::AstKind::Identifier &&
        statement.children.front()->children.front()->text == "this") {
        auto pointer = emit_expression(*statement.children.front()->children.front());
        if (pointer.value) {
            emit_cleanups();
            builder_.create_ret(pointer.value);
            return;
        }
    }
    const auto ast_type = function_ast_types_.find(current_function_);
    if (ast_type != function_ast_types_.end() && ast_type->second &&
        ast_type->second->return_type &&
        ast_type->second->return_type->is_reference) {
        auto address = emit_lvalue(*statement.children.front());
        if (address.value && current_function_->type &&
            current_function_->type->return_type) {
            auto* value = address.value;
            // Structural, not pointer identity: an instance's return type is a
            // fresh Type object, so identity reported a difference where there was
            // none and emitted a cast from a type to itself, which the backend
            // cannot encode (ADR 0036).
            if (!value->type ||
                !ir::same_type(value->type, current_function_->type->return_type)) {
                value = builder_.create(ir::Opcode::BitCast,
                                        current_function_->type->return_type,
                                        {value}, "reference.return");
            }
            emit_return_cleanups();
            builder_.create_ret(value);
            return;
        }
    }
    if (current_function_->type && current_function_->type->return_type &&
        (ir::is_integer(current_function_->type->return_type) ||
         ir::is_float(current_function_->type->return_type)) &&
        statement.children.front()->kind ==
            frontend::AstKind::CallExpression) {
        auto value = emit_expression(*statement.children.front());
        if (value.value && (!value.type ||
                            value.type->kind != ir::TypeKind::Struct)) {
            // The call already produced the value. Emitting it again here ran
            // its side effects twice: `return bump();` incremented twice, which
            // is how a forwarding wrapper read the wrong byte.
            auto converted = promote(value.value, value.type,
                                     current_function_->type->return_type);
            emit_return_cleanups();
            builder_.create_ret(converted);
            return;
        }
        if (value.value && value.type &&
            value.type->kind == ir::TypeKind::Struct) {
            auto* storage = builder_.create_alloca(value.type, 0,
                                                       "return.temp");
            builder_.create_store(value.value, storage);
            const auto record = ir_records_.find(value.type);
            if (record != ir_records_.end() && record->second) {
                const auto& return_type =
                    current_function_->type->return_type;
                if (auto* method =
                        find_conversion_method(record->second->tag, return_type)) {
                    auto* self = storage;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self}, "return.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self},
                        method->type->return_type,
                        "return.conversion");
                    auto* converted = promote(
                        call, method->type->return_type,
                        return_type);
                    if (converted) {
                        emit_return_cleanups();
                        builder_.create_ret(converted);
                        return;
                    }
                }
            }
            // A record with no conversion is not a return value. Reporting it
            // here keeps the call from being emitted a second time by the
            // generic path below, which returned a record from an integer
            // function and left invalid IR behind.
            error(statement.location,
                  "the returned record has no conversion to the return type");
            emit_cleanups();
            builder_.create_ret(nullptr);
            return;
        }
    }
    if (current_function_->type && current_function_->type->return_type &&
        (ir::is_integer(current_function_->type->return_type) ||
         ir::is_float(current_function_->type->return_type)) &&
        statement.children.front()->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(statement.children.front()->text)) {
            // A reference to a record names the record, so s[i] on a
            // reference parameter reaches operator[] like a direct object.
            const auto object_type = record_object_type(local->frontend_type);
            if (object_type && object_type->kind == frontend::TypeKind::Record &&
                object_type->record) {
                if (auto* method = find_conversion_method(
                        object_type->record->tag,
                        current_function_->type->return_type)) {
                    auto self = emit_lvalue(*statement.children.front());
                    if (self.value) {
                        if (self.value->type !=
                            method->type->parameters[0]) {
                            self.value = builder_.create(
                                ir::Opcode::BitCast,
                                method->type->parameters[0],
                                {self.value}, "return.this");
                        }
                        auto* call = create_call_instruction(
                            method, {self.value},
                            method->type->return_type,
                            "return.conversion");
                        auto* converted = promote(
                            call, method->type->return_type,
                            current_function_->type->return_type);
                        if (converted) {
                            emit_return_cleanups();
                            builder_.create_ret(converted);
                            return;
                        }
                    }
                }
            }
        }
    }
    if (current_function_->type && current_function_->type->return_type &&
        current_function_->type->return_type->kind == ir::TypeKind::Struct) {
        const auto kind = statement.children.front()->kind;
        if (kind == frontend::AstKind::InitializerList) {
            auto* storage = builder_.create_alloca(
                current_function_->type->return_type, 0, "return.temp");
            emit_initializer(*statement.children.front(), storage,
                             current_function_->type->return_type);
            auto* loaded = builder_.create_load(
                current_function_->type->return_type, storage, false, 0,
                "return.record");
            emit_return_cleanups();
            builder_.create_ret(loaded);
            return;
        }
        const bool scalar = kind == frontend::AstKind::IntegerLiteral ||
                            kind == frontend::AstKind::FloatLiteral ||
                            kind == frontend::AstKind::CharLiteral ||
                            kind == frontend::AstKind::StringLiteral;
        if (scalar) {
            const auto record =
                ir_records_.find(current_function_->type->return_type);
            if (record != ir_records_.end() && record->second) {
                auto* constructor =
                    select_constructor(record->second->tag, 1, 0);
                if (constructor && constructor->type &&
                    constructor->type->parameters.size() >= 2) {
                    auto value = emit_expression(*statement.children.front());
                    if (value.value) {
                        value.value = promote(
                            value.value, value.type,
                            constructor->type->parameters[1]);
                        auto* storage = builder_.create_alloca(
                            current_function_->type->return_type, 0,
                            "return.temp");
                        auto* self = storage;
                        if (self->type !=
                            constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                constructor->type->parameters[0], {self},
                                "return.this");
                        }
                        create_call_instruction(
                            constructor, {self, value.value}, nullptr,
                            "return.constructor");
                        auto* loaded = builder_.create_load(
                            current_function_->type->return_type, storage,
                            false, 0, "return.record");
                        emit_return_cleanups();
                        builder_.create_ret(loaded);
                        return;
                    }
                }
            }
        }
    }
    auto value = emit_expression(*statement.children.front());
    auto* converted = promote(value.value, value.type,
                              current_function_->type ? current_function_->type->return_type
                                                      : nullptr);
    emit_return_cleanups();
    builder_.create_ret(converted);
}

CIRGen::Expression CIRGen::record_conversion_self(const Expression& value,
                                                  const char* temp_name) {
    if (!value.value || !value.type) {
        return {};
    }
    // A reference-returning call (or an assignment, whose result is the left
    // object's address) already produced the record's address; it is the object
    // the conversion operator should act on, not a copy of it.
    if (value.value->type &&
        value.value->type->kind == ir::TypeKind::Pointer &&
        value.value->type->element &&
        ir::same_type(value.value->type->element, value.type)) {
        return value;
    }
    // An addressable record reached the value through a load from the object's
    // home. Keeping that address lets the conversion operator act on the
    // original object without lowering the operand's expression a second time
    // (which duplicated calls, increments and member side effects).
    if (value.value->kind == ir::ValueKind::Instruction) {
        const auto* load = static_cast<const ir::Instruction*>(value.value);
        if (load->opcode == ir::Opcode::Load && !load->operands.empty() &&
            load->operands[0] && load->operands[0]->type &&
            load->operands[0]->type->kind == ir::TypeKind::Pointer &&
            load->operands[0]->type->element &&
            ir::same_type(load->operands[0]->type->element, value.type)) {
            Expression self;
            self.value = const_cast<ir::Value*>(load->operands[0]);
            self.type = value.type;
            return self;
        }
    }
    // A prvalue record (a by-value call result, a conditional, a cast) has no
    // address until it is stored. Use the value already emitted for the
    // operand, so a call with side effects runs exactly once.
    auto* storage = builder_.create_alloca(value.type, 0, temp_name);
    builder_.create_store(value.value, storage);
    Expression self;
    self.value = storage;
    self.type = value.type;
    return self;
}

ir::Value* CIRGen::emit_condition(const frontend::AstNode& expression) {
    auto value = emit_expression(expression);
    if (!value.value || !value.type) {
        return nullptr;
    }
    if (ir::is_integer(value.type) && value.type->bits == 1) {
        return value.value;
    }
    if (value.type->kind == ir::TypeKind::Struct) {
        const auto record = ir_records_.find(value.type);
        if (record != ir_records_.end() && record->second) {
            if (auto* method = find_conversion_method(record->second->tag,
                                                      module_->types().bool_type())) {
                const bool from_integer =
                    !ir::same_type(method->type->return_type,
                                   module_->types().bool_type());
                Expression self =
                    record_conversion_self(value, "tobool.temp");
                if (self.value) {
                    if (self.value->type != method->type->parameters[0]) {
                        self.value = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self.value}, "tobool.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self.value},
                        method->type->return_type, "tobool.call");
                    if (from_integer) {
                        auto* zero = module_->constant_int(
                            method->type->return_type, 0);
                        return builder_.create_icmp(
                            ir::ICmpPredicate::Ne, call, zero, "tobool.int");
                    }
                    return call;
                }
            }
        }
    }
    if (ir::is_pointer(value.type)) {
        return builder_.create_icmp(ir::ICmpPredicate::Ne, value.value,
                                    module_->constant_null(value.type), "tobool");
    }
    if (ir::is_float(value.type)) {
        return builder_.create_fcmp(ir::FCmpPredicate::One, value.value,
                                    module_->constant_float(value.type, 0.0), "tobool");
    }
    auto* zero = module_->constant_int(value.type, 0);
    return builder_.create_icmp(ir::ICmpPredicate::Ne, value.value, zero, "tobool");
}

CIRGen::Expression CIRGen::emit_expression(const frontend::AstNode& expression) {
    switch (expression.kind) {
    case frontend::AstKind::IntegerLiteral:
        return emit_integer_literal(expression);
    case frontend::AstKind::FloatLiteral: {
        const bool is_float = !expression.text.empty() &&
                              (expression.text.back() == 'f' || expression.text.back() == 'F');
        const auto type = module_->types().float_type(is_float ? 32 : 64);
        const auto value = evaluate_float_constant(expression);
        if (!value) {
            error(expression.location, "invalid floating literal");
            return {};
        }
        return {module_->constant_float(type, *value), type};
    }
    case frontend::AstKind::CharLiteral: {
        long long value = 0;
        if (!sema_.evaluate_constant_expression(expression, value)) {
            error(expression.location, "invalid character constant");
            return {};
        }
        const auto type = int_type();
        return {module_->constant_int(type, value), type};
    }
    case frontend::AstKind::StringLiteral:
        return emit_string_literal(expression);
    case frontend::AstKind::Identifier: {
        if (expression.text == "__func__" && current_function_) {
            frontend::AstNode node;
            node.kind = frontend::AstKind::StringLiteral;
            node.location = expression.location;
            const auto source_name =
                function_source_names_.find(current_function_);
            node.text = "\"" +
                        (source_name != function_source_names_.end()
                             ? source_name->second
                             : current_function_->name) +
                        "\"";
            return emit_string_literal(node);
        }
        if (auto* local = lookup_local(expression.text)) {
            if (local->frontend_type && local->frontend_type->is_reference &&
                local->type && local->type->kind == ir::TypeKind::Pointer) {
                auto* pointer = builder_.create_load(local->type, local->address, false, 0,
                                                     expression.text + ".ref");
                if (local->frontend_type->element &&
                    local->frontend_type->element->is_atomic) {
                    Expression address;
                    address.value = pointer;
                    address.type = local->type->element;
                    address.is_atomic = true;
                    return emit_atomic_load(address, expression.location);
                }
                return {builder_.create_load(local->type->element, pointer, false, 0,
                                             expression.text + ".load"),
                        local->type->element};
            }
            if (local->type && local->type->kind == ir::TypeKind::Array) {
                auto* zero = module_->constant_int(int_type(), 0);
                auto* decay = builder_.create_gep(local->type, local->address, {zero, zero},
                                                  false, expression.text + ".decay");
                decay->type = module_->types().pointer_type(local->type->element);
                return {decay, decay->type};
            }
            if (local->frontend_type && local->frontend_type->is_atomic) {
                Expression address;
                address.value = local->address;
                address.type = local->type;
                address.is_atomic = true;
                return emit_atomic_load(address, expression.location);
            }
            const bool is_volatile =
                local->frontend_type && local->frontend_type->is_volatile;
            return {builder_.create_load(local->type, local->address,
                                         is_volatile, 0,
                                         expression.text + ".load"),
                    local->type};
        }
        auto* global = lookup_global(expression.text);
        if (in_static_method_ && current_class_) {
            global = lookup_global(current_class_->tag + "::" + expression.text);
        }
        if (global) {
            auto* variable = global;
            if (variable->element_type &&
                variable->element_type->kind == ir::TypeKind::Array) {
                auto* zero = module_->constant_int(int_type(), 0);
                auto* decay = builder_.create_gep(variable->element_type, variable, {zero, zero},
                                                  false, expression.text + ".decay");
                decay->type = module_->types().pointer_type(variable->element_type->element);
                return {decay, decay->type};
            }
            const auto frontend = global_frontend_types_.find(variable);
            if (frontend != global_frontend_types_.end() && frontend->second &&
                frontend->second->is_atomic) {
                Expression address;
                address.value = variable;
                address.type = variable->element_type;
                address.is_atomic = true;
                return emit_atomic_load(address, expression.location);
            }
            return {builder_.create_load(
                        variable->element_type, variable,
                        volatile_globals_.contains(variable), 0,
                        expression.text + ".load"),
                    variable->element_type};
        }
        if (current_class_) {
            bool has_member = false;
            for (auto* current = current_class_; current != nullptr;
                 current = current->base && current->base->record
                               ? current->base->record.get()
                               : nullptr) {
                if (std::any_of(current->members.begin(), current->members.end(),
                                [&](const frontend::RecordMember& member) {
                                    return member.name == expression.text;
                                })) {
                    has_member = true;
                    break;
                }
            }
            if (has_member) {
                return emit_implicit_member(expression.text, expression.location);
            }
        }
        if (!lookup_function(expression.text)) {
            const auto symbol = sema_.global_symbol(expression.text);
            if (symbol && symbol->kind == frontend::Sema::GlobalSymbol::Kind::Function &&
                symbol->type &&
                symbol->type->kind == frontend::TypeKind::Function) {
                const auto ir_type = map_type(symbol->type);
                if (ir_type && ir_type->kind == ir::TypeKind::Function) {
                    auto* declaration = module_->add_function(
                        expression.text, ir_type, ir::Linkage::External, true);
                    declaration->declaration = true;
                    for (std::size_t index = 0;
                         index < ir_type->parameters.size(); ++index) {
                        declaration->add_parameter(
                            ir_type->parameters[index],
                            "parameter" + std::to_string(index));
                    }
                    functions_[expression.text] = declaration;
                    function_ast_types_[declaration] = symbol->type;
                }
            }
        }
        auto* function = lookup_function(expression.text);
        if (function) {
            const auto type = module_->types().pointer_type(function->type);
            auto* address = builder_.create(ir::Opcode::BitCast, type, {function},
                                            "function.ptr");
            return {address, type};
        }
        long long constant = 0;
        if (sema_.evaluate_constant_expression(expression, constant)) {
            const auto type = int_type();
            return {module_->constant_int(type, constant), type};
        }
        error(expression.location, "identifier '" + expression.text + "' has no IR binding");
        return {};
    }
    case frontend::AstKind::UnaryExpression:
        return emit_unary(expression);
    case frontend::AstKind::PostfixExpression: {
        if (!expression.children.empty() && expression.children.front() &&
            expression.children.front()->kind == frontend::AstKind::Identifier) {
            if (auto* local = lookup_local(expression.children.front()->text)) {
                if (local->frontend_type &&
                    local->frontend_type->kind == frontend::TypeKind::Record &&
                    local->frontend_type->record) {
                    // The front end records which operator the postfix
                    // expression selected; use that exact overload. A lone
                    // operator keeps the historical key fallback.
                    ir::Function* overload = nullptr;
                    if (const auto* selection =
                            sema_.member_call_selection(expression)) {
                        overload = find_method_overload(
                            local->frontend_type->record->tag,
                            "operator" + expression.text,
                            selection->is_const, selection->type);
                    }
                    const auto methods =
                        class_methods_.find(local->frontend_type->record->tag);
                    if (overload == nullptr && methods != class_methods_.end()) {
                        // A true pre/post overload pair is keyed by parameter
                        // signature; the postfix form is the one that takes an
                        // extra `int`.
                        const auto prefix = "operator" + expression.text + "#";
                        for (const auto& [key, candidate] : methods->second) {
                            if (candidate && candidate->type &&
                                candidate->type->parameters.size() > 1 &&
                                key.starts_with(prefix)) {
                                overload = candidate;
                                break;
                            }
                        }
                    }
                    if (overload == nullptr && methods != class_methods_.end()) {
                        auto method =
                            methods->second.find("operator" + expression.text + "#1");
                        if (method == methods->second.end()) {
                            method = methods->second.find(
                                "operator" + expression.text);
                        }
                        if (method == methods->second.end()) {
                            method = methods->second.find(
                                "operator" + expression.text + "#0");
                        }
                        if (method != methods->second.end()) {
                            overload = method->second;
                        }
                    }
                    if (overload != nullptr) {
                        auto self = emit_lvalue(*expression.children.front());
                        if (self.value) {
                            auto* self_value = self.value;
                            if (self_value->type != overload->type->parameters[0]) {
                                self_value = builder_.create(
                                    ir::Opcode::BitCast,
                                    overload->type->parameters[0],
                                    {self_value}, "post.this");
                            }
                            std::vector<ir::Value*> arguments{self_value};
                            if (overload->type->parameters.size() > 1) {
                                arguments.push_back(module_->constant_int(
                                    overload->type->parameters[1], 0));
                            }
                            auto* call = create_call_instruction(
                                overload, std::move(arguments),
                                overload->type->return_type, "post.operator");
                            return reference_result(call, overload,
                                                    overload->type->return_type);
                        }
                    }
                }
            }
        }
        auto address = emit_lvalue(*expression.children.front());
        if (!address.value) {
            return {};
        }
        if (address.is_atomic) {
            auto* one = module_->constant_int(int_type(), 1);
            auto* old = emit_atomic_update(
                address, expression.text == "++" ? "+=" : "-=", one, int_type(), false,
                expression.location);
            if (!old) {
                return {};
            }
            return {old, address.type};
        }
        if (address.bit_field ||
            (address.type && (ir::is_integer(address.type) ||
                              ir::is_float(address.type)))) {
            auto* old =
                emit_increment(address, expression.text == "++", true);
            if (!old) {
                return {};
            }
            return {old, address.type};
        }
        const auto old = builder_.create_load(address.type, address.value, false, 0,
                                              "post.old");
        ir::Value* updated = nullptr;
        if (address.type && address.type->kind == ir::TypeKind::Pointer) {
            auto* one = module_->constant_int(int_type(), expression.text == "++" ? 1 : -1);
            updated = builder_.create_gep(address.type->element, old, {one}, false,
                                          "post.new");
            updated->type = address.type;
        } else {
            auto* one = module_->constant_int(address.type, 1);
            updated = expression.text == "++"
                          ? builder_.create_add(old, one, "post.new")
                          : builder_.create_sub(old, one, "post.new");
        }
        builder_.create_store(updated, address.value);
        return {old, address.type};
    }
    case frontend::AstKind::LambdaExpression:
        return emit_lambda(expression);
    case frontend::AstKind::ConditionalExpression:
        return emit_condition_expression(expression);
    case frontend::AstKind::BinaryExpression:
        return emit_binary(expression);
    case frontend::AstKind::AssignmentExpression:
        return emit_assignment(expression);
    case frontend::AstKind::CallExpression:
        return emit_call(expression);
    case frontend::AstKind::SubscriptExpression:
        return emit_subscript(expression);
    case frontend::AstKind::MemberExpression:
        return emit_member(expression);
    case frontend::AstKind::CompoundLiteral: {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            error(expression.location, "malformed compound literal");
            return {};
        }
        const auto frontend_type =
            sema_.type_from_type_name(*expression.children[0]);
        const auto type = map_type(frontend_type);
        if (!type) {
            return {};
        }
        auto* storage = builder_.create_alloca(type, 0, "compound.literal");
        emit_initializer(*expression.children[1], storage, type);
        return {storage, type};
    }
    case frontend::AstKind::CastExpression:
        return emit_cast(expression);
    case frontend::AstKind::TypeIdExpression:
        return emit_typeid(expression);
    case frontend::AstKind::GenericSelection: {
        if (expression.children.empty() || !expression.children.front()) {
            return {};
        }
        frontend::TypePtr control_type;
        const auto& control = *expression.children.front();
        if (control.kind == frontend::AstKind::Identifier) {
            if (const auto* local = lookup_local(control.text)) {
                control_type = local->frontend_type;
            }
        } else if (control.kind == frontend::AstKind::IntegerLiteral) {
            control_type = sema_.type_named("int");
        } else if (control.kind == frontend::AstKind::FloatLiteral) {
            control_type = sema_.type_named("double");
        } else if (control.kind == frontend::AstKind::CastExpression &&
                   !control.children.empty() && control.children.front()) {
            control_type = sema_.type_from_type_name(
                *control.children.front());
        }
        const frontend::AstNode* selected = nullptr;
        const frontend::AstNode* fallback = nullptr;
        std::function<bool(const frontend::TypePtr&,
                           const frontend::TypePtr&)>
            types_match;
        types_match = [&](const frontend::TypePtr& left,
                          const frontend::TypePtr& right) -> bool {
            if (!left || !right) {
                return false;
            }
            if (left->kind != right->kind) {
                return false;
            }
            if (left->kind == frontend::TypeKind::Pointer) {
                return types_match(left->element, right->element);
            }
            if (left->kind == frontend::TypeKind::Record) {
                return left->record && right->record &&
                       left->record->tag == right->record->tag;
            }
            return true;
        };
        for (std::size_t index = 1; index + 1 < expression.children.size();) {
            const auto* label = expression.children[index].get();
            if (!label) {
                break;
            }
            if (label->kind == frontend::AstKind::TypeName) {
                const auto label_type = sema_.type_from_type_name(*label);
                if (!selected && types_match(control_type, label_type)) {
                    selected = expression.children[index + 1].get();
                }
                index += 2;
            } else {
                fallback = expression.children[index].get();
                index += 1;
            }
        }
        const auto* chosen = selected ? selected : fallback;
        return chosen ? emit_expression(*chosen) : CIRGen::Expression{};
    }
    case frontend::AstKind::SizeofExpression:
    case frontend::AstKind::AlignofExpression:
        return emit_sizeof(expression);
    case frontend::AstKind::OffsetofExpression: {
        long long value = 0;
        if (!sema_.evaluate_constant_expression(expression, value)) {
            error(expression.location, "invalid offsetof expression");
            return {};
        }
        const auto type = size_type();
        return {module_->constant_int(type, value), type};
    }
    case frontend::AstKind::CommaExpression:
        if (expression.children.size() >= 2) {
            static_cast<void>(emit_expression(*expression.children[0]));
            return emit_expression(*expression.children[1]);
        }
        return {};
    default:
        error(expression.location,
              "unsupported expression in IRGen: " +
                  std::string(frontend::ast_kind_name(expression.kind)));
        return {};
    }
}

CIRGen::Expression CIRGen::emit_lambda(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    const auto lambda_type = sema_.expression_type(expression);
    if (!lambda_type || lambda_type->kind != frontend::TypeKind::Pointer ||
        !lambda_type->element ||
        lambda_type->element->kind != frontend::TypeKind::Function) {
        error(expression.location, "cannot determine lambda type");
        return {};
    }
    const bool has_captures =
        !expression.labels.empty() || expression.children.size() > 2;
    if (has_captures) {
        std::vector<std::string> captures = expression.labels;
        const bool default_by_reference =
            std::find(captures.begin(), captures.end(), "&") != captures.end();
        const bool default_by_value =
            std::find(captures.begin(), captures.end(), "=") != captures.end();
        if (default_by_reference || default_by_value) {
            std::vector<std::string> names;
            for (const auto& scope : scopes_) {
                for (const auto& [name, binding] : scope) {
                    if (name != "this" && binding.frontend_type) {
                        names.push_back(name);
                    }
                }
            }
            std::sort(names.begin(), names.end());
            names.erase(std::unique(names.begin(), names.end()), names.end());
            captures.clear();
            for (const auto& name : names) {
                captures.push_back((default_by_reference ? "&" : "") + name);
            }
        }
        const auto byte_type = module_->types().int_type(8);
        std::vector<ir::TypePtr> fields{
            module_->types().pointer_type(byte_type)};
        std::vector<std::string> field_names{"__fn"};
        std::vector<frontend::TypePtr> capture_types;
        for (const auto& capture : captures) {
            const bool by_reference = capture.starts_with("&");
            const auto name =
                by_reference ? capture.substr(1) : std::string(capture);
            auto* local = lookup_local(name);
            if (!local || !local->frontend_type) {
                error(expression.location,
                      "unknown lambda capture '" + name + "'");
                return {};
            }
            const auto local_type = local->type ? local->type
                                                : map_type(local->frontend_type);
            const auto field_type =
                by_reference ? module_->types().pointer_type(local_type)
                             : local_type;
            fields.push_back(field_type);
            field_names.push_back(name);
            if (by_reference) {
                auto reference =
                    std::make_shared<frontend::Type>(*local->frontend_type);
                reference->is_reference = true;
                capture_types.push_back(std::move(reference));
            } else {
                capture_types.push_back(local->frontend_type);
            }
        }
        std::vector<std::pair<std::string, const frontend::AstNode*>>
            init_captures;
        for (std::size_t index = 2; index < expression.children.size();
             ++index) {
            const auto* capture = expression.children[index].get();
            if (!capture || capture->kind != frontend::AstKind::LambdaCapture ||
                capture->children.empty() || !capture->children.front()) {
                continue;
            }
            const auto capture_type =
                sema_.expression_type(*capture->children.front());
            if (!capture_type) {
                continue;
            }
            fields.push_back(map_type(capture_type));
            field_names.push_back(capture->text);
            capture_types.push_back(capture_type);
            init_captures.emplace_back(capture->text,
                                       capture->children.front().get());
        }
        const auto closure_type = module_->types().struct_type(
            "__lambda_closure_" + std::to_string(lambda_counter_), fields,
            field_names);
        std::vector<ir::TypePtr> parameters{
            module_->types().pointer_type(closure_type)};
        for (const auto& parameter : lambda_type->element->parameters) {
            parameters.push_back(parameter_ir_type(map_type(parameter)));
        }
        const auto function_type = module_->types().function_type(
            map_type(lambda_type->element->return_type), parameters, false);
        auto* function = module_->add_function(
            "__lambda_" + std::to_string(lambda_counter_++), function_type,
            ir::Linkage::Internal, false);
        function->add_parameter(module_->types().pointer_type(closure_type),
                                "__closure");

        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        local_cleanups_.clear();
        // The lambda body is a separate function: its pads are emitted by
        // generate_function, not here, so its catch state must not leak into the
        // function that is still being lowered around this expression.
        const auto previous_catch_exit_pads = std::move(catch_exit_pads_);
        const auto previous_catch_copy_pads = std::move(catch_copy_pads_);
        const auto previous_catch_handlers = std::move(catch_handlers_);
        catch_exit_pads_.clear();
        catch_copy_pads_.clear();
        catch_handlers_.clear();
        // The lambda body is a separate IR function, so its destructor and copy
        // constructor calls must route to its own terminate pad, not the pad of
        // the function that is lowering the expression (ADR 0068 amendment: a
        // body built while another function's scope is live used to have no
        // pad). Save the wrapping function's noexcept state and build the
        // lambda's, which is emitted by emit_noexcept_pad below.
        const auto previous_noexcept_function = noexcept_pad_function_;
        auto* previous_noexcept_pad = noexcept_pad_;
        auto* previous_landing = current_landing_pad_;
        const bool previous_unwinding = unwinding_cleanup_;
        noexcept_pad_function_ = function;
        noexcept_pad_ = nullptr;
        current_landing_pad_ = nullptr;
        unwinding_cleanup_ = false;
        auto* closure_address = builder_.create_alloca(
            module_->types().pointer_type(closure_type), 0, "__closure.addr");
        builder_.create_store(function->parameters[0].get(), closure_address);
        declare_local("__closure",
                      LocalBinding{closure_address, function->parameters[0]->type,
                                   nullptr});
        const auto* declarator = expression.children[0].get();
        std::size_t parameter_index = 0;
        if (declarator) {
            for (std::size_t index = 1; index < declarator->children.size();
                 ++index) {
                const auto* parameter = declarator->children[index].get();
                if (!parameter ||
                    parameter->kind != frontend::AstKind::ParameterDeclaration ||
                    parameter_index >=
                        lambda_type->element->parameters.size()) {
                    continue;
                }
                function->add_parameter(
                    parameter_ir_type(map_type(lambda_type->element->parameters[parameter_index])),
                    parameter_name(*parameter, parameter_index));
                auto* parameter_address = builder_.create_alloca(
                    function->parameters[parameter_index + 1]->type, 0,
                    parameter_name(*parameter, parameter_index) + ".addr");
                builder_.create_store(
                    function->parameters[parameter_index + 1].get(),
                    parameter_address);
                declare_local(parameter_name(*parameter, parameter_index),
                              LocalBinding{parameter_address,
                                           function->parameters[parameter_index + 1]
                                               ->type,
                                           lambda_type->element
                                               ->parameters[parameter_index]});
                ++parameter_index;
            }
        }
        auto* closure_pointer = builder_.create_load(
            module_->types().pointer_type(closure_type), closure_address, false,
            0, "__closure.load");
        for (std::size_t index = 0; index < captures.size(); ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            auto* field_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index + 1));
            auto* field = builder_.create_gep(
                closure_type, closure_pointer, {zero, field_index}, false,
                "capture." + captures[index]);
            field->type = module_->types().pointer_type(fields[index + 1]);
            const auto name = captures[index].starts_with("&")
                                  ? captures[index].substr(1)
                                  : captures[index];
            declare_local(name,
                          LocalBinding{field, fields[index + 1],
                                       capture_types[index]});
        }
        for (std::size_t index = 0; index < init_captures.size(); ++index) {
            auto* zero = module_->constant_int(int_type(), 0);
            const auto field_position = captures.size() + index + 1;
            auto* field_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(field_position));
            auto* field = builder_.create_gep(
                closure_type, closure_pointer, {zero, field_index}, false,
                "capture." + init_captures[index].first);
            field->type =
                module_->types().pointer_type(fields[field_position]);
            declare_local(init_captures[index].first,
                          LocalBinding{field, fields[field_position],
                                       capture_types[field_position - 1]});
        }
        emit_statement(*expression.children[1]);
        if (!builder_.insert_block()->terminated()) {
            if (ir::is_void(function_type->return_type)) {
                builder_.create_ret(nullptr);
            } else {
                builder_.create_ret(
                    module_->constant_undef(function_type->return_type));
            }
        }
        emit_noexcept_pad();
        noexcept_pad_function_ = previous_noexcept_function;
        noexcept_pad_ = previous_noexcept_pad;
        current_landing_pad_ = previous_landing;
        unwinding_cleanup_ = previous_unwinding;
        scopes_ = std::move(previous_scopes);
        catch_exit_pads_ = std::move(previous_catch_exit_pads);
        catch_copy_pads_ = std::move(previous_catch_copy_pads);
        catch_handlers_ = std::move(previous_catch_handlers);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);

        lambda_metadata_[&expression] = LambdaInfo{closure_type, function_type};
        auto* storage = builder_.create_alloca(closure_type, 0, "lambda.closure");
        auto* zero = module_->constant_int(int_type(), 0);
        auto* fn_slot = builder_.create_gep(closure_type, storage, {zero, zero},
                                            false, "lambda.fn");
        fn_slot->type = module_->types().pointer_type(
            module_->types().pointer_type(byte_type));
        builder_.create_store(
            builder_.create(ir::Opcode::BitCast,
                            module_->types().pointer_type(byte_type), {function},
                            "lambda.fn.ptr"),
            fn_slot);
        for (std::size_t index = 0; index < captures.size(); ++index) {
            auto* field_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(index + 1));
            auto* field = builder_.create_gep(
                closure_type, storage, {zero, field_index}, false,
                "lambda.capture");
            field->type = module_->types().pointer_type(fields[index + 1]);
            const auto name = captures[index].starts_with("&")
                                  ? captures[index].substr(1)
                                  : captures[index];
            auto* local = lookup_local(name);
            if (!local || !local->type) {
                return {};
            }
            ir::Value* value = nullptr;
            if (captures[index].starts_with("&")) {
                value = local->address;
                if (value->type != fields[index + 1]) {
                    value = builder_.create(ir::Opcode::BitCast,
                                            fields[index + 1], {value},
                                            "lambda.capture.ref");
                }
            } else {
                value = builder_.create_load(
                    local->type, local->address, false, 0,
                    "lambda.capture.load");
                value = promote(value, local->type, fields[index + 1]);
            }
            builder_.create_store(value, field);
        }
        for (std::size_t index = 0; index < init_captures.size(); ++index) {
            const auto field_position = captures.size() + index + 1;
            auto* field_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(field_position));
            auto* field = builder_.create_gep(
                closure_type, storage, {zero, field_index}, false,
                "lambda.capture.init");
            field->type =
                module_->types().pointer_type(fields[field_position]);
            auto value = emit_expression(*init_captures[index].second);
            if (!value.value) {
                return {};
            }
            builder_.create_store(
                promote(value.value, value.type, fields[field_position]),
                field);
        }
        return {builder_.create(ir::Opcode::BitCast,
                                module_->types().pointer_type(closure_type),
                                {storage}, "lambda.closure.ptr"),
                module_->types().pointer_type(closure_type)};
    }
    const auto ir_function_type = map_type(lambda_type->element);
    if (!ir_function_type || ir_function_type->kind != ir::TypeKind::Function) {
        error(expression.location, "cannot map lambda type");
        return {};
    }
    auto* function = module_->add_function("__lambda_" +
                                               std::to_string(lambda_counter_++),
                                           ir_function_type, ir::Linkage::Internal,
                                           false);
    const auto* declarator = expression.children[0].get();
    std::size_t parameter_index = 0;
    if (declarator) {
        for (std::size_t index = 1; index < declarator->children.size(); ++index) {
            const auto* parameter = declarator->children[index].get();
            if (!parameter || parameter->kind != frontend::AstKind::ParameterDeclaration ||
                parameter_index >= lambda_type->element->parameters.size()) {
                continue;
            }
            function->add_parameter(
                parameter_ir_type(map_type(lambda_type->element->parameters[parameter_index])),
                parameter_name(*parameter, parameter_index));
            ++parameter_index;
        }
    }

    const auto previous_function = current_function_;
    const auto previous_class = current_class_;
    auto* previous_block = builder_.insert_block();
    const auto previous_scopes = std::move(scopes_);
    scopes_.clear();
    current_function_ = function;
    current_class_ = nullptr;
    auto* entry = function->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(entry);
    push_scope();
    local_cleanups_.clear();
    const auto previous_catch_exit_pads = std::move(catch_exit_pads_);
    const auto previous_catch_copy_pads = std::move(catch_copy_pads_);
    const auto previous_catch_handlers = std::move(catch_handlers_);
    catch_exit_pads_.clear();
    catch_copy_pads_.clear();
    catch_handlers_.clear();
    // As in the capturing-lambda path: the body is a separate IR function and
    // gets its own terminate pad (ADR 0068 amendment).
    const auto previous_noexcept_function = noexcept_pad_function_;
    auto* previous_noexcept_pad = noexcept_pad_;
    auto* previous_landing = current_landing_pad_;
    const bool previous_unwinding = unwinding_cleanup_;
    noexcept_pad_function_ = function;
    noexcept_pad_ = nullptr;
    current_landing_pad_ = nullptr;
    unwinding_cleanup_ = false;
    for (std::size_t index = 0; index < function->parameters.size(); ++index) {
        const auto& parameter = function->parameters[index];
        auto* address = builder_.create_alloca(parameter->type, 0,
                                               parameter->name + ".addr");
        builder_.create_store(parameter.get(), address);
        declare_local(parameter->name, LocalBinding{address, parameter->type, nullptr});
    }
    emit_statement(*expression.children[1]);
    if (!builder_.insert_block()->terminated()) {
        builder_.create_ret(module_->constant_int(ir_function_type->return_type, 0));
    }
    emit_noexcept_pad();
    noexcept_pad_function_ = previous_noexcept_function;
    noexcept_pad_ = previous_noexcept_pad;
    current_landing_pad_ = previous_landing;
    unwinding_cleanup_ = previous_unwinding;
    scopes_ = std::move(previous_scopes);
    catch_exit_pads_ = std::move(previous_catch_exit_pads);
    catch_copy_pads_ = std::move(previous_catch_copy_pads);
    catch_handlers_ = std::move(previous_catch_handlers);
    current_function_ = previous_function;
    current_class_ = previous_class;
    builder_.set_insert_point(previous_block);
    const auto pointer_type = module_->types().pointer_type(ir_function_type);
    return {builder_.create(ir::Opcode::BitCast, pointer_type, {function},
                            "lambda.ptr"),
            pointer_type};
}

CIRGen::Expression CIRGen::emit_condition_expression(
    const frontend::AstNode& expression) {
    if (expression.children.size() < 3 || !expression.children[0] ||
        !expression.children[1] || !expression.children[2]) {
        return {};
    }
    auto* condition = emit_condition(*expression.children[0]);
    std::function<frontend::TypePtr(const frontend::AstNode&)> infer_type =
        [&](const frontend::AstNode& node) -> frontend::TypePtr {
        switch (node.kind) {
        case frontend::AstKind::FloatLiteral: {
            auto type = std::make_shared<frontend::Type>();
            type->kind = !node.text.empty() &&
                                 (node.text.back() == 'f' ||
                                  node.text.back() == 'F')
                             ? frontend::TypeKind::Float
                             : frontend::TypeKind::Double;
            return type;
        }
        case frontend::AstKind::Identifier: {
            const auto* local = lookup_local(node.text);
            return local ? local->frontend_type : nullptr;
        }
        case frontend::AstKind::UnaryExpression:
            return node.children.empty() || !node.children.front()
                       ? nullptr
                       : infer_type(*node.children.front());
        case frontend::AstKind::BinaryExpression:
            if (node.children.size() >= 2 && node.children.front()) {
                auto left = infer_type(*node.children.front());
                if (left && left->kind == frontend::TypeKind::Double) {
                    return left;
                }
                if (node.children[1]) {
                    return infer_type(*node.children[1]);
                }
            }
            return nullptr;
        case frontend::AstKind::CastExpression:
            return node.children.empty() || !node.children.front()
                       ? nullptr
                       : sema_.type_from_type_name(*node.children.front());
        default:
            return nullptr;
        }
    };
    const auto then_frontend = infer_type(*expression.children[1]);
    const auto else_frontend = expression.children[2]
                                   ? infer_type(*expression.children[2])
                                   : nullptr;
    const auto pick_result = [&](frontend::TypePtr preferred,
                                 frontend::TypePtr fallback) {
        if (preferred && (preferred->kind == frontend::TypeKind::Double ||
                          preferred->kind == frontend::TypeKind::Float ||
                          preferred->kind == frontend::TypeKind::Pointer)) {
            return preferred;
        }
        if (fallback && (fallback->kind == frontend::TypeKind::Double ||
                         fallback->kind == frontend::TypeKind::Float ||
                         fallback->kind == frontend::TypeKind::Pointer)) {
            return fallback;
        }
        return preferred ? preferred : fallback;
    };
    // The analysed result type is authoritative: the local inference picks int
    // for a branch that names a variable, which would truncate an f64 or a
    // pointer into an i32 temporary.
    auto result_type = map_type(sema_.expression_type(expression));
    if (!result_type) {
        result_type = map_type(pick_result(then_frontend, else_frontend));
    }
    if (!result_type) {
        return {};
    }
    // C11 6.5.15p4: when both operands have arithmetic type, the usual
    // arithmetic conversions choose the result type. A bit-field operand
    // promotes by its width before those conversions, so the common type can
    // be narrower or differently signed than the declared type Sema gave the
    // conditional (an `unsigned int:3` conditional is an `int` on KR216).
    // KR216 and KR232 do not lower phi nodes, so the branches meet through a
    // temporary and the loaded value is converted to the width-promoted common
    // type afterwards. For the rare unsigned sub-int result type, store through
    // signed int so negative branch values are not lost before that conversion.
    auto storage_type = result_type;
    if (ir::is_integer(result_type) && !result_type->is_signed &&
        result_type->bits < profile_.int_bits) {
        storage_type =
            module_->types().int_type(profile_.int_bits, true);
    }
    auto* temporary = builder_.create_alloca(storage_type, 0, "cond.tmp");
    auto* then_block = current_function_->add_block("cond.then");
    auto* else_block = current_function_->add_block("cond.else");
    auto* end_block = current_function_->add_block("cond.end");
    emit_conditional_branch(condition, then_block, else_block);

    builder_.set_insert_point(then_block);
    auto then_value = emit_expression(*expression.children[1]);
    if (!then_value.value) {
        return {};
    }
    auto* converted_then = promote(then_value.value, then_value.type, storage_type);
    builder_.create_store(converted_then, temporary);
    emit_branch(end_block);

    builder_.set_insert_point(else_block);
    auto else_value = emit_expression(*expression.children[2]);
    if (!else_value.value) {
        return {};
    }
    auto* converted_else = promote(else_value.value, else_value.type, storage_type);
    builder_.create_store(converted_else, temporary);
    emit_branch(end_block);

    builder_.set_insert_point(end_block);
    ir::Value* loaded =
        builder_.create_load(storage_type, temporary, false, 0, "cond.load");
    ir::TypePtr effective_type = result_type;
    if (ir::is_integer(then_value.type) && ir::is_integer(else_value.type)) {
        const auto then_promoted = promoted_operand_type(then_value);
        const auto else_promoted = promoted_operand_type(else_value);
        if (then_promoted && else_promoted &&
            ir::is_integer(then_promoted) && ir::is_integer(else_promoted)) {
            const auto common =
                common_integer_type(then_promoted, else_promoted);
            if (common) {
                effective_type = common;
            }
        }
    }
    if (effective_type != storage_type) {
        loaded = promote(loaded, storage_type, effective_type);
    }
    return {loaded, effective_type};
}

CIRGen::Expression CIRGen::emit_integer_literal(const frontend::AstNode& expression) {
    long long value = 0;
    if (!sema_.evaluate_constant_expression(expression, value)) {
        error(expression.location, "invalid integer literal");
        return {};
    }
    const auto bool_literal =
        std::find(expression.labels.begin(), expression.labels.end(), "bool-literal") !=
        expression.labels.end();
    const auto type = bool_literal ? module_->types().bool_type()
                                   : type_for_integer_literal(expression.text, value);
    return {module_->constant_int(type, bool_literal ? (value != 0 ? 1 : 0) : value),
            type};
}

ir::TypePtr CIRGen::type_for_integer_literal(std::string_view text, std::int64_t value) {
    bool is_unsigned = false;
    int long_count = 0;
    for (auto index = text.size(); index > 0; --index) {
        const char c = text[index - 1];
        if (c == 'u' || c == 'U') {
            is_unsigned = true;
        } else if (c == 'l' || c == 'L') {
            ++long_count;
        } else {
            break;
        }
    }
    const auto width = [&](frontend::TypeKind kind) -> std::uint32_t {
        switch (kind) {
        case frontend::TypeKind::Int:
            return profile_.int_bits;
        case frontend::TypeKind::Long:
            return profile_.long_bits;
        case frontend::TypeKind::LongLong:
            return profile_.long_long_bits;
        default:
            return 0;
        }
    };
    const auto magnitude = static_cast<std::uint64_t>(value);
    const auto fits = [&](frontend::TypeKind kind, bool candidate_unsigned) {
        const auto bits = width(kind);
        if (bits == 0) return false;
        // A 64-bit candidate is not automatically a fit: a non-decimal value
        // above INT64_MAX (e.g. 0xFFFFFFFFFFFFFFFF) only fits the unsigned
        // candidate. Compare the uint64 magnitude against each type's actual
        // maximum, matching Sema::integer_literal_type and C11 6.4.4.1.
        const std::uint64_t maximum =
            bits >= 64
                ? (candidate_unsigned ? ~std::uint64_t{0}
                                      : std::uint64_t{0x7FFFFFFFFFFFFFFFULL})
                : (candidate_unsigned
                       ? (std::uint64_t{1} << bits) - 1
                       : (std::uint64_t{1} << (bits - 1)) - 1);
        return magnitude <= maximum;
    };
    const auto typed = [&](frontend::TypeKind kind, bool unsigned_type) {
        return module_->types().int_type(width(kind), !unsigned_type);
    };
    // C11 6.4.4.1, the same choice Sema::analyze_expression makes. The suffix
    // is part of the type: `0xFFFEu` names unsigned int, which is 16 bits on
    // kr216 even though the value fits in the 32-bit `long` the old search
    // reached first. Typing it `long` widened the surrounding `&` to a 32-bit
    // operation wrapped in zext/trunc.
    if (long_count > 0 || is_unsigned) {
        const auto chosen = long_count >= 2   ? frontend::TypeKind::LongLong
                            : long_count == 1 ? frontend::TypeKind::Long
                                              : frontend::TypeKind::Int;
        return typed(chosen, is_unsigned);
    }
    // An unsuffixed decimal literal takes the first of `int`, `long`,
    // `long long` that can represent it; a hexadecimal or octal literal may
    // also take the unsigned type of the same width. Choosing `int`
    // unconditionally made `long x = 32768;` an i16 constant on kr216,
    // contradicting the target's own 32-bit `long`.
    const bool prefixed_base = text.size() > 1 && text.front() == '0';
    for (const auto candidate : {frontend::TypeKind::Int, frontend::TypeKind::Long,
                                 frontend::TypeKind::LongLong}) {
        if (fits(candidate, false)) {
            return typed(candidate, false);
        }
        if (prefixed_base && fits(candidate, true)) {
            return typed(candidate, true);
        }
    }
    return module_->types().int_type(width(frontend::TypeKind::LongLong), false);
}

CIRGen::Expression CIRGen::emit_string_literal(const frontend::AstNode& expression) {
    auto bytes = decode_string(expression.text);
    bytes.push_back(0);
    const auto array_type = module_->types().array_type(
        module_->types().int_type(8, true), bytes.size());
    const auto name = ".str." + std::to_string(string_counter_++);
    auto* global = module_->add_global(name, array_type, true, 1);
    global->initializer = module_->constant_data_array(
        array_type, std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
    auto* zero = module_->constant_int(int_type(), 0);
    auto* address = builder_.create_gep(array_type, global, {zero, zero}, false, "str");
    address->type = module_->types().pointer_type(module_->types().int_type(8, true));
    return {address, address->type};
}

std::string CIRGen::decode_string(std::string_view text) const {
    while (text.size() >= 2 && (text[0] == 'u' || text[0] == 'U' || text[0] == 'L')) {
        if (text[0] == 'u' && text.size() >= 3 && text[1] == '8') {
            text.remove_prefix(2);
        } else {
            text.remove_prefix(1);
        }
    }
    if (text.size() < 2 || text.front() != '"') {
        return {};
    }
    text.remove_prefix(1);
    if (!text.empty() && text.back() == '"') {
        text.remove_suffix(1);
    }
    std::string result;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] != '\\' || index + 1 >= text.size()) {
            result.push_back(text[index]);
            continue;
        }
        const char escape = text[++index];
        switch (escape) {
        case 'n':
            result.push_back('\n');
            break;
        case 't':
            result.push_back('\t');
            break;
        case 'r':
            result.push_back('\r');
            break;
        case 'a':
            result.push_back(7);
            break;
        case 'b':
            result.push_back(8);
            break;
        case 'f':
            result.push_back(12);
            break;
        case 'v':
            result.push_back(11);
            break;
        case '?':
            result.push_back('?');
            break;
        case '\\':
            result.push_back('\\');
            break;
        case '"':
            result.push_back('"');
            break;
        case '0':
            result.push_back('\0');
            break;
        case 'x': {
            unsigned value = 0;
            while (index + 1 < text.size()) {
                const char c = text[index + 1];
                unsigned digit = 0;
                if (c >= '0' && c <= '9') {
                    digit = static_cast<unsigned>(c - '0');
                } else if (c >= 'a' && c <= 'f') {
                    digit = static_cast<unsigned>(c - 'a' + 10);
                } else if (c >= 'A' && c <= 'F') {
                    digit = static_cast<unsigned>(c - 'A' + 10);
                } else {
                    break;
                }
                value = value * 16 + digit;
                ++index;
            }
            result.push_back(static_cast<char>(value));
            break;
        }
        default:
            result.push_back(escape);
            break;
        }
    }
    return result;
}

CIRGen::Expression CIRGen::emit_binary(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    if (expression.text == ".*" || expression.text == "->*") {
        if (auto data = emit_member_pointer_data(expression); data.value) {
            return data;
        }
    }
    // `typeid(a) == typeid(b)` is type equality. The compiler emits one
    // typeinfo object per class, so two type_info lvalues compare equal
    // exactly when they name the same type; compare their addresses.
    if ((expression.text == "==" || expression.text == "!=") &&
        (expression.children[0]->kind == frontend::AstKind::TypeIdExpression ||
         expression.children[1]->kind == frontend::AstKind::TypeIdExpression)) {
        auto info = sema_.type_named("std::type_info");
        if (!info) {
            info = sema_.type_named("type_info");
        }
        const auto info_type = info ? map_type(info) : nullptr;
        if (info_type) {
            const auto address_of = [&](const frontend::AstNode& node) -> Expression {
                if (node.kind == frontend::AstKind::TypeIdExpression) {
                    return emit_typeid_reference(node);
                }
                auto lvalue = emit_lvalue(node);
                if (!lvalue.value || !lvalue.type || lvalue.type != info_type) {
                    return {};
                }
                return {lvalue.value, info_type};
            };
            auto left = address_of(*expression.children[0]);
            auto right = address_of(*expression.children[1]);
            if (left.value && right.value) {
                auto* condition = builder_.create_icmp(
                    expression.text == "==" ? ir::ICmpPredicate::Eq
                                            : ir::ICmpPredicate::Ne,
                    left.value, right.value, "typeid.compare");
                return {condition, module_->types().bool_type()};
            }
        }
    }
    // An operand that is not a name still resolves a member operator through
    // the record its address names, so *this == other calls the member.
    const auto left_kind = expression.children[0]->kind;
    bool left_names_object =
        left_kind == frontend::AstKind::MemberExpression ||
        (left_kind == frontend::AstKind::UnaryExpression &&
         expression.children[0]->text == "*");
    if (!left_names_object && left_kind == frontend::AstKind::Identifier) {
        // A name bound to a record, or to a reference to one, is an object too:
        // const type_info& a = ...; a != b must reach the member operator
        // rather than comparing two records with icmp.
        const auto* local = lookup_local(expression.children[0]->text);
        if (local != nullptr && local->frontend_type) {
            const auto& bound = *local->frontend_type;
            left_names_object =
                bound.kind == frontend::TypeKind::Record ||
                (bound.element != nullptr &&
                 bound.element->kind == frontend::TypeKind::Record);
        }
    }
    if (left_names_object) {
        const auto method_name = "operator" + expression.text;
        // Probe the left operand for a member operator only when its record can
        // declare one. Lowering it merely to look for an operator that does not
        // exist made a record-returning call (or another side-effecting lvalue)
        // run once for the probe and again on the general path below (H-09).
        bool may_have_operator = true;
        if (auto frontend = expression_frontend_type(*expression.children[0])) {
            while (frontend && frontend->is_reference && frontend->element) {
                frontend = frontend->element;
            }
            if (frontend && frontend->kind == frontend::TypeKind::Record &&
                frontend->record) {
                may_have_operator = false;
                const auto methods = class_methods_.find(frontend->record->tag);
                if (methods != class_methods_.end()) {
                    for (const auto& entry : methods->second) {
                        if (entry.first == method_name ||
                            entry.first.starts_with(method_name + "#")) {
                            may_have_operator = true;
                            break;
                        }
                    }
                }
            }
        }
        if (may_have_operator) {
            auto self = emit_lvalue(*expression.children[0]);
            if (self.value && self.type) {
                const auto record = ir_records_.find(self.type);
                if (record != ir_records_.end() && record->second) {
                    ir::Function* method_function = nullptr;
                    // A call the front end ranked uses the exact overload it chose;
                    // a lone operator keeps the historical name lookup.
                    const auto* const selection =
                        sema_.member_call_selection(expression);
                    if (selection != nullptr) {
                        method_function = find_method_overload(
                            record->second->tag, method_name, selection->is_const,
                            selection->type);
                    }
                    if (method_function == nullptr) {
                        const auto methods = class_methods_.find(record->second->tag);
                        if (methods != class_methods_.end()) {
                            const auto found = methods->second.find(method_name);
                            if (found != methods->second.end()) {
                                method_function = found->second;
                            }
                        }
                    }
                    if (method_function != nullptr) {
                        auto result = binary_operator_call(
                            method_function, self, *expression.children[1]);
                        if (result.value) {
                            return result;
                        }
                    }
                }
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(expression.children[0]->text)) {
            if (local->frontend_type &&
                local->frontend_type->kind == frontend::TypeKind::Record &&
                local->frontend_type->record) {
                const auto method_name = "operator" + expression.text;
                ir::Function* method_function = nullptr;
                const auto* const selection =
                    sema_.member_call_selection(expression);
                for (auto* record = local->frontend_type->record.get(); record != nullptr;
                     record = record->base && record->base->record
                                  ? record->base->record.get()
                                  : nullptr) {
                    if (selection != nullptr) {
                        method_function = find_method_overload(
                            record->tag, method_name, selection->is_const,
                            selection->type);
                        if (method_function != nullptr) {
                            break;
                        }
                    }
                    const auto methods = class_methods_.find(record->tag);
                    if (methods == class_methods_.end()) {
                        continue;
                    }
                    const auto found = methods->second.find(method_name);
                    if (found != methods->second.end()) {
                        method_function = found->second;
                        break;
                    }
                }
                if (method_function) {
                    auto self = emit_lvalue(*expression.children[0]);
                    if (self.value) {
                        return binary_operator_call(method_function, self,
                                                   *expression.children[1]);
                    }
                }
                if (auto* free_function = lookup_function(method_name)) {
                    const auto ast_type = function_ast_types_.find(free_function);
                    const bool left_reference =
                        ast_type != function_ast_types_.end() && ast_type->second &&
                        !ast_type->second->parameters.empty() &&
                        ast_type->second->parameters[0] &&
                        ast_type->second->parameters[0]->is_reference;
                    const bool right_reference =
                        ast_type != function_ast_types_.end() && ast_type->second &&
                        ast_type->second->parameters.size() > 1 &&
                        ast_type->second->parameters[1] &&
                        ast_type->second->parameters[1]->is_reference;
                    auto left_argument = left_reference
                                             ? emit_lvalue(*expression.children[0])
                                             : emit_expression(*expression.children[0]);
                    auto right_argument = right_reference
                                              ? emit_lvalue(*expression.children[1])
                                              : emit_expression(*expression.children[1]);
                    if (!left_argument.value || !right_argument.value) {
                        return {};
                    }
                    if (left_reference && left_argument.value->type) {
                        left_argument.type = left_argument.value->type;
                    }
                    if (right_reference && right_argument.value->type) {
                        right_argument.type = right_argument.value->type;
                    }
                    std::vector<ir::Value*> arguments{
                        promote(left_argument.value, left_argument.type,
                                free_function->type->parameters[0]),
                        promote(right_argument.value, right_argument.type,
                                free_function->type->parameters[1])};
                    auto* call = create_call_instruction(
                        free_function, std::move(arguments),
                        free_function->type->return_type, "operator.call");
                    return {call, free_function->type->return_type};
                }
            }
        }
    }
    // `&&` and `||` short-circuit, so the right operand must not be lowered
    // here: it is emitted inside the branch its own block below, so a side
    // effect it carries runs only when the left operand does not decide.
    const bool short_circuit =
        expression.text == "&&" || expression.text == "||";
    auto left = emit_expression(*expression.children[0]);
    auto right = short_circuit ? Expression{} : emit_expression(*expression.children[1]);
    if (!left.value || (!short_circuit && !right.value)) {
        return {};
    }
    const bool left_record =
        left.type && left.type->kind == ir::TypeKind::Struct;
    const bool right_record =
        right.type && right.type->kind == ir::TypeKind::Struct;
    if (!left_record && !right_record &&
        (ir::is_float(left.type) || ir::is_float(right.type))) {
        ir::TypePtr common = left.type;
        if (!ir::is_float(common) || (right.type && right.type->bits > common->bits)) {
            common = right.type;
        }
        left.value = promote(left.value, left.type, common);
        left.type = common;
        right.value = promote(right.value, right.type, common);
        right.type = common;
    }
    const auto& operation = expression.text;
    if (ir::is_integer(left.type) && ir::is_integer(right.type)) {
        // Shifts take the promoted type of the left operand (C 6.5.7); every
        // other integer operator applies the usual arithmetic conversions. A
        // bit-field operand promotes by its width, not only its declared type.
        const auto promoted_left = promoted_operand_type(left);
        const auto promoted_right = promoted_operand_type(right);
        const bool shift = operation == "<<" || operation == ">>";
        const auto target = shift
                                ? promoted_left
                                : common_integer_type(promoted_left, promoted_right);
        left.value = promote(left.value, left.type, target);
        left.type = target;
        right.value = promote(right.value, right.type, target);
        right.type = target;
    }
    if ((operation == "==" || operation == "!=") && ir::is_pointer(left.type) &&
        ir::is_integer(right.type)) {
        right.value = promote(right.value, right.type, left.type);
        right.type = left.type;
    } else if ((operation == "==" || operation == "!=") && ir::is_integer(left.type) &&
               ir::is_pointer(right.type)) {
        left.value = promote(left.value, left.type, right.type);
        left.type = right.type;
    } else if ((operation == "==" || operation == "!=") &&
               ir::is_pointer(left.type) && ir::is_pointer(right.type) &&
               left.type != right.type && left.type->element &&
               right.type->element) {
        if (left.type->element->kind == ir::TypeKind::Void &&
            right.type->element->kind != ir::TypeKind::Void) {
            left.value = builder_.create(ir::Opcode::BitCast, right.type,
                                         {left.value}, "pointer.compare");
            left.type = right.type;
        } else {
            right.value = builder_.create(ir::Opcode::BitCast, left.type,
                                          {right.value}, "pointer.compare");
            right.type = left.type;
        }
    }
    if (operation == "&&" || operation == "||") {
        std::function<ir::Value *(const Expression &, const frontend::AstNode &)>
            truth;
        truth = [&](const Expression& value,
                     const frontend::AstNode& node) -> ir::Value* {
            if (!value.value || !value.type) {
                return nullptr;
            }
            if (value.type->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(value.type);
                if (record == ir_records_.end() || !record->second) {
                    return nullptr;
                }
                auto* method = find_conversion_method(
                    record->second->tag, module_->types().bool_type());
                if (method == nullptr) {
                    return nullptr;
                }
                Expression self =
                    record_conversion_self(value, "logical.temp");
                if (!self.value) {
                    return nullptr;
                }
                if (self.value->type != method->type->parameters[0]) {
                    self.value = builder_.create(
                        ir::Opcode::BitCast,
                        method->type->parameters[0],
                        {self.value}, "logical.this");
                }
                auto* call = create_call_instruction(
                    method, {self.value},
                    method->type->return_type, "logical.conversion");
                const Expression converted{call,
                                           method->type->return_type};
                return truth(converted, node);
            }
            if (ir::is_integer(value.type) && value.type->bits == 1) {
                return value.value;
            }
            if (ir::is_pointer(value.type)) {
                return builder_.create_icmp(
                    ir::ICmpPredicate::Ne, value.value,
                    module_->constant_null(value.type), "tobool");
            }
            if (ir::is_float(value.type)) {
                return builder_.create_fcmp(
                    ir::FCmpPredicate::One, value.value,
                    module_->constant_float(value.type, 0.0), "tobool");
            }
            return builder_.create_icmp(
                ir::ICmpPredicate::Ne, value.value,
                module_->constant_int(value.type, 0), "tobool");
        };
        auto* left_bool = truth(left, *expression.children[0]);
        if (!left_bool) {
            return {};
        }
        const bool is_and = operation == "&&";
        const auto bool_type = module_->types().bool_type();
        // The result crosses the branch in a slot: the target backends lower
        // allocas and loads and have no phi.
        auto* slot = builder_.create_alloca(bool_type, 0, "logic.slot");
        builder_.create_store(
            module_->constant_int(bool_type, is_and ? 0 : 1), slot);
        auto* right_block = current_function_->add_block("logic.rhs");
        auto* merge_block = current_function_->add_block("logic.end");
        emit_conditional_branch(left_bool, is_and ? right_block : merge_block,
                                is_and ? merge_block : right_block);
        // The right operand is lowered inside its own block, so its side
        // effects run only when the left operand does not decide the result.
        builder_.set_insert_point(right_block);
        auto right_value = emit_expression(*expression.children[1]);
        if (!right_value.value) {
            return {};
        }
        auto* right_bool = truth(right_value, *expression.children[1]);
        if (!right_bool) {
            return {};
        }
        builder_.create_store(right_bool, slot);
        emit_branch(merge_block);
        builder_.set_insert_point(merge_block);
        auto* merged = builder_.create_load(bool_type, slot, false, 0, "logic");
        return {merged, bool_type};
    }
    if (operation == "==" || operation == "!=" || operation == "<" ||
        operation == ">" || operation == "<=" || operation == ">=") {
        auto convert_record = [&](Expression& value,
                                const frontend::AstNode& node,
                                ir::TypePtr target) {
            if (!value.value || !value.type ||
                value.type->kind != ir::TypeKind::Struct) {
                return;
            }
            const auto record = ir_records_.find(value.type);
            if (record == ir_records_.end() || !record->second) {
                return;
            }
            auto* method = find_conversion_method(record->second->tag, target);
            if (method == nullptr) {
                return;
            }
            auto* storage = builder_.create_alloca(value.type, 0,
                                                       "compare.temp");
            builder_.create_store(value.value, storage);
            auto* self = storage;
            if (self->type != method->type->parameters[0]) {
                self = builder_.create(
                    ir::Opcode::BitCast,
                    method->type->parameters[0], {self},
                    "compare.this");
            }
            auto* call = create_call_instruction(
                method, {self},
                method->type->return_type, "compare.conversion");
            value.value = call;
            value.type = method->type->return_type;
            static_cast<void>(node);
        };
        if ((ir::is_integer(left.type) || ir::is_float(left.type)) &&
            right.type && right.type->kind == ir::TypeKind::Struct) {
            convert_record(right, *expression.children[1], left.type);
        } else if ((ir::is_integer(right.type) ||
                    ir::is_float(right.type)) &&
                   left.type && left.type->kind == ir::TypeKind::Struct) {
            convert_record(left, *expression.children[0], right.type);
        }
    }
    if (operation == "==" || operation == "!=" || operation == "<" || operation == ">" ||
        operation == "<=" || operation == ">=") {
        if (ir::is_float(left.type) && ir::is_float(right.type)) {
            ir::FCmpPredicate predicate = ir::FCmpPredicate::Oeq;
            if (operation == "!=") {
                predicate = ir::FCmpPredicate::One;
            } else if (operation == "<") {
                predicate = ir::FCmpPredicate::Olt;
            } else if (operation == ">") {
                predicate = ir::FCmpPredicate::Ogt;
            } else if (operation == "<=") {
                predicate = ir::FCmpPredicate::Ole;
            } else if (operation == ">=") {
                predicate = ir::FCmpPredicate::Oge;
            }
            auto* value = builder_.create_fcmp(predicate, left.value, right.value, "cmp");
            return {value, value->type};
        }
        ir::ICmpPredicate predicate = ir::ICmpPredicate::Eq;
        const bool is_signed = left.type && left.type->is_signed;
        if (operation == "!=") {
            predicate = ir::ICmpPredicate::Ne;
        } else if (operation == "<") {
            predicate = is_signed ? ir::ICmpPredicate::Slt : ir::ICmpPredicate::Ult;
        } else if (operation == ">") {
            predicate = is_signed ? ir::ICmpPredicate::Sgt : ir::ICmpPredicate::Ugt;
        } else if (operation == "<=") {
            predicate = is_signed ? ir::ICmpPredicate::Sle : ir::ICmpPredicate::Ule;
        } else if (operation == ">=") {
            predicate = is_signed ? ir::ICmpPredicate::Sge : ir::ICmpPredicate::Uge;
        }
        auto* value = builder_.create_icmp(predicate, left.value, right.value, "cmp");
        return {value, value->type};
    }
    const bool arithmetic = operation == "+" || operation == "-" ||
                          operation == "*" || operation == "/" ||
                          operation == "%" || operation == "<<" ||
                          operation == ">>" || operation == "&" ||
                          operation == "|" || operation == "^";
    if (arithmetic && left_record != right_record) {
        Expression& converted = left_record ? left : right;
        const frontend::AstNode& node =
            left_record ? *expression.children[0] : *expression.children[1];
        const ir::TypePtr target = left_record ? right.type : left.type;
        if (target && (ir::is_integer(target) || ir::is_float(target))) {
            const auto record = ir_records_.find(converted.type);
            if (record != ir_records_.end() && record->second) {
                if (auto* method =
                        find_conversion_method(record->second->tag, target)) {
                    auto* storage = builder_.create_alloca(
                        converted.type, 0, "arith.temp");
                    builder_.create_store(converted.value, storage);
                    auto* self = storage;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self}, "arith.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self},
                        method->type->return_type,
                        "arith.conversion");
                    converted.value = call;
                    converted.type = method->type->return_type;
                    static_cast<void>(node);
                }
            }
        }
    }
    if (operation == "-" && ir::is_pointer(left.type) &&
        ir::is_pointer(right.type)) {
        auto* left_integer = builder_.create(
            ir::Opcode::PtrToInt, int_type(), {left.value}, "ptrdiff.left");
        auto* right_integer = builder_.create(
            ir::Opcode::PtrToInt, int_type(), {right.value}, "ptrdiff.right");
        auto* difference = builder_.create_sub(left_integer, right_integer,
                                               "ptrdiff.bytes");
        const auto element_size =
            left.type->element ? ir_size_of(left.type->element) : 0;
        if (element_size > 1) {
            auto* divisor = module_->constant_int(
                int_type(), static_cast<std::int64_t>(element_size));
            difference = builder_.create_sdiv(difference, divisor,
                                             "ptrdiff.elements");
        }
        return {difference, int_type()};
    }
    if ((operation == "+" || operation == "-") && ir::is_pointer(left.type)) {
        auto* zero = module_->constant_int(int_type(), 0);
        const bool subtract = operation == "-";
        // The offset is an element count, so it takes the index type whatever
        // the operand was; without this an unsigned `sizeof` operand makes the
        // subtraction's operand types disagree.
        auto* offset = promote(right.value, right.type, int_type());
        auto* index = subtract ? builder_.create_sub(zero, offset, "neg") : offset;
        auto* value = builder_.create_gep(left.type->element, left.value, {index}, false,
                                          "ptradd");
        value->type = left.type;
        return {value, left.type};
    }
    ir::Opcode opcode = ir::Opcode::Add;
    if (operation == "-") {
        opcode = ir::Opcode::Sub;
    } else if (operation == "*") {
        opcode = ir::Opcode::Mul;
    } else if (operation == "/") {
        opcode = (left.type && left.type->is_signed) ? ir::Opcode::SDiv : ir::Opcode::UDiv;
    } else if (operation == "%") {
        opcode = (left.type && left.type->is_signed) ? ir::Opcode::SRem : ir::Opcode::URem;
    } else if (operation == "<<") {
        opcode = ir::Opcode::Shl;
    } else if (operation == ">>") {
        opcode = (left.type && left.type->is_signed) ? ir::Opcode::AShr : ir::Opcode::LShr;
    } else if (operation == "&") {
        opcode = ir::Opcode::And;
    } else if (operation == "|") {
        opcode = ir::Opcode::Or;
    } else if (operation == "^") {
        opcode = ir::Opcode::Xor;
    }
    if (ir::is_float(left.type) || ir::is_float(right.type)) {
        if (operation == "+") {
            opcode = ir::Opcode::FAdd;
        } else if (operation == "-") {
            opcode = ir::Opcode::FSub;
        } else if (operation == "*") {
            opcode = ir::Opcode::FMul;
        } else if (operation == "/") {
            opcode = ir::Opcode::FDiv;
        }
    }
    auto* value = builder_.create(opcode, left.type, {left.value, right.value}, "arith");
    return {value, left.type};
}


}  // namespace krc::irgen
