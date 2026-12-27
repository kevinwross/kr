#include "irgen/c_irgen_internal.h"

namespace krc::irgen {

namespace {

// The pointee qualifier of a declared pointer type, if it has one.
bool pointer_to_volatile(const frontend::TypePtr& type) {
    return type && type->kind == frontend::TypeKind::Pointer && type->element &&
           type->element->is_volatile;
}

// The element of a pointer or array type is atomic. A pointer itself may be
// atomic (`int * _Atomic`), which is a different question from its pointee and
// is asked by the caller where the pointer object is accessed.
bool points_to_atomic(const frontend::TypePtr& type) {
    return type && type->element && type->element->is_atomic &&
           (type->kind == frontend::TypeKind::Pointer ||
            type->kind == frontend::TypeKind::Array);
}

// A reference-returning call names its referent directly. A call typed
// `T&`/`T*&` whose referent is a pointer to an atomic object is the same
// dereference target as a call typed `_Atomic T*`, so look through references
// before asking whether the pointer's pointee is atomic.
bool references_atomic_pointer(const frontend::TypePtr& type) {
    auto current = type;
    while (current && current->is_reference && current->element) {
        current = current->element;
    }
    return points_to_atomic(current);
}

bool is_atomic_builtin_name(std::string_view name) {
    return name == "__builtin_ll" || name == "__builtin_sc" ||
           name == "__builtin_fence" || name == "__builtin_kr32_syscall" ||
           name.rfind("__atomic_", 0) == 0;
}

frontend::TypePtr unwrap_reference(frontend::TypePtr type) {
    while (type && type->is_reference && type->element) {
        type = type->element;
    }
    return type;
}

const frontend::RecordInfo* record_of(frontend::TypePtr type) {
    type = unwrap_reference(std::move(type));
    if (!type || type->kind != frontend::TypeKind::Record || !type->record) {
        return nullptr;
    }
    return type->record.get();
}

// Marks `count` value bits starting at `bit_offset` in a compare-exchange
// mask. Bits beyond the object image are ignored, so a record whose Sema
// layout is wider than its IR storage cannot read past the mask.
void mark_atomic_bits(std::vector<std::uint8_t>& mask, std::uint64_t bit_offset,
                      std::uint64_t count) {
    for (std::uint64_t index = 0; index < count; ++index) {
        const std::uint64_t bit = bit_offset + index;
        const std::uint64_t byte = bit / 8;
        if (byte >= mask.size()) {
            break;
        }
        mask[byte] |= static_cast<std::uint8_t>(1u << (bit % 8));
    }
}

// The integer opcode a compound assignment applies in the promoted or common
// operand type. Signedness of that type selects signed or unsigned division,
// remainder and right shift; the other operators have one opcode.
ir::Opcode integer_compound_opcode(std::string_view operation,
                                   ir::TypePtr type) {
    if (operation == "-=") {
        return ir::Opcode::Sub;
    }
    if (operation == "*=") {
        return ir::Opcode::Mul;
    }
    if (operation == "/=") {
        return type->is_signed ? ir::Opcode::SDiv : ir::Opcode::UDiv;
    }
    if (operation == "%=") {
        return type->is_signed ? ir::Opcode::SRem : ir::Opcode::URem;
    }
    if (operation == "<<=") {
        return ir::Opcode::Shl;
    }
    if (operation == ">>=") {
        return type->is_signed ? ir::Opcode::AShr : ir::Opcode::LShr;
    }
    if (operation == "&=") {
        return ir::Opcode::And;
    }
    if (operation == "|=") {
        return ir::Opcode::Or;
    }
    if (operation == "^=") {
        return ir::Opcode::Xor;
    }
    return ir::Opcode::Add;
}

}  // namespace

frontend::TypePtr CIRGen::function_return_type(frontend::TypePtr callee_type) const {
    auto type = unwrap_reference(std::move(callee_type));
    if (!type) {
        return nullptr;
    }
    if (type->kind == frontend::TypeKind::Function) {
        return type->return_type;
    }
    if (type->kind == frontend::TypeKind::Pointer && type->element) {
        const auto element = unwrap_reference(type->element);
        if (element && element->kind == frontend::TypeKind::Function) {
            return element->return_type;
        }
    }
    return nullptr;
}

frontend::TypePtr CIRGen::expression_frontend_type(const frontend::AstNode& expression) {
    switch (expression.kind) {
    case frontend::AstKind::Identifier: {
        if (expression.text == "this") {
            return nullptr;
        }
        if (auto* local = lookup_local(expression.text)) {
            return local->frontend_type;
        }
        if (const auto global = globals_.find(expression.text); global != globals_.end()) {
            const auto frontend = global_frontend_types_.find(global->second);
            if (frontend != global_frontend_types_.end()) {
                return frontend->second;
            }
        }
        return nullptr;
    }
    case frontend::AstKind::CallExpression:
        return call_result_frontend_type(expression);
    case frontend::AstKind::MemberExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return nullptr;
        }
        const bool arrow = !expression.labels.empty() && expression.labels.front() == "->";
        auto base_type = expression_frontend_type(*expression.children.front());
        base_type = unwrap_reference(std::move(base_type));
        if (base_type && arrow) {
            if (base_type->kind == frontend::TypeKind::Pointer ||
                base_type->kind == frontend::TypeKind::Array) {
                base_type = base_type->element;
            } else {
                return nullptr;
            }
        }
        const auto* record = record_of(std::move(base_type));
        for (const auto* level = record; level != nullptr;
             level = level->base && level->base->record ? level->base->record.get()
                                                        : nullptr) {
            for (const auto& member : level->members) {
                if (member.name == expression.text) {
                    return member.type;
                }
            }
        }
        return nullptr;
    }
    case frontend::AstKind::UnaryExpression: {
        if (expression.text == "*" && !expression.children.empty() &&
            expression.children.front()) {
            auto operand = unwrap_reference(
                expression_frontend_type(*expression.children.front()));
            if (!operand) {
                return nullptr;
            }
            if (operand->kind == frontend::TypeKind::Pointer ||
                operand->kind == frontend::TypeKind::Array) {
                return operand->element;
            }
            return nullptr;
        }
        if (expression.text == "&" && !expression.children.empty() &&
            expression.children.front()) {
            auto operand = expression_frontend_type(*expression.children.front());
            if (operand) {
                auto pointer = std::make_shared<frontend::Type>();
                pointer->kind = frontend::TypeKind::Pointer;
                pointer->element = operand;
                return pointer;
            }
        }
        return sema_.cached_expression_type(expression);
    }
    case frontend::AstKind::CastExpression: {
        if (const auto recorded = sema_.cast_target_type(expression)) {
            return recorded;
        }
        if (!expression.children.empty() && expression.children.front()) {
            return sema_.type_from_type_name_node(*expression.children.front());
        }
        return nullptr;
    }
    case frontend::AstKind::SubscriptExpression: {
        if (expression.children.empty() || !expression.children.front()) {
            return nullptr;
        }
        auto base = unwrap_reference(
            expression_frontend_type(*expression.children.front()));
        if (base && (base->kind == frontend::TypeKind::Pointer ||
                     base->kind == frontend::TypeKind::Array)) {
            return base->element;
        }
        return nullptr;
    }
    default:
        return sema_.cached_expression_type(expression);
    }
}

const frontend::RecordInfo* CIRGen::record_of_expression(
    const frontend::AstNode* base_node, bool arrow) {
    if (!base_node) {
        return nullptr;
    }
    if (base_node->kind == frontend::AstKind::Identifier && base_node->text == "this" &&
        current_class_ && arrow) {
        return current_class_;
    }
    auto base_type = unwrap_reference(expression_frontend_type(*base_node));
    if (!base_type) {
        return nullptr;
    }
    if (arrow) {
        if (base_type->kind != frontend::TypeKind::Pointer) {
            return nullptr;
        }
        base_type = unwrap_reference(base_type->element);
    }
    return record_of(std::move(base_type));
}

frontend::TypePtr CIRGen::call_result_frontend_type(const frontend::AstNode& call) {
    if (call.children.size() < 2 || !call.children[0]) {
        return nullptr;
    }
    // Sema analyses every call during the front-end pass and caches its result
    // type; that answer covers callee shapes code generation cannot reconstruct
    // from the callee's AST (a local functor's operator(), for one). The
    // shape-based resolution below remains the fallback for call nodes Sema
    // never analysed, such as ones synthesized while lowering.
    if (const auto cached = sema_.cached_expression_type(call); cached) {
        return cached;
    }
    // A ranked member call recorded its exact signature; that covers overloaded
    // methods with different return types and calls on call-result bases.
    if (const auto* selection = sema_.member_call_selection(call)) {
        if (selection->type && selection->type->kind == frontend::TypeKind::Function) {
            return selection->type->return_type;
        }
    }
    const auto& callee = *call.children[0];
    if (callee.kind == frontend::AstKind::Identifier) {
        if (auto* function = lookup_function(callee.text)) {
            const auto ast_type = function_ast_types_.find(function);
            if (ast_type != function_ast_types_.end() && ast_type->second &&
                ast_type->second->kind == frontend::TypeKind::Function) {
                return ast_type->second->return_type;
            }
        }
        // A local, global or parameter whose type is a function pointer; and a
        // function name that only a call result could have produced.
        if (auto result = function_return_type(expression_frontend_type(callee))) {
            return result;
        }
        // An unqualified call inside a member body names a member of this class.
        if (current_class_) {
            const auto methods = class_methods_.find(current_class_->tag);
            if (methods != class_methods_.end()) {
                const ir::Function* match = nullptr;
                std::size_t matches = 0;
                for (const auto& [key, function] : methods->second) {
                    if (key == callee.text || key.rfind(callee.text + "#", 0) == 0) {
                        match = function;
                        ++matches;
                    }
                }
                if (matches == 1 && match) {
                    const auto ast_type =
                        function_ast_types_.find(const_cast<ir::Function*>(match));
                    if (ast_type != function_ast_types_.end() && ast_type->second) {
                        return ast_type->second->return_type;
                    }
                }
            }
        }
        return nullptr;
    }
    if (callee.kind == frontend::AstKind::MemberExpression) {
        // A data member of function-pointer type.
        if (auto result = function_return_type(expression_frontend_type(callee))) {
            return result;
        }
        const bool arrow = !callee.labels.empty() && callee.labels.front() == "->";
        const auto* record =
            record_of_expression(callee.children.empty() ? nullptr
                                                         : callee.children.front().get(),
                                 arrow);
        if (!record) {
            return nullptr;
        }
        // A function pointer reached through a call-result base.
        const auto methods = class_methods_.find(record->tag);
        if (methods == class_methods_.end()) {
            return nullptr;
        }
        const ir::Function* match = nullptr;
        std::size_t matches = 0;
        for (const auto& [key, function] : methods->second) {
            if (key == callee.text || key.rfind(callee.text + "#", 0) == 0) {
                match = function;
                ++matches;
            }
        }
        if (matches != 1 || !match) {
            return nullptr;
        }
        const auto ast_type = function_ast_types_.find(const_cast<ir::Function*>(match));
        if (ast_type == function_ast_types_.end() || !ast_type->second) {
            return nullptr;
        }
        return ast_type->second->return_type;
    }
    // `(*fp)()`, `get_fp()()` and any other expression that produces a callable.
    return function_return_type(expression_frontend_type(callee));
}

bool CIRGen::dereference_is_atomic(const frontend::AstNode& operand) {
    // Pointer arithmetic preserves the pointee, and a cast keeps the pointee
    // qualifier, so both forms recurse; the rest resolve a declared type.
    if (operand.kind == frontend::AstKind::BinaryExpression && operand.children.size() == 2 &&
        (operand.text == "+" || operand.text == "-")) {
        return dereference_is_atomic(*operand.children[0]) ||
               dereference_is_atomic(*operand.children[1]);
    }
    if (operand.kind == frontend::AstKind::CastExpression && operand.children.size() > 1 &&
        operand.children[1]) {
        return dereference_is_atomic(*operand.children[1]);
    }
    // `*s.p` and `s.p[i]` read through a pointer held in a record member. The
    // member's declared type carries the atomic qualifier.
    if (operand.kind == frontend::AstKind::MemberExpression && !operand.children.empty() &&
        operand.children.front()) {
        const bool arrow = !operand.labels.empty() && operand.labels.front() == "->";
        const auto* record = record_of_expression(operand.children.front().get(), arrow);
        for (const auto* level = record; level != nullptr;
             level = level->base && level->base->record ? level->base->record.get()
                                                        : nullptr) {
            for (const auto& member : level->members) {
                if (member.name == operand.text) {
                    return points_to_atomic(member.type);
                }
            }
        }
        return false;
    }
    // A call is resolved from its callee: a named function, a function pointer,
    // a member call (including overloaded methods and call-result bases), or
    // any expression that yields a callable.
    if (operand.kind == frontend::AstKind::CallExpression) {
        return references_atomic_pointer(call_result_frontend_type(operand));
    }
    if (operand.kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(operand.text)) {
            return references_atomic_pointer(local->frontend_type);
        }
        const auto global = globals_.find(operand.text);
        if (global == globals_.end()) {
            return false;
        }
        const auto frontend = global_frontend_types_.find(global->second);
        if (frontend == global_frontend_types_.end()) {
            return false;
        }
        return references_atomic_pointer(frontend->second);
    }
    // Any other pointer-producing expression: casts, dereferences, subscripts.
    return references_atomic_pointer(expression_frontend_type(operand));
}

bool CIRGen::dereference_is_volatile(const frontend::AstNode& operand) {
    // Pointer arithmetic keeps the pointee, so `*(p + 1)` is as volatile as `*p` and
    // `*(1 + p)` is the same expression. IRGen has no general expression typing -- the
    // AST carries no types, `ir::Type` has no qualifier, and the qualifier survives only
    // on a declared binding -- so the rule stops at the forms whose pointee is a
    // declared type. A call result or a cast answers false, which loses the marking
    // rather than inventing one: no pass acts on a load's volatility today, whereas a
    // false positive would suppress optimisation of a non-volatile access.
    if (operand.kind == frontend::AstKind::BinaryExpression && operand.children.size() == 2 &&
        (operand.text == "+" || operand.text == "-")) {
        return dereference_is_volatile(*operand.children[0]) ||
               dereference_is_volatile(*operand.children[1]);
    }
    if (operand.kind != frontend::AstKind::Identifier) {
        return false;
    }
    if (auto* local = lookup_local(operand.text)) {
        return pointer_to_volatile(local->frontend_type);
    }
    const auto global = globals_.find(operand.text);
    if (global == globals_.end()) {
        return false;
    }
    const auto frontend = global_frontend_types_.find(global->second);
    return frontend != global_frontend_types_.end() &&
           pointer_to_volatile(frontend->second);
}

CIRGen::Expression CIRGen::emit_unary(const frontend::AstNode& expression) {
    if (expression.children.empty() || !expression.children.front()) {
        return {};
    }
    if (expression.text == "&") {
        const auto& operand = *expression.children.front();
        // `&Class::method` names a member function's address. Non-static methods
        // are ordinary functions taking the object as their first parameter, so
        // their address is a pointer to that signature. A static method is an
        // ordinary function pointer in the language but its IR definition still
        // carries the hidden object parameter; synthesize a small no-object thunk
        // so calls through the pointer pass only the explicit arguments.
        if (const auto target = sema_.member_address_target(expression)) {
            if (target->is_data) {
                if (!target->data_type) {
                    error(expression.location,
                          "data member pointer has no member type");
                    return {};
                }
                auto* target_type = map_type(target->data_type);
                auto* pointer_type =
                    module_->types().pointer_type(target_type);
                // A data member pointer is stored as an offset biased by one,
                // so the zero bit pattern is the null member pointer.
                auto* biased = module_->constant_int(
                    size_type(),
                    static_cast<long long>(target->data_offset) + 1);
                auto* address = builder_.create(
                    ir::Opcode::BitCast, pointer_type, {biased},
                    "member.data.address");
                return {address, pointer_type};
            }
            const auto find_method =
                [&](std::string_view class_name,
                    std::string_view method_name) -> ir::Function* {
                auto methods =
                    class_methods_.find(std::string(class_name));
                if (methods != class_methods_.end()) {
                    const auto direct =
                        methods->second.find(std::string(method_name));
                    if (direct != methods->second.end() && direct->second) {
                        return direct->second;
                    }
                    const auto prefix = std::string(method_name) + "#";
                    for (const auto& [key, function] : methods->second) {
                        if (function && key.starts_with(prefix)) {
                            return function;
                        }
                    }
                }
                for (auto type = sema_.type_named(class_name);
                     type && type->kind == frontend::TypeKind::Record &&
                     type->record;
                     type = type->record->base) {
                    auto base = class_methods_.find(type->record->tag);
                    if (base == class_methods_.end()) {
                        continue;
                    }
                    const auto direct =
                        base->second.find(std::string(method_name));
                    if (direct != base->second.end() && direct->second) {
                        return direct->second;
                    }
                    const auto prefix = std::string(method_name) + "#";
                    for (const auto& [key, function] : base->second) {
                        if (function && key.starts_with(prefix)) {
                            return function;
                        }
                    }
                }
                return nullptr;
            };
            const auto expected_frontend =
                sema_.cached_expression_type(expression);
            ir::Function* method = nullptr;
            // An overloaded `&C::f` was selected by the front end against the
            // target pointer type. The class method table may hold several
            // same-name entries, so match the target's parameter signature (the
            // first parameter is the hidden object for a non-static method)
            // before falling back to the name-only lookup for a lone method.
            if (expected_frontend &&
                expected_frontend->kind == frontend::TypeKind::Pointer &&
                expected_frontend->element &&
                expected_frontend->element->kind ==
                    frontend::TypeKind::Function) {
                auto method_type = std::make_shared<frontend::Type>(
                    *expected_frontend->element);
                if (!target->is_static) {
                    if (!method_type->parameters.empty()) {
                        method_type->parameters.erase(
                            method_type->parameters.begin());
                    } else {
                        method_type.reset();
                    }
                }
                if (method_type) {
                    const std::string key =
                        method_key_of(target->method_name, target->is_const) +
                        "#" + overload_signature_key(method_type);
                    const auto class_entry =
                        class_method_signatures_.find(target->class_name);
                    if (class_entry != class_method_signatures_.end()) {
                        const auto found = class_entry->second.find(key);
                        if (found != class_entry->second.end()) {
                            method = found->second;
                        }
                    }
                }
            }
            if (method == nullptr) {
                method = find_method(target->class_name, target->method_name);
            }
            if (!method || !method->type ||
                method->type->kind != ir::TypeKind::Function) {
                error(expression.location,
                      "member function '" + target->class_name + "::" +
                          target->method_name + "' has no IR definition");
                return {};
            }
            ir::TypePtr expected_pointer =
                expected_frontend ? map_type(expected_frontend) : nullptr;
            if (expected_pointer &&
                expected_pointer->kind == ir::TypeKind::Function) {
                expected_pointer =
                    module_->types().pointer_type(expected_pointer);
            }
            const bool is_static =
                target->is_static || static_methods_.contains(method);
            if (is_static) {
                const auto sanitize = [](std::string_view text) {
                    std::string result;
                    for (const auto character : text) {
                        result.push_back(
                            std::isalnum(static_cast<unsigned char>(character))
                                ? character
                                : '_');
                    }
                    return result;
                };
                // The thunk takes the selected overload's explicit parameters;
                // same-name static overloads therefore need one thunk each, keyed
                // by the emitted method symbol rather than the source name.
                const auto thunk_name =
                    "__krc_static_member_address_" +
                    sanitize(target->class_name) + "_" +
                    sanitize(method->name);
                auto* thunk = lookup_function(thunk_name);
                ir::TypePtr thunk_pointer = nullptr;
                if (thunk) {
                    thunk_pointer = module_->types().pointer_type(thunk->type);
                } else {
                    ir::TypePtr thunk_type =
                        expected_pointer &&
                                expected_pointer->kind ==
                                    ir::TypeKind::Pointer &&
                                expected_pointer->element &&
                                expected_pointer->element->kind ==
                                    ir::TypeKind::Function
                            ? expected_pointer->element
                            : nullptr;
                    if (!thunk_type) {
                        std::vector<ir::TypePtr> parameters;
                        for (std::size_t index = 1;
                             index < method->type->parameters.size();
                             ++index) {
                            parameters.push_back(
                                method->type->parameters[index]);
                        }
                        thunk_type = module_->types().function_type(
                            method->type->return_type, std::move(parameters),
                            method->type->variadic, false,
                            method->type->is_noexcept);
                    }
                    thunk_pointer = module_->types().pointer_type(thunk_type);
                    thunk = module_->add_function(
                        thunk_name, thunk_type, ir::Linkage::Internal, false);
                    thunk->debug_name =
                        target->class_name + "::" + target->method_name;
                    for (std::size_t index = 0;
                         index < thunk_type->parameters.size(); ++index) {
                        const auto name =
                            index + 1 < method->parameters.size()
                                ? method->parameters[index + 1]->name
                                : "parameter" + std::to_string(index);
                        thunk->add_parameter(thunk_type->parameters[index],
                                             name);
                    }
                    const auto previous_function = current_function_;
                    const auto previous_class = current_class_;
                    const auto previous_destructor = in_destructor_;
                    const auto previous_constructor = in_constructor_;
                    const auto previous_static_method = in_static_method_;
                    auto* previous_block = builder_.insert_block();
                    current_function_ = thunk;
                    current_class_ = nullptr;
                    in_destructor_ = false;
                    in_constructor_ = false;
                    in_static_method_ = false;
                    begin_synthesized_body(thunk);
                    auto* entry = thunk->add_block("entry");
                    builder_.reset_value_names();
                    builder_.set_insert_point(entry);
                    std::vector<ir::Value*> call_arguments;
                    call_arguments.push_back(module_->constant_null(
                        method->type->parameters[0]));
                    for (std::size_t index = 0;
                         index < thunk_type->parameters.size(); ++index) {
                        ir::Value* argument = thunk->parameters[index].get();
                        if (index + 1 < method->type->parameters.size()) {
                            argument = promote(
                                argument, thunk_type->parameters[index],
                                method->type->parameters[index + 1]);
                        }
                        call_arguments.push_back(argument);
                    }
                    if (thunk_type->return_type &&
                        ir::is_void(thunk_type->return_type)) {
                        create_call_instruction(method,
                                                std::move(call_arguments),
                                                nullptr,
                                                "static.member.address.call");
                        builder_.create_ret(nullptr);
                    } else {
                        auto* result = create_call_instruction(
                            method, std::move(call_arguments),
                            thunk_type->return_type,
                            "static.member.address.call");
                        builder_.create_ret(result);
                    }
                    end_synthesized_body();
                    current_function_ = previous_function;
                    current_class_ = previous_class;
                    in_destructor_ = previous_destructor;
                    in_constructor_ = previous_constructor;
                    in_static_method_ = previous_static_method;
                    builder_.set_insert_point(previous_block);
                    functions_[thunk_name] = thunk;
                }
                auto* address = builder_.create(
                    ir::Opcode::BitCast, thunk_pointer, {thunk},
                    "member.address");
                return {address, thunk_pointer};
            }
            if (target->is_virtual) {
                // A pointer to a virtual member function cannot name one
                // implementation: the object's dynamic vtable selects it. The
                // value is a thunk with the ordinary member-pointer signature
                // (object first) that loads the class's virtual slot and calls
                // the implementation the object's vtable names.
                const frontend::RecordInfo* owner_record = nullptr;
                if (const auto owner_type =
                        sema_.type_named(target->class_name);
                    owner_type &&
                    owner_type->kind == frontend::TypeKind::Record &&
                    owner_type->record) {
                    owner_record = owner_type->record.get();
                }
                if (!owner_record) {
                    for (const auto& entry : ir_records_) {
                        if (entry.second &&
                            entry.second->tag == target->class_name) {
                            owner_record = entry.second;
                            break;
                        }
                    }
                }
                if (!owner_record) {
                    error(expression.location,
                          "virtual member function '" + target->class_name +
                              "::" + target->method_name +
                              "' has no record metadata");
                    return {};
                }
                const int slot = virtual_slot_for_method(
                    *owner_record, method, target->method_name,
                    target->is_const ? 1 : 0);
                if (slot < 0) {
                    error(expression.location,
                          "virtual member function '" + target->class_name +
                              "::" + target->method_name +
                              "' has no vtable slot");
                    return {};
                }
                const auto sanitize = [](std::string_view text) {
                    std::string result;
                    for (const auto character : text) {
                        result.push_back(
                            std::isalnum(static_cast<unsigned char>(character))
                                ? character
                                : '_');
                    }
                    return result;
                };
                const auto thunk_name =
                    "__krc_virtual_member_address_" +
                    sanitize(target->class_name) + "_" +
                    sanitize(method->name) + "_" + std::to_string(slot);
                auto* thunk = lookup_function(thunk_name);
                ir::TypePtr thunk_pointer = nullptr;
                if (thunk) {
                    thunk_pointer =
                        module_->types().pointer_type(thunk->type);
                } else {
                    ir::TypePtr thunk_type =
                        expected_pointer &&
                                expected_pointer->kind ==
                                    ir::TypeKind::Pointer &&
                                expected_pointer->element &&
                                expected_pointer->element->kind ==
                                    ir::TypeKind::Function
                            ? expected_pointer->element
                            : method->type;
                    thunk_pointer =
                        module_->types().pointer_type(thunk_type);
                    thunk = module_->add_function(
                        thunk_name, thunk_type, ir::Linkage::Internal, false);
                    thunk->debug_name =
                        target->class_name + "::" + target->method_name;
                    for (std::size_t index = 0;
                         index < thunk_type->parameters.size(); ++index) {
                        thunk->add_parameter(
                            thunk_type->parameters[index],
                            index == 0
                                ? "object"
                                : (index < method->type->parameters.size()
                                       ? method->type->parameters[index]->name
                                       : "parameter" +
                                             std::to_string(index)));
                    }
                    const auto previous_function = current_function_;
                    const auto previous_class = current_class_;
                    const auto previous_destructor = in_destructor_;
                    const auto previous_constructor = in_constructor_;
                    const auto previous_static_method = in_static_method_;
                    auto* previous_block = builder_.insert_block();
                    current_function_ = thunk;
                    current_class_ = nullptr;
                    in_destructor_ = false;
                    in_constructor_ = false;
                    in_static_method_ = false;
                    begin_synthesized_body(thunk);
                    auto* entry = thunk->add_block("entry");
                    builder_.reset_value_names();
                    builder_.set_insert_point(entry);
                    auto* self = thunk->parameters[0].get();
                    const ir::Type* owner_ir =
                        thunk_type->parameters.empty()
                            ? nullptr
                            : thunk_type->parameters[0];
                    owner_ir = owner_ir &&
                                       owner_ir->kind ==
                                           ir::TypeKind::Pointer
                                   ? owner_ir->element
                                   : nullptr;
                    const auto byte_type =
                        module_->types().int_type(8, false);
                    const auto pointer_bytes = static_cast<std::int64_t>(
                        target::get_target(module_->target()).pointer_bits /
                        8);
                    auto* zero = module_->constant_int(int_type(), 0);
                    if (owner_ir && owner_ir->kind == ir::TypeKind::Struct) {
                        auto* vptr_slot = builder_.create_gep(
                            owner_ir, self, {zero, zero}, false,
                            "member.vptr.slot");
                        vptr_slot->type = module_->types().pointer_type(
                            module_->types().pointer_type(byte_type));
                        auto* table = builder_.create_load(
                            module_->types().pointer_type(byte_type),
                            vptr_slot, false, 0, "member.vtable");
                        auto* function_slot = builder_.create_gep(
                            byte_type, table,
                            {module_->constant_int(
                                size_type(),
                                static_cast<std::int64_t>(slot) *
                                    pointer_bytes)},
                            false, "member.vslot");
                        function_slot->type = module_->types().pointer_type(
                            module_->types().pointer_type(byte_type));
                        auto* function = builder_.create_load(
                            module_->types().pointer_type(byte_type),
                            function_slot, false, 0, "member.vfn");
                        auto* callee = builder_.create(
                            ir::Opcode::BitCast,
                            module_->types().pointer_type(method->type),
                            {function}, "member.vfn.ptr");
                        std::vector<ir::Value*> arguments;
                        ir::Value* method_self = self;
                        if (!method->type->parameters.empty() &&
                            method_self->type !=
                                method->type->parameters[0]) {
                            method_self = builder_.create(
                                ir::Opcode::BitCast,
                                method->type->parameters[0], {method_self},
                                "member.virtual.this");
                        }
                        arguments.push_back(method_self);
                        for (std::size_t index = 1;
                             index < thunk->parameters.size(); ++index) {
                            ir::Value* argument =
                                thunk->parameters[index].get();
                            if (index < method->type->parameters.size()) {
                                argument = promote(
                                    argument,
                                    thunk_type->parameters[index],
                                    method->type->parameters[index]);
                            }
                            arguments.push_back(argument);
                        }
                        if (thunk_type->return_type &&
                            ir::is_void(thunk_type->return_type)) {
                            create_call_instruction(
                                callee, std::move(arguments), nullptr,
                                "virtual.member.call");
                            builder_.create_ret(nullptr);
                        } else {
                            auto* result = create_call_instruction(
                                callee, std::move(arguments),
                                thunk_type->return_type,
                                "virtual.member.call");
                            builder_.create_ret(result);
                        }
                    }
                    end_synthesized_body();
                    current_function_ = previous_function;
                    current_class_ = previous_class;
                    in_destructor_ = previous_destructor;
                    in_constructor_ = previous_constructor;
                    in_static_method_ = previous_static_method;
                    builder_.set_insert_point(previous_block);
                    functions_[thunk_name] = thunk;
                }
                auto* address = builder_.create(
                    ir::Opcode::BitCast, thunk_pointer, {thunk},
                    "member.address");
                return {address, thunk_pointer};
            }
            auto* pointer_type = expected_pointer &&
                                         expected_pointer->kind ==
                                             ir::TypeKind::Pointer &&
                                         expected_pointer->element &&
                                         expected_pointer->element->kind ==
                                             ir::TypeKind::Function
                                     ? expected_pointer
                                     : module_->types().pointer_type(
                                           method->type);
            auto* address = builder_.create(
                ir::Opcode::BitCast, pointer_type, {method},
                "member.address");
            return {address, pointer_type};
        }
        // `&function` names the function's address, like function decay; there
        // is no object address for emit_lvalue to produce. Resolve it through
        // the same path as a bare function identifier so `Fn(&f)`,
        // `bool(&f)` and function-pointer initializers work in executed code.
        if (const auto target = sema_.function_address_target(expression);
            !target.empty()) {
            auto* function = lookup_function(target);
            if (!function) {
                function = declaration_for_function(
                    target, sema_.function_overload_type(target));
            }
            if (function) {
                const auto type =
                    module_->types().pointer_type(function->type);
                auto* address = builder_.create(ir::Opcode::BitCast, type,
                                                {function}, "function.ptr");
                return {address, type};
            }
        }
        if (operand.kind == frontend::AstKind::Identifier) {
            bool is_function = lookup_function(operand.text) != nullptr;
            if (!is_function) {
                const auto symbol = sema_.global_symbol(operand.text);
                is_function =
                    symbol &&
                    symbol->kind == frontend::Sema::GlobalSymbol::Kind::Function;
            }
            if (is_function) {
                return emit_expression(operand);
            }
        }
        auto address = emit_lvalue(operand);
        if (!address.value) {
            return {};
        }
        auto* type = module_->types().pointer_type(address.type);
        return {address.value, type};
    }
    if (expression.text == "*") {
        auto pointer = emit_expression(*expression.children.front());
        if (!pointer.value || !pointer.type || pointer.type->kind != ir::TypeKind::Pointer) {
            // A class may overload dereference, so *owner calls the member.
            if (auto* overload = dereference_overload(pointer)) {
                auto object = emit_lvalue(*expression.children.front());
                return unary_operator_call(overload, object, false);
            }
            error(expression.location, "dereference of a non-pointer");
            return {};
        }
        const auto type = pointer.type->element;
        if (dereference_is_atomic(*expression.children.front())) {
            Expression address;
            address.value = pointer.value;
            address.type = type;
            address.is_atomic = true;
            return emit_atomic_load(address, expression.location);
        }
        // A dereference through a volatile-qualified pointer is a volatile access.
        return {builder_.create_load(
                    type, pointer.value,
                    dereference_is_volatile(*expression.children.front()), 0,
                    "deref"),
                type};
    }
    if (expression.text == "placement_new") {
        if (expression.children.size() < 2 || !expression.children[0] ||
            !expression.children[1]) {
            return {};
        }
        const auto frontend_type = sema_.type_from_type_name(*expression.children[1]);
        const auto type = frontend_type ? map_type(frontend_type) : nullptr;
        if (!type) {
            error(expression.location, "placement new requires a type");
            return {};
        }
        auto placement = emit_expression(*expression.children[0]);
        if (!placement.value) {
            return {};
        }
        auto* pointer = builder_.create(ir::Opcode::BitCast,
                                        module_->types().pointer_type(type),
                                        {placement.value}, "placement.new");
        emit_vtable_init(pointer, type);
        if (type->kind == ir::TypeKind::Struct) {
            const auto record = ir_records_.find(type);
            if (record != ir_records_.end()) {
                std::vector<const frontend::AstNode*> placement_arguments;
                if (expression.children.size() > 2 &&
                    expression.children[2] &&
                    expression.children[2]->kind ==
                        frontend::AstKind::ExpressionStatement) {
                    for (const auto& argument :
                         expression.children[2]->children) {
                        placement_arguments.push_back(argument.get());
                    }
                }
                auto* constructor = select_constructor(
                    record->second->tag, placement_arguments);
                // A constructor that exists only as a class template pattern's
                // declaration has no body to call (ADR 0032), and a placement-new'd
                // record with no members has nothing to construct. Emitting the call left
                // `new (buffer) std::tuple<>()` bound to an undefined
                // `tuple_ctor_0_value`; the local-initialisation path carries the same
                // guard for the same reason.
                if (constructor && constructor->declaration &&
                    record->second->members.empty()) {
                    constructor = nullptr;
                }
                if (constructor) {
                    std::vector<ir::Value*> arguments{pointer};
                    if (expression.children.size() > 2 &&
                        expression.children[2] &&
                        expression.children[2]->kind ==
                            frontend::AstKind::ExpressionStatement) {
                        const auto& argument_nodes = expression.children[2]->children;
                        for (std::size_t index = 0; index < argument_nodes.size();
                             ++index) {
                            if (!argument_nodes[index]) {
                                continue;
                            }
                            auto argument = emit_by_value_argument(
                                *argument_nodes[index],
                                frontend_parameter_type(constructor, index),
                                index + 1 < constructor->type->parameters.size()
                                    ? constructor->type->parameters[index + 1]
                                    : nullptr);
                            const auto parameter_index = index + 1;
                            if (parameter_index < constructor->type->parameters.size()) {
                                argument.value = promote(
                                    argument.value, argument.type,
                                    constructor->type->parameters[parameter_index]);
                            }
                            arguments.push_back(argument.value);
                        }
                    }
                    create_call_instruction(constructor, std::move(arguments), nullptr,
                                         "placement.ctor");
                }
            }
        }
        return {pointer, pointer->type};
    }
    if (expression.text == "new") {
        const auto frontend_type =
            expression.children.empty() || !expression.children.front()
                ? nullptr
                : sema_.type_from_type_name(*expression.children.front());
        const auto mapped_type = frontend_type ? map_type(frontend_type) : nullptr;
        if (!mapped_type) {
            error(expression.location, "new requires a type");
            return {};
        }
        const bool type_is_array = mapped_type->kind == ir::TypeKind::Array;
        const auto type = type_is_array ? mapped_type->element : mapped_type;
        // The allocation cookie and element count travel in the target's size
        // type; an element count that cannot fit there is refused before the
        // allocation instead of wrapping the requested byte size.
        const auto size_bits = size_type()->bits;
        const std::uint64_t size_limit =
            size_bits >= 32 ? 0xFFFFFFFFull
                            : ((std::uint64_t{1} << size_bits) - 1);
        const std::uint64_t element_bytes =
            static_cast<std::uint64_t>(ir_size_of(type));
        const std::uint64_t max_count =
            size_limit > 4 && element_bytes > 0
                ? (size_limit - 4) / element_bytes
                : 0;
        auto* malloc_function = functions_.find("malloc") != functions_.end()
                                    ? functions_["malloc"]
                                    : nullptr;
        if (!malloc_function) {
            auto* function_type = module_->types().function_type(
                module_->types().pointer_type(module_->types().void_type()),
                {size_type()}, false);
            malloc_function = module_->add_function("malloc", function_type,
                                                   ir::Linkage::External, true);
            malloc_function->add_parameter(size_type(), "size");
            functions_["malloc"] = malloc_function;
        }
        const bool has_argument_list =
            !type_is_array && expression.children.size() > 1 &&
            expression.children[1] &&
            expression.children[1]->kind ==
                frontend::AstKind::ExpressionStatement;
        const frontend::AstNode* array_initializer = nullptr;
        if (type_is_array && expression.children.size() > 1 &&
            expression.children[1] &&
            expression.children[1]->kind ==
                frontend::AstKind::ExpressionStatement) {
            array_initializer = expression.children[1].get();
        } else if (!type_is_array && expression.children.size() > 2 &&
                   expression.children[2] &&
                   expression.children[2]->kind ==
                       frontend::AstKind::ExpressionStatement) {
            array_initializer = expression.children[2].get();
        }
        const bool array =
            type_is_array ||
            (expression.children.size() > 1 && expression.children[1] &&
             !has_argument_list);
        ir::Value* count_value = nullptr;
        // A run-time element count is read from the new-expression's array
        // declarator, validated in a 32-bit width before narrowing to the
        // target's size type, and failure (oversized or out of memory) yields a
        // null result instead of storing a cookie through a null allocation.
        bool runtime_bound = false;
        ir::Value* too_large = nullptr;
        ir::Value* new_result_slot = nullptr;
        const auto new_pointer_type = module_->types().pointer_type(type);
        ir::BasicBlock* new_allocate_block = nullptr;
        ir::BasicBlock* new_body_block = nullptr;
        ir::BasicBlock* new_done_block = nullptr;
        if (type_is_array) {
            if (frontend_type && frontend_type->array_has_count) {
                if (static_cast<std::uint64_t>(mapped_type->count) > max_count) {
                    auto* pointer_type = module_->types().pointer_type(type);
                    return {module_->constant_null(pointer_type), pointer_type};
                }
                count_value = module_->constant_int(
                    size_type(), static_cast<std::int64_t>(mapped_type->count));
            } else {
                const frontend::AstNode* bound = nullptr;
                if (expression.children.front() &&
                    expression.children.front()->children.size() > 1) {
                    const auto* declarator =
                        expression.children.front()->children[1].get();
                    if (declarator &&
                        declarator->kind ==
                            frontend::AstKind::ArrayDeclarator &&
                        declarator->children.size() > 1) {
                        bound = declarator->children[1].get();
                    }
                }
                if (!bound) {
                    // `new T[]{...}` deduces its element count from the braced
                    // initializer list; there is no run-time bound expression.
                    if (array_initializer != nullptr) {
                        const auto deduced = static_cast<std::uint64_t>(
                            array_initializer->children.size());
                        if (deduced > max_count) {
                            auto* pointer_type =
                                module_->types().pointer_type(type);
                            return {module_->constant_null(pointer_type),
                                    pointer_type};
                        }
                        count_value = module_->constant_int(
                            size_type(),
                            static_cast<std::int64_t>(deduced));
                    } else {
                        error(expression.location,
                              "new array expression has no element count");
                        return {};
                    }
                } else {
                    runtime_bound = true;
                    auto count = emit_expression(*bound);
                    if (!count.value) {
                        return {};
                    }
                    const auto wide_type =
                        module_->types().int_type(32, false);
                    auto* wide_count =
                        promote(count.value, count.type, wide_type);
                    too_large = builder_.create_icmp(
                        ir::ICmpPredicate::Ugt, wide_count,
                        module_->constant_int(
                            wide_type, static_cast<std::int64_t>(max_count)),
                        "new.too.large");
                    count_value =
                        promote(count.value, count.type, size_type());
                }
            }
        }
        std::vector<const frontend::AstNode*> constructor_arguments;
        if (has_argument_list) {
            for (const auto& argument : expression.children[1]->children) {
                constructor_arguments.push_back(argument.get());
            }
        }
        ir::Value* size = module_->constant_int(size_type(), ir_size_of(type));
        if (array) {
            if (!count_value) {
                if (expression.children.size() > 1 && expression.children[1] &&
                    expression.children[1]->kind !=
                        frontend::AstKind::ExpressionStatement) {
                    auto count = emit_expression(*expression.children[1]);
                    if (!count.value) {
                        return {};
                    }
                    count_value =
                        promote(count.value, count.type, size_type());
                } else {
                    error(expression.location,
                          "new array expression has no element count");
                    return {};
                }
            }
            size = builder_.create_add(
                builder_.create_mul(module_->constant_int(size_type(),
                                                          ir_size_of(type)),
                                    count_value, "new.size"),
                module_->constant_int(size_type(), 4), "new.cookie.size");
        }
        // Every array allocation checks the malloc result before writing the
        // cookie or running constructors: a failed allocation yields null
        // rather than storing through a null base. A run-time bound also
        // branches around the allocation when the count cannot fit the target's
        // size type.
        if (array) {
            new_result_slot =
                builder_.create_alloca(new_pointer_type, 0, "new.result");
            builder_.create_store(
                module_->constant_null(new_pointer_type), new_result_slot);
            new_allocate_block =
                current_function_->add_block("new.allocate");
            new_body_block =
                current_function_->add_block("new.runtime.body");
            new_done_block =
                current_function_->add_block("new.runtime.done");
            if (runtime_bound) {
                emit_conditional_branch(too_large, new_done_block,
                                        new_allocate_block);
            } else {
                builder_.create_br(new_allocate_block);
            }
            builder_.set_insert_point(new_allocate_block);
        }
        auto* call = create_call_instruction(malloc_function, {size},
                                          module_->types().pointer_type(
                                              module_->types().void_type()),
                                          "new.raw");
          if (array) {
              auto* is_null = builder_.create_icmp(
                  ir::ICmpPredicate::Eq, call,
                  module_->constant_null(call->type), "new.isnull");
              emit_conditional_branch(is_null, new_done_block, new_body_block);
              builder_.set_insert_point(new_body_block);
          } else {
              // A scalar allocation also checks the result before running a
              // value initializer, constructor or vtable store through it. The
              // null result is the defined OOM answer for every `new` form.
              // Store the pointer in a result slot before any constructor runs
              // and reload it after the merge. Volatile keeps the slot in
              // memory: mem2reg would otherwise turn it into a phi copy after
              // the constructor, which can observe a clobbered argument register.
              new_result_slot = builder_.create_alloca(
                  new_pointer_type, 0, "new.result");
              builder_.create_store(
                  module_->constant_null(new_pointer_type), new_result_slot,
                  true);
              new_body_block =
                  current_function_->add_block("new.scalar.body");
              new_done_block =
                  current_function_->add_block("new.scalar.done");
              auto* is_null = builder_.create_icmp(
                  ir::ICmpPredicate::Eq, call,
                  module_->constant_null(call->type), "new.isnull");
              emit_conditional_branch(is_null, new_done_block, new_body_block);
              builder_.set_insert_point(new_body_block);
          }
        auto* raw = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(module_->types().int_type(8)),
            {call}, "new.raw.bytes");
        ir::Value* pointer = nullptr;
        if (array) {
            auto* count_pointer = builder_.create(
                ir::Opcode::BitCast, module_->types().pointer_type(size_type()),
                {raw}, "new.count.ptr");
            builder_.create_store(count_value, count_pointer);
            auto* offset = builder_.create_gep(
                module_->types().int_type(8), raw,
                {module_->constant_int(size_type(), 4)}, false, "new.data");
            pointer = builder_.create(ir::Opcode::BitCast,
                                      module_->types().pointer_type(type), {offset},
                                      "new");
        } else {
            pointer = builder_.create(ir::Opcode::BitCast,
                                      module_->types().pointer_type(type), {call}, "new");
        }
        if (!array && new_result_slot) {
            builder_.create_store(pointer, new_result_slot, true);
        }
        if (array && array_initializer) {
            auto* memset_function =
                functions_.find("memset") != functions_.end()
                    ? functions_["memset"]
                    : nullptr;
            if (!memset_function) {
                auto* function_type = module_->types().function_type(
                    module_->types().pointer_type(
                        module_->types().void_type()),
                    {module_->types().pointer_type(
                         module_->types().void_type()),
                     int_type(), size_type()},
                    false);
                memset_function = module_->add_function(
                    "memset", function_type, ir::Linkage::External, true);
                memset_function->add_parameter(
                    module_->types().pointer_type(
                        module_->types().void_type()),
                    "destination");
                memset_function->add_parameter(int_type(), "value");
                memset_function->add_parameter(size_type(), "size");
                functions_["memset"] = memset_function;
            }
            auto* bytes = builder_.create_mul(
                module_->constant_int(size_type(), ir_size_of(type)),
                count_value, "new.init.size");
            auto* destination = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(
                    module_->types().void_type()),
                {pointer}, "new.init.bytes");
            create_call_instruction(memset_function,
                                  {destination,
                                   module_->constant_int(int_type(), 0),
                                   bytes},
                                  memset_function->type->return_type,
                                  "new.init.clear");
            const auto& initializers = array_initializer->children;
            for (std::size_t index = 0; index < initializers.size(); ++index) {
                if (!initializers[index]) {
                    continue;
                }
                // Two indices: the first steps past the array type itself, the
                // second selects an element. With one index the stride is the whole
                // array, so element 1 landed at base + the array size and every
                // initialiser past the first wrote outside it.
                auto* element_pointer = builder_.create_gep(
                    type, pointer,
                    {module_->constant_int(size_type(), 0),
                     module_->constant_int(size_type(),
                                           static_cast<std::int64_t>(index))},
                    false, "new.element");
                element_pointer->type = module_->types().pointer_type(type);
                if (initializers[index]->kind ==
                    frontend::AstKind::InitializerList) {
                    if (type->kind == ir::TypeKind::Struct) {
                        emit_initializer(*initializers[index],
                                         element_pointer, type);
                    }
                    continue;
                }
                auto element = emit_expression(*initializers[index]);
                builder_.create_store(
                    promote(element.value, element.type, type),
                    element_pointer);
            }
        }
        if (!array && !constructor_arguments.empty() &&
            (ir::is_integer(type) || ir::is_float(type)) &&
            constructor_arguments.front()) {
            auto value = emit_expression(*constructor_arguments.front());
            if (value.value) {
                builder_.create_store(
                    promote(value.value, value.type, type), pointer);
            }
        }
        if (!array && has_argument_list && constructor_arguments.empty() &&
            (ir::is_integer(type) || ir::is_float(type))) {
            if (ir::is_integer(type)) {
                builder_.create_store(module_->constant_int(type, 0),
                                      pointer);
            } else {
                builder_.create_store(module_->constant_float(type, 0.0),
                                      pointer);
            }
        }
        if (type->kind == ir::TypeKind::Struct) {
            if (!array) {
                emit_vtable_init(pointer, type);
            }
            const auto record = ir_records_.find(type);
            if (record != ir_records_.end()) {
                auto* constructor = select_constructor(
                    record->second->tag, constructor_arguments);
                if (!constructor && constructor_arguments.empty()) {
                    constructor = ensure_default_constructor(record->second);
                }
                const bool needs_vtable =
                    record->second && record->second->polymorphic;
                const bool has_defaults = std::any_of(
                    record->second->members.begin(),
                    record->second->members.end(),
                    [](const frontend::RecordMember& member) {
                        return member.default_initializer != nullptr;
                    });
                bool has_member_ctors = false;
                for (const auto& member : record->second->members) {
                    if (member.type &&
                        member.type->kind == frontend::TypeKind::Record &&
                        member.type->record &&
                        select_constructor(member.type->record->tag, 0)) {
                        has_member_ctors = true;
                    }
                }
                bool has_base_ctor = false;
                if (record->second->base &&
                    record->second->base->kind ==
                        frontend::TypeKind::Record &&
                    record->second->base->record &&
                    select_constructor(
                        record->second->base->record->tag, 0)) {
                    has_base_ctor = true;
                }
                const auto emit_defaults = [&](ir::Value* target) {
                    if (record->second->polymorphic || record->second->is_union) {
                        // A union's IR type is one coverage field, so its members
                        // have no sequential field homes; its default
                        // initialisation stays with the ordinary zero fill.
                        return;
                    }
                    if (record->second->base &&
                        record->second->base->kind ==
                            frontend::TypeKind::Record &&
                        record->second->base->record) {
                        auto* base_constructor = select_constructor(
                            record->second->base->record->tag, 0);
                        if (base_constructor) {
                            auto* base_this = target;
                            if (base_this->type !=
                                base_constructor->type->parameters[0]) {
                                base_this = builder_.create(
                                    ir::Opcode::BitCast,
                                    base_constructor->type->parameters[0],
                                    {base_this}, "new.base.this");
                            }
                            create_call_instruction(
                                base_constructor, {base_this}, nullptr,
                                "new.base.ctor");
                        }
                    }
                    const auto field_offset =
                        type->fields.size() -
                        record->second->members.size();
                    for (std::size_t member_index = 0;
                         member_index < record->second->members.size() &&
                         member_index < type->fields.size();
                         ++member_index) {
                        const auto& member =
                            record->second->members[member_index];
                        const auto position = field_offset + member_index;
                        if (position >= type->fields.size()) {
                            continue;
                        }
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* field_index = module_->constant_int(
                            int_type(),
                            static_cast<std::int64_t>(position));
                        auto* field = builder_.create_gep(
                            type, target, {zero, field_index}, false,
                            "new.default");
                        field->type = module_->types().pointer_type(
                            type->fields[position]);
                        if (member.default_initializer &&
                            !member.default_initializer->children.empty() &&
                            member.default_initializer->children.front()) {
                            emit_member_initializer(
                                field, type->fields[position], *record->second,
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
                                {self}, "new.member.this");
                        }
                        create_call_instruction(member_constructor, {self},
                                             nullptr, "new.member.ctor");
                    }
                };
                if (array && count_value &&
                    (constructor || needs_vtable || has_defaults ||
                     has_member_ctors || has_base_ctor)) {
                    auto* index = builder_.create_alloca(size_type(), 0, "new.index");
                    builder_.create_store(module_->constant_int(size_type(), 0), index);
                    auto* condition_block = current_function_->add_block("new.cond");
                    auto* body_block = current_function_->add_block("new.body");
                    auto* increment_block = current_function_->add_block("new.inc");
                    auto* end_block = current_function_->add_block("new.end");
                    emit_branch(condition_block);
                    builder_.set_insert_point(condition_block);
                    auto* current =
                        builder_.create_load(size_type(), index, false, 0, "new.i");
                    auto* condition = builder_.create_icmp(ir::ICmpPredicate::Ult, current,
                                                           count_value, "new.cmp");
                    emit_conditional_branch(condition, body_block, end_block);
                    builder_.set_insert_point(body_block);
                    auto* element = builder_.create_gep(type, pointer, {current}, false,
                                                        "new.element");
                    element->type = module_->types().pointer_type(type);
                    auto* self = element;
                    emit_vtable_init(self, type);
                    if (constructor) {
                        if (self->type != constructor->type->parameters[0]) {
                            self = builder_.create(ir::Opcode::BitCast,
                                                   constructor->type->parameters[0],
                                                   {self}, "new.this");
                        }
                        create_call_instruction(constructor, {self}, nullptr,
                                             "new.ctor");
                    } else if (has_defaults || has_member_ctors ||
                               has_base_ctor) {
                        emit_defaults(self);
                    }
                    emit_branch(increment_block);
                    builder_.set_insert_point(increment_block);
                    auto* old = builder_.create_load(size_type(), index, false, 0,
                                                     "new.old");
                    auto* next = builder_.create_add(old,
                                                     module_->constant_int(size_type(), 1),
                                                     "new.next");
                    builder_.create_store(next, index);
                    emit_branch(condition_block);
                    builder_.set_insert_point(end_block);
                } else if (constructor) {
                    std::vector<ir::Value*> arguments{pointer};
                    for (std::size_t index = 0;
                         index < constructor_arguments.size(); ++index) {
                        if (!constructor_arguments[index]) {
                            continue;
                        }
                        auto argument = emit_by_value_argument(
                            *constructor_arguments[index],
                            frontend_parameter_type(constructor, index),
                            index + 1 < constructor->type->parameters.size()
                                ? constructor->type->parameters[index + 1]
                                : nullptr);
                        if (!argument.value) {
                            continue;
                        }
                        const auto parameter_index = index + 1;
                        if (parameter_index <
                            constructor->type->parameters.size()) {
                            argument.value = promote(
                                argument.value, argument.type,
                                constructor->type->parameters[parameter_index]);
                        }
                        arguments.push_back(argument.value);
                    }
                    create_call_instruction(constructor, std::move(arguments),
                                         nullptr, "new.ctor");
                } else if (!array && (has_defaults || has_member_ctors ||
                                      has_base_ctor)) {
                    emit_defaults(pointer);
                }
            }
        }
        if (new_result_slot) {
            if (array) {
                builder_.create_store(pointer, new_result_slot);
            }
            builder_.create_br(new_done_block);
            builder_.set_insert_point(new_done_block);
            auto* result = builder_.create_load(
                new_pointer_type, new_result_slot, !array, 0, "new.result");
            return {result, new_pointer_type};
        }
        return {pointer, pointer->type};
    }
    if (expression.text == "delete" || expression.text == "delete[]") {
        auto operand = emit_expression(*expression.children.front());
        if (!operand.value) {
            return {};
        }
        ir::BasicBlock* done_block = nullptr;
        if (operand.value) {
            auto* nonnull_block =
                current_function_->add_block("delete.nonnull");
            done_block = current_function_->add_block("delete.done");
            auto* null_value = module_->constant_null(operand.type);
            auto* is_null = builder_.create_icmp(
                ir::ICmpPredicate::Eq, operand.value, null_value, "delete.isnull");
            emit_conditional_branch(is_null, done_block, nonnull_block);
            builder_.set_insert_point(nonnull_block);
            const auto element = operand.type && operand.type->kind == ir::TypeKind::Pointer
                                     ? operand.type->element
                                     : nullptr;
            if (expression.text == "delete" && element &&
                element->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(element);
                if (record != ir_records_.end() && record->second) {
                    const auto destructor_name = "~" + record->second->tag;
                    const int slot = virtual_slot(
                        *record->second, VirtualSlot{"~", false, std::string{}});
                    if (slot >= 0 &&
                        method_is_virtual(*record->second, destructor_name)) {
                        const auto methods =
                            class_methods_.find(record->second->tag);
                        ir::Function* destructor = nullptr;
                        if (methods != class_methods_.end()) {
                            const auto found =
                                methods->second.find(destructor_name);
                            if (found != methods->second.end()) {
                                destructor = found->second;
                            }
                        }
                        if (destructor) {
                            const auto byte_type = module_->types().int_type(8);
                            auto* zero = module_->constant_int(int_type(), 0);
                            auto* vptr_slot = builder_.create_gep(
                                element, operand.value, {zero, zero}, false,
                                "delete.vptr");
                            vptr_slot->type = module_->types().pointer_type(
                                module_->types().pointer_type(byte_type));
                            auto* table = builder_.create_load(
                                module_->types().pointer_type(byte_type), vptr_slot,
                                false, 0, "delete.vtable");
                            auto* function_slot = builder_.create_gep(
                                byte_type, table,
                                {module_->constant_int(
                                    size_type(),
                                    static_cast<std::int64_t>(slot) * static_cast<std::int64_t>(target::get_target(module_->target()).pointer_bits / 8))},
                                false, "delete.slot");
                            function_slot->type = module_->types().pointer_type(
                                module_->types().pointer_type(byte_type));
                            auto* function = builder_.create_load(
                                module_->types().pointer_type(byte_type),
                                function_slot, false, 0, "delete.vfn");
                            auto* callee = builder_.create(
                                ir::Opcode::BitCast,
                                module_->types().pointer_type(destructor->type),
                                {function}, "delete.dtor.ptr");
                            auto* self = operand.value;
                            if (self->type != destructor->type->parameters[0]) {
                                self = builder_.create(
                                    ir::Opcode::BitCast,
                                    destructor->type->parameters[0], {self},
                                    "delete.dtor.this");
                            }
                            // The slot's target is the static type's virtual
                            // destructor, so the call is non-throwing when that
                            // destructor is: the noexcept contract travels
                            // through the slot (ADR 0068 amendment).
                            create_call_instruction(callee, {self}, nullptr,
                                                 "delete.dtor", destructor);
                        }
                    }
                    const auto delete_methods =
                        class_methods_.find(record->second->tag);
                    const bool has_own_destructor =
                        delete_methods != class_methods_.end() &&
                        delete_methods->second.find(destructor_name) !=
                            delete_methods->second.end();
                    if (!has_own_destructor || slot < 0) {
                        auto* member_destructor =
                            ensure_member_destructor(record->second);
                        if (member_destructor) {
                            auto* self = operand.value;
                            if (self->type !=
                                member_destructor->type->parameters[0]) {
                                self = builder_.create(
                                    ir::Opcode::BitCast,
                                    member_destructor->type->parameters[0],
                                    {self}, "delete.member.this");
                            }
                            create_call_instruction(member_destructor, {self},
                                                 nullptr,
                                                 "delete.member.dtor");
                        }
                    }
                }
            }
        }
        auto* free_function = functions_.find("free") != functions_.end()
                                  ? functions_["free"]
                                  : nullptr;
        if (!free_function) {
            auto* function_type = module_->types().function_type(
                module_->types().void_type(),
                {module_->types().pointer_type(module_->types().void_type())}, false);
            free_function = module_->add_function("free", function_type,
                                                  ir::Linkage::External, true);
            free_function->add_parameter(
                module_->types().pointer_type(module_->types().void_type()), "pointer");
            functions_["free"] = free_function;
        }
        auto* cast = builder_.create(
            ir::Opcode::BitCast,
            module_->types().pointer_type(module_->types().void_type()), {operand.value},
            "delete.raw");
        if (expression.text == "delete[]" && operand.type &&
            operand.type->kind == ir::TypeKind::Pointer) {
            auto* raw = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(module_->types().int_type(8)),
                {operand.value}, "delete.bytes");
            auto* base = builder_.create_gep(
                module_->types().int_type(8), raw,
                {module_->constant_int(size_type(), -4)}, false, "delete.base");
            auto* count_pointer = builder_.create(
                ir::Opcode::BitCast, module_->types().pointer_type(size_type()), {base},
                "delete.count.ptr");
            auto* count = builder_.create_load(size_type(), count_pointer, false, 0,
                                               "delete.count");
            const auto element = operand.type->element;
            ir::Function* destructor = nullptr;
            int destructor_slot = -1;
            if (element && element->kind == ir::TypeKind::Struct) {
                const auto record = ir_records_.find(element);
                if (record != ir_records_.end()) {
                    if (record->second && record->second->polymorphic) {
                        const auto destructor_name =
                            "~" + record->second->tag;
                        if (method_is_virtual(*record->second,
                                              destructor_name)) {
                            destructor_slot = virtual_slot(
                                *record->second,
                                VirtualSlot{"~", false, std::string{}});
                        }
                    }
                    for (auto* current = record->second; current != nullptr;
                         current = current->base && current->base->record
                                       ? current->base->record.get()
                                       : nullptr) {
                        const auto methods = class_methods_.find(current->tag);
                        if (methods == class_methods_.end()) {
                            continue;
                        }
                        const auto found = methods->second.find("~" + current->tag);
                        if (found != methods->second.end()) {
                            destructor = found->second;
                            break;
                        }
                    }
                    if (destructor_slot < 0) {
                        destructor =
                            ensure_member_destructor(record->second);
                    }
                }
            }
            if (destructor) {
                auto* index = builder_.create_alloca(size_type(), 0, "delete.index");
                builder_.create_store(module_->constant_int(size_type(), 0), index);
                auto* condition_block = current_function_->add_block("delete.cond");
                auto* body_block = current_function_->add_block("delete.body");
                auto* increment_block = current_function_->add_block("delete.inc");
                auto* end_block = current_function_->add_block("delete.end");
                emit_branch(condition_block);
                builder_.set_insert_point(condition_block);
                auto* current =
                    builder_.create_load(size_type(), index, false, 0, "delete.i");
                auto* condition = builder_.create_icmp(ir::ICmpPredicate::Ult, current,
                                                       count, "delete.cmp");
                emit_conditional_branch(condition, body_block, end_block);
                builder_.set_insert_point(body_block);
                auto* element_pointer = builder_.create_gep(
                    operand.type->element, operand.value, {current}, false,
                    "delete.element");
                element_pointer->type =
                    module_->types().pointer_type(operand.type->element);
                auto* self = element_pointer;
                if (self->type != destructor->type->parameters[0]) {
                    self = builder_.create(ir::Opcode::BitCast,
                                           destructor->type->parameters[0], {self},
                                           "delete.this");
                }
                if (destructor_slot >= 0) {
                    const auto byte_type = module_->types().int_type(8);
                    auto* zero = module_->constant_int(int_type(), 0);
                    auto* vptr_slot = builder_.create_gep(
                        self->type->element, self, {zero, zero}, false,
                        "delete.vptr");
                    vptr_slot->type = module_->types().pointer_type(
                        module_->types().pointer_type(byte_type));
                    auto* table = builder_.create_load(
                        module_->types().pointer_type(byte_type), vptr_slot,
                        false, 0, "delete.vtable");
                    auto* function_slot = builder_.create_gep(
                        byte_type, table,
                        {module_->constant_int(
                            size_type(),
                            static_cast<std::int64_t>(destructor_slot) * static_cast<std::int64_t>(target::get_target(module_->target()).pointer_bits / 8))},
                        false, "delete.slot");
                    function_slot->type = module_->types().pointer_type(
                        module_->types().pointer_type(byte_type));
                    auto* function = builder_.create_load(
                        module_->types().pointer_type(byte_type), function_slot,
                        false, 0, "delete.vfn");
                    auto* callee = builder_.create(
                        ir::Opcode::BitCast,
                        module_->types().pointer_type(destructor->type),
                        {function}, "delete.vfn.ptr");
                    // The `delete[]` slot has the same static destructor
                    // contract as a single-object delete.
                    create_call_instruction(callee, {self}, nullptr,
                                         "delete.vdtor", destructor);
                } else {
                    create_call_instruction(destructor, {self}, nullptr,
                                         "delete.dtor");
                }
                emit_branch(increment_block);
                builder_.set_insert_point(increment_block);
                auto* old = builder_.create_load(size_type(), index, false, 0,
                                                 "delete.old");
                auto* next = builder_.create_add(old,
                                                 module_->constant_int(size_type(), 1),
                                                 "delete.next");
                builder_.create_store(next, index);
                emit_branch(condition_block);
                builder_.set_insert_point(end_block);
            }
            cast = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(module_->types().void_type()), {base},
                "delete.base.raw");
        }
        create_call_instruction(free_function, {cast}, nullptr, "delete.call");
        builder_.create_br(done_block);
        builder_.set_insert_point(done_block);
        return {nullptr, module_->types().void_type()};
    }
    if (expression.text == "-" || expression.text == "!" ||
        expression.text == "~" || expression.text == "++" ||
        expression.text == "--") {
        if (!expression.children.empty() && expression.children.front() &&
            expression.children.front()->kind == frontend::AstKind::Identifier) {
            if (auto* local = lookup_local(expression.children.front()->text)) {
                if (local->frontend_type &&
                    local->frontend_type->kind == frontend::TypeKind::Record &&
                    local->frontend_type->record) {
                    const auto operator_name = "operator" + expression.text;
                    ir::Function* overload = nullptr;
                    // A ranked unary operator uses the exact overload the front
                    // end selected; a lone one keeps the historical keys.
                    if (const auto* selection =
                            sema_.member_call_selection(expression)) {
                        overload = find_method_overload(
                            local->frontend_type->record->tag, operator_name,
                            selection->is_const, selection->type);
                    }
                    if (overload == nullptr) {
                        const auto methods = class_methods_.find(
                            local->frontend_type->record->tag);
                        if (methods != class_methods_.end()) {
                            auto method =
                                methods->second.find(operator_name + "#0");
                            if (method == methods->second.end()) {
                                method = methods->second.find(operator_name);
                            }
                            if (method != methods->second.end()) {
                                overload = method->second;
                            }
                        }
                    }
                    if (overload != nullptr) {
                        auto self = emit_lvalue(*expression.children.front());
                        if (self.value) {
                            auto* self_value = self.value;
                            if (self_value->type != overload->type->parameters[0]) {
                                self_value = builder_.create(
                                    ir::Opcode::BitCast,
                                    overload->type->parameters[0], {self_value},
                                    "unary.this");
                            }
                            auto* call = create_call_instruction(
                                overload, {self_value}, overload->type->return_type,
                                "unary.operator");
                            return reference_result(call, overload,
                                                    overload->type->return_type);
                        }
                    }
                }
            }
        }
    }
    if ((expression.text == "-" || expression.text == "~") &&
        !expression.children.empty() &&
        expression.children.front() &&
        expression.children.front()->kind ==
            frontend::AstKind::CallExpression) {
        auto record_value = emit_expression(*expression.children.front());
        if (record_value.value && record_value.type &&
            record_value.type->kind == ir::TypeKind::Struct) {
            auto* storage = builder_.create_alloca(record_value.type, 0,
                                                       "unary.temp");
            builder_.create_store(record_value.value, storage);
            const auto record = ir_records_.find(record_value.type);
            if (record != ir_records_.end() && record->second) {
                if (auto* method = find_conversion_method(record->second->tag,
                                                          int_type())) {
                    auto* self = storage;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self}, "unary.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self}, method->type->return_type,
                        "unary.conversion");
                    if (expression.text == "-") {
                        auto* zero = module_->constant_int(
                            method->type->return_type, 0);
                        auto* value = builder_.create_sub(
                            zero, call, "negate");
                        return {value, value->type};
                    }
                    auto* mask = module_->constant_int(
                        method->type->return_type, -1);
                    auto* value = builder_.create(
                        ir::Opcode::Xor, call->type, {call, mask}, "bitnot");
                    return {value, value->type};
                }
            }
        }
    }
    // A !call() emits the call once and keeps the value: the generic path
    // below would emit it again, running its side effects twice.
    std::optional<Expression> unary_operand;
    if (expression.text == "!" && !expression.children.empty() &&
        expression.children.front() &&
        expression.children.front()->kind ==
            frontend::AstKind::CallExpression) {
        auto record_value = emit_expression(*expression.children.front());
        unary_operand = record_value;
        if (record_value.value && record_value.type &&
            record_value.type->kind == ir::TypeKind::Struct) {
            auto* storage = builder_.create_alloca(record_value.type, 0,
                                                       "not.temp");
            builder_.create_store(record_value.value, storage);
            const auto record = ir_records_.find(record_value.type);
            if (record != ir_records_.end() && record->second) {
                if (auto* method = find_conversion_method(
                        record->second->tag, module_->types().bool_type())) {
                    auto* self = storage;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0],
                            {self}, "not.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self}, method->type->return_type,
                        "not.bool");
                    auto* zero = module_->constant_int(
                        method->type->return_type, 0);
                    auto* value = builder_.create_icmp(
                        ir::ICmpPredicate::Eq, call, zero, "not");
                    return {value, value->type};
                }
            }
        }
    }
    if (expression.text == "!" && !expression.children.empty() &&
        expression.children.front() &&
        expression.children.front()->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(expression.children.front()->text)) {
            // A reference to a record names the record, so s[i] on a
            // reference parameter reaches operator[] like a direct object.
            const auto object_type = record_object_type(local->frontend_type);
            if (object_type && object_type->kind == frontend::TypeKind::Record &&
                object_type->record) {
                if (auto* method = find_conversion_method(
                        object_type->record->tag, module_->types().bool_type())) {
                    auto self = emit_lvalue(*expression.children.front());
                    if (self.value) {
                        if (self.value->type !=
                            method->type->parameters[0]) {
                            self.value = builder_.create(
                                ir::Opcode::BitCast,
                                method->type->parameters[0],
                                {self.value}, "not.this");
                        }
                        auto* call = create_call_instruction(
                            method, {self.value},
                            method->type->return_type,
                            "not.bool");
                        auto* zero = module_->constant_int(
                            method->type->return_type, 0);
                        auto* value = builder_.create_icmp(
                            ir::ICmpPredicate::Eq, call, zero, "not");
                        return {value, value->type};
                    }
                }
            }
        }
    }
    if (expression.text == "++" || expression.text == "--") {
        auto address = emit_lvalue(*expression.children.front());
        if (!address.value) {
            return {};
        }
        if (address.is_atomic) {
            auto* one = module_->constant_int(int_type(), 1);
            auto* updated = emit_atomic_update(
                address, expression.text == "++" ? "+=" : "-=", one, int_type(), true,
                expression.location);
            if (!updated) {
                return {};
            }
            return {updated, address.type};
        }
        if (address.bit_field ||
            (address.type && (ir::is_integer(address.type) ||
                              ir::is_float(address.type)))) {
            auto* updated =
                emit_increment(address, expression.text == "++", false);
            if (!updated) {
                return {};
            }
            return {updated, address.type};
        }
        auto* old = builder_.create_load(address.type, address.value, false, 0, "inc.old");
        ir::Value* updated = nullptr;
        if (address.type && address.type->kind == ir::TypeKind::Pointer) {
            auto* one = module_->constant_int(int_type(), expression.text == "++" ? 1 : -1);
            updated = builder_.create_gep(address.type->element, old, {one}, false,
                                          "inc.new");
            updated->type = address.type;
        } else {
            auto* one = module_->constant_int(address.type, 1);
            updated = expression.text == "++"
                          ? builder_.create_add(old, one, "inc.new")
                          : builder_.create_sub(old, one, "inc.new");
        }
        builder_.create_store(updated, address.value);
        return {updated, address.type};
    }
    auto operand = unary_operand ? *unary_operand
                                  : emit_expression(*expression.children.front());
    if (!operand.value) {
        return {};
    }
    if ((expression.text == "+" || expression.text == "-" ||
         expression.text == "~") && ir::is_integer(operand.type)) {
        // C 6.5.3.3 with the integer promotions of 6.3.1.1: promotions apply to
        // the operand of unary +, - and ~ before the operator. Running the
        // operator in the storage type made ~(unsigned char)0 a zero-extended
        // 255 instead of the int -1, and unary minus of signed char -128 stay
        // -128.
        // A bit-field operand promotes by its width; the unary result is no
        // longer a bit-field, so its width metadata ends here.
        const auto promoted_type = promoted_operand_type(operand);
        operand.value = promote(operand.value, operand.type, promoted_type);
        operand.type = promoted_type;
        operand.bit_field_value = false;
        operand.bit_width = 0;
    }
    if (expression.text == "+" ) {
        return operand;
    }
    if (expression.text == "-") {
        if (ir::is_float(operand.type)) {
            // C unary minus negates the sign, including +0.0 -> -0.0 and
            // -0.0 -> +0.0. Starting from +0.0 makes 0.0 - 0.0 round to +0.0
            // and drops the sign; -0.0 - x is the IEEE negation of x.
            auto* zero = module_->constant_float(operand.type, -0.0);
            return {builder_.create(ir::Opcode::FSub, operand.type, {zero, operand.value},
                                    "fneg"),
                    operand.type};
        }
        auto* zero = module_->constant_int(operand.type, 0);
        return {builder_.create_sub(zero, operand.value, "neg"), operand.type};
    }
    if (expression.text == "~") {
        auto* minus_one = module_->constant_int(operand.type, -1);
        return {builder_.create_xor(operand.value, minus_one, "not"), operand.type};
    }
    if (expression.text == "!") {
        if (ir::is_float(operand.type)) {
            // Logical not is equality with zero; ordered equality is false for
            // NaN, so `!NaN` is false as C requires.
            auto* zero = module_->constant_float(operand.type, 0.0);
            auto* value = builder_.create_fcmp(ir::FCmpPredicate::Oeq, operand.value,
                                               zero, "not");
            return {value, value->type};
        }
        // `!` applies to pointers as well as integers. An integer constant
        // cannot carry a pointer type and the comparison wants matching
        // operands, so a pointer is reduced to an integer first; an integer
        // operand keeps its own width.
        auto* compared = operand.value;
        ir::TypePtr compare_type = operand.type;
        if (operand.type && operand.type->kind == ir::TypeKind::Pointer) {
            compared = builder_.create(ir::Opcode::PtrToInt, int_type(),
                                       {operand.value}, "not.int");
            compare_type = int_type();
        }
        auto* zero = module_->constant_int(compare_type, 0);
        auto* value = builder_.create_icmp(ir::ICmpPredicate::Eq, compared, zero, "not");
        return {value, value->type};
    }
    return operand;
}

ir::TypePtr CIRGen::bitfield_promoted_type(ir::TypePtr type,
                                            std::uint32_t width) const {
    if (!type || !ir::is_integer(type) || width == 0 ||
        width > type->bits) {
        return integer_promoted_type(type);
    }
    const auto int_bits = static_cast<std::uint32_t>(profile_.int_bits);
    // int represents every value of a signed field up to int width, and every
    // value of an unsigned field narrower than int. An unsigned field exactly
    // int-wide promotes to unsigned int; a wider field, which neither int nor
    // unsigned int represents, keeps its declared type.
    if (type->is_signed) {
        return width <= int_bits ? module_->types().int_type(int_bits, true)
                                 : type;
    }
    if (width < int_bits) {
        return module_->types().int_type(int_bits, true);
    }
    if (width == int_bits) {
        return module_->types().int_type(int_bits, false);
    }
    return type;
}

ir::TypePtr CIRGen::promoted_operand_type(const Expression& operand) const {
    if (!operand.type || !ir::is_integer(operand.type)) {
        return operand.type;
    }
    if (operand.bit_field_value) {
        return bitfield_promoted_type(operand.type, operand.bit_width);
    }
    return integer_promoted_type(operand.type);
}

ir::Value* CIRGen::sign_extend_bitfield_value(ir::Value* value,
                                                ir::TypePtr type,
                                                std::uint32_t width) {
    const auto int_bits = static_cast<std::uint32_t>(profile_.int_bits);
    const auto wide_bits = std::max(int_bits, type->bits);
    if (wide_bits == type->bits) {
        auto* left_shift = module_->constant_int(type, type->bits - width);
        auto* left = builder_.create_shl(value, left_shift, "bitfield.sign");
        return builder_.create_ashr(left, left_shift, "bitfield.extend");
    }
    // A narrower declared type signs through int: the backends' arithmetic
    // shift reads the word's sign bit, so an i8/i16 value must be extended to
    // the word before its own sign bit is shifted into place.
    const auto wide_type = module_->types().int_type(wide_bits, true);
    auto* wide = promote(value, type, wide_type);
    const auto shift_amount = wide_bits - width;
    auto* left_shift = module_->constant_int(wide_type, shift_amount);
    auto* left = builder_.create_shl(wide, left_shift, "bitfield.sign");
    auto* right = builder_.create_ashr(left, left_shift, "bitfield.extend");
    return promote(right, wide_type, type);
}

ir::Value* CIRGen::read_bitfield(const Expression& address) {
    if (!address.value || !address.type || !address.value->type ||
        !address.value->type->element) {
        return nullptr;
    }
    // A _Bool bit-field is one bit in a byte shared with its neighbours. Its
    // declared i1 cannot address that byte or carry a bit offset, so the load
    // and mask run in an i8 unit and narrow back to the declared type.
    const bool narrow_declared = address.type->bits < 8;
    const auto storage_type =
        narrow_declared ? module_->types().int_type(8, false) : address.type;
    ir::Value* storage_address = address.value;
    if (narrow_declared) {
        storage_address = builder_.create(
            ir::Opcode::BitCast,
            module_->types().pointer_type(storage_type), {address.value},
            "bitfield.byte");
    }
    auto* loaded = builder_.create_load(storage_type, storage_address,
                                        address.is_volatile, 0,
                                        "bitfield.load");
    auto* shift = module_->constant_int(storage_type, address.bit_offset);
    auto* shifted = builder_.create_lshr(loaded, shift, "bitfield.shift");
    const auto width = address.bit_width;
    const std::uint64_t mask =
        width >= 64 ? ~0ull : ((std::uint64_t{1} << width) - 1);
    auto* mask_value =
        module_->constant_int(storage_type, static_cast<std::int64_t>(mask));
    auto* masked = builder_.create_and(shifted, mask_value, "bitfield.mask");
    if (address.type->is_signed && width < address.type->bits) {
        return sign_extend_bitfield_value(masked, address.type, width);
    }
    if (narrow_declared) {
        return builder_.create(ir::Opcode::Trunc, address.type, {masked},
                               "bitfield.value");
    }
    return masked;
}

ir::Value* CIRGen::write_bitfield(const Expression& address, ir::Value* value) {
    if (!address.value || !address.type || !address.value->type ||
        !address.value->type->element || !value) {
        return nullptr;
    }
    // Match read_bitfield: a _Bool bit-field edits its byte unit and narrows
    // the result to the declared i1, so truthiness conversion happens before
    // the field's width mask (2 becomes true, not bit 0 of 2).
    const bool narrow_declared = address.type->bits < 8;
    const auto storage_type =
        narrow_declared ? module_->types().int_type(8, false) : address.type;
    ir::Value* storage_address = address.value;
    if (narrow_declared) {
        storage_address = builder_.create(
            ir::Opcode::BitCast,
            module_->types().pointer_type(storage_type), {address.value},
            "bitfield.byte");
    }
    auto* old = builder_.create_load(storage_type, storage_address,
                                     address.is_volatile, 0,
                                     "bitfield.old");
    const auto width = address.bit_width;
    const auto field_bits = storage_type->bits;
    const std::uint64_t mask =
        width >= 64 ? ~0ull : ((std::uint64_t{1} << width) - 1);
    auto* mask_value =
        module_->constant_int(storage_type, static_cast<std::int64_t>(mask));
    ir::Value* stored_value = value;
    if (narrow_declared) {
        stored_value = promote(value, address.type, storage_type);
    }
    auto* narrowed =
        builder_.create_and(stored_value, mask_value, "bitfield.value");
    ir::Value* shifted = narrowed;
    if (address.bit_offset != 0) {
        auto* shift =
            module_->constant_int(storage_type, address.bit_offset);
        shifted = builder_.create_shl(narrowed, shift, "bitfield.shift");
    }
    std::uint64_t field_mask = mask << address.bit_offset;
    std::uint64_t inverse_bits = ~field_mask;
    if (field_bits < 64) {
        inverse_bits &= (std::uint64_t{1} << field_bits) - 1;
    }
    auto* inverse = module_->constant_int(
        storage_type, static_cast<std::int64_t>(inverse_bits));
    auto* cleared = builder_.create_and(old, inverse, "bitfield.clear");
    auto* combined = builder_.create_or(cleared, shifted, "bitfield.combine");
    builder_.create_store(combined, storage_address, address.is_volatile, 0);
    // The assignment result is the value the bit-field holds after truncation
    // to its width; a signed field narrower than its storage sign-extends.
    if (address.type->is_signed && width < address.type->bits) {
        return sign_extend_bitfield_value(narrowed, address.type, width);
    }
    if (narrow_declared) {
        return builder_.create(ir::Opcode::Trunc, address.type, {narrowed},
                               "bitfield.result");
    }
    return narrowed;
}

ir::Value* CIRGen::emit_increment(const Expression& address, bool increment,
                                  bool postfix) {
    if (!address.value || !address.type) {
        return nullptr;
    }
    if (address.bit_field) {
        auto* old = read_bitfield(address);
        if (!old) {
            return nullptr;
        }
        // ++/-- on a bit-field is E1 += 1 / E1 -= 1: promote by the field's
        // width, run the operation in that type, and convert back to the field.
        const auto left_type =
            bitfield_promoted_type(address.type, address.bit_width);
        auto* left = promote(old, address.type, left_type);
        auto* one = module_->constant_int(left_type, 1);
        auto* operation = builder_.create(
            increment ? ir::Opcode::Add : ir::Opcode::Sub, left_type,
            {left, one}, "inc.op");
        auto* converted = promote(operation, left_type, address.type);
        auto* result = write_bitfield(address, converted);
        if (!result) {
            return nullptr;
        }
        return postfix ? old : result;
    }
    if (ir::is_float(address.type)) {
        // C/C++ ++/-- on a floating lvalue is E1 += 1 / E1 -= 1: the
        // operation stays in the operand's floating type. A floating constant
        // of that type is required; an integer constant is rejected by the IR
        // verifier.
        auto* old = builder_.create_load(address.type, address.value,
                                         address.is_volatile, 0, "inc.old");
        auto* one = module_->constant_float(address.type, 1.0);
        auto* operation = builder_.create(
            increment ? ir::Opcode::FAdd : ir::Opcode::FSub, address.type,
            {old, one}, "inc.op");
        builder_.create_store(operation, address.value, address.is_volatile);
        return postfix ? old : operation;
    }
    if (!ir::is_integer(address.type)) {
        return nullptr;
    }
    // Integer and _Bool lvalues use the compound-assignment semantics: int
    // promotes the operand, adds or subtracts one, and converts the result
    // back. For _Bool that conversion is a truth test, so true++ stays true
    // and false-- becomes true instead of wrapping bit 0.
    const auto operation_type =
        common_integer_type(address.type, int_type());
    auto* old = builder_.create_load(address.type, address.value,
                                     address.is_volatile, 0, "inc.old");
    auto* left = promote(old, address.type, operation_type);
    auto* one = module_->constant_int(operation_type, 1);
    auto* operation = builder_.create(
        increment ? ir::Opcode::Add : ir::Opcode::Sub, operation_type,
        {left, one}, "inc.op");
    auto* converted = promote(operation, operation_type, address.type);
    builder_.create_store(converted, address.value, address.is_volatile);
    return postfix ? old : converted;
}

CIRGen::Expression CIRGen::emit_lvalue(const frontend::AstNode& expression) {
    if (expression.kind == frontend::AstKind::CompoundLiteral) {
        return emit_expression(expression);
    }
    if (expression.kind == frontend::AstKind::TypeIdExpression) {
        return emit_typeid_reference(expression);
    }
    if (expression.kind == frontend::AstKind::CastExpression &&
        !expression.children.empty() && expression.children.front()) {
        const auto target =
            sema_.type_from_type_name(*expression.children.front());
        if (target && target->is_reference && target->element) {
            // A static cast to a reference names its operand, so the address is
            // the operand's: the cast itself yields a value for a non-record
            // reference. A dynamic cast is different -- it checks the object at
            // run time and answers with its own address.
            const bool dynamic = !expression.labels.empty() &&
                                 expression.labels.front() == "dynamic_cast";
            if (!dynamic) {
                auto address = emit_lvalue(*expression.children[1]);
                if (address.value) {
                    Expression result;
                    result.value = address.value;
                    result.type = map_type(target->element);
                    result.is_atomic = target->element && target->element->is_atomic;
                    return result;
                }
                return {};
            }
            auto cast = emit_cast(expression);
            if (cast.value) {
                Expression result;
                result.value = cast.value;
                result.type = map_type(target->element);
                result.is_atomic = target->element && target->element->is_atomic;
                return result;
            }
            return {};
        }
    }
    if (expression.kind == frontend::AstKind::BinaryExpression &&
        expression.children.size() >= 2 && expression.children[0] &&
        expression.children[1] &&
        (expression.text == ".*" || expression.text == "->*")) {
        const auto member_type =
            sema_.cached_expression_type(*expression.children[1]);
        if (member_type && member_type->is_member_pointer &&
            member_type->element &&
            member_type->element->kind != frontend::TypeKind::Function) {
            Expression base;
            if (expression.text == ".*") {
                base = emit_lvalue(*expression.children[0]);
                if (!base.value) {
                    return {};
                }
            } else {
                base = emit_expression(*expression.children[0]);
                if (!base.value || !base.type ||
                    base.type->kind != ir::TypeKind::Pointer) {
                    error(expression.location,
                          "member pointer arrow access requires a pointer");
                    return {};
                }
            }
            auto member = emit_expression(*expression.children[1]);
            if (!member.value) {
                return {};
            }
            auto* byte_type = module_->types().pointer_type(
                module_->types().int_type(8));
            auto* offset = builder_.create(
                ir::Opcode::BitCast, size_type(), {member.value},
                "member.pointer.offset");
            auto* adjusted = builder_.create_sub(
                offset, module_->constant_int(size_type(), 1),
                "member.pointer.offset");
            auto* base_bytes = builder_.create(
                ir::Opcode::BitCast, byte_type, {base.value},
                "member.pointer.base");
            auto* address = builder_.create_gep(
                module_->types().int_type(8), base_bytes, {adjusted}, false,
                "member.pointer.address");
            auto* target_type = map_type(member_type->element);
            auto* typed = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(target_type), {address},
                "member.pointer.typed");
            return {typed, target_type};
        }
    }
    if (expression.kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(expression.text)) {
            if (local->frontend_type && local->frontend_type->is_reference &&
                local->type && local->type->kind == ir::TypeKind::Pointer) {
                auto* pointer = builder_.create_load(local->type, local->address, false, 0,
                                                     expression.text + ".ref");
                Expression result;
                result.value = pointer;
                result.type = local->type->element;
                result.is_atomic = local->frontend_type->element &&
                                   local->frontend_type->element->is_atomic;
                return result;
            }
            Expression result;
            result.value = local->address;
            result.type = local->type;
            result.is_volatile =
                local->frontend_type && local->frontend_type->is_volatile;
            result.is_atomic = local->frontend_type && local->frontend_type->is_atomic;
            return result;
        }
        const auto global = globals_.find(expression.text);
        if (global != globals_.end()) {
            Expression result;
            result.value = global->second;
            result.type = global->second->element_type;
            result.is_volatile = volatile_globals_.contains(global->second);
            const auto frontend = global_frontend_types_.find(global->second);
            result.is_atomic = frontend != global_frontend_types_.end() &&
                               frontend->second && frontend->second->is_atomic;
            return result;
        }
        if (current_class_) {
            const auto static_global =
                globals_.find(current_class_->tag + "::" + expression.text);
            if (static_global != globals_.end()) {
                Expression result;
                result.value = static_global->second;
                result.type = static_global->second->element_type;
                result.is_volatile =
                    volatile_globals_.contains(static_global->second);
                const auto frontend =
                    global_frontend_types_.find(static_global->second);
                result.is_atomic = frontend != global_frontend_types_.end() &&
                                   frontend->second && frontend->second->is_atomic;
                return result;
            }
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
                return emit_implicit_member_lvalue(expression.text);
            }
        }
        error(expression.location, "identifier '" + expression.text + "' has no address");
        return {};
    }
    if (expression.kind == frontend::AstKind::UnaryExpression && expression.text == "*" &&
        !expression.children.empty() && expression.children.front()) {
        auto pointer = emit_expression(*expression.children.front());
        if (!pointer.value || !pointer.type ||
            pointer.type->kind != ir::TypeKind::Pointer) {
            // (*owner).member writes the object the overloaded dereference
            // refers to.
            if (auto* overload = dereference_overload(pointer)) {
                auto object = emit_lvalue(*expression.children.front());
                return unary_operator_call(overload, object, true);
            }
            error(expression.location, "dereference of a non-pointer lvalue");
            return {};
        }
        Expression reference;
        reference.value = pointer.value;
        reference.type = pointer.type->element;
        // `*p = value` through a volatile-qualified pointer is a volatile store.
        reference.is_volatile =
            dereference_is_volatile(*expression.children.front());
        reference.is_atomic = dereference_is_atomic(*expression.children.front());
        return reference;
    }
    if (expression.kind == frontend::AstKind::SubscriptExpression) {
        if (expression.children.size() < 2) {
            return {};
        }
        // (*this)[i] = v writes the object the operand refers to, so the
        // record's operator[] receives that address.
        if (expression.children[0] &&
            expression.children[0]->kind == frontend::AstKind::UnaryExpression &&
            expression.children[0]->text == "*") {
            auto self = emit_lvalue(*expression.children[0]);
            if (self.value && self.type) {
                const auto record = ir_records_.find(self.type);
                if (record != ir_records_.end() && record->second) {
                    const auto methods = class_methods_.find(record->second->tag);
                    if (methods != class_methods_.end()) {
                        const auto method = methods->second.find("operator[]");
                        if (method != methods->second.end()) {
                            return subscript_operator(method->second, self,
                                                     *expression.children[1], true);
                        }
                    }
                }
            }
        }
        if (expression.children[0] &&
            expression.children[0]->kind == frontend::AstKind::Identifier) {
            if (auto* local = lookup_local(expression.children[0]->text)) {
                const auto object_type =
                    record_object_type(local->frontend_type);
                if (object_type &&
                    object_type->kind == frontend::TypeKind::Record &&
                    object_type->record) {
                    const auto methods =
                        class_methods_.find(object_type->record->tag);
                    if (methods != class_methods_.end()) {
                        const auto method = methods->second.find("operator[]");
                        if (method != methods->second.end()) {
                            auto self = emit_lvalue(*expression.children[0]);
                            auto index = emit_expression(*expression.children[1]);
                            if (self.value && index.value) {
                                auto* function = method->second;
                                if (self.value->type !=
                                    function->type->parameters[0]) {
                                    self.value = builder_.create(
                                        ir::Opcode::BitCast,
                                        function->type->parameters[0],
                                        {self.value}, "subscript.this");
                                }
                                std::vector<ir::Value*> arguments{self.value};
                                if (index.value->type !=
                                    function->type->parameters[1]) {
                                    index.value = promote(
                                        index.value, index.type,
                                        function->type->parameters[1]);
                                }
                                arguments.push_back(index.value);
                                auto* call = create_call_instruction(
                                    function, std::move(arguments),
                                    function->type->return_type,
                                    "subscript.lvalue");
                                if (function->type->return_type &&
                                    function->type->return_type->kind ==
                                        ir::TypeKind::Pointer) {
                                    return {call,
                                            function->type->return_type->element};
                                }
                                error(expression.location,
                                      "operator[] does not return a reference");
                                return {};
                            }
                        }
                    }
                }
            }
        }
        auto base = emit_expression(*expression.children[0]);
        auto index = emit_expression(*expression.children[1]);
        if (!base.value || !base.type || base.type->kind != ir::TypeKind::Pointer) {
            error(expression.location, "subscripted lvalue is not a pointer");
            return {};
        }
        auto* address = builder_.create_gep(base.type->element, base.value, {index.value},
                                            false, "element");
        address->type = base.type;
        Expression result;
        result.value = address;
        result.type = base.type->element;
        result.is_atomic = dereference_is_atomic(*expression.children[0]);
        return result;
    }
    if (expression.kind == frontend::AstKind::MemberExpression) {
        return emit_member_lvalue(expression);
    }
    if (is_move_call(expression)) {
        // A move names its argument, so its lvalue is the argument's.
        return emit_lvalue(*expression.children[1]->children.front());
    }
    if (expression.kind == frontend::AstKind::CallExpression) {
        // A reference-returning call names the object it refers to; any other
        // call has no address of its own, so callers that need one for the
        // value it returns get a temporary. `reference_result` records the
        // address it answered with, which is the lvalue for `front() = 11`.
        const auto frontend_result = call_result_frontend_type(expression);
        last_reference_address_ = nullptr;
        last_reference_atomic_ = false;
        auto value = emit_expression(expression);
        if (last_reference_address_ != nullptr) {
            auto* address = last_reference_address_;
            const bool atomic_referent = last_reference_atomic_;
            last_reference_address_ = nullptr;
            last_reference_atomic_ = false;
            Expression result;
            result.value = address;
            result.type = address->type && address->type->element
                              ? address->type->element
                              : value.type;
            result.is_atomic = atomic_referent;
            return result;
        }
        // A call through a callee with no AST binding (a function pointer)
        // answers with the referent's address too, but `reference_result`
        // cannot recognise the reference from the IR function type alone. The
        // frontend result type says it is a reference, so the returned pointer
        // is the lvalue and its element is the value type.
        if (frontend_result && frontend_result->is_reference &&
            frontend_result->element && value.value && value.type &&
            value.type->kind == ir::TypeKind::Pointer && value.type->element) {
            Expression result;
            result.value = value.value;
            result.type = value.type->element;
            result.is_atomic = frontend_result->element->is_atomic;
            return result;
        }
        if (value.value && value.type) {
            // A by-value call result (or a record-returning overloaded
            // operator) has no address until it is stored; the temporary is the
            // lvalue a member access or a record assignment addresses (G-227).
            auto* storage = builder_.create_alloca(value.type, 0, "call.temp");
            builder_.create_store(value.value, storage);
            return {storage, value.type};
        }
        return {};
    }
    // An overloaded operator is a binary or unary expression rather than a
    // CallExpression, but it returns a value exactly the way a call does. A
    // record result is materialised into a temporary, which is the lvalue a
    // copy-initialisation or an assignment from `a + b` needs; a scalar result
    // is not an lvalue and keeps the diagnostic below.
    if ((expression.kind == frontend::AstKind::BinaryExpression ||
         expression.kind == frontend::AstKind::UnaryExpression)) {
        last_reference_address_ = nullptr;
        auto value = emit_expression(expression);
        if (value.value && value.type &&
            (value.type->kind == ir::TypeKind::Struct ||
             value.type->kind == ir::TypeKind::Union)) {
            auto* storage = builder_.create_alloca(value.type, 0, "operator.temp");
            builder_.create_store(value.value, storage);
            return {storage, value.type};
        }
        return {};
    }
    error(expression.location, "expression is not an lvalue");
    return {};
}

CIRGen::Expression CIRGen::emit_assignment(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    auto address = emit_lvalue(*expression.children[0]);
    if (!address.value) {
        return {};
    }
    // `object = { ... }` is list-initialisation of a temporary followed by
    // assignment. A record temporary keeps the class assignment-operator rules
    // in emit_copy_assign; a scalar/pointer initializer writes the target
    // directly. Without this path the braced list reached emit_lvalue (which
    // has no address) and emit_expression (which has no InitializerList kind).
    if (expression.text == "=" &&
        expression.children[1]->kind ==
            frontend::AstKind::InitializerList &&
        address.type && !address.bit_field && !address.is_atomic) {
        if (address.type->kind == ir::TypeKind::Struct ||
            address.type->kind == ir::TypeKind::Union) {
            auto* storage =
                builder_.create_alloca(address.type, 0, "assign.init");
            emit_initializer(*expression.children[1], storage, address.type);
            emit_copy_assign(address.value, storage, address.type, 2,
                             expression.location);
            return {address.value, address.type};
        }
        emit_initializer(*expression.children[1], address.value, address.type);
        return {address.value, address.type};
    }
    if (address.type && address.type->kind == ir::TypeKind::Struct &&
        expression.text != "=") {
        const auto record = ir_records_.find(address.type);
        if (record != ir_records_.end()) {
            // A compound assignment operator the front end resolved to a
            // specific overload is called exactly; a lone one keeps the
            // historical name lookup.
            ir::Function* compound = nullptr;
            const auto compound_name = "operator" + expression.text;
            if (const auto* selection =
                    sema_.member_call_selection(expression)) {
                compound = find_method_overload(record->second->tag,
                                                compound_name,
                                                selection->is_const,
                                                selection->type);
            }
            if (!compound) {
                const auto methods = class_methods_.find(record->second->tag);
                if (methods != class_methods_.end()) {
                    const auto method = methods->second.find(compound_name);
                    if (method != methods->second.end()) {
                        compound = method->second;
                    }
                }
            }
            if (compound) {
                // A compound assignment operator that takes the right operand
                // by value gets a caller-built parameter object; a reference
                // parameter keeps the operand's address.
                const auto declared_argument =
                    frontend_parameter_type(compound, 0);
                auto source =
                    declared_argument && !declared_argument->is_reference
                        ? emit_by_value_argument(
                              *expression.children[1], declared_argument,
                              compound->type->parameters.size() > 1
                                  ? compound->type->parameters[1]
                                  : nullptr)
                        : emit_lvalue(*expression.children[1]);
                if (!source.value) {
                    return {};
                }
                auto* self = address.value;
                if (self->type != compound->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast, compound->type->parameters[0],
                        {self}, "assign.this");
                }
                create_call_instruction(compound, {self, source.value}, nullptr,
                                     "assign.compound");
                return {nullptr, module_->types().void_type()};
            }
        }
    }
    // The right operand is evaluated at most once. The record-assignment block
    // below evaluates it itself (as an address when it has one); every other
    // path reads the value from here.
    Expression right;
    if (address.type && address.type->kind == ir::TypeKind::Struct &&
        expression.text == "=") {
        const auto record = ir_records_.find(address.type);
        if (record != ir_records_.end()) {
            int reference_mode = 1;
            if (is_move_call(*expression.children[1])) {
                reference_mode = 2;
            } else if (expression.children[1]->kind ==
                           frontend::AstKind::CastExpression &&
                       expression.children[1]->children.size() > 1 &&
                       expression.children[1]->children.front()) {
                const auto cast_type = sema_.type_from_type_name(
                    *expression.children[1]->children.front());
                if (cast_type && cast_type->is_rvalue_reference) {
                    reference_mode = 2;
                }
            }
            // A user-declared assignment operator is selected first: an rvalue
            // prefers the move assignment and may fall back to the copy
            // assignment, an lvalue selects the copy assignment, and a by-value
            // parameter falls through to the ADR 0066 parameter-object boundary.
            // A declared reference assignment that selects nothing is deleted;
            // the implicit assignment path diagnoses it.
            const bool copy_declared =
                record_declares_reference_assignment(*record->second, false);
            const bool move_declared =
                record_declares_reference_assignment(*record->second, true);
            ir::Function* method = nullptr;
            // A ranked assignment uses the exact operator the front end chose,
            // which is how `a = "text"` reaches a declared operator=(const
            // char*): the value category alone only ever names the copy or move
            // assignment, whose parameter is the record. A ranking that names a
            // defaulted operator has no body, so the fallback below keeps the
            // deletion rules in charge.
            if (const auto* selection = sema_.member_call_selection(expression)) {
                method = find_method_overload(record->second->tag, "operator=",
                                              selection->is_const, selection->type);
            }
            if (!method) {
                if (reference_mode == 2) {
                    method = select_assignment(record->second->tag, 2);
                    if (!method && !move_declared) {
                        method = select_assignment(record->second->tag, 1);
                    }
                } else {
                    method = select_assignment(record->second->tag, 1);
                }
            }
            if (!method && !copy_declared && !move_declared) {
                method = select_assignment(record->second->tag, 0);
            }
            if (method && method->type && method->type->parameters.size() > 1) {
                const frontend::AstNode* source_node = expression.children[1].get();
                if (is_move_call(*source_node)) {
                    const auto& arguments = source_node->children[1]->children;
                    if (!arguments.empty() && arguments.front()) {
                        source_node = arguments.front().get();
                    }
                } else if (source_node->kind == frontend::AstKind::CastExpression &&
                           source_node->children.size() > 1) {
                    source_node = source_node->children[1].get();
                }
                Expression source;
                const auto declared_parameter =
                    frontend_parameter_type(method, 0);
                if (declared_parameter && !declared_parameter->is_reference) {
                    source = emit_by_value_argument(
                        *source_node, declared_parameter,
                        method->type->parameters[1]);
                } else if (source_node->kind ==
                           frontend::AstKind::AssignmentExpression) {
                    source = emit_expression(*source_node);
                } else {
                    source = emit_lvalue(*source_node);
                }
                if (source.value) {
                    if (method->type->parameters.size() > 1) {
                        // A parameter that is not the record itself (a
                        // `const char*` assignment target) needs the argument
                        // converted to its parameter type; the record boundary
                        // paths already answer an exact type.
                        source.value = promote(source.value, source.type,
                                               method->type->parameters[1]);
                        source.type = method->type->parameters[1];
                    }
                    auto* self = address.value;
                    if (self->type != method->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast, method->type->parameters[0], {self},
                            "assign.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self, source.value}, method->type->return_type,
                        "assign.operator");
                    if (method->type->return_type &&
                        !ir::is_void(method->type->return_type)) {
                        return reference_result(call, method, method->type->return_type);
                    }
                    return {nullptr, module_->types().void_type()};
                }
            }
            // No user assignment operator runs: the implicit member-wise
            // assignment assigns the base subobject and every member, recursing
            // into a member or array element that declares its own assignment
            // operator. A deleted (or implicitly deleted) assignment is
            // diagnosed there instead of silently copying fields.
            auto source = emit_lvalue(*expression.children[1]);
            if (source.value && source.type &&
                source.type->kind == ir::TypeKind::Struct) {
                emit_copy_assign(address.value, source.value, address.type,
                                 reference_mode, expression.location);
                return {address.value, address.type};
            }
            right = emit_expression(*expression.children[1]);
            if (right.value && right.type &&
                right.type->kind == ir::TypeKind::Struct) {
                // A record value in this IR is its address. A result that
                // already is one (a reference-returning operator= or a nested
                // implicit assignment) is the source object; anything else has
                // no address and is materialised into a temporary first.
                ir::Value* source_address = nullptr;
                if (right.value->type &&
                    right.value->type->kind == ir::TypeKind::Pointer &&
                    right.value->type->element &&
                    ir::same_type(right.value->type->element, address.type)) {
                    source_address = right.value;
                } else {
                    auto* storage = builder_.create_alloca(right.type, 0,
                                                           "assign.temp");
                    builder_.create_store(right.value, storage);
                    source_address = storage;
                }
                emit_copy_assign(address.value, source_address, address.type,
                                 reference_mode, expression.location);
                return {address.value, address.type};
            }
        }
    }

    if (!right.value) {
        right = emit_expression(*expression.children[1]);
        if (!right.value) {
            return {};
        }
    }

    if (address.is_atomic) {
        if (address.bit_field) {
            error(expression.location, "'_Atomic' cannot be applied to a bit-field");
            return {};
        }
        if (expression.text == "=") {
            return emit_atomic_store(address, right.value, right.type,
                                     expression.location);
        }
        auto* updated = emit_atomic_update(address, expression.text, right.value, right.type,
                                           true, expression.location);
        if (!updated) {
            return {};
        }
        return {updated, address.type};
    }

    if (address.bit_field) {
        ir::Value* converted = nullptr;
        if (expression.text == "=") {
            converted = promote(right.value, right.type, address.type);
        } else if (right.type && ir::is_integer(address.type) &&
                   ir::is_integer(right.type)) {
            // An integral bit-field where the compound operator applies is
            // promoted by its width, the operator runs in the promoted or
            // common type, and the result converts back to the field. Assigning
            // only the converted right operand made `x.ub += 2` write 2 and
            // `x.sb /= 2` write 2 regardless of the old value.
            const auto left_type =
                bitfield_promoted_type(address.type, address.bit_width);
            const auto right_type = promoted_operand_type(right);
            const bool shift =
                expression.text == "<<=" || expression.text == ">>=";
            const auto operation_type =
                shift ? left_type
                      : common_integer_type(left_type, right_type);
            auto* left_value = read_bitfield(address);
            if (!left_value) {
                return {};
            }
            left_value = promote(left_value, address.type, operation_type);
            auto* right_value =
                promote(right.value, right.type, operation_type);
            auto* operation = builder_.create(
                integer_compound_opcode(expression.text, operation_type),
                operation_type, {left_value, right_value}, "assign.op");
            converted = promote(operation, operation_type, address.type);
        } else if (right.type && ir::is_integer(address.type) &&
                   ir::is_float(right.type) &&
                   (expression.text == "+=" || expression.text == "-=" ||
                    expression.text == "*=" || expression.text == "/=")) {
            // Usual arithmetic conversions with a floating right operand make
            // the operation floating: promote the field's value to the float
            // type, run it there, and convert the result back to the field.
            const auto operation_type = right.type;
            ir::Opcode opcode = ir::Opcode::FAdd;
            if (expression.text == "-=") {
                opcode = ir::Opcode::FSub;
            } else if (expression.text == "*=") {
                opcode = ir::Opcode::FMul;
            } else if (expression.text == "/=") {
                opcode = ir::Opcode::FDiv;
            }
            auto* left_value = read_bitfield(address);
            if (!left_value) {
                return {};
            }
            // Integer promotion precedes the conversion to the floating type:
            // a signed char bit-field must become int -3 before it becomes
            // -3.0, not the zero-extended 253.0 a sub-word direct conversion
            // would produce.
            const auto left_type =
                bitfield_promoted_type(address.type, address.bit_width);
            left_value = promote(left_value, address.type, left_type);
            left_value = promote(left_value, left_type, operation_type);
            auto* operation = builder_.create(opcode, operation_type,
                                              {left_value, right.value}, "assign.op");
            converted = promote(operation, operation_type, address.type);
        } else {
            // Keep the pre-existing conversion path for any other non-integral
            // compound operand; integral fields and operands use the promoted
            // operation above.
            converted = promote(right.value, right.type, address.type);
        }
        auto* result = write_bitfield(address, converted);
        if (!result) {
            return {};
        }
        return {result, address.type};
    }
    if (address.type && address.type->kind == ir::TypeKind::Pointer &&
        (expression.text == "+=" || expression.text == "-=")) {
        auto* left = builder_.create_load(address.type, address.value, false, 0, "assign.old");
        auto* index = promote(right.value, right.type, int_type());
        if (expression.text == "-=") {
            auto* zero = module_->constant_int(int_type(), 0);
            index = builder_.create_sub(zero, index, "neg");
        }
        auto* updated = builder_.create_gep(address.type->element, left, {index}, false,
                                            "ptradd");
        updated->type = address.type;
        builder_.create_store(updated, address.value);
        return {updated, address.type};
    }
    if (address.type && (ir::is_integer(address.type) ||
                          ir::is_float(address.type)) &&
        right.value && right.type &&
        right.type->kind == ir::TypeKind::Struct &&
        expression.children[1]->kind ==
            frontend::AstKind::CallExpression) {
        auto* storage = builder_.create_alloca(right.type, 0,
                                                   "assign.temp");
        builder_.create_store(right.value, storage);
        const auto record = ir_records_.find(right.type);
        if (record != ir_records_.end() && record->second) {
            if (auto* method =
                    find_conversion_method(record->second->tag, address.type)) {
                auto* self = storage;
                if (self->type != method->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast,
                        method->type->parameters[0], {self},
                        "assign.this");
                }
                auto* call = create_call_instruction(
                    method, {self}, method->type->return_type,
                    "assign.conversion");
                right.value = call;
                right.type = method->type->return_type;
            }
        }
    }
    ir::Value* value = nullptr;
    if (expression.text != "=" && address.type && ir::is_integer(address.type) &&
        right.value && right.type && ir::is_integer(right.type)) {
        // C 6.5.16.2: a compound assignment applies the operator to the left
        // and right operands as if written `E1 = E1 op E2`; integer promotions
        // and the usual arithmetic conversions therefore happen before the
        // operation, and the result is converted back to E1's type. Shifts
        // promote the left operand and use its type for the operation. Without
        // this a sub-word operation ran in its storage width, so a signed
        // character shifted or divided as the unsigned word representation.
        const auto left_type = integer_promoted_type(address.type);
        const auto right_type = promoted_operand_type(right);
        const bool shift = expression.text == "<<=" || expression.text == ">>=";
        const auto operation_type =
            shift ? left_type : common_integer_type(left_type, right_type);
        ir::Value* left = builder_.create_load(address.type, address.value, false, 0,
                                               "assign.old");
        left = promote(left, address.type, operation_type);
        auto* operand = promote(right.value, right.type, operation_type);
        auto* operation = builder_.create(
            integer_compound_opcode(expression.text, operation_type),
            operation_type, {left, operand}, "assign.op");
        value = promote(operation, operation_type, address.type);
    } else if (expression.text != "=" && address.type && right.value &&
               right.type &&
               (expression.text == "+=" || expression.text == "-=" ||
                expression.text == "*=" || expression.text == "/=") &&
               ((ir::is_integer(address.type) && ir::is_float(right.type)) ||
                (ir::is_float(address.type) &&
                 (ir::is_float(right.type) || ir::is_integer(right.type))))) {
        // A floating operand makes the usual arithmetic conversions choose a
        // floating type: promote the integer side to it, run the operation
        // there, and convert the result back to the left operand's type. This
        // is what makes `int x = 3; x /= 1.5` compute 3 / 1.5 rather than
        // 3 / (int)1.5, and `float f += double` operate in double.
        ir::TypePtr operation_type = address.type;
        if (ir::is_integer(address.type)) {
            operation_type = right.type;
        } else if (ir::is_float(right.type) &&
                   right.type->bits > address.type->bits) {
            operation_type = right.type;
        }
        ir::Opcode opcode = ir::Opcode::FAdd;
        if (expression.text == "-=") {
            opcode = ir::Opcode::FSub;
        } else if (expression.text == "*=") {
            opcode = ir::Opcode::FMul;
        } else if (expression.text == "/=") {
            opcode = ir::Opcode::FDiv;
        }
        ir::Value* left = builder_.create_load(address.type, address.value,
                                               address.is_volatile, 0,
                                               "assign.old");
        if (ir::is_integer(address.type)) {
            // Integer promotion precedes the conversion to the floating type,
            // so a negative signed char/short is converted by value (-5 to
            // -5.0), not zero-extended through a sub-word-to-float conversion.
            const auto left_integer_type =
                integer_promoted_type(address.type);
            left = promote(left, address.type, left_integer_type);
            left = promote(left, left_integer_type, operation_type);
        } else {
            left = promote(left, address.type, operation_type);
        }
        ir::Value* operand = nullptr;
        if (ir::is_integer(right.type)) {
            const auto right_integer_type = promoted_operand_type(right);
            auto* promoted_right =
                promote(right.value, right.type, right_integer_type);
            operand = promote(promoted_right, right_integer_type,
                              operation_type);
        } else {
            operand = promote(right.value, right.type, operation_type);
        }
        auto* operation = builder_.create(opcode, operation_type,
                                          {left, operand}, "assign.op");
        value = promote(operation, operation_type, address.type);
    } else {
        value = promote(right.value, right.type, address.type);
        if (expression.text != "=") {
            auto* left = builder_.create_load(address.type, address.value, false, 0,
                                              "assign.old");
            ir::Opcode opcode = ir::Opcode::Add;
            if (expression.text == "-=") {
                opcode = ir::Opcode::Sub;
            } else if (expression.text == "*=") {
                opcode = ir::Opcode::Mul;
            } else if (expression.text == "/=") {
                opcode = ir::Opcode::SDiv;
            } else if (expression.text == "%=") {
                opcode = ir::Opcode::SRem;
            } else if (expression.text == "<<=") {
                opcode = ir::Opcode::Shl;
            } else if (expression.text == ">>=") {
                opcode = ir::Opcode::AShr;
            } else if (expression.text == "&=") {
                opcode = ir::Opcode::And;
            } else if (expression.text == "|=") {
                opcode = ir::Opcode::Or;
            } else if (expression.text == "^=") {
                opcode = ir::Opcode::Xor;
            }
            if (ir::is_float(address.type)) {
                if (expression.text == "+=") {
                    opcode = ir::Opcode::FAdd;
                } else if (expression.text == "-=") {
                    opcode = ir::Opcode::FSub;
                } else if (expression.text == "*=") {
                    opcode = ir::Opcode::FMul;
                } else if (expression.text == "/=") {
                    opcode = ir::Opcode::FDiv;
                }
            }
            value = builder_.create(opcode, address.type, {left, value}, "assign.op");
        }
    }
    builder_.create_store(value, address.value, address.is_volatile);
    return {value, address.type};
}

CIRGen::Expression CIRGen::emit_matrix_intrinsic(const frontend::AstNode& expression,
                                                 const ir::Function& callee,
                                                 ir::Intrinsic intrinsic) {
    if (!profile_.has_matrix) {
        error(expression.location, "matrix intrinsics are not supported for target '" +
                                       std::string(profile_.name) + "'");
        return {};
    }
    if (expression.children.size() < 2 || !expression.children[1]) {
        return {};
    }
    std::vector<ir::Value*> arguments;
    for (const auto& node : expression.children[1]->children) {
        if (!node) {
            continue;
        }
        auto argument = emit_lvalue(*node);
        if (!argument.value) {
            error(node->location, "matrix intrinsic argument is not an lvalue");
            return {};
        }
        arguments.push_back(argument.value);
    }
    const auto result_type = callee.type ? callee.type->return_type : nullptr;
    auto* call = builder_.create_intrinsic(intrinsic, result_type, std::move(arguments),
                                           "intrinsic");
    return {call, result_type};
}

bool CIRGen::is_atomic_ir_type(ir::TypePtr type) const {
    if (!type) {
        return false;
    }
    if (type->kind == ir::TypeKind::Pointer) {
        return true;
    }
    if (type->kind == ir::TypeKind::Integer) {
        return type->bits == 1 || type->bits == 8 || type->bits == 16 ||
               type->bits == 32 || type->bits == 64;
    }
    return type->kind == ir::TypeKind::Float &&
           (type->bits == 32 || type->bits == 64);
}

bool CIRGen::atomic_uses_lock(ir::TypePtr type) const {
    return type &&
           ((type->kind == ir::TypeKind::Integer && type->bits == 64) ||
            (type->kind == ir::TypeKind::Float && type->bits == 64));
}

bool CIRGen::is_float_atomic_ir_type(ir::TypePtr type) const {
    return type && type->kind == ir::TypeKind::Float;
}

bool CIRGen::is_aggregate_atomic_ir_type(ir::TypePtr type) const {
    return type && (type->kind == ir::TypeKind::Struct ||
                    type->kind == ir::TypeKind::Union);
}

ir::Value* CIRGen::emit_atomic_byte_call(std::string_view helper,
                                         const std::vector<ir::Value*>& pointers,
                                         std::uint64_t size, ir::TypePtr result,
                                         std::string_view name) {
    const auto byte_type = module_->types().int_type(8, false);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    std::vector<ir::TypePtr> parameters(pointers.size(), byte_pointer);
    parameters.push_back(module_->types().int_type(32));
    auto* function = ensure_runtime_function(helper, result, parameters);
    std::vector<ir::Value*> arguments;
    arguments.reserve(pointers.size() + 1);
    for (auto* pointer : pointers) {
        if (!pointer) {
            return nullptr;
        }
        arguments.push_back(
            pointer->type && ir::same_type(pointer->type, byte_pointer)
                ? pointer
                : builder_.create(ir::Opcode::BitCast, byte_pointer, {pointer},
                                  std::string(name) + ".bytes"));
    }
    arguments.push_back(module_->constant_int(
        module_->types().int_type(32), static_cast<std::int64_t>(size)));
    return create_call_instruction(function, std::move(arguments), result,
                                   std::string(name) + ".call");
}

ir::Value* CIRGen::atomic_value_address(ir::Value* value, ir::TypePtr type,
                                        std::string_view name) {
    if (!value || !type) {
        return nullptr;
    }
    // A record value is its address in some lowering paths (a reference
    // result, an aggregate argument object); otherwise store the value into a
    // frame slot and copy from there.
    if (value->type && value->type->kind == ir::TypeKind::Pointer &&
        value->type->element && ir::same_type(value->type->element, type)) {
        return value;
    }
    auto* storage = builder_.create_alloca(type, 0, std::string(name) + ".slot");
    builder_.create_store(value, storage);
    return storage;
}

void CIRGen::mark_atomic_type_bits(const frontend::TypePtr& type,
                                   std::uint64_t bit_offset,
                                   std::vector<std::uint8_t>& mask) const {
    if (!type) {
        return;
    }
    if (type->kind == frontend::TypeKind::Record) {
        if (type->record) {
            mark_atomic_record_bits(*type->record, bit_offset,
                                    sema_.size_of_type(type) * 8, mask);
        } else {
            mark_atomic_bits(mask, bit_offset, sema_.size_of_type(type) * 8);
        }
        return;
    }
    if (type->kind == frontend::TypeKind::Array && type->element) {
        const auto element_bits = sema_.size_of_type(type->element) * 8;
        const auto count = type->array_has_count ? type->array_count : 0;
        for (std::uint64_t index = 0; index < count; ++index) {
            mark_atomic_type_bits(type->element,
                                  bit_offset + index * element_bits, mask);
        }
        return;
    }
    if (type->kind == frontend::TypeKind::Function) {
        return;
    }
    mark_atomic_bits(mask, bit_offset, sema_.size_of_type(type) * 8);
}

void CIRGen::mark_atomic_record_bits(const frontend::RecordInfo& record,
                                     std::uint64_t bit_offset,
                                     std::uint64_t object_bits,
                                     std::vector<std::uint8_t>& mask) const {
    if (object_bits == 0) {
        return;
    }
    if (record.is_union) {
        // A union has no active-member tag, so all bytes any member can occupy
        // are value bytes: compare them conservatively up to the widest member.
        // Trailing alignment padding beyond that member is padding. A union
        // with a base, a vtable or a bit-field member is compared whole.
        bool whole_image = record.base || record.polymorphic;
        for (const auto& member : record.members) {
            if (member.type && member.bit_field) {
                whole_image = true;
            }
        }
        if (whole_image) {
            mark_atomic_bits(mask, bit_offset, object_bits);
            return;
        }
        std::uint64_t span_bits = 0;
        for (const auto& member : record.members) {
            if (member.type) {
                span_bits = std::max(span_bits, sema_.size_of_type(member.type) * 8);
            }
        }
        mark_atomic_bits(mask, bit_offset, span_bits);
        return;
    }
    // A struct or class: the vptr (when it is not inherited from a base), the
    // base subobject's value bits, then each member at Sema's byte offset. A
    // bit-field contributes exactly its width; another record or array recurses
    // into its own value bits, so nested padding is padding too.
    if (record.base) {
        mark_atomic_type_bits(record.base, bit_offset, mask);
    } else if (record.polymorphic) {
        mark_atomic_bits(mask, bit_offset,
                         static_cast<std::uint64_t>(profile_.pointer_bits));
    }
    const auto offsets = sema_.record_member_offsets(record);
    for (std::size_t index = 0; index < record.members.size(); ++index) {
        const auto& member = record.members[index];
        if (!member.type) {
            continue;
        }
        const auto member_bit = bit_offset + offsets[index] * 8;
        if (member.bit_field) {
            if (member.bit_width == 0) {
                continue;
            }
            std::uint64_t within_unit = 0;
            for (std::size_t previous = 0; previous < index; ++previous) {
                const auto& earlier = record.members[previous];
                if (earlier.bit_field && earlier.bit_width > 0 &&
                    offsets[previous] == offsets[index]) {
                    within_unit += earlier.bit_width;
                }
            }
            mark_atomic_bits(mask, member_bit + within_unit, member.bit_width);
        } else {
            mark_atomic_type_bits(member.type, member_bit, mask);
        }
    }
}

ir::GlobalVariable* CIRGen::atomic_compare_mask(ir::TypePtr type) {
    const auto size = ir_size_of(type);
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(size), 0);
    const auto found = ir_records_.find(type);
    if (found != ir_records_.end() && found->second) {
        mark_atomic_record_bits(*found->second, 0, size * 8, mask);
    } else {
        std::fill(mask.begin(), mask.end(), static_cast<std::uint8_t>(0xFF));
    }
    std::string key;
    key.reserve(mask.size());
    for (const auto byte : mask) {
        key.push_back(static_cast<char>(byte));
    }
    if (const auto cached = atomic_compare_masks_.find(key);
        cached != atomic_compare_masks_.end()) {
        return cached->second;
    }
    const auto mask_type = module_->types().array_type(
        module_->types().int_type(8, false),
        std::max<std::size_t>(1, mask.size()));
    // Build the copy at its final size; a copy followed by a conditional
    // push_back trips GCC 15's -O3 -Wfree-nonheap-object false positive.
    std::vector<std::uint8_t> initializer(
        std::max<std::size_t>(1, mask.size()), 0);
    std::copy(mask.begin(), mask.end(), initializer.begin());
    auto* global = module_->add_global(
        ".atomic.mask." + std::to_string(atomic_mask_counter_++), mask_type, true, 1);
    global->initializer = module_->constant_data_array(mask_type, std::move(initializer));
    atomic_compare_masks_.emplace(std::move(key), global);
    return global;
}

ir::Value* CIRGen::atomic_float_bits(ir::Value* value, ir::TypePtr bits_type,
                                     std::string_view name) {
    if (!value || !bits_type || !value->type) {
        return nullptr;
    }
    // Always round-trip through a frame slot. A constant float (or a load later
    // folded to one) cannot be the operand of a float-to-integer BitCast: the
    // KR32 backend's load_low_word materialises ConstantFloat as zero for that
    // integer cast. Storing the float and loading the same bytes as its integer
    // type is exact and works for constants and folded loads alike.
    auto* storage = builder_.create_alloca(value->type, 0, std::string(name) + ".slot");
    builder_.create_store(value, storage);
    auto* address = builder_.create(
        ir::Opcode::BitCast, module_->types().pointer_type(bits_type), {storage},
        std::string(name) + ".addr");
    return builder_.create_load(bits_type, address, false, 0,
                                std::string(name) + ".value");
}

CIRGen::Expression CIRGen::emit_atomic_load(const Expression& address,
                                            const frontend::SourceLocation& location) {
    if (!address.value || !address.type) {
        return {};
    }
    if (!is_atomic_ir_type(address.type) &&
        !is_aggregate_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, a pointer, or a trivially "
                        "copyable struct or union");
        return {};
    }
    if (is_aggregate_atomic_ir_type(address.type)) {
        // Copy the object's bytes under the runtime hash lock into a value
        // image, then read the record value from that image.
        auto* storage = builder_.create_alloca(address.type, 0,
                                               "atomic.aggregate");
        if (!emit_atomic_byte_call("__krc_atomic_load_bytes",
                                   {address.value, storage},
                                   ir_size_of(address.type),
                                   module_->types().void_type(),
                                   "atomic.aggregate")) {
            return {};
        }
        auto* value = builder_.create_load(address.type, storage, false, 0,
                                           "atomic.aggregate.value");
        return {value, address.type};
    }
    if (address.type->kind == ir::TypeKind::Float && address.type->bits == 32) {
        // A 4-byte float is loaded atomically as its i32 bit pattern, keeping
        // the lock-free LL/SC path and the size-based lock-free predicate true.
        auto* bits_type = module_->types().int_type(32);
        auto* bits_address = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(bits_type),
            {address.value}, "atomic.f32.addr");
        auto* bits = builder_.create_intrinsic(ir::Intrinsic::AtomicLoad, bits_type,
                                               {bits_address}, "atomic.load");
        auto* value = builder_.create(ir::Opcode::BitCast, address.type, {bits},
                                      "atomic.f32");
        return {value, address.type};
    }
    if (atomic_uses_lock(address.type)) {
        // 8-byte integers and doubles have no KR32 word LL/SC; bracket an
        // ordinary load with the shared runtime hash lock.
        builder_.create_intrinsic(ir::Intrinsic::AtomicLock, module_->types().void_type(),
                                  {address.value}, "atomic.lock");
        auto* load = builder_.create_load(address.type, address.value, false, 0,
                                          "atomic.load");
        builder_.create_intrinsic(ir::Intrinsic::AtomicUnlock, module_->types().void_type(),
                                  {address.value}, "atomic.unlock");
        return {load, address.type};
    }
    auto* load = builder_.create_intrinsic(ir::Intrinsic::AtomicLoad, address.type,
                                           {address.value}, "atomic.load");
    return {load, address.type};
}

CIRGen::Expression CIRGen::emit_atomic_store(const Expression& address, ir::Value* value,
                                             ir::TypePtr value_type,
                                             const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !value) {
        return {};
    }
    if (!is_atomic_ir_type(address.type) &&
        !is_aggregate_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, a pointer, or a trivially "
                        "copyable struct or union");
        return {};
    }
    auto* converted = promote(value, value_type, address.type);
    if (!converted) {
        return {};
    }
    if (is_aggregate_atomic_ir_type(address.type)) {
        auto* source = atomic_value_address(converted, address.type,
                                            "atomic.aggregate.store");
        if (!source) {
            return {};
        }
        if (!emit_atomic_byte_call("__krc_atomic_store_bytes",
                                   {address.value, source},
                                   ir_size_of(address.type),
                                   module_->types().void_type(),
                                   "atomic.aggregate")) {
            return {};
        }
        return {converted, address.type};
    }
    if (address.type->kind == ir::TypeKind::Float && address.type->bits == 32) {
        auto* bits_type = module_->types().int_type(32);
        auto* bits_address = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(bits_type),
            {address.value}, "atomic.f32.addr");
        auto* bits = atomic_float_bits(converted, bits_type, "atomic.f32.bits");
        if (!bits) {
            return {};
        }
        builder_.create_intrinsic(ir::Intrinsic::AtomicStore, module_->types().void_type(),
                                  {bits_address, bits}, "atomic.store");
        return {converted, address.type};
    }
    if (atomic_uses_lock(address.type)) {
        builder_.create_intrinsic(ir::Intrinsic::AtomicLock, module_->types().void_type(),
                                  {address.value}, "atomic.lock");
        builder_.create_store(converted, address.value, false, 0);
        builder_.create_intrinsic(ir::Intrinsic::AtomicUnlock, module_->types().void_type(),
                                  {address.value}, "atomic.unlock");
        return {converted, address.type};
    }
    builder_.create_intrinsic(ir::Intrinsic::AtomicStore, module_->types().void_type(),
                              {address.value, converted}, "atomic.store");
    return {converted, address.type};
}

ir::Value* CIRGen::emit_atomic_fetch(ir::Intrinsic intrinsic, const Expression& address,
                                     ir::Value* value, ir::TypePtr value_type,
                                     const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !value) {
        return nullptr;
    }
    if (!is_atomic_ir_type(address.type) &&
        !is_aggregate_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, a pointer, or a trivially "
                        "copyable struct or union");
        return nullptr;
    }
    if (is_aggregate_atomic_ir_type(address.type)) {
        if (intrinsic != ir::Intrinsic::AtomicExchange) {
            error(location, "an aggregate atomic supports load, store, exchange "
                            "and compare-exchange only");
            return nullptr;
        }
        auto* operand = promote(value, value_type, address.type);
        if (!operand) {
            return nullptr;
        }
        auto* image = builder_.create_alloca(address.type, 0,
                                             "atomic.aggregate.exchange");
        if (operand->type && operand->type->kind == ir::TypeKind::Pointer &&
            operand->type->element &&
            ir::same_type(operand->type->element, address.type)) {
            emit_copy(image, operand, address.type);
        } else {
            builder_.create_store(operand, image);
        }
        // The helper swaps the object with the image: the image ends up
        // holding the old value the exchange returns.
        if (!emit_atomic_byte_call("__krc_atomic_exchange_bytes",
                                   {address.value, image},
                                   ir_size_of(address.type),
                                   module_->types().void_type(),
                                   "atomic.aggregate")) {
            return nullptr;
        }
        return builder_.create_load(address.type, image, false, 0,
                                    "atomic.aggregate.exchange.value");
    }
    if (atomic_uses_lock(address.type) || is_float_atomic_ir_type(address.type)) {
        if (intrinsic == ir::Intrinsic::AtomicExchange) {
            return emit_atomic_rmw_value(address, {}, value, value_type, false, true,
                                         location);
        }
        std::string_view operation;
        switch (intrinsic) {
        case ir::Intrinsic::AtomicFetchAdd:
            operation = "+";
            break;
        case ir::Intrinsic::AtomicFetchSub:
            operation = "-";
            break;
        case ir::Intrinsic::AtomicFetchAnd:
            operation = "&";
            break;
        case ir::Intrinsic::AtomicFetchOr:
            operation = "|";
            break;
        case ir::Intrinsic::AtomicFetchXor:
            operation = "^";
            break;
        default:
            error(location, "unsupported wide atomic fetch operation");
            return nullptr;
        }
        return emit_atomic_rmw_value(address, operation, value, value_type, false, false,
                                     location);
    }
    ir::Value* operand = nullptr;
    // Pointer arithmetic on an atomic pointer object is scaled by the size of
    // the pointee, matching C's `p += n` / `p -= n` semantics. Pass a
    // pointer-typed offset to the word-add primitive; the backend adds or
    // subtracts the raw address bits, which is the scaled byte offset.
    if (address.type->kind == ir::TypeKind::Pointer &&
        (intrinsic == ir::Intrinsic::AtomicFetchAdd ||
         intrinsic == ir::Intrinsic::AtomicFetchSub) &&
        value_type && ir::is_integer(value_type)) {
        auto* delta = promote(value, value_type, int_type());
        if (!delta) {
            return nullptr;
        }
        operand = builder_.create_gep(address.type->element,
                                      module_->constant_null(address.type), {delta}, false,
                                      "atomic.offset");
        operand->type = address.type;
    } else {
        operand = promote(value, value_type, address.type);
    }
    if (!operand) {
        return nullptr;
    }
    return builder_.create_intrinsic(intrinsic, address.type,
                                     {address.value, operand}, "atomic.fetch");
}

ir::Value* CIRGen::emit_atomic_binary(ir::Value* left, ir::Value* right, ir::TypePtr type,
                                      std::string_view operation,
                                      const frontend::SourceLocation& location) {
    if (!left || !right || !type) {
        return nullptr;
    }
    if (type->kind == ir::TypeKind::Float) {
        ir::Opcode opcode = ir::Opcode::FAdd;
        if (operation == "+") {
            opcode = ir::Opcode::FAdd;
        } else if (operation == "-") {
            opcode = ir::Opcode::FSub;
        } else if (operation == "*") {
            opcode = ir::Opcode::FMul;
        } else if (operation == "/") {
            opcode = ir::Opcode::FDiv;
        } else {
            error(location, "atomic floating-point operation '" +
                                std::string(operation) + "' is not supported");
            return nullptr;
        }
        return builder_.create(opcode, type, {left, right}, "atomic.fp.op");
    }
    if (type->kind == ir::TypeKind::Pointer) {
        // Pointer bitwise operations are raw 32-bit word operations on the
        // address; nand (and the bitwise fetch builtins) are lowered that way so
        // a generic template body remains valid for a pointer instantiation.
        auto* left_bits = builder_.create(ir::Opcode::PtrToInt, int_type(), {left},
                                          "atomic.ptr.left");
        ir::Value* right_bits = nullptr;
        if (right->type && right->type->kind == ir::TypeKind::Pointer) {
            right_bits = builder_.create(ir::Opcode::PtrToInt, int_type(), {right},
                                         "atomic.ptr.right");
        } else {
            right_bits = promote(right, right->type, int_type());
        }
        if (!right_bits) {
            return nullptr;
        }
        ir::Value* combined = nullptr;
        if (operation == "nand") {
            auto* anded = builder_.create(ir::Opcode::And, int_type(),
                                          {left_bits, right_bits}, "atomic.nand.and");
            combined = builder_.create(ir::Opcode::Xor, int_type(),
                                       {anded, module_->constant_int(int_type(), -1)},
                                       "atomic.nand");
        } else {
            ir::Opcode opcode = ir::Opcode::Add;
            if (operation == "+") {
                opcode = ir::Opcode::Add;
            } else if (operation == "-") {
                opcode = ir::Opcode::Sub;
            } else if (operation == "&") {
                opcode = ir::Opcode::And;
            } else if (operation == "|") {
                opcode = ir::Opcode::Or;
            } else if (operation == "^") {
                opcode = ir::Opcode::Xor;
            } else {
                error(location, "atomic pointer operation '" + std::string(operation) +
                                    "' is not supported");
                return nullptr;
            }
            combined = builder_.create(opcode, int_type(), {left_bits, right_bits},
                                       "atomic.ptr.op");
        }
        return builder_.create(ir::Opcode::IntToPtr, type, {combined}, "atomic.ptr.new");
    }
    if (operation == "nand") {
        auto* anded = builder_.create(ir::Opcode::And, type, {left, right},
                                      "atomic.nand.and");
        return builder_.create(ir::Opcode::Xor, type,
                               {anded, module_->constant_int(type, -1)}, "atomic.nand");
    }
    ir::Opcode opcode = ir::Opcode::Add;
    if (operation == "+") {
        opcode = ir::Opcode::Add;
    } else if (operation == "-") {
        opcode = ir::Opcode::Sub;
    } else if (operation == "*") {
        opcode = ir::Opcode::Mul;
    } else if (operation == "/") {
        opcode = type->is_signed ? ir::Opcode::SDiv : ir::Opcode::UDiv;
    } else if (operation == "%") {
        opcode = type->is_signed ? ir::Opcode::SRem : ir::Opcode::URem;
    } else if (operation == "<<") {
        opcode = ir::Opcode::Shl;
    } else if (operation == ">>") {
        opcode = type->is_signed ? ir::Opcode::AShr : ir::Opcode::LShr;
    } else if (operation == "&") {
        opcode = ir::Opcode::And;
    } else if (operation == "|") {
        opcode = ir::Opcode::Or;
    } else if (operation == "^") {
        opcode = ir::Opcode::Xor;
    } else {
        error(location, "atomic operation '" + std::string(operation) +
                            "' is not supported");
        return nullptr;
    }
    return builder_.create(opcode, type, {left, right}, "atomic.op");
}

ir::Value* CIRGen::emit_atomic_rmw_value(const Expression& address,
                                         std::string_view operation, ir::Value* rhs,
                                         ir::TypePtr rhs_type, bool return_new,
                                         bool exchange,
                                         const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !rhs) {
        return nullptr;
    }
    if (!is_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, or a pointer");
        return nullptr;
    }
    const bool floating = is_float_atomic_ir_type(address.type);
    if (floating && !exchange && operation != "+" && operation != "-" &&
        operation != "*" && operation != "/") {
        error(location, "atomic floating-point operation '" + std::string(operation) +
                            "' is not supported");
        return nullptr;
    }
    auto* operand = promote(rhs, rhs_type, address.type);
    if (!operand) {
        return nullptr;
    }
    if (floating && address.type->bits == 32) {
        // 4-byte float stays on the lock-free path by retrying an i32 compare-
        // exchange over the float's bit pattern.
        auto* bits_type = module_->types().int_type(32);
        auto* bits_address = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(bits_type),
            {address.value}, "atomic.f32.addr");
        auto* expected = builder_.create_alloca(bits_type, 0, "atomic.f32.expected");
        auto* result = builder_.create_alloca(address.type, 0, "atomic.f32.result");
        auto* initial = builder_.create_intrinsic(ir::Intrinsic::AtomicLoad, bits_type,
                                                  {bits_address}, "atomic.f32.initial");
        builder_.create_store(initial, expected);
        auto* loop = current_function_->add_block("atomic.f32.cas.loop");
        auto* success = current_function_->add_block("atomic.f32.cas.success");
        auto* retry = current_function_->add_block("atomic.f32.cas.retry");
        auto* done = current_function_->add_block("atomic.f32.cas.done");
        emit_branch(loop);
        builder_.set_insert_point(loop);
        auto* old_bits = builder_.create_load(bits_type, expected, false, 0,
                                              "atomic.f32.old.bits");
        auto* old_value = builder_.create(ir::Opcode::BitCast, address.type, {old_bits},
                                          "atomic.f32.old");
        ir::Value* updated_value =
            exchange ? operand
                     : emit_atomic_binary(old_value, operand, address.type, operation,
                                          location);
        if (!updated_value) {
            return nullptr;
        }
        auto* updated_bits = atomic_float_bits(updated_value, bits_type,
                                               "atomic.f32.new.bits");
        if (!updated_bits) {
            return nullptr;
        }
        auto* ok = builder_.create_intrinsic(
            ir::Intrinsic::AtomicCompareExchange, int_type(),
            {bits_address, expected, updated_bits}, "atomic.f32.cas");
        auto* ok_bool = builder_.create_icmp(ir::ICmpPredicate::Ne, ok,
                                             module_->constant_int(int_type(), 0),
                                             "atomic.f32.cas.ok");
        emit_conditional_branch(ok_bool, success, retry);
        builder_.set_insert_point(success);
        builder_.create_store(exchange ? old_value
                                       : (return_new ? updated_value : old_value),
                              result);
        emit_branch(done);
        builder_.set_insert_point(retry);
        emit_branch(loop);
        builder_.set_insert_point(done);
        return builder_.create_load(address.type, result, false, 0,
                                    "atomic.f32.result.value");
    }

    builder_.create_intrinsic(ir::Intrinsic::AtomicLock, module_->types().void_type(),
                              {address.value}, "atomic.lock");
    auto* old = builder_.create_load(address.type, address.value, false, 0,
                                     "atomic.wide.old");
    ir::Value* updated =
        exchange ? operand
                 : emit_atomic_binary(old, operand, address.type, operation, location);
    if (!updated) {
        return nullptr;
    }
    builder_.create_store(updated, address.value, false, 0);
    builder_.create_intrinsic(ir::Intrinsic::AtomicUnlock, module_->types().void_type(),
                              {address.value}, "atomic.unlock");
    if (exchange) {
        return old;
    }
    return return_new ? updated : old;
}

CIRGen::Expression CIRGen::emit_atomic_compare_exchange_value(
    const Expression& address, ir::Value* expected, ir::Value* desired,
    ir::TypePtr desired_type, const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !expected || !desired) {
        return {};
    }
    if (!is_atomic_ir_type(address.type) &&
        !is_aggregate_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, a pointer, or a trivially "
                        "copyable struct or union");
        return {};
    }
    auto* converted = promote(desired, desired_type, address.type);
    if (!converted) {
        return {};
    }
    const auto bool_result = [&](ir::Value* result) -> Expression {
        auto* ok = builder_.create_icmp(ir::ICmpPredicate::Ne, result,
                                        module_->constant_int(int_type(), 0),
                                        "atomic.cas.ok");
        return {ok, module_->types().bool_type()};
    };
    if (is_aggregate_atomic_ir_type(address.type)) {
        // The helper compares the value bits under the lock (the mask clears
        // padding bits) and writes the observed image through `expected` on a
        // mismatch.
        auto* desired_image = atomic_value_address(
            converted, address.type, "atomic.aggregate.desired");
        if (!desired_image) {
            return {};
        }
        auto* compare_mask = atomic_compare_mask(address.type);
        if (!compare_mask) {
            return {};
        }
        auto* result = emit_atomic_byte_call(
            "__krc_atomic_compare_exchange_bytes",
            {address.value, expected, desired_image, compare_mask},
            ir_size_of(address.type), int_type(), "atomic.aggregate");
        if (!result) {
            return {};
        }
        return bool_result(result);
    }
    if (is_float_atomic_ir_type(address.type) && address.type->bits == 32) {
        auto* bits_type = module_->types().int_type(32);
        auto* bits_address = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(bits_type),
            {address.value}, "atomic.f32.addr");
        auto* bits_expected = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(bits_type), {expected},
            "atomic.f32.expected.addr");
        auto* bits_desired = atomic_float_bits(converted, bits_type,
                                               "atomic.f32.desired.bits");
        if (!bits_desired) {
            return {};
        }
        auto* result = builder_.create_intrinsic(
            ir::Intrinsic::AtomicCompareExchange, int_type(),
            {bits_address, bits_expected, bits_desired}, "atomic.cas");
        return bool_result(result);
    }
    if (atomic_uses_lock(address.type)) {
        builder_.create_intrinsic(ir::Intrinsic::AtomicLock, module_->types().void_type(),
                                  {address.value}, "atomic.lock");
        auto* old = builder_.create_load(address.type, address.value, false, 0,
                                         "atomic.wide.old");
        auto* expected_value = builder_.create_load(address.type, expected, false, 0,
                                                    "atomic.expected.value");
        ir::Value* equal = nullptr;
        if (is_float_atomic_ir_type(address.type)) {
            auto* bits_type = module_->types().int_type(64);
            auto* old_bits = atomic_float_bits(old, bits_type, "atomic.f64.old.bits");
            auto* expected_bits = atomic_float_bits(expected_value, bits_type,
                                                    "atomic.f64.expected.bits");
            if (!old_bits || !expected_bits) {
                return {};
            }
            equal = builder_.create_icmp(ir::ICmpPredicate::Eq, old_bits, expected_bits,
                                         "atomic.f64.equal");
        } else {
            equal = builder_.create_icmp(ir::ICmpPredicate::Eq, old, expected_value,
                                         "atomic.wide.equal");
        }
        auto* equal_block = current_function_->add_block("atomic.wide.cas.equal");
        auto* different_block = current_function_->add_block("atomic.wide.cas.different");
        auto* done = current_function_->add_block("atomic.wide.cas.done");
        auto* result_slot = builder_.create_alloca(int_type(), 0,
                                                   "atomic.wide.cas.result");
        emit_conditional_branch(equal, equal_block, different_block);
        builder_.set_insert_point(equal_block);
        builder_.create_store(converted, address.value, false, 0);
        builder_.create_store(module_->constant_int(int_type(), 1), result_slot);
        emit_branch(done);
        builder_.set_insert_point(different_block);
        builder_.create_store(old, expected, false, 0);
        builder_.create_store(module_->constant_int(int_type(), 0), result_slot);
        emit_branch(done);
        builder_.set_insert_point(done);
        auto* result = builder_.create_load(int_type(), result_slot, false, 0,
                                            "atomic.wide.cas.value");
        builder_.create_intrinsic(ir::Intrinsic::AtomicUnlock, module_->types().void_type(),
                                  {address.value}, "atomic.unlock");
        return bool_result(result);
    }
    auto* result = builder_.create_intrinsic(
        ir::Intrinsic::AtomicCompareExchange, int_type(),
        {address.value, expected, converted}, "atomic.cas");
    return bool_result(result);
}

ir::Value* CIRGen::emit_atomic_cas_update(const Expression& address,
                                          std::string_view operation, ir::Value* rhs,
                                          ir::TypePtr rhs_type, bool return_new,
                                          const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !rhs) {
        return nullptr;
    }
    if (!is_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2- or 4-byte integer or pointer type");
        return nullptr;
    }
    auto* operand = promote(rhs, rhs_type, address.type);
    if (!operand) {
        return nullptr;
    }
    auto* expected = builder_.create_alloca(address.type, 0, "atomic.expected");
    auto* result = builder_.create_alloca(address.type, 0, "atomic.result");
    auto* initial = builder_.create_intrinsic(ir::Intrinsic::AtomicLoad, address.type,
                                              {address.value}, "atomic.initial");
    builder_.create_store(initial, expected);
    auto* loop = current_function_->add_block("atomic.cas.loop");
    auto* success = current_function_->add_block("atomic.cas.success");
    auto* retry = current_function_->add_block("atomic.cas.retry");
    auto* done = current_function_->add_block("atomic.cas.done");
    emit_branch(loop);
    builder_.set_insert_point(loop);
    auto* old = builder_.create_load(address.type, expected, false, 0, "atomic.old");
    auto* updated = emit_atomic_binary(old, operand, address.type, operation, location);
    if (!updated) {
        return nullptr;
    }
    auto* ok = builder_.create_intrinsic(
        ir::Intrinsic::AtomicCompareExchange, int_type(),
        {address.value, expected, updated}, "atomic.cas");
    auto* ok_bool = builder_.create_icmp(ir::ICmpPredicate::Ne, ok,
                                         module_->constant_int(int_type(), 0),
                                         "atomic.cas.ok");
    emit_conditional_branch(ok_bool, success, retry);
    builder_.set_insert_point(success);
    builder_.create_store(return_new ? updated : old, result);
    emit_branch(done);
    builder_.set_insert_point(retry);
    emit_branch(loop);
    builder_.set_insert_point(done);
    return builder_.create_load(address.type, result, false, 0, "atomic.result.value");
}

ir::Value* CIRGen::emit_atomic_update(const Expression& address,
                                      std::string_view operation, ir::Value* rhs,
                                      ir::TypePtr rhs_type, bool return_new,
                                      const frontend::SourceLocation& location) {
    if (!address.value || !address.type || !rhs) {
        return nullptr;
    }
    if (!is_atomic_ir_type(address.type)) {
        error(location, "atomic access requires a 1-, 2-, 4- or 8-byte integer, a "
                        "4- or 8-byte floating type, or a pointer");
        return nullptr;
    }
    std::string_view base;
    if (operation == "+=") {
        base = "+";
    } else if (operation == "-=") {
        base = "-";
    } else if (operation == "*=") {
        base = "*";
    } else if (operation == "/=") {
        base = "/";
    } else if (operation == "%=") {
        base = "%";
    } else if (operation == "<<=") {
        base = "<<";
    } else if (operation == ">>=") {
        base = ">>";
    } else if (operation == "&=") {
        base = "&";
    } else if (operation == "|=") {
        base = "|";
    } else if (operation == "^=") {
        base = "^";
    } else {
        error(location, "atomic operator '" + std::string(operation) +
                            "' is not supported");
        return nullptr;
    }
    if (atomic_uses_lock(address.type) || is_float_atomic_ir_type(address.type)) {
        if (is_float_atomic_ir_type(address.type) && base != "+" && base != "-" &&
            base != "*" && base != "/") {
            error(location, "an atomic floating-point object only supports +=, -=, "
                            "*=, /=, ++ and --");
            return nullptr;
        }
        return emit_atomic_rmw_value(address, base, rhs, rhs_type, return_new, false,
                                     location);
    }
    if (address.type->kind == ir::TypeKind::Pointer) {
        if (base != "+" && base != "-") {
            error(location, "an atomic pointer only supports += and -=");
            return nullptr;
        }
        if (!rhs_type || !ir::is_integer(rhs_type)) {
            error(location, "atomic pointer arithmetic requires an integer operand");
            return nullptr;
        }
        auto* delta = promote(rhs, rhs_type, int_type());
        if (!delta) {
            return nullptr;
        }
        const bool subtract = base == "-";
        auto* offset = builder_.create_gep(address.type->element,
                                           module_->constant_null(address.type), {delta},
                                           false, "atomic.offset");
        offset->type = address.type;
        auto* old = emit_atomic_fetch(
            subtract ? ir::Intrinsic::AtomicFetchSub : ir::Intrinsic::AtomicFetchAdd,
            address, offset, address.type, location);
        if (!old) {
            return nullptr;
        }
        if (!return_new) {
            return old;
        }
        auto* index = delta;
        if (subtract) {
            index = builder_.create_sub(module_->constant_int(int_type(), 0), delta,
                                        "atomic.neg");
        }
        auto* next = builder_.create_gep(address.type->element, old, {index}, false,
                                         "atomic.next");
        next->type = address.type;
        return next;
    }
    ir::Intrinsic intrinsic = ir::Intrinsic::None;
    if (base == "+") {
        intrinsic = ir::Intrinsic::AtomicFetchAdd;
    } else if (base == "-") {
        intrinsic = ir::Intrinsic::AtomicFetchSub;
    } else if (base == "&") {
        intrinsic = ir::Intrinsic::AtomicFetchAnd;
    } else if (base == "|") {
        intrinsic = ir::Intrinsic::AtomicFetchOr;
    } else if (base == "^") {
        intrinsic = ir::Intrinsic::AtomicFetchXor;
    }
    if (intrinsic != ir::Intrinsic::None) {
        auto* operand = promote(rhs, rhs_type, address.type);
        if (!operand) {
            return nullptr;
        }
        auto* old = emit_atomic_fetch(intrinsic, address, operand, address.type, location);
        if (!old) {
            return nullptr;
        }
        if (!return_new) {
            return old;
        }
        return emit_atomic_binary(old, operand, address.type, base, location);
    }
    return emit_atomic_cas_update(address, base, rhs, rhs_type, return_new, location);
}

CIRGen::Expression CIRGen::emit_atomic_builtin_call(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    const auto* callee = expression.children[0].get();
    if (!callee || callee->kind != frontend::AstKind::Identifier) {
        return {};
    }
    const auto& name = callee->text;
    const auto& arguments = expression.children[1]->children;
    const auto void_type = module_->types().void_type();
    const auto bool_type = module_->types().bool_type();

    const auto evaluate = [&](std::size_t index) -> Expression {
        if (index >= arguments.size() || !arguments[index]) {
            return {};
        }
        return emit_expression(*arguments[index]);
    };
    // Memory-order and weak arguments are evaluated for side effects and then
    // ignored: every IR atomic intrinsic is sequentially consistent, and weak
    // compare-exchange uses the same retrying LL/SC loop as the strong form.
    const auto discard = [&](std::size_t index) {
        return evaluate(index).value != nullptr;
    };
    const auto is_pointer = [](ir::TypePtr type) {
        return type && type->kind == ir::TypeKind::Pointer && type->element != nullptr;
    };
    const auto address_from = [&](const Expression& pointer) -> Expression {
        if (!is_pointer(pointer.type)) {
            return {};
        }
        Expression address;
        address.value = pointer.value;
        address.type = pointer.type->element;
        address.is_atomic = true;
        return address;
    };
    const auto bool_from_i32 = [&](ir::Value* value) -> Expression {
        if (!value) {
            return {};
        }
        // test_and_set reads a 1-byte flag, while compare_exchange returns i32;
        // compare against a zero of the value's own type so the icmp agrees.
        const auto compared_type = value->type ? value->type : int_type();
        auto* result = builder_.create_icmp(ir::ICmpPredicate::Ne, value,
                                            module_->constant_int(compared_type, 0),
                                            "atomic.bool");
        return {result, bool_type};
    };
    const auto load_plain = [&](const Expression& pointer) -> Expression {
        if (!is_pointer(pointer.type) || !pointer.value) {
            return {};
        }
        auto* loaded = builder_.create_load(pointer.type->element, pointer.value, false, 0,
                                            "atomic.plain");
        return {loaded, pointer.type->element};
    };
    const auto require_address = [&](const Expression& pointer) -> Expression {
        auto address = address_from(pointer);
        if (!address.value) {
            error(expression.location, "builtin '" + name + "' requires a pointer argument");
        }
        return address;
    };
    const auto store_plain = [&](const Expression& pointer, ir::Value* value) {
        if (!is_pointer(pointer.type) || !pointer.value || !value) {
            error(expression.location, "builtin '" + name + "' has an invalid result pointer");
            return false;
        }
        builder_.create_store(value, pointer.value, false, 0);
        return true;
    };
    const auto combine_bool = [&](std::vector<ir::Value*> conditions) -> Expression {
        if (conditions.empty()) {
            return {};
        }
        auto* result = conditions.front();
        for (std::size_t index = 1; index < conditions.size(); ++index) {
            result = builder_.create(ir::Opcode::Or, bool_type, {result, conditions[index]},
                                     "lockfree.any");
        }
        return {result, bool_type};
    };

    // GCC fetch family: __atomic_fetch_<op> returns the old value,
    // __atomic_<op>_fetch returns the new value.
    const auto is_fetch_op = [](std::string_view op) {
        return op == "add" || op == "sub" || op == "and" || op == "or" ||
               op == "xor" || op == "nand";
    };
    std::string_view fetch_op;
    bool old_style = false;
    if (name.rfind("__atomic_fetch_", 0) == 0) {
        fetch_op = std::string_view(name).substr(15);
        old_style = true;
    } else if (name.rfind("__atomic_", 0) == 0 && name.size() > 7 &&
               name.compare(name.size() - 6, 6, "_fetch") == 0) {
        fetch_op = std::string_view(name).substr(9, name.size() - 9 - 6);
    }
    if (!fetch_op.empty() && is_fetch_op(fetch_op)) {
        const auto pointer = evaluate(0);
        const auto value = evaluate(1);
        if (!discard(2)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !value.value) {
            return {};
        }
        const bool return_new = !old_style;
        if (atomic_uses_lock(address.type) || is_float_atomic_ir_type(address.type)) {
            std::string_view operation;
            if (fetch_op == "add") {
                operation = "+";
            } else if (fetch_op == "sub") {
                operation = "-";
            } else if (fetch_op == "and") {
                operation = "&";
            } else if (fetch_op == "or") {
                operation = "|";
            } else if (fetch_op == "xor") {
                operation = "^";
            } else {
                operation = "nand";
            }
            auto* updated = emit_atomic_rmw_value(
                address, operation, value.value, value.type, return_new, false,
                expression.location);
            if (!updated) {
                return {};
            }
            return {updated, address.type};
        }
        if (fetch_op == "nand") {
            auto* updated = emit_atomic_cas_update(address, "nand", value.value, value.type,
                                                   return_new, expression.location);
            if (!updated) {
                return {};
            }
            return {updated, address.type};
        }
        ir::Intrinsic intrinsic = ir::Intrinsic::AtomicFetchAdd;
        std::string_view base = "+";
        if (fetch_op == "add") {
            intrinsic = ir::Intrinsic::AtomicFetchAdd;
            base = "+";
        } else if (fetch_op == "sub") {
            intrinsic = ir::Intrinsic::AtomicFetchSub;
            base = "-";
        } else if (fetch_op == "and") {
            intrinsic = ir::Intrinsic::AtomicFetchAnd;
            base = "&";
        } else if (fetch_op == "or") {
            intrinsic = ir::Intrinsic::AtomicFetchOr;
            base = "|";
        } else {
            intrinsic = ir::Intrinsic::AtomicFetchXor;
            base = "^";
        }
        auto* old = emit_atomic_fetch(intrinsic, address, value.value, value.type,
                                      expression.location);
        if (!old) {
            return {};
        }
        if (!return_new) {
            return {old, address.type};
        }
        if (address.type->kind == ir::TypeKind::Pointer &&
            (fetch_op == "add" || fetch_op == "sub")) {
            if (value.type && ir::is_integer(value.type)) {
                auto* delta = promote(value.value, value.type, int_type());
                auto* index = delta;
                if (fetch_op == "sub") {
                    index = builder_.create_sub(module_->constant_int(int_type(), 0), delta,
                                                "atomic.neg");
                }
                auto* next = builder_.create_gep(address.type->element, old, {index}, false,
                                                 "atomic.next");
                next->type = address.type;
                return {next, address.type};
            }
            auto* operand = promote(value.value, value.type, address.type);
            auto* next = emit_atomic_binary(old, operand, address.type,
                                            fetch_op == "add" ? "+" : "-",
                                            expression.location);
            return {next, address.type};
        }
        auto* operand = promote(value.value, value.type, address.type);
        if (!operand) {
            return {};
        }
        auto* updated = emit_atomic_binary(old, operand, address.type, base,
                                           expression.location);
        if (!updated) {
            return {};
        }
        return {updated, address.type};
    }

    if (name == "__atomic_load_n") {
        const auto pointer = evaluate(0);
        if (!discard(1)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value) {
            return {};
        }
        return emit_atomic_load(address, expression.location);
    }
    if (name == "__atomic_store_n") {
        const auto pointer = evaluate(0);
        const auto value = evaluate(1);
        if (!discard(2)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !value.value) {
            return {};
        }
        if (!emit_atomic_store(address, value.value, value.type, expression.location).value) {
            return {};
        }
        return {nullptr, void_type};
    }
    if (name == "__atomic_exchange_n") {
        const auto pointer = evaluate(0);
        const auto value = evaluate(1);
        if (!discard(2)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !value.value) {
            return {};
        }
        auto* old = emit_atomic_fetch(ir::Intrinsic::AtomicExchange, address, value.value,
                                      value.type, expression.location);
        if (!old) {
            return {};
        }
        return {old, address.type};
    }
    if (name == "__atomic_compare_exchange_n") {
        const auto pointer = evaluate(0);
        const auto expected = evaluate(1);
        const auto desired = evaluate(2);
        if (!discard(3) || !discard(4) || !discard(5)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !expected.value || !is_pointer(expected.type) ||
            !desired.value) {
            error(expression.location, "builtin '" + name + "' has invalid arguments");
            return {};
        }
        auto result = emit_atomic_compare_exchange_value(
            address, expected.value, desired.value, desired.type, expression.location);
        if (!result.value) {
            return {};
        }
        return result;
    }
    if (name == "__atomic_load") {
        const auto pointer = evaluate(0);
        const auto destination = evaluate(1);
        if (!discard(2)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !destination.value) {
            return {};
        }
        auto loaded = emit_atomic_load(address, expression.location);
        if (!loaded.value || !store_plain(destination, loaded.value)) {
            return {};
        }
        return {nullptr, void_type};
    }
    if (name == "__atomic_store") {
        const auto pointer = evaluate(0);
        const auto source = evaluate(1);
        if (!discard(2)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value) {
            return {};
        }
        auto loaded = load_plain(source);
        if (!loaded.value ||
            !emit_atomic_store(address, loaded.value, loaded.type, expression.location).value) {
            return {};
        }
        return {nullptr, void_type};
    }
    if (name == "__atomic_exchange") {
        const auto pointer = evaluate(0);
        const auto source = evaluate(1);
        const auto destination = evaluate(2);
        if (!discard(3)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !destination.value) {
            return {};
        }
        auto loaded = load_plain(source);
        if (!loaded.value) {
            return {};
        }
        auto* old = emit_atomic_fetch(ir::Intrinsic::AtomicExchange, address, loaded.value,
                                      loaded.type, expression.location);
        if (!old || !store_plain(destination, old)) {
            return {};
        }
        return {nullptr, void_type};
    }
    if (name == "__atomic_compare_exchange") {
        const auto pointer = evaluate(0);
        const auto expected = evaluate(1);
        const auto desired_pointer = evaluate(2);
        if (!discard(3) || !discard(4) || !discard(5)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value || !expected.value || !is_pointer(expected.type)) {
            error(expression.location, "builtin '" + name + "' has invalid arguments");
            return {};
        }
        auto desired = load_plain(desired_pointer);
        if (!desired.value) {
            return {};
        }
        auto result = emit_atomic_compare_exchange_value(
            address, expected.value, desired.value, desired.type, expression.location);
        if (!result.value) {
            return {};
        }
        return result;
    }
    if (name == "__atomic_test_and_set") {
        const auto pointer = evaluate(0);
        if (!discard(1)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value) {
            return {};
        }
        auto* old = emit_atomic_fetch(ir::Intrinsic::AtomicExchange, address,
                                      module_->constant_int(address.type, 1), address.type,
                                      expression.location);
        return bool_from_i32(old);
    }
    if (name == "__atomic_clear") {
        const auto pointer = evaluate(0);
        if (!discard(1)) {
            return {};
        }
        auto address = require_address(pointer);
        if (!address.value) {
            return {};
        }
        if (!emit_atomic_store(address, module_->constant_int(address.type, 0), address.type,
                               expression.location)
                 .value) {
            return {};
        }
        return {nullptr, void_type};
    }
    if (name == "__atomic_thread_fence" || name == "__atomic_signal_fence") {
        if (!discard(0)) {
            return {};
        }
        auto* result = builder_.create_intrinsic(ir::Intrinsic::Fence, void_type, {},
                                                 "atomic.fence");
        return {result, void_type};
    }
    if (name == "__atomic_always_lock_free" || name == "__atomic_is_lock_free") {
        const auto size_value = evaluate(0);
        const auto pointer_value = evaluate(1);
        // An aggregate atomic is always lock-based whatever its width: the
        // byte helpers hold the runtime hash lock even for a 1/2/4-byte struct.
        const bool aggregate_object =
            pointer_value.value && pointer_value.value->type &&
            pointer_value.value->type->kind == ir::TypeKind::Pointer &&
            pointer_value.value->type->element &&
            is_aggregate_atomic_ir_type(pointer_value.value->type->element);
        // Fold from the emitted IR value, not by re-analyzing the AST through
        // Sema: at IRGen time the enclosing function's local scopes are gone, so
        // re-analysis of `sizeof(local)` would report the local as undeclared.
        if (size_value.value &&
            size_value.value->kind == ir::ValueKind::ConstantInt) {
            const auto constant_size =
                static_cast<const ir::ConstantInt*>(size_value.value)->value;
            const bool lock_free = !aggregate_object && profile_.has_atomics &&
                                   (constant_size == 1 || constant_size == 2 ||
                                    constant_size == 4);
            return {module_->constant_int(bool_type, lock_free ? 1 : 0), bool_type};
        }
        if (aggregate_object) {
            return {module_->constant_int(bool_type, 0), bool_type};
        }
        if (!size_value.value || !pointer_value.value || !size_value.type ||
            !ir::is_integer(size_value.type)) {
            error(expression.location, "builtin '" + name + "' requires a constant or "
                                       "integer size");
            return {};
        }
        std::vector<ir::Value*> conditions;
        for (const std::int64_t supported : {std::int64_t{1}, std::int64_t{2},
                                             std::int64_t{4}}) {
            conditions.push_back(builder_.create_icmp(
                ir::ICmpPredicate::Eq, size_value.value,
                module_->constant_int(size_value.type, supported), "lockfree.size"));
        }
        return combine_bool(std::move(conditions));
    }
    if (name == "__builtin_ll") {
        const auto pointer = evaluate(0);
        auto address = require_address(pointer);
        if (!address.value) {
            return {};
        }
        if (!is_atomic_ir_type(address.type) ||
            !(address.type->kind == ir::TypeKind::Pointer ||
              (address.type->kind == ir::TypeKind::Integer &&
               address.type->bits == 32))) {
            error(expression.location,
                  "'__builtin_ll' requires a pointer to a 4-byte integer or pointer");
            return {};
        }
        auto* result = builder_.create_intrinsic(ir::Intrinsic::LoadLinked, address.type,
                                                 {address.value}, "atomic.ll");
        return {result, address.type};
    }
    if (name == "__builtin_sc") {
        const auto pointer = evaluate(0);
        const auto value = evaluate(1);
        auto address = require_address(pointer);
        if (!address.value || !value.value) {
            return {};
        }
        auto* converted = promote(value.value, value.type, address.type);
        if (!converted) {
            return {};
        }
        auto* result = builder_.create_intrinsic(ir::Intrinsic::StoreConditional, int_type(),
                                                 {address.value, converted}, "atomic.sc");
        return {result, int_type()};
    }
    if (name == "__builtin_fence") {
        auto* result = builder_.create_intrinsic(ir::Intrinsic::Fence, void_type, {},
                                                 "atomic.fence");
        return {result, void_type};
    }
    if (name == "__builtin_kr32_syscall") {
        std::vector<Expression> values;
        values.reserve(4);
        for (std::size_t index = 0; index < 4; ++index) {
            values.push_back(evaluate(index));
        }
        long long vector = 0;
        if (!arguments.empty() && arguments[0] &&
            !sema_.evaluate_constant_expression(*arguments[0], vector)) {
            error(expression.location,
                  "the syscall vector argument to '__builtin_kr32_syscall' must be a "
                  "compile-time integer constant");
            return {};
        }
        std::vector<ir::Value*> operands;
        operands.push_back(module_->constant_int(int_type(), vector));
        for (std::size_t index = 1; index < 4; ++index) {
            if (!values[index].value) {
                return {};
            }
            operands.push_back(promote(values[index].value, values[index].type, int_type()));
        }
        auto* result = builder_.create_intrinsic(ir::Intrinsic::Syscall, int_type(),
                                                 std::move(operands), "syscall");
        return {result, int_type()};
    }
    error(expression.location, "unsupported atomic builtin '" + name + "'");
    return {};
}

CIRGen::Expression CIRGen::reference_result(ir::Value* call, ir::Function* callee,
                                            ir::TypePtr result_type) {
    if (!call || !callee || !result_type ||
        result_type->kind != ir::TypeKind::Pointer) {
        return {call, result_type};
    }
    const auto ast_type = function_ast_types_.find(callee);
    if (ast_type == function_ast_types_.end() || !ast_type->second ||
        !ast_type->second->return_type ||
        !ast_type->second->return_type->is_reference) {
        return {call, result_type};
    }
    // A reference-returning call answers with the address of the object (ADR
    // 0036). The address is kept aside as well as returned: a value context
    // wants the loaded value, and the assignment path needs the address, so
    // `values.front() = 11` can write the element instead of a temporary.
    last_reference_address_ = call;
    const bool atomic_referent = points_to_atomic(ast_type->second->return_type);
    last_reference_atomic_ = atomic_referent;
    // A record value is its address in this IR, so a record keeps it; only a
    // scalar or floating element is read, because a value context wants the
    // value there.
    if (result_type->element &&
        (result_type->element->kind == ir::TypeKind::Struct ||
         result_type->element->kind == ir::TypeKind::Array)) {
        return {call, result_type};
    }
    if (atomic_referent) {
        Expression address;
        address.value = call;
        address.type = result_type->element;
        address.is_atomic = true;
        return emit_atomic_load(address, frontend::SourceLocation{});
    }
    return {builder_.create_load(result_type->element, call, false, 0,
                                 "reference.result"),
            result_type->element};
}
CIRGen::Expression CIRGen::emit_by_value_argument(
    const frontend::AstNode& node, frontend::TypePtr frontend_parameter,
    ir::TypePtr ir_parameter) {
    if (node.kind == frontend::AstKind::InitializerList) {
        // A braced default argument has no value expression of its own: it is a
        // list-initialisation of the parameter. Build the parameter object at
        // the call site with the ordinary initializer lowering.
        frontend::TypePtr target_frontend = frontend_parameter;
        if (target_frontend && target_frontend->is_reference) {
            target_frontend = target_frontend->element;
        }
        const auto target =
            target_frontend ? map_type(target_frontend) : nullptr;
        // The list-initialisation path below is the aggregate one. A class
        // with a base or a declared constructor is not an aggregate; leave
        // that shape to the ordinary expression path instead of writing its
        // fields without running the constructor.
        const bool aggregate_target = [&]() {
            auto current = target_frontend;
            while (current &&
                   current->kind == frontend::TypeKind::Array) {
                current = current->element;
            }
            if (!current) {
                return false;
            }
            if (current->kind == frontend::TypeKind::Record) {
                const auto& record = current->record;
                return record && !record->base &&
                       class_constructors_.find(record->tag) ==
                           class_constructors_.end();
            }
            return current->kind != frontend::TypeKind::Function &&
                   current->kind != frontend::TypeKind::Void;
        }();
        if (target && aggregate_target &&
            target->kind != ir::TypeKind::Void) {
            const bool reference_parameter =
                frontend_parameter && frontend_parameter->is_reference;
            auto* storage = builder_.create_alloca(target, 0, "argument.list");
            emit_initializer(node, storage, target);
            if (reference_parameter) {
                ir::Value* pointer = storage;
                if (ir_parameter && pointer->type != ir_parameter) {
                    pointer = builder_.create(ir::Opcode::BitCast, ir_parameter,
                                              {storage}, "argument.pointer");
                }
                return {pointer, pointer->type};
            }
            if (ir_parameter && ir_parameter->kind == ir::TypeKind::Pointer &&
                ir_parameter->element &&
                (ir_parameter->element->kind == ir::TypeKind::Struct ||
                 ir_parameter->element->kind == ir::TypeKind::Union)) {
                ir::Value* pointer = storage;
                if (pointer->type != ir_parameter) {
                    pointer = builder_.create(ir::Opcode::BitCast, ir_parameter,
                                              {storage}, "argument.pointer");
                }
                return {pointer, pointer->type};
            }
            auto* loaded = builder_.create_load(
                target, storage, false, 0, "argument.list.value");
            return {loaded, target};
        }
    }
    // A reference parameter names the caller's object, so it is not a
    // parameter object: the reference-argument paths bind it, and a copy here
    // would duplicate a whole object for every call.
    if (frontend_parameter && frontend_parameter->is_reference) {
        // A move call names its operand's object: binding a reference parameter
        // must alias that object rather than a temporary copy of its value.
        if (is_move_call(node)) {
            return emit_lvalue(node);
        }
        return emit_expression(node);
    }
    const bool hidden_pointer =
        ir_parameter && ir_parameter->kind == ir::TypeKind::Pointer &&
        ir_parameter->element &&
        (ir_parameter->element->kind == ir::TypeKind::Struct ||
         ir_parameter->element->kind == ir::TypeKind::Union);
    if (!hidden_pointer) {
        return emit_expression(node);
    }
    // An addressable argument is an lvalue: copy-construct the parameter object
    // from the object it names. Taking the address first also avoids reading the
    // object twice (the ordinary expression path would load the record and then
    // this path would read it again).
    const auto kind = node.kind;
    const bool addressable =
        kind == frontend::AstKind::Identifier ||
        kind == frontend::AstKind::MemberExpression ||
        kind == frontend::AstKind::SubscriptExpression ||
        (kind == frontend::AstKind::UnaryExpression && node.text == "*");
    if (addressable) {
        const auto reference = emit_lvalue(node);
        if (reference.value && reference.type &&
            reference.value->type &&
            reference.value->type->kind == ir::TypeKind::Pointer &&
            reference.value->type->element &&
            ir::same_type(reference.value->type->element, reference.type) &&
            (reference.type->kind == ir::TypeKind::Struct ||
             reference.type->kind == ir::TypeKind::Union)) {
            auto* storage = builder_.create_alloca(reference.type, 0, "argument.copy");
            // One copy construction of the parameter object, run by the caller.
            // A nested member's or base's user copy constructor runs from here.
            emit_copy_construct(storage, reference.value, reference.type);
            ir::Value* pointer = storage;
            if (pointer->type != ir_parameter) {
                pointer = builder_.create(ir::Opcode::BitCast, ir_parameter,
                                          {storage}, "argument.pointer");
            }
            return {pointer, ir_parameter};
        }
    }
    auto argument = emit_expression(node);
    if (!argument.value || !argument.type ||
        (argument.type->kind != ir::TypeKind::Struct &&
         argument.type->kind != ir::TypeKind::Union)) {
        // A pointer argument is already the address the parameter wants. Only a
        // record value names an object the caller must build.
        return argument;
    }
    auto* storage = builder_.create_alloca(argument.type, 0, "argument.copy");
    // A prvalue is written into its final storage directly: C++17 requires the
    // initialisation of a parameter from a prvalue to be elided, so no copy
    // constructor runs and the object the callee owns is the only one. A
    // whole-record store copies every byte on each target.
    builder_.create_store(argument.value, storage);
    ir::Value* pointer = storage;
    if (pointer->type != ir_parameter) {
        pointer = builder_.create(ir::Opcode::BitCast, ir_parameter, {storage},
                                  "argument.pointer");
    }
    return {pointer, ir_parameter};
}

CIRGen::Expression CIRGen::emit_call(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        is_atomic_builtin_name(expression.children[0]->text)) {
        return emit_atomic_builtin_call(expression);
    }
    if (is_move_call(expression)) {
        // `std::move(x)` and `std::forward<T>(x)` name x and are typed as an
        // rvalue reference, so in a value context a move is the referent's
        // value. A record value in this IR is a loaded value (an initialiser,
        // return or by-value argument compares its emitted type against the
        // target's), not its address: returning the address typed as the
        // record produced `store ptr<%T> ..., %record.addr` and pointer-typed
        // returns for `T t = std::move(s)` / `return std::move(s)`. Paths that
        // want the address (reference binding, a reference parameter, a
        // copy/move constructor) call emit_lvalue, which still answers the
        // referent's address for a move call.
        auto address = emit_lvalue(*expression.children[1]->children.front());
        if (address.value) {
            auto* element = address.value->type &&
                                    address.value->type->kind == ir::TypeKind::Pointer
                                ? address.value->type->element
                                : nullptr;
            if (element && (element->kind == ir::TypeKind::Struct ||
                            element->kind == ir::TypeKind::Union)) {
                return {builder_.create_load(element, address.value, false, 0,
                                             "move.record"),
                        element};
            }
            if (element && element->kind == ir::TypeKind::Array) {
                return {address.value, element};
            }
            if (element) {
                return {builder_.create_load(element, address.value, false, 0,
                                             "move.value"),
                        element};
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        (expression.children[0]->text == "std::min" ||
         expression.children[0]->text == "std::max")) {
        const bool minimum = expression.children[0]->text == "std::min";
        const std::string name = minimum ? "std::min" : "std::max";
        const auto& arguments = expression.children[1]->children;
        if (arguments.size() != 2 || !arguments[0] || !arguments[1]) {
            error(expression.location, name + " expects two arguments");
            return {module_->constant_int(int_type(), 0), int_type()};
        }
        auto left = emit_expression(*arguments[0]);
        auto right = emit_expression(*arguments[1]);
        if (!left.value || !right.value || !left.type || !right.type) {
            return {};
        }
        // An explicit template argument fixes the parameter and result type;
        // otherwise the usual arithmetic conversions of the argument types do.
        // The parser keeps the explicit spelling in a label on the callee, so
        // resolve it through Sema.
        ir::TypePtr explicit_type = nullptr;
        for (const auto& label : expression.children[0]->labels) {
            constexpr std::string_view prefix = "template-arg:";
            if (label.rfind(prefix.data(), 0) != 0) {
                continue;
            }
            auto frontend_type =
                sema_.type_from_spelling(label.substr(prefix.size()));
            while (frontend_type && frontend_type->is_reference &&
                   frontend_type->element) {
                frontend_type = frontend_type->element;
            }
            if (frontend_type) {
                explicit_type = map_type(frontend_type);
            }
        }
        // std::min/std::max order arithmetic values. Pointer, record and void
        // operands have no ordering the comparison can express; report them
        // rather than returning a silent null expression.
        const auto arithmetic = [](const ir::TypePtr& type) {
            return ir::is_integer(type) || ir::is_float(type);
        };
        if (!arithmetic(left.type) || !arithmetic(right.type)) {
            error(expression.location, name + " requires arithmetic operands");
            return {module_->constant_int(int_type(), 0), int_type()};
        }
        ir::TypePtr common;
        if (explicit_type) {
            common = explicit_type;
        } else if (ir::is_float(left.type) || ir::is_float(right.type)) {
            // double outranks float; an integer operand converts to whichever
            // floating type the other operand has.
            common = ir::is_float(left.type) ? left.type : right.type;
            if (ir::is_float(left.type) && ir::is_float(right.type) &&
                right.type->bits > common->bits) {
                common = right.type;
            }
        } else {
            common = common_integer_type(promoted_operand_type(left),
                                         promoted_operand_type(right));
        }
        if (!arithmetic(common)) {
            error(expression.location,
                  name + " requires an arithmetic template argument");
            return {module_->constant_int(int_type(), 0), int_type()};
        }
        // Sema is the authority for the expression's type. Once the front end
        // resolves the explicit template argument or the arithmetic common
        // type it agrees with the computation above and is kept; until then
        // (the old first-argument typing) this local conversion is the
        // fallback that keeps the IR types consistent with the operands.
        if (const auto cached_frontend =
                sema_.cached_expression_type(expression)) {
            if (const auto cached = map_type(cached_frontend);
                cached && arithmetic(cached) && ir::same_type(cached, common)) {
                common = cached;
            }
        }
        left.value = promote(left.value, left.type, common);
        left.type = common;
        right.value = promote(right.value, right.type, common);
        right.type = common;
        // C++ defines min(a, b) as (b < a) ? b : a and max(a, b) as
        // (a < b) ? b : a. Both test with less-than, so equal values return the
        // first operand and NaN follows the standard rather than the `>` arm;
        // the predicate signedness comes from the common type, not an operand.
        ir::Value* condition = nullptr;
        if (ir::is_float(common)) {
            condition = builder_.create_fcmp(
                ir::FCmpPredicate::Olt,
                minimum ? right.value : left.value,
                minimum ? left.value : right.value, "minmax.compare");
        } else {
            condition = builder_.create_icmp(
                common->is_signed ? ir::ICmpPredicate::Slt
                                  : ir::ICmpPredicate::Ult,
                minimum ? right.value : left.value,
                minimum ? left.value : right.value, "minmax.compare");
        }
        auto* storage = builder_.create_alloca(common, 0, "minmax.temp");
        auto* then_block = current_function_->add_block("minmax.then");
        auto* else_block = current_function_->add_block("minmax.else");
        auto* end_block = current_function_->add_block("minmax.end");
        emit_conditional_branch(condition, then_block, else_block);
        builder_.set_insert_point(then_block);
        builder_.create_store(right.value, storage);
        builder_.create_br(end_block);
        builder_.set_insert_point(else_block);
        builder_.create_store(left.value, storage);
        builder_.create_br(end_block);
        builder_.set_insert_point(end_block);
        auto* loaded =
            builder_.create_load(common, storage, false, 0, "minmax.value");
        return {loaded, common};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        expression.children[0]->text == "std::swap") {
        const auto& arguments = expression.children[1]->children;
        if (arguments.size() != 2 || !arguments[0] || !arguments[1]) {
            error(expression.location, "std::swap expects two arguments");
            return {};
        }
        auto left = emit_lvalue(*arguments[0]);
        auto right = emit_lvalue(*arguments[1]);
        if (!left.value || !right.value || !left.type || !right.type) {
            return {};
        }
        if (!ir::same_type(left.type, right.type)) {
            error(expression.location,
                  "std::swap operands must have the same type");
            return {};
        }
        const auto type = left.type;
        if (left.value == right.value) {
            // The same expression names the object twice; swapping it with
            // itself is a no-op (and must not run a consuming move assignment).
            return {nullptr, module_->types().void_type()};
        }
        if (type->kind != ir::TypeKind::Struct) {
            // A scalar swap loads both values before either store, so an
            // aliased self-swap (same address through two names) leaves the
            // object unchanged.
            auto* left_value =
                builder_.create_load(type, left.value, false, 0, "swap.left");
            auto* right_value =
                builder_.create_load(type, right.value, false, 0, "swap.right");
            builder_.create_store(right_value, left.value);
            builder_.create_store(left_value, right.value);
            return {nullptr, module_->types().void_type()};
        }
        // A record swap needs a temporary object and the class's move (or copy)
        // operations; loading and storing the raw bytes neither runs a declared
        // move constructor/assignment nor survives a self-swap of a consuming
        // move assignment. The self-swap check is made at run time because two
        // distinct expressions can name the same object.
        const auto record = ir_records_.find(type);
        const frontend::RecordInfo* record_info =
            record == ir_records_.end() ? nullptr : record->second;
        auto* temp = builder_.create_alloca(type, 0, "swap.temp");
        auto* same = builder_.create_icmp(ir::ICmpPredicate::Eq, left.value,
                                          right.value, "swap.same");
        auto* work_block = current_function_->add_block("swap.work");
        auto* end_block = current_function_->add_block("swap.end");
        emit_conditional_branch(same, end_block, work_block);
        builder_.set_insert_point(work_block);
        ir::Function* move_constructor = nullptr;
        if (record_info) {
            move_constructor = select_constructor(record_info->tag, 1, 2);
        }
        if (move_constructor && move_constructor->type &&
            move_constructor->type->kind == ir::TypeKind::Function &&
            move_constructor->type->parameters.size() >= 2) {
            auto* self = temp;
            if (self->type != move_constructor->type->parameters[0]) {
                self = builder_.create(ir::Opcode::BitCast,
                                       move_constructor->type->parameters[0],
                                       {temp}, "swap.this");
            }
            auto* source = left.value;
            if (source->type != move_constructor->type->parameters[1]) {
                source = builder_.create(ir::Opcode::BitCast,
                                         move_constructor->type->parameters[1],
                                         {left.value}, "swap.source");
            }
            create_call_instruction(move_constructor, {self, source}, nullptr,
                                    "swap.construct");
        } else {
            // No declared move constructor: the copy constructor (or implicit
            // member copy) builds the temporary object, exactly as std::swap
            // falls back to the copy operations when no move exists.
            emit_copy_construct(temp, left.value, type);
        }
        emit_copy_assign(left.value, right.value, type, 2, expression.location);
        emit_copy_assign(right.value, temp, type, 2, expression.location);
        if (record_info) {
            // The temporary is a real object: destroy it on the path that
            // constructed it, after its value has been moved into `right`.
            if (auto* destructor = ensure_member_destructor(record_info)) {
                auto* self = temp;
                if (self->type != destructor->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast,
                        destructor->type->parameters[0], {temp},
                        "swap.destroy.this");
                }
                create_call_instruction(destructor, {self}, nullptr,
                                        "swap.destroy");
            }
        }
        builder_.create_br(end_block);
        builder_.set_insert_point(end_block);
        return {nullptr, module_->types().void_type()};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        expression.children[0]->text == "__krc_destroy") {
        const auto& arguments = expression.children[1]->children;
        if (arguments.size() != 1 || !arguments.front()) {
            return {};
        }
        auto argument = emit_expression(*arguments.front());
        if (!argument.value || !argument.type ||
            argument.type->kind != ir::TypeKind::Pointer ||
            !argument.type->element ||
            argument.type->element->kind != ir::TypeKind::Struct) {
            return {};
        }
        const auto record = ir_records_.find(argument.type->element);
        if (record != ir_records_.end() && record->second) {
            if (auto* cleanup = ensure_member_destructor(record->second)) {
                create_call_instruction(cleanup, {argument.value}, nullptr,
                                        "destroy");
            }
        }
        return {nullptr, module_->types().void_type()};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        (expression.children[0]->text == "std::move" ||
         expression.children[0]->text == "std::forward")) {
        const auto& arguments = expression.children[1]->children;
        if (arguments.empty() || !arguments.front()) {
            return {};
        }
        auto argument = emit_lvalue(*arguments.front());
        if (!argument.value) {
            return {};
        }
        return {argument.value, module_->types().pointer_type(argument.type)};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        !lookup_local(expression.children[0]->text) &&
        !functions_.contains(expression.children[0]->text)) {
        // A call whose callee names a type is a constructor call; a function
        // call that returns a record is not. `type_of_name` decides that (and
        // resolves a template-id constructor through its labels too); inside a
        // template the cached call result is the correct instance where
        // `type_of_name` can only answer with the pattern, so prefer the cached
        // record once the callee is known to name a type. The cached type alone
        // cannot decide constructor-ness: every call now carries one, and a
        // record-returning function call (`std::atomic_load(&slot)`) would be
        // mistaken for a constructor of its return type.
        const auto callee_named = sema_.type_of_name(*expression.children[0]);
        const auto cached = sema_.cached_expression_type(expression);
        const auto named = cached && cached->kind == frontend::TypeKind::Record
                               ? cached
                               : callee_named;
        if (callee_named && callee_named->kind == frontend::TypeKind::Record &&
            named && named->kind == frontend::TypeKind::Record) {
            const auto type = map_type(named);
            const auto record = ir_records_.find(type);
            if (record != ir_records_.end() && record->second) {
                const auto& argument_nodes = expression.children[1]->children;
                std::vector<const frontend::AstNode*> constructor_arguments;
                for (const auto& argument : argument_nodes) {
                    constructor_arguments.push_back(argument.get());
                }
                auto* constructor = select_constructor(
                    record->second->tag, constructor_arguments, 0);
                // A constructor that exists only as a class template pattern's declaration
                // has no body to call (ADR 0032). A record with no members has nothing to
                // construct, so it falls through to the zero-initialising path below.
                // Emitting the call left `std::tuple<> t = std::tuple<>();` bound to an
                // undefined `tuple_ctor_0_value`; the local, the placement-new and this
                // temporary path each reach that constructor by a different route.
                if (constructor && constructor->declaration &&
                    record->second->members.empty()) {
                    constructor = nullptr;
                }
                auto* storage =
                    builder_.create_alloca(type, 0, "temporary.record");
                if (!constructor) {
                    // A class with no declared constructor is still constructible: an
                    // implicit default constructor initialises it, exactly as a
                    // declared local of this type is initialised. Default member
                    // initializers, a base or virtual dispatch need the synthesized
                    // constructor; a trivial aggregate is zero-initialised. A call
                    // passing arguments that match no constructor stays an error.
                    if (!argument_nodes.empty()) {
                        error(expression.location,
                              "constructor-initialized class has no constructor");
                        return {};
                    }
                    ir::Function* default_constructor = nullptr;
                    if (select_constructor(record->second->tag, 0, 0) == nullptr) {
                        default_constructor =
                            ensure_default_constructor(record->second);
                    }
                    if (default_constructor) {
                        auto* self = storage;
                        if (self->type !=
                            default_constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                default_constructor->type->parameters[0],
                                {self}, "temporary.this");
                        }
                        create_call_instruction(default_constructor, {self},
                                                nullptr, "temporary.ctor");
                    } else {
                        emit_zero_initializer(storage, type);
                    }
                    auto* initialized = builder_.create_load(
                        type, storage, false, 0, "temporary.value");
                    return {initialized, type};
                }
                std::vector<ir::Value*> arguments{storage};
                for (std::size_t index = 0; index < argument_nodes.size();
                     ++index) {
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
                        return {};
                    }
                    if (index + 1 < constructor->type->parameters.size()) {
                        argument.value = promote(
                            argument.value, argument.type,
                            constructor->type->parameters[index + 1]);
                    }
                    arguments.push_back(argument.value);
                }
                create_call_instruction(constructor, std::move(arguments), nullptr,
                                     "temporary.constructor");
                auto* loaded = builder_.create_load(
                    type, storage, false, 0, "temporary.value");
                return {loaded, type};
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier) {
        const auto lambda = lambda_locals_.find(expression.children[0]->text);
        if (lambda != lambda_locals_.end()) {
            auto* local = lookup_local(expression.children[0]->text);
            if (!local || !local->type) {
                return {};
            }
            const auto byte_type = module_->types().int_type(8);
            auto* closure = builder_.create_load(
                local->type, local->address, false, 0, "lambda.closure.load");
            auto* zero = module_->constant_int(int_type(), 0);
            auto* fn_slot = builder_.create_gep(
                lambda->second.closure, closure, {zero, zero}, false,
                "lambda.fn.slot");
            fn_slot->type = module_->types().pointer_type(
                module_->types().pointer_type(byte_type));
            auto* fn = builder_.create_load(
                module_->types().pointer_type(byte_type), fn_slot, false, 0,
                "lambda.fn");
            auto* callee = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(lambda->second.function), {fn},
                "lambda.fn.call");
            std::vector<ir::Value*> arguments{closure};
            const auto& argument_nodes = expression.children[1]->children;
            for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                if (!argument_nodes[index]) {
                    continue;
                }
                const auto parameter_index = index + 1;
                auto argument = emit_by_value_argument(
                    *argument_nodes[index], nullptr,
                    parameter_index <
                            lambda->second.function->parameters.size()
                        ? lambda->second.function->parameters[parameter_index]
                        : nullptr);
                if (!argument.value) {
                    return {};
                }
                if (parameter_index <
                    lambda->second.function->parameters.size()) {
                    argument.value = promote(
                        argument.value, argument.type,
                        lambda->second.function->parameters[parameter_index]);
                }
                arguments.push_back(argument.value);
            }
            auto* call = create_call_instruction(
                callee, std::move(arguments),
                lambda->second.function->return_type, "lambda.call");
            // A lambda returns a value here, so the result is not dereferenced.
            return {call, lambda->second.function->return_type};
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(expression.children[0]->text)) {
            // A reference to a record names the record, so s[i] on a
            // reference parameter reaches operator[] like a direct object.
            const auto object_type = record_object_type(local->frontend_type);
            if (object_type && object_type->kind == frontend::TypeKind::Record &&
                object_type->record) {
                const auto methods = class_methods_.find(object_type->record->tag);
                if (methods != class_methods_.end()) {
                    const auto method = methods->second.find("operator()");
                    if (method != methods->second.end()) {
                        auto self = emit_lvalue(*expression.children[0]);
                        if (!self.value) {
                            return {};
                        }
                        if (self.value->type !=
                            method->second->type->parameters[0]) {
                            self.value = builder_.create(
                                ir::Opcode::BitCast,
                                method->second->type->parameters[0],
                                {self.value}, "call.this");
                        }
                        std::vector<ir::Value*> arguments{self.value};
                        const auto& argument_nodes = expression.children[1]->children;
                        for (std::size_t index = 0; index < argument_nodes.size();
                             ++index) {
                            if (!argument_nodes[index]) {
                                continue;
                            }
                            const auto parameter_index = index + 1;
                            const ir::TypePtr parameter_type =
                                parameter_index <
                                        method->second->type->parameters.size()
                                    ? method->second->type->parameters[parameter_index]
                                    : nullptr;
                            const auto declared_parameter =
                                frontend_parameter_type(method->second, index);
                            Expression argument;
                            if (declared_parameter && declared_parameter->is_reference) {
                                argument = emit_expression(*argument_nodes[index]);
                            } else {
                                // A by-value aggregate parameter is a hidden
                                // pointer to the caller-built parameter object
                                // (ADR 0066), so it is not routed through the
                                // reference-materialising branch below.
                                argument = emit_by_value_argument(
                                    *argument_nodes[index], declared_parameter,
                                    parameter_type);
                            }
                            if (!argument.value) {
                                return {};
                            }
                            if (parameter_type &&
                                parameter_type->kind == ir::TypeKind::Pointer &&
                                argument.value->type &&
                                argument.value->type->kind != ir::TypeKind::Pointer) {
                                // A reference parameter is a pointer, so the caller
                                // passes the object's address rather than a load of
                                // it; promoting the loaded value to a pointer is
                                // what made a const T& operator() receive zero.
                                // A literal bound to a const reference needs storage,
                                // so it is materialised rather than rejected.
                                auto* stored = static_cast<ir::Value*>(nullptr);
                                const auto& argument_node =
                                    *argument_nodes[index];
                                const bool argument_is_lvalue =
                                    argument_node.kind ==
                                        frontend::AstKind::Identifier ||
                                    argument_node.kind ==
                                        frontend::AstKind::MemberExpression ||
                                    argument_node.kind ==
                                        frontend::AstKind::SubscriptExpression ||
                                    (argument_node.kind ==
                                         frontend::AstKind::UnaryExpression &&
                                     argument_node.text == "*");
                                if (argument_is_lvalue) {
                                    auto reference =
                                        emit_lvalue(*argument_nodes[index]);
                                    if (!reference.value) {
                                        return {};
                                    }
                                    stored = reference.value;
                                } else {
                                    auto element_type =
                                        parameter_type->element
                                            ? parameter_type->element
                                            : int_type();
                                    auto* temporary = builder_.create_alloca(
                                        element_type, 0, "call.operator.temp");
                                    auto held =
                                        emit_expression(*argument_nodes[index]);
                                    if (!held.value) {
                                        return {};
                                    }
                                    builder_.create_store(held.value, temporary);
                                    stored = temporary;
                                }
                                if (stored->type != parameter_type) {
                                    stored = builder_.create(
                                        ir::Opcode::BitCast, parameter_type,
                                        {stored}, "call.operator.reference");
                                }
                                arguments.push_back(stored);
                                continue;
                            }
                            if (parameter_type) {
                                argument.value = promote(argument.value, argument.type,
                                                         parameter_type);
                            }
                            arguments.push_back(argument.value);
                        }
                        auto* call = create_call_instruction(
                            method->second, std::move(arguments),
                            method->second->type->return_type, "call.operator");
                        return reference_result(call, method->second,
                                            method->second->type->return_type);
                    }
                }
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier && current_class_) {
        // An unqualified call inside a member body: the front end may have
        // selected one overload of the name, which is called exactly; otherwise
        // the historical name lookup finds the lone method.
        ir::Function* method_function = nullptr;
        const auto* const selection = sema_.member_call_selection(expression);
        if (selection != nullptr) {
            method_function = find_method_overload(
                current_class_->tag, expression.children[0]->text,
                selection->is_const, selection->type);
        }
        if (!method_function) {
            const auto methods = class_methods_.find(current_class_->tag);
            if (methods != class_methods_.end()) {
                const auto method =
                    methods->second.find(expression.children[0]->text);
                if (method != methods->second.end()) {
                    method_function = method->second;
                }
            }
        }
        if (method_function == nullptr && selection != nullptr) {
            // Sema ranked the overload set and chose a function, so the silence
            // here is a lowering gap: a class-template instance whose two
            // same-arity overloads collapsed to one signature used to drop the
            // whole call and leave the function returning void. Name the defect
            // instead of emitting a function with a missing call in it.
            error(expression.location,
                  "call to member function '" + current_class_->tag + "::" +
                      expression.children[0]->text +
                      "' has no generated definition");
            return {};
        }
        if (method_function) {
            auto* self = lookup_local("this");
            if (self) {
                auto* self_value =
                    builder_.create_load(self->type, self->address, false, 0,
                                         "this.call");
                if (self_value->type != method_function->type->parameters[0]) {
                    self_value = builder_.create(
                        ir::Opcode::BitCast,
                        method_function->type->parameters[0], {self_value},
                        "this.cast");
                }
                std::vector<ir::Value*> arguments{self_value};
                const auto& argument_nodes = expression.children[1]->children;
                for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                    if (!argument_nodes[index]) {
                        continue;
                    }
                    const auto parameter_index = index + 1;
                    const ir::TypePtr parameter_type =
                        parameter_index <
                                method_function->type->parameters.size()
                            ? method_function->type->parameters[parameter_index]
                            : nullptr;
                    auto argument = emit_by_value_argument(
                        *argument_nodes[index],
                        frontend_parameter_type(method_function, index),
                        parameter_type);
                    if (!argument.value) {
                        return {};
                    }
                    if (parameter_type) {
                        argument.value = promote(
                            argument.value, argument.type,
                            method_function->type->parameters[parameter_index]);
                    }
                    arguments.push_back(argument.value);
                }
                ir::Value* callee = method_function;
                if (!in_destructor_ && !in_constructor_ && current_class_ &&
                    current_class_->polymorphic &&
                    method_is_virtual(*current_class_,
                                      expression.children[0]->text)) {
                    const int slot = virtual_slot_for_method(
                        *current_class_, method_function,
                        expression.children[0]->text,
                        selection == nullptr ? -1
                                             : (selection->is_const ? 1 : 0));
                    if (slot >= 0 && self_value->type &&
                        self_value->type->element) {
                        const auto byte_type = module_->types().int_type(8);
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* vptr_slot = builder_.create_gep(
                            self_value->type->element, self_value, {zero, zero},
                            false, "this.vptr");
                        vptr_slot->type = module_->types().pointer_type(
                            module_->types().pointer_type(byte_type));
                        auto* table = builder_.create_load(
                            module_->types().pointer_type(byte_type),
                            vptr_slot, false, 0, "this.vtable");
                        auto* function_slot = builder_.create_gep(
                            byte_type, table,
                            {module_->constant_int(
                                size_type(),
                                static_cast<std::int64_t>(slot) * static_cast<std::int64_t>(target::get_target(module_->target()).pointer_bits / 8))},
                            false, "this.slot");
                        function_slot->type =
                            module_->types().pointer_type(
                                module_->types().pointer_type(byte_type));
                        auto* function = builder_.create_load(
                            module_->types().pointer_type(byte_type),
                            function_slot, false, 0, "this.vfn");
                        callee = builder_.create(
                            ir::Opcode::BitCast,
                            module_->types().pointer_type(method_function->type),
                            {function}, "this.vfn.ptr");
                    }
                }
                auto* call = create_call_instruction(
                    callee, std::move(arguments),
                    method_function->type->return_type, "this.method");
                return reference_result(call, method_function,
                                        method_function->type->return_type);
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        expression.children[0]->text == "__builtin_va_start") {
        auto* instruction = builder_.create_va_start("vastart");
        return {instruction, instruction->type};
    }
    if (expression.children[0]->kind == frontend::AstKind::MemberExpression) {
        const auto& member = *expression.children[0];
        if (!member.children.empty() && member.children.front()) {
            const bool arrow = !member.labels.empty() && member.labels.front() == "->";
            bool reference_base = false;
            if (!arrow && member.children.front() &&
                member.children.front()->kind == frontend::AstKind::Identifier) {
                if (auto* local =
                        lookup_local(member.children.front()->text)) {
                    reference_base = local->frontend_type &&
                                     local->frontend_type->is_reference;
                }
            }
            Expression base;
            ir::TypePtr record_type = nullptr;
            if (arrow) {
                base = arrow_base(*member.children.front(), record_type);
                if (!base.value) {
                    error(expression.location,
                          "member access on a non-record pointer");
                    return {};
                }
            } else {
                if (member.children.front()->kind ==
                    frontend::AstKind::CallExpression) {
                    // A record value is its address, and a reference-returning
                    // call answers with one, so the member is read through it
                    // rather than through a copy (ADR 0036).
                    auto value = emit_expression(*member.children.front());
                    if (value.value && value.type) {
                        base.value = value.value;
                        base.type = value.type->kind == ir::TypeKind::Pointer &&
                                            value.type->element
                                        ? value.type->element
                                        : value.type;
                        if (base.type && base.type->kind != ir::TypeKind::Struct) {
                            base = {};
                        }
                    }
                } else {
                    base = emit_lvalue(*member.children.front());
                }
                record_type = base.type;
            }
            const auto source_record =
                record_type ? ir_records_.find(record_type) : ir_records_.end();
            ir::Function* method_function = nullptr;
            const auto* const selection = sema_.member_call_selection(expression);
            if (source_record != ir_records_.end()) {
                // A const object calls the const overload of an overload pair,
                // which is the choice Sema made for the same call.
                bool base_is_const = false;
                if (member.children.front()->kind ==
                    frontend::AstKind::Identifier) {
                    const auto* local =
                        lookup_local(member.children.front()->text);
                    if (local != nullptr && local->frontend_type) {
                        base_is_const =
                            local->frontend_type->is_const ||
                            (local->frontend_type->element != nullptr &&
                             local->frontend_type->element->is_const);
                    }
                }
                // A call the front end resolved to a specific overload uses that
                // exact function; otherwise the historical name/constness lookup
                // still owns a lone method and the data-member fallbacks.
                if (selection != nullptr) {
                    method_function = find_method_overload(
                        source_record->second->tag, member.text,
                        selection->is_const, selection->type);
                }
                if (!method_function) {
                    method_function = find_method(source_record->second->tag,
                                                  member.text, base_is_const);
                }
                if (!method_function) {
                    const auto direct =
                        functions_.find(source_record->second->tag + "_" + member.text);
                    if (direct != functions_.end()) {
                        method_function = direct->second;
                    }
                }
                if (method_function == nullptr && selection != nullptr) {
                    // Sema ranked the overload set; a miss here means the
                    // lowering lost the selected function, which must be
                    // reported rather than lowered as some other call.
                    error(expression.location,
                          "call to member function '" + source_record->second->tag +
                              "::" + member.text +
                              "' has no generated definition");
                    return {};
                }
            }
            if (method_function && base.value) {
                const auto& method = method_function;
                std::vector<ir::Value*> arguments;
                auto* this_argument = base.value;
                // A member call needs the object's **address**. When the base is a
                // temporary it arrives as a record value, and bitcasting that to a
                // pointer handed the callee garbage -- `Holder().value()` read whatever
                // the load happened to contain. Materialise the value and pass its
                // address.
                if (this_argument && this_argument->type &&
                    this_argument->type->kind == ir::TypeKind::Struct) {
                    auto* storage = builder_.create_alloca(
                        this_argument->type, 0, "temporary.this");
                    builder_.create_store(this_argument, storage);
                    this_argument = storage;
                }
                if (this_argument && this_argument->type &&
                    method->type->parameters[0] != this_argument->type) {
                    this_argument = builder_.create(
                        ir::Opcode::BitCast, method->type->parameters[0], {this_argument},
                        "this.cast");
                }
                arguments.push_back(this_argument);
                const auto& argument_nodes = expression.children[1]->children;
                for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                    if (!argument_nodes[index]) {
                        continue;
                    }
                    bool reference_parameter = false;
                    const auto ast_type = function_ast_types_.find(method);
                    if (ast_type != function_ast_types_.end() && ast_type->second &&
                        index < ast_type->second->parameters.size() &&
                        ast_type->second->parameters[index] &&
                        ast_type->second->parameters[index]->is_reference) {
                        reference_parameter = true;
                    }
                    Expression argument;
                    if (reference_parameter) {
                        // Only an addressable argument is bound directly; an
                        // rvalue bound to a const reference lives in a temporary.
                        // static_cast<T&&>(x) and static_cast<const T&>(x) name
                        // x, so the parameter binds to it rather than to a copy:
                        // a write through the parameter must reach the caller's
                        // object.
                        const frontend::AstNode* bound = argument_nodes[index].get();
                        if (bound->kind == frontend::AstKind::CastExpression &&
                            bound->children.size() > 1 && bound->children[1]) {
                            bound = bound->children[1].get();
                        }
                        const auto kind = bound->kind;
                        const bool addressable =
                            kind == frontend::AstKind::Identifier ||
                            kind == frontend::AstKind::MemberExpression ||
                            kind == frontend::AstKind::SubscriptExpression ||
                            (kind == frontend::AstKind::UnaryExpression &&
                             bound->text == "*");
                        if (addressable) {
                            argument = emit_lvalue(*bound);
                        }
                        if (!argument.value) {
                            auto value = emit_expression(*argument_nodes[index]);
                            if (value.value && value.type &&
                                value.type->kind == ir::TypeKind::Pointer) {
                                // A reference parameter holds the address the
                                // callee wants; copying the referent would
                                // duplicate the whole object.
                                argument.value = value.value;
                                argument.type = value.type;
                            } else if (value.value && value.type) {
                                auto* storage =
                                    builder_.create_alloca(value.type, 0,
                                                       "argument.temporary");
                                builder_.create_store(value.value, storage);
                                argument = {storage, value.type};
                            }
                        }
                    } else {
                        const auto parameter_type =
                            index + 1 < method->type->parameters.size()
                                ? method->type->parameters[index + 1]
                                : nullptr;
                        argument = emit_by_value_argument(
                            *argument_nodes[index],
                            frontend_parameter_type(method, index),
                            parameter_type);
                    }
                    if (!argument.value) {
                        return {};
                    }
                    if (reference_parameter && argument.value->type) {
                        argument.type = argument.value->type;
                    }
                    const auto parameter_index = index + 1;
                    if (parameter_index < method->type->parameters.size()) {
                        argument.value = promote(
                            argument.value, argument.type,
                            method->type->parameters[parameter_index]);
                    }
                    arguments.push_back(argument.value);
                }
                const auto defaults = function_defaults_.find(method);
                if (defaults != function_defaults_.end()) {
                    for (std::size_t index = arguments.size();
                         index < method->type->parameters.size(); ++index) {
                        const auto default_index = index - 1;
                        if (default_index >= defaults->second.size() ||
                            !defaults->second[default_index]) {
                            break;
                        }
                        auto value = emit_by_value_argument(
                            *defaults->second[default_index],
                            frontend_parameter_type(method, default_index),
                            index < method->type->parameters.size()
                                ? method->type->parameters[index]
                                : nullptr);
                        if (!value.value) {
                            break;
                        }
                        arguments.push_back(promote(
                            value.value, value.type, method->type->parameters[index]));
                    }
                }
                ir::Value* callee = method;
                const bool receiver_is_this =
                    expression.children[0] &&
                    expression.children[0]->kind == frontend::AstKind::Identifier &&
                    expression.children[0]->text == "this";
                if (!((in_destructor_ || in_constructor_) &&
                      receiver_is_this) &&
                    (arrow || reference_base) && base.value &&
                    source_record != ir_records_.end() &&
                    method_is_virtual(*source_record->second, member.text)) {
                    const int slot = virtual_slot_for_method(
                        *source_record->second, method, member.text,
                        selection == nullptr ? -1
                                             : (selection->is_const ? 1 : 0));
                    if (slot >= 0) {
                        const auto byte_type = module_->types().int_type(8);
                        auto* zero = module_->constant_int(int_type(), 0);
                        auto* vptr_slot = builder_.create_gep(
                            record_type, base.value, {zero, zero}, false, "vptr.slot");
                        vptr_slot->type = module_->types().pointer_type(
                            module_->types().pointer_type(byte_type));
                        auto* table = builder_.create_load(
                            module_->types().pointer_type(byte_type), vptr_slot,
                            false, 0, "vtable");
                        auto* function_slot = builder_.create_gep(
                            byte_type, table,
                            {module_->constant_int(
                                size_type(), static_cast<std::int64_t>(slot) * static_cast<std::int64_t>(target::get_target(module_->target()).pointer_bits / 8))},
                            false, "vslot");
                        function_slot->type = module_->types().pointer_type(
                            module_->types().pointer_type(byte_type));
                        auto* function = builder_.create_load(
                            module_->types().pointer_type(byte_type), function_slot,
                            false, 0, "vfn");
                        callee = builder_.create(
                            ir::Opcode::BitCast,
                            module_->types().pointer_type(method->type), {function},
                            "vfn.ptr");
                    }
                }
                auto* call = create_call_instruction(
                    callee, std::move(arguments), method->type->return_type,
                    "method.call");
                return reference_result(call, method, method->type->return_type);
            }
        }
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier &&
        expression.children[0]->text.find("::") != std::string::npos) {
        const auto separator = expression.children[0]->text.rfind("::");
        const auto class_name = expression.children[0]->text.substr(0, separator);
        const auto method_name = expression.children[0]->text.substr(separator + 2);
        const auto methods = class_methods_.find(class_name);
        if (methods != class_methods_.end()) {
            const auto found = methods->second.find(method_name);
            if (found != methods->second.end() && found->second &&
                !found->second->type->parameters.empty()) {
                ir::Function* method = found->second;
                std::vector<ir::Value*> arguments;
                arguments.push_back(
                    module_->constant_null(method->type->parameters[0]));
                const auto& argument_nodes = expression.children[1]->children;
                for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
                    if (!argument_nodes[index]) {
                        continue;
                    }
                    const auto parameter_index = index + 1;
                    auto argument = emit_by_value_argument(
                        *argument_nodes[index],
                        frontend_parameter_type(method, index),
                        parameter_index < method->type->parameters.size()
                            ? method->type->parameters[parameter_index]
                            : nullptr);
                    if (!argument.value) {
                        return {};
                    }
                    if (parameter_index < method->type->parameters.size()) {
                        argument.value = promote(
                            argument.value, argument.type,
                            method->type->parameters[parameter_index]);
                    }
                    arguments.push_back(argument.value);
                }
                auto* call = create_call_instruction(
                    method, std::move(arguments), method->type->return_type,
                    "static.method.call");
                return reference_result(call, method, method->type->return_type);
            }
        }
    }
    // A direct callee is resolved before its expression is lowered: the
    // expression form would emit a function-pointer bitcast the call does not
    // use, and a tile intrinsic must not reference the symbol it replaces.
    const auto* call_callee = expression.children[0].get();
    const auto callee_member_pointer =
        call_callee->kind == frontend::AstKind::BinaryExpression &&
                call_callee->children.size() >= 2 &&
                call_callee->children[1]
            ? sema_.cached_expression_type(*call_callee->children[1])
            : nullptr;
    // `(obj.*pm)()` binds the object only when `pm` is a pointer to member
    // function. A data member pointer may hold a function pointer instead, and
    // that is an ordinary indirect call through the loaded value.
    const bool member_pointer_call =
        call_callee->kind == frontend::AstKind::BinaryExpression &&
        (call_callee->text == ".*" || call_callee->text == "->*") &&
        (callee_member_pointer
             ? callee_member_pointer->is_member_pointer &&
                   callee_member_pointer->element &&
                   callee_member_pointer->element->kind ==
                       frontend::TypeKind::Function
             : (call_callee->labels.empty() ||
                call_callee->labels.front() == "member-pointer"));
    ir::Value* member_object_value = nullptr;
    ir::Function* direct_function = nullptr;
    if (!member_pointer_call &&
        expression.children[0]->kind == frontend::AstKind::Identifier) {
        // A template callee with a non-int deduction resolved to an
        // instantiated definition at analysis time (ADR 0031).
        const auto target = sema_.call_target(expression);
        direct_function = lookup_function(target.empty()
                                           ? expression.children[0]->text
                                           : std::string_view(target));
        if (!direct_function && !target.empty()) {
            direct_function = declaration_for_function(
                target, sema_.function_overload_type(target));
        }
    }
    if (direct_function) {
        const auto intrinsic = matrix_intrinsic(*direct_function);
        if (intrinsic != ir::Intrinsic::None) {
            return emit_matrix_intrinsic(expression, *direct_function, intrinsic);
        }
    }
    Expression callee;
    if (member_pointer_call) {
        if (call_callee->children.size() < 2 || !call_callee->children[0] ||
            !call_callee->children[1]) {
            return {};
        }
        if (call_callee->text == ".*") {
            auto object = emit_lvalue(*call_callee->children[0]);
            if (!object.value) {
                error(expression.location,
                      "member pointer call requires an object");
                return {};
            }
            member_object_value = object.value;
        } else {
            auto object = emit_expression(*call_callee->children[0]);
            if (!object.value || !object.type ||
                object.type->kind != ir::TypeKind::Pointer) {
                error(expression.location,
                      "member pointer arrow call requires a pointer");
                return {};
            }
            member_object_value = object.value;
        }
        callee = emit_expression(*call_callee->children[1]);
    } else if (direct_function) {
        callee = {direct_function, direct_function->type};
    } else {
        callee = emit_expression(*expression.children[0]);
    }
    if (!callee.value) {
        return {};
    }
    ir::TypePtr function_type = callee.type;
    if (function_type && function_type->kind == ir::TypeKind::Pointer) {
        function_type = function_type->element;
    }
    if (!function_type || function_type->kind != ir::TypeKind::Function) {
        error(expression.location, "called object is not a function");
        return {};
    }
    if (member_pointer_call) {
        if (function_type->parameters.empty() ||
            !function_type->parameters.front() ||
            function_type->parameters.front()->kind !=
                ir::TypeKind::Pointer) {
            error(expression.location,
                  "member pointer has no object parameter");
            return {};
        }
        auto* object_parameter = function_type->parameters.front();
        if (!member_object_value->type ||
            !ir::same_type(member_object_value->type, object_parameter)) {
            member_object_value = builder_.create(
                ir::Opcode::BitCast, object_parameter, {member_object_value},
                "member.object");
        }
    }
    const std::size_t parameter_offset = member_pointer_call ? 1u : 0u;
    std::vector<ir::Value*> arguments;
    const auto& argument_nodes = expression.children[1]->children;
    const auto convert_record_argument =
        [&](Expression argument, const frontend::AstNode& node,
            ir::TypePtr target) -> Expression {
        if (!argument.type || !target) {
            return argument;
        }
        if (target->kind == ir::TypeKind::Struct &&
            argument.type->kind != ir::TypeKind::Struct) {
            const auto record = ir_records_.find(target);
            if (record != ir_records_.end() && record->second) {
                std::vector<const frontend::AstNode*> conversion_arguments{&node};
                auto* constructor = select_constructor(
                    record->second->tag, conversion_arguments, 0);
                if (constructor && constructor->type &&
                    constructor->type->parameters.size() >= 2) {
                    auto value = emit_expression(node);
                    if (value.value) {
                        value.value = promote(
                            value.value, value.type,
                            constructor->type->parameters[1]);
                        auto* storage = builder_.create_alloca(
                            target, 0, "argument.temp");
                        auto* self = storage;
                        if (self->type !=
                            constructor->type->parameters[0]) {
                            self = builder_.create(
                                ir::Opcode::BitCast,
                                constructor->type->parameters[0], {self},
                                "argument.this");
                        }
                        create_call_instruction(
                            constructor, {self, value.value}, nullptr,
                            "argument.constructor");
                        auto* loaded = builder_.create_load(
                            target, storage, false, 0, "argument.record");
                        return {loaded, target};
                    }
                }
            }
        }
        if (argument.type->kind != ir::TypeKind::Struct ||
            (!ir::is_integer(target) && !ir::is_float(target))) {
            return argument;
        }
        const auto record = ir_records_.find(argument.type);
        if (record == ir_records_.end() || !record->second) {
            return argument;
        }
        auto* method = find_conversion_method(record->second->tag, target);
        if (method == nullptr) {
            return argument;
        }
        Expression self;
        if (argument.value->type &&
            argument.value->type->kind == ir::TypeKind::Pointer &&
            argument.value->type->element &&
            ir::same_type(argument.value->type->element, argument.type)) {
            self = {argument.value, argument.type};
        } else {
            auto* storage = builder_.create_alloca(argument.type, 0,
                                                   "argument.temp");
            builder_.create_store(argument.value, storage);
            self = {storage, argument.type};
        }
        if (!self.value) {
            return argument;
        }
        if (self.value->type != method->type->parameters[0]) {
            self.value = builder_.create(
                ir::Opcode::BitCast, method->type->parameters[0],
                {self.value}, "argument.this");
        }
        auto* call = create_call_instruction(
            method, {self.value}, method->type->return_type,
            "argument.conversion");
        return reference_result(call, method, method->type->return_type);
    };
    // A memory-class aggregate parameter is a hidden pointer to the parameter
    // object the caller builds (ADR 0066): `emit_by_value_argument` constructs it
    // from the argument's address for an lvalue, or materialises a prvalue into
    // it, and the callee owns and destroys it.
    ir::Function* metadata_function = direct_function;
    if (!metadata_function) {
        metadata_function = dynamic_cast<ir::Function*>(callee.value);
    }
    for (std::size_t index = 0; index < argument_nodes.size(); ++index) {
        if (!argument_nodes[index]) {
            continue;
        }
        bool reference_parameter = false;
        if (metadata_function) {
            const auto ast_type = function_ast_types_.find(metadata_function);
            if (ast_type != function_ast_types_.end() && ast_type->second &&
                index < ast_type->second->parameters.size() &&
                ast_type->second->parameters[index] &&
                ast_type->second->parameters[index]->is_reference) {
                reference_parameter = true;
            }
        }
        Expression argument;
        if (reference_parameter) {
            if (is_move_call(*argument_nodes[index])) {
                // std::move/std::forward names the source object; a reference
                // parameter binds that object, not a copy of its value.
                argument = emit_lvalue(*argument_nodes[index]);
            } else if (argument_nodes[index]->kind ==
                       frontend::AstKind::CallExpression) {
                auto value = emit_expression(*argument_nodes[index]);
                if (value.value && value.type &&
                    value.type->kind == ir::TypeKind::Struct) {
                    auto* storage = builder_.create_alloca(
                        value.type, 0, "argument.reference");
                    builder_.create_store(value.value, storage);
                    argument.value = storage;
                    argument.type = value.type;
                } else if (value.value && value.type &&
                           value.type->kind == ir::TypeKind::Pointer) {
                    // A call returning a reference already yields the address the
                    // parameter wants, so it is bound directly. Leaving the argument
                    // empty here dropped the *outer* call entirely: `head(pick(x))`
                    // emitted `pick` and never `head`, and the comparison consuming
                    // it then had a null operand.
                    argument.value = value.value;
                    argument.type = value.type;
                }
            } else {
                // Only an addressable argument is bound directly; an rvalue
                // bound to a const reference lives in a temporary.
                // The same binding rule as a member call: a cast to a reference
                // names the operand, so the parameter aliases it.
                const frontend::AstNode* bound = argument_nodes[index].get();
                if (bound->kind == frontend::AstKind::CastExpression &&
                    bound->children.size() > 1 && bound->children[1]) {
                    bound = bound->children[1].get();
                }
                const auto kind = bound->kind;
                const bool addressable =
                    kind == frontend::AstKind::Identifier ||
                    kind == frontend::AstKind::MemberExpression ||
                    kind == frontend::AstKind::SubscriptExpression ||
                    (kind == frontend::AstKind::UnaryExpression &&
                     bound->text == "*");
                if (addressable) {
                    argument = emit_lvalue(*bound);
                }
                if (!argument.value) {
                    auto value = emit_expression(*argument_nodes[index]);
                    if (value.value && value.type &&
                        value.type->kind == ir::TypeKind::Pointer) {
                        argument.value = value.value;
                        argument.type = value.type;
                    } else if (value.value && value.type) {
                        auto* storage = builder_.create_alloca(value.type, 0,
                                                             "argument.temporary");
                        builder_.create_store(value.value, storage);
                        argument = {storage, value.type};
                    }
                }
            }
        } else {
            const auto parameter_type =
                index + parameter_offset < function_type->parameters.size()
                    ? function_type->parameters[index + parameter_offset]
                    : nullptr;
            argument = emit_by_value_argument(
                *argument_nodes[index],
                frontend_parameter_type(metadata_function,
                                        index + parameter_offset),
                parameter_type);
        }
        if (!argument.value) {
            return {};
        }
        if (reference_parameter && argument.value->type) {
            argument.type = argument.value->type;
        }
        if (index + parameter_offset < function_type->parameters.size()) {
            const auto parameter_type =
                function_type->parameters[index + parameter_offset];
            // A reference parameter already holds the address its caller wants
            // to pass on; loading the referent and copying it would duplicate a
            // whole object for every call.
            const auto* argument_node = argument_nodes[index].get();
            const auto* reference_local =
                argument_node->kind == frontend::AstKind::Identifier
                    ? lookup_local(argument_node->text)
                    : nullptr;
            if (parameter_type && parameter_type->kind == ir::TypeKind::Pointer &&
                parameter_type->element &&
                parameter_type->element->kind == ir::TypeKind::Struct &&
                reference_local && reference_local->frontend_type &&
                reference_local->frontend_type->is_reference) {
                auto direct = emit_expression(*argument_node);
                if (direct.value) {
                    arguments.push_back(
                        promote(direct.value, direct.type, parameter_type));
                    continue;
                }
            }
            // A by-value aggregate parameter arrives here already converted to
            // the pointer to its parameter object (ADR 0066); every other
            // parameter takes the ordinary conversion and promotion.
            argument = convert_record_argument(
                argument, *argument_nodes[index],
                function_type->parameters[index + parameter_offset]);
            argument.value = promote(
                argument.value, argument.type,
                function_type->parameters[index + parameter_offset]);
            argument.type = function_type->parameters[index + parameter_offset];
        } else if (ir::is_integer(argument.type) &&
                   argument.type->bits < profile_.int_bits) {
            const auto promoted = module_->types().int_type(profile_.int_bits, true);
            argument.value = promote(argument.value, argument.type, promoted);
            argument.type = promoted;
        } else if (ir::is_float(argument.type) && argument.type->bits < 64) {
            const auto promoted = module_->types().float_type(64);
            argument.value = promote(argument.value, argument.type, promoted);
            argument.type = promoted;
        }
        arguments.push_back(argument.value);
    }
    if (direct_function) {
        const auto defaults = function_defaults_.find(direct_function);
        if (defaults != function_defaults_.end()) {
            for (std::size_t index = arguments.size();
                 index < function_type->parameters.size(); ++index) {
                if (index >= defaults->second.size() || !defaults->second[index]) {
                    break;
                }
                // A default argument is evaluated at the call site, but may name
                // the function's earlier parameters (`int call(Fn Fn, int y =
                // Fn(1))`). Bind those parameters to the already-emitted argument
                // values in a temporary scope so the default sees the callee's
                // parameters, not the caller's locals or the typedef they shadow.
                push_scope();
                for (std::size_t parameter = 0; parameter < index; ++parameter) {
                    if (parameter >= arguments.size() ||
                        parameter >= direct_function->parameters.size()) {
                        break;
                    }
                    const auto& parameter_name =
                        direct_function->parameters[parameter]->name;
                    if (parameter_name.empty()) {
                        continue;
                    }
                    auto* slot = builder_.create_alloca(
                        function_type->parameters[parameter], 0,
                        parameter_name + ".default.arg");
                    builder_.create_store(arguments[parameter], slot);
                    declare_local(parameter_name,
                                  LocalBinding{slot,
                                               function_type->parameters[parameter],
                                               nullptr});
                }
                auto value = emit_by_value_argument(
                    *defaults->second[index],
                    frontend_parameter_type(direct_function, index),
                    function_type->parameters[index]);
                pop_scope();
                if (!value.value) {
                    break;
                }
                arguments.push_back(
                    promote(value.value, value.type, function_type->parameters[index]));
            }
        }
    }
    if (member_pointer_call && member_object_value != nullptr) {
        arguments.insert(arguments.begin(), member_object_value);
    }
    auto* call = create_call_instruction(callee.value, arguments, function_type->return_type,
                                      "call");
    return reference_result(call, direct_function, function_type->return_type);
}

CIRGen::Expression CIRGen::emit_member_lvalue(const frontend::AstNode& expression) {
    if (expression.children.empty() || !expression.children.front()) {
        return {};
    }
    const bool arrow = !expression.labels.empty() && expression.labels.front() == "->";
    Expression base;
    ir::TypePtr record_type = nullptr;
    ir::Value* record_address = nullptr;
    const frontend::RecordInfo* source_record = nullptr;
    if (arrow) {
        base = arrow_base(*expression.children.front(), record_type);
        if (!base.value) {
            error(expression.location, "member access on a non-record pointer");
            return {};
        }
        record_address = base.value;
        if (expression.children.front()->kind ==
            frontend::AstKind::Identifier) {
            frontend::TypePtr pointer_frontend;
            if (auto* local = lookup_local(
                    expression.children.front()->text)) {
                pointer_frontend = local->frontend_type;
            } else {
                const auto found = globals_.find(
                    expression.children.front()->text);
                if (found != globals_.end()) {
                    const auto frontend =
                        global_frontend_types_.find(found->second);
                    if (frontend != global_frontend_types_.end()) {
                        pointer_frontend = frontend->second;
                    }
                }
            }
            if (pointer_frontend &&
                pointer_frontend->kind == frontend::TypeKind::Pointer &&
                pointer_frontend->element &&
                pointer_frontend->element->is_volatile) {
                base.is_volatile = true;
            }
        }
        const auto source = ir_records_.find(record_type);
        if (source != ir_records_.end()) {
            source_record = source->second;
        }
    } else {
        // The base needs an address, and `emit_lvalue` answers one for every
        // record shape: a declared object is its address, a reference-returning
        // call is the referent's address (ADR 0036), and a call (or overloaded
        // operator) that returns a record by value is materialised into a
        // temporary whose address is that value's home. Treating a by-value
        // call result as an address read the member through the first word of
        // the returned record -- `make().b` and `slot.load().first` read the
        // wrong word or faulted (G-227).
        base = emit_lvalue(*expression.children.front());
        if (!base.value || !base.type || base.type->kind != ir::TypeKind::Struct) {
            error(expression.location, "member access on a non-record value");
            return {};
        }
        record_type = base.type;
        record_address = base.value;
        const auto source = ir_records_.find(record_type);
        if (source != ir_records_.end()) {
            source_record = source->second;
        }
    }

    if (source_record) {
        const frontend::RecordInfo* selected_record = source_record;
        std::size_t field_index = selected_record->members.size();
        for (auto* current = source_record; current != nullptr;
             current = current->base && current->base->record
                           ? current->base->record.get()
                           : nullptr) {
            for (std::size_t index = 0; index < current->members.size();
                 ++index) {
                if (current->members[index].name == expression.text) {
                    field_index = index;
                    selected_record = current;
                    break;
                }
            }
            if (field_index < current->members.size()) {
                break;
            }
        }
        const auto& record = *selected_record;
        if (field_index >= record.members.size() || !record.members[field_index].type) {
            error(expression.location, "no member named '" + expression.text + "'");
            return {};
        }
        const auto& member = record.members[field_index];
        const auto offsets = sema_.record_member_offsets(record);
        const auto field_type = map_type(member.type);
        if (!field_type) {
            error(expression.location, "cannot map bit-field member type");
            return {};
        }
        auto* byte_type = module_->types().int_type(8, false);
        auto* byte_pointer = builder_.create(ir::Opcode::BitCast,
                                             module_->types().pointer_type(byte_type),
                                             {record_address}, "member.byte");
        auto* offset = module_->constant_int(int_type(),
                                             static_cast<std::int64_t>(offsets[field_index]));
        auto* address = builder_.create_gep(byte_type, byte_pointer, {offset}, false,
                                            "member");
        address->type = module_->types().pointer_type(field_type);
        Expression result{address, field_type};
        result.reference_member = member.type->is_reference;
        result.is_volatile = base.is_volatile || member.type->is_volatile;
        result.is_atomic = member.type->is_atomic;
        if (member.bit_field && member.bit_width > 0) {
            std::uint32_t bit_offset = 0;
            // In a union every member (including a bit-field) starts at offset
            // zero's bit zero; summing earlier widths is a struct layout rule.
            if (!record.is_union) {
                for (std::size_t index = 0; index < field_index; ++index) {
                    if (record.members[index].bit_field &&
                        offsets[index] == offsets[field_index] &&
                        record.members[index].bit_width > 0) {
                        bit_offset += record.members[index].bit_width;
                    }
                }
            }
            result.bit_field = true;
            result.bit_offset = bit_offset;
            result.bit_width = member.bit_width;
        }
        return result;
    }

    std::size_t field_index = record_type->field_names.size();
    for (std::size_t index = 0; index < record_type->field_names.size(); ++index) {
        if (record_type->field_names[index] == expression.text) {
            field_index = index;
            break;
        }
    }
    if (field_index >= record_type->fields.size()) {
        error(expression.location, "no member named '" + expression.text + "'");
        return {};
    }
    auto* zero = module_->constant_int(int_type(), 0);
    auto* index_value = module_->constant_int(int_type(),
                                              static_cast<std::int64_t>(field_index));
    auto* address = builder_.create_gep(record_type, record_address, {zero, index_value},
                                        false, "member");
    address->type = module_->types().pointer_type(record_type->fields[field_index]);
    Expression result{address, record_type->fields[field_index]};
    result.is_volatile = base.is_volatile;
    return result;
}

CIRGen::Expression CIRGen::emit_implicit_member_lvalue(std::string_view name) {
    auto* self = lookup_local("this");
    if (!current_class_ || !self || !self->type || self->type->kind != ir::TypeKind::Pointer) {
        return {};
    }
    std::size_t index = current_class_->members.size();
    const frontend::RecordInfo* owner = current_class_;
    for (auto* current = current_class_; current != nullptr;
         current = current->base && current->base->record
                       ? current->base->record.get()
                       : nullptr) {
        for (std::size_t member_index = 0; member_index < current->members.size();
             ++member_index) {
            if (current->members[member_index].name == name) {
                index = member_index;
                owner = current;
                break;
            }
        }
        if (index < current->members.size()) {
            break;
        }
    }
    if (index >= owner->members.size() || !owner->members[index].type) {
        return {};
    }
    // A polymorphic record's IR struct carries hidden fields (the vptr, and the
    // base subobject), so its field index is not the frontend member index. Map
    // the member type directly; the byte offset below already accounts for them.
    const auto field_type = map_type(owner->members[index].type);
    if (!field_type) {
        return {};
    }
    const auto offsets = sema_.record_member_offsets(*owner);
    auto* self_value = current_this_;
    if (self_value == nullptr) {
        self_value =
            builder_.create_load(self->type, self->address, false, 0, "this.load");
    }
    auto* byte_type = module_->types().int_type(8, false);
    auto* byte_pointer = current_this_byte_;
    if (byte_pointer == nullptr) {
        byte_pointer = builder_.create(
            ir::Opcode::BitCast, module_->types().pointer_type(byte_type), {self_value},
            "this.byte");
    }
    auto* offset =
        module_->constant_int(int_type(), static_cast<std::int64_t>(offsets[index]));
    auto* address =
        builder_.create_gep(byte_type, byte_pointer, {offset}, false, "this.member");
    address->type = module_->types().pointer_type(field_type);
    Expression result{address, field_type};
    result.reference_member = owner->members[index].type->is_reference;
    result.is_atomic = owner->members[index].type->is_atomic;
    const auto& implicit = owner->members[index];
    if (implicit.bit_field && implicit.bit_width > 0) {
        std::uint32_t bit_offset = 0;
        if (!owner->is_union) {
            for (std::size_t previous = 0; previous < index; ++previous) {
                if (owner->members[previous].bit_field &&
                    offsets[previous] == offsets[index] &&
                    owner->members[previous].bit_width > 0) {
                    bit_offset += owner->members[previous].bit_width;
                }
            }
        }
        result.bit_field = true;
        result.bit_offset = bit_offset;
        result.bit_width = implicit.bit_width;
    }
    return result;
}

bool CIRGen::method_is_virtual(const frontend::RecordInfo& record,
                               std::string_view name) const {
    for (auto* current = &record; current != nullptr;
         current = current->base && current->base->record
                       ? current->base->record.get()
                       : nullptr) {
        for (const auto& method : current->methods) {
            if (method.name == name && method.is_virtual) {
                return true;
            }
        }
    }
    return false;
}

std::vector<CIRGen::VirtualSlot> CIRGen::virtual_slots(
    const frontend::RecordInfo& record) const {
    std::vector<VirtualSlot> slots;
    if (record.base && record.base->record) {
        slots = virtual_slots(*record.base->record);
    }
    for (const auto& method : record.methods) {
        if (!method.is_virtual) {
            continue;
        }
        VirtualSlot slot;
        if (method.name.starts_with("~")) {
            // Every class has the one destructor slot; the name differs per class
            // but the slot identity is the destructor itself.
            slot.name = "~";
        } else {
            slot.name = method.name;
            slot.is_const = method.is_const;
            slot.signature = overload_signature_key(method.type);
        }
        if (std::find(slots.begin(), slots.end(), slot) == slots.end()) {
            slots.push_back(std::move(slot));
        }
    }
    return slots;
}

int CIRGen::virtual_slot(const frontend::RecordInfo& record,
                         const VirtualSlot& slot) const {
    const auto slots = virtual_slots(record);
    for (std::size_t index = 0; index < slots.size(); ++index) {
        if (slots[index] == slot) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int CIRGen::virtual_slot_for_method(const frontend::RecordInfo& record,
                                    ir::Function* method,
                                    std::string_view name,
                                    int is_const_mode) const {
    if (method == nullptr) {
        return -1;
    }
    if (name.starts_with("~")) {
        return virtual_slot(record, VirtualSlot{"~", false, std::string{}});
    }
    const auto ast_type = function_ast_types_.find(method);
    if (ast_type == function_ast_types_.end() || !ast_type->second) {
        return -1;
    }
    const auto signature = overload_signature_key(ast_type->second);
    if (is_const_mode >= 0) {
        return virtual_slot(
            record, VirtualSlot{std::string(name), is_const_mode == 1, signature});
    }
    // A lone virtual member is not split by constness in the method tables, so
    // its call site does not know the constness the slot carries. The signature
    // identifies the slot unless the class also declares a const/non-const pair,
    // which only a ranked call can reach and which passes its answer above.
    int found = -1;
    const auto slots = virtual_slots(record);
    for (std::size_t index = 0; index < slots.size(); ++index) {
        if (slots[index].name != name || slots[index].signature != signature) {
            continue;
        }
        if (found >= 0) {
            return -1;
        }
        found = static_cast<int>(index);
    }
    return found;
}

// The spelling a scalar's descriptor is keyed and named by. Only the kinds the
// language has without a class are covered, which is what `typeid(int)` needs.
std::string scalar_type_name(const frontend::Type& type) {
    auto name = std::string{};
    switch (type.kind) {
        case frontend::TypeKind::Void:
            name = "void";
            break;
        case frontend::TypeKind::Bool:
            name = "bool";
            break;
        case frontend::TypeKind::Char:
            name = "char";
            break;
        case frontend::TypeKind::Int:
            // The language has one integer kind here, so the spelling is the
            // common one; a distinct long descriptor is not distinguished.
            name = "int";
            break;
        case frontend::TypeKind::Float:
            name = "float";
            break;
        case frontend::TypeKind::Double:
            name = "double";
            break;
        case frontend::TypeKind::Pointer:
            name = "pointer";
            break;
        default:
            name = "unknown";
            break;
    }
    // The spelling is also the symbol suffix, so it carries no space: the
    // assembler rejects a symbol it cannot lex.
    if (type.is_unsigned && name != "pointer" && name != "unknown") {
        name = "unsigned_" + name;
    }
    return name;
}
ir::GlobalVariable* CIRGen::ensure_scalar_typeinfo(std::string_view name) {
    const auto key = std::string(name);
    const auto cached = scalar_typeinfos_.find(key);
    if (cached != scalar_typeinfos_.end() && cached->second) {
        return cached->second;
    }
    const auto i32 = int_type();
    std::vector<std::uint8_t> name_bytes(key.begin(), key.end());
    name_bytes.push_back(0);
    const auto name_type = module_->types().array_type(
        module_->types().int_type(8), name_bytes.size());
    auto* type_name = module_->add_global("_ZTS" + key, name_type, true, 1);
    type_name->weak = true;
    type_name->initializer = module_->constant_data_array(name_type, std::move(name_bytes));

    // The same layout a class descriptor has: vtable pointer, name pointer,
    // flags, and a base word that stays zero because a scalar has no base.
    const auto words = module_->types().array_type(i32, 4);
    auto* typeinfo = module_->add_global("_ZTI" + key, words, true, 4);
    typeinfo->weak = true;
    scalar_typeinfos_[key] = typeinfo;
    auto* zero = module_->constant_int(i32, 0);
    typeinfo->initializer =
        module_->constant_address_array(words, {zero, type_name, zero, zero});
    return typeinfo;
}
ir::GlobalVariable* CIRGen::ensure_typeinfo(const frontend::RecordInfo& record) {
    const auto cached = typeinfo_globals_.find(&record);
    if (cached != typeinfo_globals_.end() && cached->second) {
        return cached->second;
    }
    const auto i32 = int_type();
    std::vector<std::uint8_t> name_bytes(record.tag.begin(), record.tag.end());
    name_bytes.push_back(0);
    const auto name_type = module_->types().array_type(
        module_->types().int_type(8), name_bytes.size());
    auto* name = module_->add_global(type_symbol(record, "_ZTS"), name_type, true, 1);
    name->weak = true;
    name->initializer = module_->constant_data_array(name_type, std::move(name_bytes));

    // type_info layout: vtable pointer, name pointer, flags. A class that
    // derives from another adds the base typeinfo as a fourth word, the
    // single-inheritance form, so dynamic_cast can walk the chain.
    const auto words = module_->types().array_type(i32, 4);
    auto* typeinfo = module_->add_global(type_symbol(record, "_ZTI"), words, true, 4);
    typeinfo->weak = true;
    typeinfo_globals_[&record] = typeinfo;
    ir::GlobalVariable* base = nullptr;
    if (record.base && record.base->kind == frontend::TypeKind::Record &&
        record.base->record) {
        base = ensure_typeinfo(*record.base->record);
    }
    auto* zero = module_->constant_int(i32, 0);
    typeinfo->initializer = module_->constant_address_array(
        words, {zero, name, zero,
                base ? static_cast<ir::Value*>(base) : static_cast<ir::Value*>(zero)});
    return typeinfo;
}

ir::GlobalVariable* CIRGen::ensure_vtable(const frontend::RecordInfo& record) {
    const auto cached = vtable_globals_.find(&record);
    if (cached != vtable_globals_.end() && cached->second) {
        return cached->second;
    }
    const auto slots = virtual_slots(record);
    if (slots.empty()) {
        return nullptr;
    }
    // Word 0 is the typeinfo address and the object's vptr points at word 1,
    // so virtual slot k is at vptr + 4*k and the RTTI pointer at vptr - 4.
    const auto count = slots.size() + 1;
    const auto table_type = module_->types().array_type(int_type(), count);
    auto* table = module_->add_global(type_symbol(record, "_ZTV"), table_type, true, 4);
    table->weak = true;
    table->initializer = module_->constant_address_array(
        table_type, std::vector<ir::Value*>(count, module_->constant_int(int_type(), 0)));
    vtable_globals_[&record] = table;
    pending_vtables_.push_back({&record, table});
    return table;
}

ir::Function* CIRGen::vtable_slot_implementation(const frontend::RecordInfo& record,
                                                 const VirtualSlot& slot) {
    const bool destructor_slot = slot.name == "~";
    for (auto* current = &record; current != nullptr;
         current = current->base && current->base->record
                       ? current->base->record.get()
                       : nullptr) {
        if (destructor_slot) {
            if (auto* implementation = ensure_member_destructor(current)) {
                return implementation;
            }
        }
        const auto methods = class_methods_.find(current->tag);
        if (methods == class_methods_.end()) {
            continue;
        }
        // A name declared once keeps its plain key, an overload set is keyed by
        // its signature, and a const overload pair adds the constness suffix.
        // Trying the exact signature key first, then the lone-method key whose
        // recorded signature still has to match, finds the override a base slot
        // names and skips a same-name derived function with another signature.
        std::vector<std::string> keys;
        keys.push_back(method_key_of(slot.name, slot.is_const));
        if (slot.is_const) {
            const auto plain = std::string(slot.name);
            keys.push_back(plain);
        }
        for (const auto& key : keys) {
            if (const auto exact = methods->second.find(key + "#" + slot.signature);
                exact != methods->second.end()) {
                if (exact->second->declaration) {
                    for (const auto& method : current->methods) {
                        if (method.name == slot.name && method.is_pure) {
                            return nullptr;
                        }
                    }
                }
                return exact->second;
            }
            const auto lone = methods->second.find(key);
            if (lone == methods->second.end()) {
                continue;
            }
            const auto ast_type = function_ast_types_.find(lone->second);
            if (ast_type == function_ast_types_.end() || !ast_type->second ||
                overload_signature_key(ast_type->second) != slot.signature) {
                continue;
            }
            if (lone->second->declaration) {
                for (const auto& method : current->methods) {
                    if (method.name == slot.name && method.is_pure) {
                        return nullptr;
                    }
                }
            }
            // A declaration may be defined in another translation unit. The
            // vtable references it so the linker resolves the slot; treating it
            // as absent emitted a null slot and made the call jump to zero.
            return lone->second;
        }
        if (destructor_slot) {
            for (const auto& candidate : methods->second) {
                if (candidate.first.starts_with("~")) {
                    return candidate.second;
                }
            }
        }
    }
    return nullptr;
}

void CIRGen::finalize_vtables() {
    for (auto& pending : pending_vtables_) {
        if (!pending.record || !pending.table || !pending.table->initializer) {
            continue;
        }
        auto* words = static_cast<ir::ConstantAddressArray*>(pending.table->initializer);
        if (words->elements.empty()) {
            continue;
        }
        words->elements[0] = ensure_typeinfo(*pending.record);
        const auto slots = virtual_slots(*pending.record);
        for (std::size_t index = 0; index < slots.size() &&
                                    index + 1 < words->elements.size();
             ++index) {
            if (auto* implementation =
                    vtable_slot_implementation(*pending.record, slots[index])) {
                words->elements[index + 1] = implementation;
            } else {
                words->elements[index + 1] = module_->constant_int(int_type(), 0);
            }
        }
    }
}

void CIRGen::emit_vtable_init(ir::Value* object, ir::TypePtr type) {
    if (!object || !type || type->kind != ir::TypeKind::Struct) {
        return;
    }
    const auto entry = ir_records_.find(type);
    if (entry == ir_records_.end() || !entry->second ||
        !entry->second->polymorphic) {
        return;
    }
    auto* table = ensure_vtable(*entry->second);
    if (!table) {
        return;
    }
    const auto byte_type = module_->types().int_type(8);
    auto* table_pointer = builder_.create(
        ir::Opcode::BitCast, module_->types().pointer_type(byte_type), {table},
        "vtable");
    // The vptr points at the first virtual entry, which is one pointer past
    // the descriptor slot -- and a pointer is not always four bytes. A literal 4
    // here put the vptr two words into a 16-bit vtable, so every dynamic read
    // landed one slot off (ADR 0037).
    const auto descriptor_bytes = static_cast<std::int64_t>(
        target::get_target(module_->target()).pointer_bits / 8);
    auto* functions = builder_.create_gep(
        byte_type, table_pointer,
        {module_->constant_int(int_type(), descriptor_bytes)}, false,
        "vtable.functions");
    auto* zero = module_->constant_int(int_type(), 0);
    auto* vptr_slot = builder_.create_gep(type, object, {zero, zero}, false,
                                          "vptr.slot");
    vptr_slot->type = module_->types().pointer_type(
        module_->types().pointer_type(byte_type));
    builder_.create_store(functions, vptr_slot);
}

CIRGen::Expression CIRGen::emit_implicit_member(std::string_view name,
                                                const frontend::SourceLocation& location) {
    auto address = emit_implicit_member_lvalue(name);
    if (!address.value || !address.type) {
        return {};
    }
    if (address.bit_field) {
        if (address.is_atomic) {
            error(location, "'_Atomic' cannot be applied to a bit-field");
            return {};
        }
        if (!address.value->type || !address.value->type->element) {
            error(location, "bit-field has no storage type");
            return {};
        }
        // Implicit member access uses the same width/sign metadata as `this->a`
        // and `object.a`: read the storage unit and shift by the field's bit
        // offset instead of loading the whole unit.
        auto* value = read_bitfield(address);
        Expression result{value, address.type};
        result.bit_field_value = true;
        result.bit_width = address.bit_width;
        return result;
    }
    if (address.type->kind == ir::TypeKind::Array) {
        auto* zero = module_->constant_int(int_type(), 0);
        auto* decay = builder_.create_gep(address.type, address.value, {zero, zero},
                                          false, std::string(name) + ".decay");
        decay->type = module_->types().pointer_type(address.type->element);
        return {decay, decay->type};
    }
    if (address.reference_member && address.type &&
        address.type->kind == ir::TypeKind::Pointer && address.type->element) {
        auto* pointer = builder_.create_load(address.type, address.value, false, 0,
                                             std::string(name) + ".ref");
        return {builder_.create_load(address.type->element, pointer, false, 0,
                                     std::string(name) + ".ref.load"),
                address.type->element};
    }
    if (address.is_atomic) {
        return emit_atomic_load(address, location);
    }
    return {builder_.create_load(address.type, address.value, false, 0,
                                 std::string(name) + ".load"),
            address.type};
}

ir::Function* CIRGen::find_conversion_method(const std::string& tag,
                                             ir::TypePtr target) const {
    if (!target) {
        return nullptr;
    }
    const auto methods = class_methods_.find(tag);
    if (methods == class_methods_.end()) {
        return nullptr;
    }
    // A conversion operator's key is its declaration spelling, `operator T`
    // with a space; the symbol operators (`operator=`, `operator+`) carry no
    // space and are not conversions. A const overload adds `#const`.
    const auto is_conversion = [](const std::string& key) {
        const auto hash = key.find('#');
        const auto name = key.substr(0, hash);
        return name.starts_with("operator ");
    };
    const auto score = [&](const ir::Function* function) -> int {
        if (!function || !function->type || !function->type->return_type) {
            return -1;
        }
        const auto result = function->type->return_type;
        if (ir::same_type(result, target)) {
            return 0;
        }
        if (target->kind == ir::TypeKind::Integer) {
            if (ir::is_integer(result) || result->kind == ir::TypeKind::Pointer) {
                return 1;
            }
            return -1;
        }
        if (ir::is_float(target)) {
            return ir::is_float(result) ? 1 : -1;
        }
        if (target->kind == ir::TypeKind::Pointer) {
            return result->kind == ir::TypeKind::Pointer ? 1 : -1;
        }
        if (target->kind == ir::TypeKind::Struct) {
            return result->kind == ir::TypeKind::Struct ? 1 : -1;
        }
        return -1;
    };
    ir::Function* best = nullptr;
    int best_score = 100;
    for (const auto& [key, function] : methods->second) {
        if (!is_conversion(key)) {
            continue;
        }
        const auto rank = score(function);
        if (rank >= 0 && rank < best_score) {
            best = function;
            best_score = rank;
        }
    }
    if (best) {
        return best;
    }
    // Historical fallback for a conversion whose return type was not recorded:
    // the names the pre-template code looked up directly.
    std::vector<std::string> names;
    if (target->kind == ir::TypeKind::Integer && target->bits == 1) {
        names = {"operator bool", "operator int"};
    } else if (ir::is_integer(target)) {
        names = {"operator int", "operator long", "operator long long",
                 "operator char", "operator short", "operator bool"};
    } else if (ir::is_float(target)) {
        names = {"operator double", "operator float", "operator long double"};
    }
    for (const auto& name : names) {
        const auto found = methods->second.find(name);
        if (found != methods->second.end() && found->second) {
            return found->second;
        }
    }
    return nullptr;
}

ir::Function* CIRGen::find_method(const std::string& tag,
                                       const std::string& name,
                                       bool want_const) const {
    const auto methods = class_methods_.find(tag);
    if (methods == class_methods_.end()) {
        return nullptr;
    }
    const auto& table = methods->second;
    const auto const_key = name + "#const";
    if (want_const) {
        const auto found = table.find(const_key);
        if (found != table.end() && found->second) {
            return found->second;
        }
    }
    const auto plain = table.find(name);
    if (plain != table.end() && plain->second) {
        return plain->second;
    }
    const auto only = table.find(const_key);
    return only != table.end() ? only->second : nullptr;
}

ir::Function* CIRGen::find_method_overload(
    const std::string& tag, const std::string& name, bool is_const,
    const frontend::TypePtr& function_type) const {
    if (!function_type ||
        function_type->kind != frontend::TypeKind::Function) {
        return nullptr;
    }
    const auto methods = class_method_signatures_.find(tag);
    if (methods == class_method_signatures_.end()) {
        return nullptr;
    }
    auto key = method_key_of(name, is_const);
    key += "#";
    key += overload_signature_key(function_type);
    const auto found = methods->second.find(key);
    return found == methods->second.end() ? nullptr : found->second;
}

CIRGen::Expression CIRGen::emit_member(const frontend::AstNode& expression) {    auto address = emit_member_lvalue(expression);
    if (!address.value) {
        return {};
    }
    if (address.bit_field) {
        if (address.is_atomic) {
            error(expression.location, "'_Atomic' cannot be applied to a bit-field");
            return {};
        }
        if (!address.value->type || !address.value->type->element) {
            error(expression.location, "bit-field has no storage type");
            return {};
        }
        auto* value = read_bitfield(address);
        Expression result{value, address.type};
        result.bit_field_value = true;
        result.bit_width = address.bit_width;
        return result;
    }
    if (address.type && address.type->kind == ir::TypeKind::Array) {
        auto* zero = module_->constant_int(int_type(), 0);
        auto* decay = builder_.create_gep(address.type, address.value, {zero, zero}, false,
                                          "member.decay");
        decay->type = module_->types().pointer_type(address.type->element);
        return {decay, decay->type};
    }
    if (address.reference_member && address.type &&
        address.type->kind == ir::TypeKind::Pointer && address.type->element) {
        auto* pointer = builder_.create_load(address.type, address.value, false, 0,
                                             "member.reference");
        return {builder_.create_load(address.type->element, pointer, false, 0,
                                     "member.reference.load"),
                address.type->element};
    }
    if (!address.type) {
        error(expression.location, "member type is unknown");
        return {};
    }
    if (address.is_atomic) {
        return emit_atomic_load(address, expression.location);
    }
    // An aggregate member is a value like any other: the backend copies it out
    // of the object into the value's frame slot.
    const auto aggregate = address.type->kind == ir::TypeKind::Struct ||
                           address.type->kind == ir::TypeKind::Union;
    return {builder_.create_load(address.type, address.value,
                                 address.is_volatile, 0,
                                 aggregate ? "member.aggregate" : "member.load"),
            address.type};
}

CIRGen::Expression CIRGen::emit_member_pointer_data(
    const frontend::AstNode& expression) {
    if (expression.kind != frontend::AstKind::BinaryExpression ||
        expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1] ||
        (expression.text != ".*" && expression.text != "->*")) {
        return {};
    }
    const auto member_type =
        sema_.cached_expression_type(*expression.children[1]);
    if (!member_type || !member_type->is_member_pointer ||
        !member_type->element ||
        member_type->element->kind == frontend::TypeKind::Function) {
        return {};
    }
    auto address = emit_lvalue(expression);
    if (!address.value || !address.type) {
        return {};
    }
    if (address.type->kind == ir::TypeKind::Array) {
        auto* zero = module_->constant_int(int_type(), 0);
        auto* decay = builder_.create_gep(address.type, address.value,
                                          {zero, zero}, false, "member.decay");
        decay->type = module_->types().pointer_type(address.type->element);
        return {decay, decay->type};
    }
    if (address.is_atomic) {
        return emit_atomic_load(address, expression.location);
    }
    const bool aggregate = address.type->kind == ir::TypeKind::Struct ||
                           address.type->kind == ir::TypeKind::Union;
    return {builder_.create_load(address.type, address.value,
                                 address.is_volatile, 0,
                                 aggregate ? "member.aggregate" : "member.load"),
            address.type};
}

// Calls a member operator with the already-emitted object address, so a
// binary operator resolves the same way whether its left operand is a name or
// an expression such as `*this`.
// Calls a member operator that takes no argument, such as `operator*`, on an
// already-emitted object address. `as_address` returns the address the operator
// produced when it returns a reference, which is what an lvalue context needs.
CIRGen::Expression CIRGen::unary_operator_call(ir::Function* method_function,
                                               Expression self,
                                               bool as_address) {
    if (!self.value || method_function->type->parameters.empty()) {
        return {};
    }
    if (self.value->type != method_function->type->parameters[0]) {
        self.value = builder_.create(ir::Opcode::BitCast,
                                     method_function->type->parameters[0],
                                     {self.value}, "op.this");
    }
    auto* call = create_call_instruction(method_function, {self.value},
                                         method_function->type->return_type,
                                         "operator.call");
    const auto returned = method_function->type->return_type;
    if (returned && returned->kind == ir::TypeKind::Pointer && returned->element) {
        if (as_address) {
            return {call, returned->element};
        }
        return {builder_.create_load(returned->element, call, false, 0,
                                     "operator.load"),
                returned->element};
    }
    return {call, returned};
}

// A record that overloads `operator*` answers a dereference with that member;
// `nullptr` means the operand is not such a record.
ir::Function* CIRGen::dereference_overload(const Expression& object) {
    if (!object.value || !object.type) {
        return nullptr;
    }
    const auto record = ir_records_.find(object.type);
    if (record == ir_records_.end() || !record->second) {
        return nullptr;
    }
    const auto methods = class_methods_.find(record->second->tag);
    if (methods == class_methods_.end()) {
        return nullptr;
    }
    const auto method = methods->second.find("operator*");
    return method == methods->second.end() ? nullptr : method->second;
}

// A record that overloads `operator->` answers `owner->member` with that member;
// `nullptr` means the operand is not such a record.
ir::Function* CIRGen::arrow_overload(const Expression& object) {
    if (!object.value || !object.type) {
        return nullptr;
    }
    const auto record = ir_records_.find(object.type);
    if (record == ir_records_.end() || !record->second) {
        return nullptr;
    }
    const auto methods = class_methods_.find(record->second->tag);
    if (methods == class_methods_.end()) {
        return nullptr;
    }
    const auto method = methods->second.find("operator->");
    return method == methods->second.end() ? nullptr : method->second;
}

// Resolves the base of `a->member`: a pointer to a record, or the call an
// overloaded `operator->` makes. `record_type` receives the record whose member
// is named. Returns an empty expression when the base is neither.
CIRGen::Expression CIRGen::arrow_base(const frontend::AstNode& operand,
                                      ir::TypePtr& record_type) {
    auto base = emit_expression(operand);
    if (!base.value || !base.type) {
        return {};
    }
    if (base.type->kind == ir::TypeKind::Pointer && base.type->element &&
        base.type->element->kind == ir::TypeKind::Struct) {
        record_type = base.type->element;
        return base;
    }
    auto* overload = arrow_overload(base);
    if (overload == nullptr || overload->type->parameters.empty()) {
        return {};
    }
    auto object = emit_lvalue(operand);
    if (!object.value) {
        return {};
    }
    if (object.value->type != overload->type->parameters[0]) {
        object.value = builder_.create(ir::Opcode::BitCast,
                                       overload->type->parameters[0],
                                       {object.value}, "arrow.this");
    }
    base.value = create_call_instruction(overload, {object.value},
                                         overload->type->return_type,
                                         "arrow.call");
    base.type = overload->type->return_type;
    if (base.type && base.type->kind == ir::TypeKind::Pointer &&
        base.type->element && base.type->element->kind == ir::TypeKind::Struct) {
        record_type = base.type->element;
        return base;
    }
    return {};
}

CIRGen::Expression CIRGen::binary_operator_call(ir::Function* method_function,
                                                Expression self,
                                                const frontend::AstNode& right) {
    const auto ast_type = function_ast_types_.find(method_function);
    const frontend::TypePtr declared_argument =
        ast_type != function_ast_types_.end() && ast_type->second &&
                !ast_type->second->parameters.empty()
            ? ast_type->second->parameters.front()
            : nullptr;
    const bool reference_argument =
        declared_argument && declared_argument->is_reference;
    auto argument = reference_argument
                        ? emit_lvalue(right)
                        : emit_by_value_argument(
                              right, declared_argument,
                              method_function->type->parameters.size() > 1
                                  ? method_function->type->parameters[1]
                                  : nullptr);
    if (!self.value || !argument.value) {
        return {};
    }
    if (reference_argument && argument.value->type) {
        argument.type = argument.value->type;
    }
    if (self.value->type != method_function->type->parameters[0]) {
        self.value = builder_.create(ir::Opcode::BitCast,
                                     method_function->type->parameters[0],
                                     {self.value}, "op.this");
    }
    if (method_function->type->parameters.size() > 1) {
        argument.value = promote(argument.value, argument.type,
                                 method_function->type->parameters[1]);
    }
    auto* call = create_call_instruction(
        method_function, {self.value, argument.value},
        method_function->type->return_type, "operator.call");
    return {call, method_function->type->return_type};
}
CIRGen::Expression CIRGen::subscript_operator(ir::Function* function,
                                              Expression self,
                                              const frontend::AstNode& index_node,
                                              bool as_address) {
    auto index = emit_expression(index_node);
    if (!self.value || !index.value) {
        return {};
    }
    if (self.value->type != function->type->parameters[0]) {
        self.value = builder_.create(ir::Opcode::BitCast,
                                     function->type->parameters[0], {self.value},
                                     "subscript.this");
    }
    std::vector<ir::Value*> arguments{self.value};
    if (index.value->type != function->type->parameters[1]) {
        index.value = promote(index.value, index.type, function->type->parameters[1]);
    }
    arguments.push_back(index.value);
    auto* call = create_call_instruction(function, std::move(arguments),
                                         function->type->return_type, "subscript.call");
    if (function->type->return_type &&
        function->type->return_type->kind != ir::TypeKind::Pointer) {
        error(index_node.location, "operator[] does not return a reference");
        return {};
    }
    if (as_address) {
        // An lvalue result is an address typed as the element it names, the
        // same shape emit_lvalue produces for a member or an array element.
        return {call, function->type->return_type->element};
    }
    const auto ast_type = function_ast_types_.find(function);
    if (ast_type != function_ast_types_.end() && ast_type->second &&
        ast_type->second->return_type &&
        ast_type->second->return_type->is_reference &&
        function->type->return_type->kind == ir::TypeKind::Pointer) {
        return {builder_.create_load(function->type->return_type->element, call,
                                     false, 0, "subscript.load"),
                function->type->return_type->element};
    }
    return {call, function->type->return_type};
}
// Emits the begin()/end() form of a range-for. Returns false when the loop
// could not be built, so the caller can fall back to the array form.
bool CIRGen::emit_range_for_class(const frontend::AstNode& statement,
                                  ir::Function& begin_method,
                                  ir::Function& end_method,
                                  const std::string& value_name,
                                  bool bound_by_reference,
                                  ir::TypePtr element_ir,
                                  frontend::TypePtr element_type) {
    auto self = emit_lvalue(*statement.children[2]);
    if (!self.value) {
        return false;
    }
    const auto pointer_type = begin_method.type->return_type;
    auto* cursor = builder_.create_alloca(pointer_type, 0, "range.cursor");
    auto* limit = builder_.create_alloca(pointer_type, 0, "range.limit");
    const auto self_argument = [&]() -> ir::Value* {
        if (self.value->type == begin_method.type->parameters[0]) {
            return self.value;
        }
        return builder_.create(ir::Opcode::BitCast, begin_method.type->parameters[0],
                               {self.value}, "range.this");
    };
    builder_.create_store(
        create_call_instruction(&begin_method, {self_argument()}, pointer_type,
                                "range.begin"),
        cursor);
    builder_.create_store(
        create_call_instruction(&end_method, {self_argument()}, pointer_type,
                                "range.end"),
        limit);
    auto* value_address = builder_.create_alloca(
        bound_by_reference ? module_->types().pointer_type(element_ir) : element_ir, 0,
        value_name + ".range");
    declare_local(value_name,
                  LocalBinding{value_address,
                               bound_by_reference
                                   ? module_->types().pointer_type(element_ir)
                                   : element_ir,
                               element_type});
    auto* condition_block = current_function_->add_block("range.cond");
    auto* body_block = current_function_->add_block("range.body");
    auto* advance_block = current_function_->add_block("range.inc");
    auto* end_block = current_function_->add_block("range.end");
    emit_branch(condition_block);
    builder_.set_insert_point(condition_block);
    auto* current = builder_.create_load(pointer_type, cursor, false, 0, "range.at");
    auto* finished = builder_.create_load(pointer_type, limit, false, 0, "range.stop");
    auto* condition =
        builder_.create_icmp(ir::ICmpPredicate::Ne, current, finished, "range.cmp");
    emit_conditional_branch(condition, body_block, end_block);
    builder_.set_insert_point(body_block);
    if (bound_by_reference) {
        builder_.create_store(current, value_address);
    } else {
        builder_.create_store(
            builder_.create_load(element_ir, current, false, 0, "range.load"),
            value_address);
    }
    break_targets_.push_back({end_block, local_cleanups_.size()});
    continue_targets_.push_back({advance_block, local_cleanups_.size()});
    emit_statement(*statement.children[3]);
    break_targets_.pop_back();
    continue_targets_.pop_back();
    emit_branch(advance_block);
    builder_.set_insert_point(advance_block);
    auto* next = builder_.create_gep(
        element_ir, builder_.create_load(pointer_type, cursor, false, 0, "range.old"),
        {module_->constant_int(int_type(), 1)}, false, "range.next");
    builder_.create_store(next, cursor);
    emit_branch(condition_block);
    builder_.set_insert_point(end_block);
    return true;
}
CIRGen::Expression CIRGen::emit_subscript(const frontend::AstNode& expression) {
    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    if (expression.children[0]->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(expression.children[0]->text)) {
            // A reference to a record names the record, so s[i] on a
            // reference parameter reaches operator[] like a direct object.
            const auto object_type = record_object_type(local->frontend_type);
            if (object_type && object_type->kind == frontend::TypeKind::Record &&
                object_type->record) {
                const auto methods = class_methods_.find(object_type->record->tag);
                if (methods != class_methods_.end()) {
                    const auto method = methods->second.find("operator[]");
                    if (method != methods->second.end()) {
                        auto self = emit_lvalue(*expression.children[0]);
                        auto index = emit_expression(*expression.children[1]);
                        if (self.value && index.value) {
                            auto* function = method->second;
                            if (self.value->type !=
                                function->type->parameters[0]) {
                                self.value = builder_.create(
                                    ir::Opcode::BitCast,
                                    function->type->parameters[0], {self.value},
                                    "subscript.this");
                            }
                            std::vector<ir::Value*> arguments{self.value};
                            if (index.value->type !=
                                    function->type->parameters[1]) {
                                index.value = promote(
                                    index.value, index.type,
                                    function->type->parameters[1]);
                            }
                            arguments.push_back(index.value);
                            auto* call = create_call_instruction(
                                function, std::move(arguments),
                                function->type->return_type, "subscript.call");
                            const auto ast_type =
                                function_ast_types_.find(function);
                            if (ast_type != function_ast_types_.end() &&
                                ast_type->second &&
                                ast_type->second->return_type &&
                                ast_type->second->return_type->is_reference &&
                                function->type->return_type->kind ==
                                    ir::TypeKind::Pointer) {
                                return {builder_.create_load(
                                            function->type->return_type->element,
                                            call, false, 0,
                                            "subscript.load"),
                                        function->type->return_type->element};
                            }
                            return {call, function->type->return_type};
                        }
                    }
                }
            }
        }
    }
    // (*this)[i] and (*p)[i] name the object the operand refers to, so the
    // record's operator[] receives that address rather than a loaded copy.
    if (expression.children[0]->kind == frontend::AstKind::UnaryExpression &&
        expression.children[0]->text == "*") {
        auto self = emit_lvalue(*expression.children[0]);
        if (self.value && self.type) {
            const auto record = ir_records_.find(self.type);
            if (record != ir_records_.end() && record->second) {
                const auto methods = class_methods_.find(record->second->tag);
                if (methods != class_methods_.end()) {
                    const auto method = methods->second.find("operator[]");
                    if (method != methods->second.end()) {
                        return subscript_operator(method->second, self,
                                                 *expression.children[1]);
                    }
                }
            }
        }
    }
    auto base = emit_expression(*expression.children[0]);
    auto index = emit_expression(*expression.children[1]);
    if (!base.value || !base.type || base.type->kind != ir::TypeKind::Pointer) {
        error(expression.location, "subscripted value is not a pointer");
        return {};
    }
    auto* address = builder_.create_gep(base.type->element, base.value, {index.value}, false,
                                        "element");
    address->type = base.type;
    const auto type = base.type->element;
    if (type && type->kind == ir::TypeKind::Array) {
        auto* zero = module_->constant_int(int_type(), 0);
        auto* decay = builder_.create_gep(type, address, {zero, zero}, false,
                                          "element.decay");
        decay->type = module_->types().pointer_type(type->element);
        return {decay, decay->type};
    }
    if (dereference_is_atomic(*expression.children[0])) {
        Expression lvalue;
        lvalue.value = address;
        lvalue.type = type;
        lvalue.is_atomic = true;
        return emit_atomic_load(lvalue, expression.location);
    }
    return {builder_.create_load(type, address, false, 0, "element.load"), type};
}

CIRGen::Expression CIRGen::emit_typeid_reference(const frontend::AstNode& expression) {
    frontend::TypePtr info = sema_.type_named("std::type_info");
    if (!info || info->kind != frontend::TypeKind::Record || !info->record) {
        info = sema_.type_named("type_info");
    }
    if (!info || info->kind != frontend::TypeKind::Record || !info->record) {
        error(expression.location, "typeid requires <typeinfo>");
        return {};
    }
    const auto info_type = map_type(info);
    if (!info_type) {
        return {};
    }
    if (expression.children.empty() || !expression.children.front()) {
        return {};
    }
    const auto& operand = *expression.children.front();
    const auto byte_type = module_->types().int_type(8);
    const auto static_reference = [&](frontend::TypePtr type) -> ir::Value* {
        if (!type) {
            error(expression.location, "typeid needs a type");
            return nullptr;
        }
        // A scalar has a descriptor too: one weak object per spelling, with an
        // empty base word, so 	ypeid(int) == typeid(int) holds and a class
        // descriptor never equals it.
        auto* global = type->kind == frontend::TypeKind::Record && type->record
                           ? ensure_typeinfo(*type->record)
                           : ensure_scalar_typeinfo(scalar_type_name(*type));
        return builder_.create(ir::Opcode::BitCast,
                               module_->types().pointer_type(info_type), {global},
                               "typeid.static");
    };
    ir::Value* address = nullptr;
    if (operand.kind == frontend::AstKind::TypeName) {
        address = static_reference(sema_.typeid_operand_type(expression));
    } else {
        const auto operand_type = sema_.typeid_operand_type(expression);
        const bool polymorphic = operand_type &&
                                 operand_type->kind == frontend::TypeKind::Record &&
                                 operand_type->record &&
                                 operand_type->record->polymorphic;
        if (!polymorphic) {
            address = static_reference(operand_type);
        } else {
            // The dynamic type is the one the object's vtable names, one word
            // before the first virtual slot. An lvalue expression carries the
            // object's address and its record type.
            auto object = emit_lvalue(operand);
            if (!object.value || !object.type ||
                object.type->kind != ir::TypeKind::Struct) {
                return {};
            }
            auto* zero = module_->constant_int(int_type(), 0);
            auto* vptr_slot = builder_.create_gep(object.type, object.value,
                                                  {zero, zero}, false, "typeid.vptr");
            vptr_slot->type = module_->types().pointer_type(
                module_->types().pointer_type(byte_type));
            auto* table = builder_.create_load(module_->types().pointer_type(byte_type),
                                               vptr_slot, false, 0, "typeid.vtable");
            // The descriptor sits one pointer below the first virtual entry,
            // and a pointer is not always four bytes (ADR 0037).
            const auto pointer_bytes = static_cast<std::int64_t>(
                target::get_target(module_->target()).pointer_bits / 8);
            auto* info_slot = builder_.create_gep(
                byte_type, table,
                {module_->constant_int(int_type(), -pointer_bytes)}, false,
                "typeid.slot");
            info_slot->type = module_->types().pointer_type(
                module_->types().pointer_type(byte_type));
            address = builder_.create_load(module_->types().pointer_type(byte_type),
                                           info_slot, false, 0, "typeid.info");
        }
    }
    if (!address) {
        return {};
    }
    const auto reference_type = module_->types().pointer_type(info_type);
    if (address->type != reference_type) {
        address = builder_.create(ir::Opcode::BitCast, reference_type, {address},
                                  "typeid.reference");
    }
    return {address, info_type};
}

CIRGen::Expression CIRGen::emit_typeid(const frontend::AstNode& expression) {
    auto reference = emit_typeid_reference(expression);
    if (!reference.value || !reference.type) {
        return {};
    }
    auto* value = builder_.create_load(reference.type, reference.value, false, 0,
                                       "typeid.value");
    return {value, reference.type};
}

void CIRGen::throw_object(const frontend::RecordInfo& record,
                          const frontend::SourceLocation& location) {
    const auto info = sema_.type_named(record.tag);
    if (!info || info->kind != frontend::TypeKind::Record) {
        error(location, "cannot throw '" + record.tag + "'");
        return;
    }
    const auto type = map_type(info);
    const auto void_type = module_->types().void_type();
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    auto* allocate = ensure_runtime_function("__cxa_allocate_exception", byte_pointer,
                                             {size_type()});
    auto* throw_function = ensure_runtime_function(
        "__cxa_throw", void_type, {byte_pointer, byte_pointer, byte_pointer});
    const auto size = ir_size_of(type);
    auto* memory = create_call_instruction(
        allocate, {module_->constant_int(size_type(), static_cast<std::int64_t>(size))},
        byte_pointer, "exception.memory");
    auto* object = builder_.create(ir::Opcode::BitCast,
                                   module_->types().pointer_type(type), {memory},
                                   "exception.object");
    if (auto* constructor = ensure_default_constructor(&record)) {
        create_call_instruction(constructor, {object}, nullptr, "exception.ctor");
    }
    // A declared constructor does not set the vptr itself; the code that
    // materializes the object does, as it does for locals and new.
    emit_vtable_init(object, type);
    auto* typeinfo = builder_.create(ir::Opcode::BitCast, byte_pointer,
                                     {ensure_typeinfo(record)}, "exception.type");
    ir::Value* destructor = module_->constant_null(byte_pointer);
    auto* cleanup = ensure_member_destructor(info->record.get());
    if (cleanup) {
        const auto slot_type = module_->types().int_type(profile_.pointer_bits);
        const auto table_type = module_->types().array_type(slot_type, 1);
        auto* table = module_->add_global(
            "__exception_dtor_" + std::to_string(static_local_counter_++),
            table_type, true, 2);
        table->initializer =
            module_->constant_address_array(table_type, {cleanup});
        auto* zero = module_->constant_int(int_type(), 0);
        auto* slot = builder_.create_gep(table_type, table, {zero, zero}, false,
                                         "dtor.slot");
        slot->type = module_->types().pointer_type(slot_type);
        auto* bits = builder_.create_load(slot_type, slot, false, 0, "dtor.value");
        destructor = builder_.create(ir::Opcode::IntToPtr, byte_pointer, {bits},
                                     "exception.dtor");
    }
    create_call_instruction(throw_function,
                            {memory, typeinfo, destructor},
                            void_type, "throw.exception");
    builder_.create_unreachable();
}

CIRGen::Expression CIRGen::emit_dynamic_cast(const frontend::AstNode& expression) {
    // Sema recorded both types; re-analysing here would not see the scopes the
    // operand was written in.
    const auto target_frontend = sema_.cast_target_type(expression);
    const auto source_frontend = sema_.cast_operand_type(expression);
    if (!target_frontend || !source_frontend) {
        return {};
    }
    const auto target = map_type(target_frontend);
    if (!target || target->kind != ir::TypeKind::Pointer) {
        return {};
    }
    // An lvalue or a reference operand names the object itself; its address is
    // what the runtime check takes. A pointer operand already is that address.
    const bool source_is_object =
        source_frontend->kind == frontend::TypeKind::Record ||
        source_frontend->is_reference;
    auto operand = source_is_object ? emit_lvalue(*expression.children[1])
                                    : emit_expression(*expression.children[1]);
    if (!operand.value) {
        return {};
    }
    const auto* source_record =
        source_frontend->kind == frontend::TypeKind::Record
            ? (source_frontend->record ? source_frontend->record.get() : nullptr)
            : (source_frontend->element && source_frontend->element->record
                   ? source_frontend->element->record.get()
                   : nullptr);
    // A oid* target names the complete object, which under single
    // inheritance is the operand's own address: no descriptor walk is needed.
    if (target_frontend->element &&
        target_frontend->element->kind == frontend::TypeKind::Void) {
        if (operand.type == target) {
            return {operand.value, target};
        }
        return {builder_.create(ir::Opcode::BitCast, target, {operand.value},
                                "cast.void"),
                target};
    }
    const auto* target_record = target_frontend->element &&
                                        target_frontend->element->record
                                    ? target_frontend->element->record.get()
                                    : nullptr;
    if (!source_record || !target_record) {
        return {};
    }
    // An upcast names a base class of the source, so no object can fail it.
    for (const auto* current = source_record; current != nullptr;
         current = current->base && current->base->record
                       ? current->base->record.get()
                       : nullptr) {
        if (current == target_record) {
            if (operand.type == target) {
                return {operand.value, target};
            }
            auto* cast = builder_.create(ir::Opcode::BitCast, target, {operand.value},
                                         "dynamic_cast.up");
            return {cast, target};
        }
    }
    // A downcast asks the runtime whether the object's dynamic type is or
    // derives from the target, and yields null when it does not.
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    const auto helper_type = module_->types().function_type(
        byte_pointer, {byte_pointer, byte_pointer}, false);
    auto* helper = module_->add_function("__krc_dynamic_cast", helper_type,
                                        ir::Linkage::External, true);
    if (helper->parameters.empty()) {
        helper->add_parameter(byte_pointer, "object");
        helper->add_parameter(byte_pointer, "target_type");
    }
    auto* object = operand.value->type == byte_pointer
                       ? operand.value
                       : builder_.create(ir::Opcode::BitCast, byte_pointer,
                                         {operand.value}, "dynamic_cast.object");
    auto* typeinfo_global = ensure_typeinfo(*target_record);
    auto* typeinfo = builder_.create(ir::Opcode::BitCast, byte_pointer,
                                     {typeinfo_global}, "dynamic_cast.type");
    auto* result = create_call_instruction(helper, {object, typeinfo}, byte_pointer,
                                        "dynamic_cast.call");
    if (target_frontend->is_reference) {
        // A reference cast cannot yield null: a failed check throws
        // std::bad_cast, which the caller's handlers see like any other throw.
        auto* failed = builder_.create_icmp(
            ir::ICmpPredicate::Eq, result, module_->constant_null(byte_pointer),
            "dynamic_cast.failed");
        auto* throw_block = current_function_->add_block("dynamic_cast.throw");
        auto* ok_block = current_function_->add_block("dynamic_cast.ok");
        emit_conditional_branch(failed, throw_block, ok_block);
        builder_.set_insert_point(throw_block);
        const auto info = sema_.type_named("std::bad_cast");
        if (!info || info->kind != frontend::TypeKind::Record || !info->record) {
            error(expression.location, "a reference dynamic_cast requires <typeinfo>");
            builder_.create_unreachable();
        } else {
            throw_object(*info->record, expression.location);
        }
        builder_.set_insert_point(ok_block);
    }
    auto* cast = builder_.create(ir::Opcode::BitCast, target, {result},
                                 "dynamic_cast.result");
    return {cast, target};
}

ir::Function* CIRGen::ensure_runtime_function(std::string_view name, ir::TypePtr result,
                                              const std::vector<ir::TypePtr>& parameters) {
    if (const auto found = functions_.find(std::string(name)); found != functions_.end()) {
        return found->second;
    }
    auto* function = module_->add_function(
        std::string(name), module_->types().function_type(result, parameters, false),
        ir::Linkage::External, true);
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        function->add_parameter(parameters[index], "arg" + std::to_string(index));
    }
    functions_[std::string(name)] = function;
    return function;
}

const ir::Function* CIRGen::known_callee(ir::Value* callee) const {
    const ir::Value* value = callee;
    // Follow the value as far as the IR proves it names one function: a run of
    // bitcasts ends at a Function, and a load from a constant global whose
    // initializer is one function address names that function. Anything else
    // (a load from a mutable slot, a phi, a call result) is genuinely dynamic.
    for (int depth = 0; value != nullptr && depth < 16; ++depth) {
        if (value->kind == ir::ValueKind::Function) {
            return static_cast<const ir::Function*>(value);
        }
        if (value->kind != ir::ValueKind::Instruction) {
            return nullptr;
        }
        const auto* instruction = static_cast<const ir::Instruction*>(value);
        if (instruction->opcode == ir::Opcode::BitCast &&
            !instruction->operands.empty() &&
            instruction->operands.front() != nullptr) {
            value = instruction->operands.front();
            continue;
        }
        if (instruction->opcode == ir::Opcode::Load) {
            const ir::Value* pointer =
                instruction->operands.empty() ? nullptr
                                              : instruction->operands.front();
            while (pointer != nullptr &&
                   pointer->kind == ir::ValueKind::Instruction) {
                const auto* cast = static_cast<const ir::Instruction*>(pointer);
                if (cast->opcode != ir::Opcode::BitCast ||
                    cast->operands.empty() || cast->operands.front() == nullptr) {
                    break;
                }
                pointer = cast->operands.front();
            }
            if (pointer == nullptr || pointer->kind != ir::ValueKind::Global) {
                return nullptr;
            }
            const auto* global = static_cast<const ir::GlobalVariable*>(pointer);
            if (!global->constant || global->initializer == nullptr ||
                global->initializer->kind !=
                    ir::ValueKind::ConstantAddressArray) {
                return nullptr;
            }
            const auto* words = static_cast<const ir::ConstantAddressArray*>(
                global->initializer);
            if (words->elements.size() != 1 || words->elements.front() == nullptr ||
                words->elements.front()->kind != ir::ValueKind::Function) {
                return nullptr;
            }
            return static_cast<const ir::Function*>(words->elements.front());
        }
        return nullptr;
    }
    return nullptr;
}

void CIRGen::append_default_arguments(ir::Function* function,
                                      std::vector<ir::Value*>& arguments) {
    if (!function || !function->type ||
        function->type->kind != ir::TypeKind::Function) {
        return;
    }
    const auto defaults = call_defaults(function);
    if (defaults.empty()) {
        return;
    }
    const auto& parameters = function->type->parameters;
    const auto ast_type = function_ast_types_.find(function);
    const std::size_t explicit_count =
        ast_type != function_ast_types_.end() && ast_type->second
            ? ast_type->second->parameters.size()
            : defaults.size();
    const std::size_t receiver =
        parameters.size() > explicit_count ? parameters.size() - explicit_count
                                           : 0;
    if (arguments.size() < receiver || arguments.size() >= parameters.size()) {
        return;
    }
    for (std::size_t index = arguments.size(); index < parameters.size();
         ++index) {
        const std::size_t default_index =
            index >= receiver ? index - receiver : index;
        if (default_index >= defaults.size() || !defaults[default_index]) {
            break;
        }
        // A default argument may name the function's earlier parameters. Bind
        // them to the already-emitted argument values in a temporary scope, as
        // the direct-call default path does, so the expression resolves there
        // rather than to a caller local of the same name.
        push_scope();
        for (std::size_t parameter = receiver; parameter < index; ++parameter) {
            if (parameter >= arguments.size() ||
                parameter >= function->parameters.size() ||
                !function->parameters[parameter]) {
                break;
            }
            const auto& parameter_name =
                function->parameters[parameter]->name;
            if (parameter_name.empty()) {
                continue;
            }
            auto* slot = builder_.create_alloca(
                parameters[parameter], 0,
                parameter_name + ".default.arg");
            builder_.create_store(arguments[parameter], slot);
            declare_local(parameter_name,
                          LocalBinding{slot, parameters[parameter], nullptr});
        }
        auto value = emit_by_value_argument(
            *defaults[default_index],
            frontend_parameter_type(function, default_index),
            parameters[index]);
        pop_scope();
        if (!value.value) {
            break;
        }
        arguments.push_back(
            promote(value.value, value.type, parameters[index]));
    }
}

ir::Instruction* CIRGen::create_call_instruction(ir::Value* callee,
                                                 std::vector<ir::Value*> arguments,
                                                 ir::TypePtr result_type,
                                                 const std::string& name,
                                                 const ir::Function* noexcept_contract) {
    if (callee != nullptr && callee->kind == ir::ValueKind::Function) {
        append_default_arguments(static_cast<ir::Function*>(callee),
                                 arguments);
    }
    // Last-resort conversion for a by-value aggregate argument whose parameter
    // is a hidden pointer: the paths that know the argument's address build the
    // parameter object before they get here (ADR 0066). A record value that
    // reaches this point has no address (a call returning a record, or an
    // operator call reached directly), so it is materialised into the parameter
    // object and the callee owns and destroys it. A whole-record store copies
    // every byte on each target.
    if (const auto signature = call_signature(callee)) {
        const auto count = std::min(arguments.size(), signature->parameters.size());
        for (std::size_t index = 0; index < count; ++index) {
            auto* parameter = signature->parameters[index];
            auto* argument = arguments[index];
            if (!parameter || !argument || parameter->kind != ir::TypeKind::Pointer ||
                !parameter->element ||
                (parameter->element->kind != ir::TypeKind::Struct &&
                 parameter->element->kind != ir::TypeKind::Union) ||
                !argument->type ||
                (argument->type->kind != ir::TypeKind::Struct &&
                 argument->type->kind != ir::TypeKind::Union)) {
                continue;
            }
            auto* copy = builder_.create_alloca(argument->type, 0, "argument.copy");
            builder_.create_store(argument, copy);
            arguments[index] =
                copy->type == parameter
                    ? static_cast<ir::Value*>(copy)
                    : builder_.create(ir::Opcode::BitCast, parameter, {copy},
                                      "argument.pointer");
        }
    }
    // Minimal implicit `noexcept` (ADR 0068): a direct call to a destructor or
    // to a copy/move constructor must terminate when it throws, because the
    // language declares those functions non-throwing. The call unwinds into the
    // function's terminate pad instead of the pad in force. The by-value handler
    // parameter's copy keeps its catch.copy.pad: that pad must end the catch the
    // handler had begun before it terminates, which the shared pad does not.
    ir::BasicBlock* landing = current_landing_pad_;
    if (current_function_ && profile_.has_eh && exceptions_enabled_ &&
        current_function_ == noexcept_pad_function_) {
        // A direct call knows its callee. An indirect call can name the contract
        // it dispatches through: `delete p` through a virtual destructor slot
        // proves its target is a destructor of the static type, and a virtual
        // destructor's noexcept specification is inherited by every override, so
        // the indirect call is non-throwing on the same terms as a direct one.
        const auto* contract =
            callee && callee->kind == ir::ValueKind::Function
                ? static_cast<const ir::Function*>(callee)
                : noexcept_contract;
        // A statically known callee value carries the target's own exception
        // specification: `((Hook)target)()` and a load from a constant global
        // naming one function are proven, while a genuinely dynamic target is
        // not (terminating every indirect call would override the declared
        // `noexcept(false)` of ordinary pointer targets).
        if (contract == nullptr && callee != nullptr &&
            callee->kind != ir::ValueKind::Function) {
            contract = known_callee(callee);
        }
        // A function pointer whose declared type says `noexcept` carries the
        // contract itself (ADR 0068 amendment 2026-12-01): the callee value does
        // not have to be known, because the type the program calls through says
        // the call cannot throw. A pointer whose type is unannotated or
        // `noexcept(false)` keeps the dynamic rule above.
        bool declared_non_throwing = false;
        if (callee != nullptr && callee->type != nullptr &&
            callee->type->kind == ir::TypeKind::Pointer &&
            callee->type->element != nullptr &&
            callee->type->element->kind == ir::TypeKind::Function) {
            declared_non_throwing = callee->type->element->is_noexcept;
        }
        const bool non_throwing =
            declared_non_throwing ||
            (contract != nullptr && noexcept_functions_.count(contract) != 0) ||
            (contract != nullptr && unwinding_cleanup_ &&
             destructor_functions_.count(contract) != 0);
        bool inside_catch_copy_pad = false;
        if (non_throwing) {
            for (const auto& pad : catch_copy_pads_) {
                if (pad.block == current_landing_pad_) {
                    inside_catch_copy_pad = true;
                    break;
                }
            }
        }
        if (non_throwing && !inside_catch_copy_pad) {
            landing = ensure_noexcept_pad();
        }
    }
    if (!owned_landing_pad(landing) || !current_function_ ||
        !builder_.insert_block()) {
        return builder_.create_call(callee, std::move(arguments), result_type, name);
    }
    auto* normal = current_function_->add_block("invoke.continue");
    auto* invoke = builder_.create_invoke(callee, std::move(arguments), result_type,
                                          normal, landing, name);
    builder_.set_insert_point(normal);
    return invoke;
}
void CIRGen::emit_throw(const frontend::AstNode& statement) {
    const auto void_type = module_->types().void_type();
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    if (statement.children.empty() || !statement.children.front()) {
        auto* rethrow = ensure_runtime_function("__cxa_rethrow", void_type, {});
        note_scope_cleanup();
        create_call_instruction(rethrow, {}, void_type, "rethrow");
        builder_.create_unreachable();
        return;
    }
    auto value = emit_expression(*statement.children.front());
    if (!value.value || !value.type || value.type->kind != ir::TypeKind::Struct) {
        error(statement.location, "throw requires a class type");
        return;
    }
    const auto record = ir_records_.find(value.type);
    if (record == ir_records_.end() || !record->second) {
        error(statement.location, "throw requires a class type");
        return;
    }
    auto* allocate = ensure_runtime_function("__cxa_allocate_exception", byte_pointer,
                                             {size_type()});
    auto* throw_function = ensure_runtime_function(
        "__cxa_throw", void_type, {byte_pointer, byte_pointer, byte_pointer});
    const auto size = ir_size_of(value.type);
    auto* object = create_call_instruction(
        allocate, {module_->constant_int(size_type(), static_cast<std::int64_t>(size))},
        byte_pointer, "exception.memory");
    auto* record_pointer = builder_.create(
        ir::Opcode::BitCast, module_->types().pointer_type(value.type), {object},
        "exception.object");
    builder_.create_store(value.value, record_pointer);
    auto* typeinfo = builder_.create(ir::Opcode::BitCast, byte_pointer,
                                     {ensure_typeinfo(*record->second)},
                                     "exception.type");
    // The throw unwinds through the objects that are live here, so its call site
    // needs a pad holding them (ADR 0027).
    note_scope_cleanup();
    ir::Value* destructor = module_->constant_null(byte_pointer);
    auto* cleanup = ensure_member_destructor(record->second);
    if (cleanup) {
        const auto slot_type = module_->types().int_type(profile_.pointer_bits);
        const auto table_type = module_->types().array_type(slot_type, 1);
        auto* table = module_->add_global(
            "__exception_dtor_" + std::to_string(static_local_counter_++),
            table_type, true, 2);
        table->initializer =
            module_->constant_address_array(table_type, {cleanup});
        auto* zero = module_->constant_int(int_type(), 0);
        auto* slot = builder_.create_gep(table_type, table, {zero, zero}, false,
                                         "dtor.slot");
        slot->type = module_->types().pointer_type(slot_type);
        auto* bits = builder_.create_load(slot_type, slot, false, 0, "dtor.value");
        destructor = builder_.create(ir::Opcode::IntToPtr, byte_pointer, {bits},
                                     "exception.dtor");
    }
    create_call_instruction(throw_function,
                            {object, typeinfo, destructor},
                            void_type, "throw");
    builder_.create_unreachable();
}

ir::Value* CIRGen::emit_catch_value_copy(const frontend::RecordInfo& record,
                                         ir::TypePtr type, ir::Value* exception) {
    // `catch (T e)` copy-initialises the handler's parameter from the exception
    // object (ADR 0026 §Landing pads), so the parameter is a separate object with
    // the handler's scope for a lifetime. A class that declares a copy
    // constructor gets it called; every other class gets the implicit copy, which
    // copies each member -- recursing into a member's own copy constructor --
    // so a nested subobject is copied the way C++ copies it.
    auto* storage = builder_.create_alloca(type, 0, "catch.variable");
    ir::Function* copy_constructor = select_copy_constructor(record);
    if (copy_constructor) {
        // A declared constructor does not install the vptr; the code that
        // materialises the object does, as it does for a declared local. It is
        // also what slices a polymorphic thrown object to the handler's static
        // type instead of carrying the derived vtable into the copy.
        emit_vtable_init(storage, type);
        auto* destination = storage;
        if (destination->type != copy_constructor->type->parameters[0]) {
            destination = builder_.create(
                ir::Opcode::BitCast, copy_constructor->type->parameters[0],
                {storage}, "catch.copy.this");
        }
        auto* source = builder_.create(
            ir::Opcode::BitCast, copy_constructor->type->parameters[1],
            {exception}, "catch.copy.source");
        create_call_instruction(copy_constructor, {destination, source}, nullptr,
                                "catch.copy");
        return storage;
    }
    auto* source = builder_.create(
        ir::Opcode::BitCast, module_->types().pointer_type(type), {exception},
        "catch.copy.source");
    emit_copy_construct(storage, source, type);
    // A field-wise copy carries the thrown object's vptr across with its other
    // fields. The handler's copy has the handler's static type, so its table --
    // Base's, where a Derived was thrown -- is installed after the copy.
    emit_vtable_init(storage, type);
    return storage;
}

void CIRGen::emit_try(const frontend::AstNode& statement) {
    if (statement.children.empty() || !statement.children.front()) {
        return;
    }
    const auto void_type = module_->types().void_type();
    const auto byte_type = module_->types().int_type(8);
    const auto byte_pointer = module_->types().pointer_type(byte_type);
    auto* pad = current_function_->add_block("catch.pad");
    auto* end = current_function_->add_block("catch.end");
    const auto previous_pad = current_landing_pad_;
    current_landing_pad_ = pad;
    // The chain outside the catch pad already destroys the objects that were
    // live when the `try` was entered, so a cleanup pad inside the body starts
    // its own snapshot there rather than at zero (ADR 0027 errata). Without the
    // record, the body pad destroyed those outer objects before the handler ran
    // and again when the enclosing scope exited.
    catch_pad_coverages_.push_back({pad, local_cleanups_.size()});
    emit_statement(*statement.children.front());
    current_landing_pad_ = previous_pad;
    // The body may end in a throw, in which case the normal edge is dead.
    if (!builder_.insert_block()->terminated()) {
        builder_.create_br(end);
    }

    // The handler: the unwinder enters the pad with the exception object
    // pointer in R0 and its typeinfo in R1 (ADR 0026).
    builder_.set_insert_point(pad);
    auto* landing = builder_.create_landingpad("exception");
    auto* object_slot = builder_.create_gep(
        byte_type, landing, {module_->constant_int(int_type(), 0)}, false,
        "exception.object.slot");
    object_slot->type = module_->types().pointer_type(byte_pointer);
    auto* exception = builder_.create_load(byte_pointer, object_slot, false, 0,
                                           "exception.object");
    auto* type_slot = builder_.create_gep(
        byte_type, landing, {module_->constant_int(int_type(), 4)}, false,
        "exception.type.slot");
    type_slot->type = module_->types().pointer_type(byte_pointer);
    auto* exception_type =
        builder_.create_load(byte_pointer, type_slot, false, 0, "exception.type");
    auto* matches = ensure_runtime_function("__krc_eh_matches", int_type(),
                                            {byte_pointer, byte_pointer});
    auto* begin_catch = ensure_runtime_function("__cxa_begin_catch", byte_pointer,
                                                {byte_pointer});
    auto* end_catch = ensure_runtime_function("__cxa_end_catch", void_type, {});

    for (std::size_t index = 1; index < statement.children.size(); ++index) {
        const auto* clause = statement.children[index].get();
        if (!clause || clause->kind != frontend::AstKind::CatchClause) {
            continue;
        }
        const bool catch_all = clause->children.empty() ||
                               !clause->children.front() ||
                               clause->children.front()->kind !=
                                   frontend::AstKind::ParameterDeclaration;
        const frontend::AstNode* parameter =
            catch_all ? nullptr : clause->children.front().get();
        frontend::TypePtr frontend_type;
        if (parameter) {
            frontend_type = sema_.declaration_type(*parameter->children[0],
                                                   parameter->children[1].get());
        }
        // A reference handler binds the exception object; a by-value handler
        // copies out of it. Both name a class type (ADR 0026 §Landing pads).
        bool by_value = false;
        const frontend::RecordInfo* handler_record = nullptr;
        if (!catch_all) {
            if (!frontend_type) {
                error(clause->location,
                      "cannot determine the catch parameter's type");
                continue;
            }
            if (frontend_type->is_reference) {
                if (!frontend_type->element ||
                    !frontend_type->element->record) {
                    error(clause->location,
                          "catch requires a class type or a reference to a "
                          "class type");
                    continue;
                }
                handler_record = frontend_type->element->record.get();
            } else if (frontend_type->kind == frontend::TypeKind::Record &&
                       frontend_type->record) {
                by_value = true;
                handler_record = frontend_type->record.get();
            } else {
                error(clause->location,
                      "catch requires a class type or a reference to a class "
                      "type");
                continue;
            }
        }
        const auto type = frontend_type ? map_type(frontend_type) : nullptr;
        if (!catch_all && !type) {
            error(clause->location, "cannot map the catch type to IR");
            continue;
        }
        ir::Value* condition = module_->constant_int(module_->types().bool_type(), 1);
        if (!catch_all) {
            auto* catch_typeinfo = builder_.create(
                ir::Opcode::BitCast, byte_pointer,
                {ensure_typeinfo(*handler_record)}, "catch.type");
            auto* matched = create_call_instruction(
                matches, {exception_type, catch_typeinfo}, int_type(), "catch.matches");
            condition = builder_.create_icmp(ir::ICmpPredicate::Ne, matched,
                                             module_->constant_int(int_type(), 0),
                                             "catch.matched");
        }
        auto* handler = current_function_->add_block("catch.handler");
        auto* next = current_function_->add_block("catch.next");
        emit_conditional_branch(condition, handler, next);
        builder_.set_insert_point(handler);
        create_call_instruction(begin_catch, {exception}, byte_pointer,
                                "catch.begin");
        push_scope();
        // The handler exits by an exception through its own exit pad: a new
        // `throw` there must end this catch after the handler's automatic
        // objects are destroyed, while a `throw;` rethrows the object saved here
        // and must leave the catch open for the outer handler (ADR 0065 errata
        // item 4). The saved object is what tells the two apart.
        auto* saved_exception = builder_.create_alloca(byte_pointer, 0,
                                                       "catch.saved");
        // The slot is written on the ordinary path and read by the handler's
        // exit pad, which the unwinder enters with no SSA value live. It must
        // stay a frame slot: a promoted value would be kept in a register at the
        // pad, and the promotion pass joins it with a phi that a landing pad
        // cannot open its block with.
        saved_exception->is_volatile = true;
        builder_.create_store(exception, saved_exception, true);
        auto* catch_exit = current_function_->add_block("catch.exit");
        // The parameter belongs to the handler's scope, so its cleanup has to
        // leave with it. Record where the cleanup chain stood and which pad is
        // in force outside the parameter: the parameter's own pad protects the
        // handler body, and the pad outside it protects the parameter's
        // destructor call on the normal exit.
        const auto cleanup_mark = local_cleanups_.size();
        const auto cleanup_enclosing = owned_landing_pad(current_landing_pad_);
        catch_exit_pads_.push_back(
            {catch_exit, cleanup_enclosing, saved_exception, cleanup_mark});
        catch_handlers_.push_back({cleanup_mark, cleanup_enclosing});
        ir::Function* parameter_destructor = nullptr;
        const auto name = parameter && parameter->children.size() > 1 &&
                                  parameter->children[1]
                              ? declarator_name(*parameter->children[1])
                              : std::string{};
        if (by_value) {
            // The copy still runs under the pad in force outside the handler, as
            // it did before the handler took ownership of the catch, but with a
            // pad of its own: a copy constructor that throws while the parameter
            // is being initialised must terminate, not propagate the new
            // exception past this handler's catch. That pad ends the catch the
            // handler had already begun and then exits with the uncaught status.
            auto* copy_pad = current_function_->add_block("catch.copy.pad");
            catch_copy_pads_.push_back({copy_pad, previous_pad, saved_exception});
            current_landing_pad_ = copy_pad;
            auto* storage =
                emit_catch_value_copy(*handler_record, type, exception);
            current_landing_pad_ = catch_exit;
            parameter_destructor = ensure_member_destructor(handler_record);
            if (parameter_destructor) {
                local_cleanups_.push_back(
                    {storage, parameter_destructor, 1, nullptr});
                // A throw or rethrow leaves the handler through a pad that
                // destroys the handler's copy before the exception moves on.
                note_scope_cleanup();
            }
            if (!name.empty()) {
                declare_local(name, {storage, type, frontend_type});
            }
        } else {
            // The handler owns the catch from here: a new exception thrown by
            // the body ends it in the exit pad, a rethrow of this handler's own
            // exception leaves the catch open.
            current_landing_pad_ = catch_exit;
            if (parameter && !name.empty()) {
                // The handler sees a reference to the thrown object; the
                // exception object already holds the thrown value.
                auto* storage = builder_.create_alloca(type, 0, "catch.variable");
                auto* object = builder_.create(ir::Opcode::BitCast, type,
                                               {exception}, "catch.object");
                builder_.create_store(object, storage);
                declare_local(name, {storage, type, frontend_type});
            }
        }
        emit_statement(*clause->children.back());
        pop_scope();
        // A handler that ends in a throw leaves the catch state to the
        // propagating exception: a new exception ends this catch in the exit pad
        // after the handler's destructors, and a rethrow of this handler's own
        // exception continues outward without ending it.
        if (!builder_.insert_block()->terminated()) {
            if (parameter_destructor) {
                // The copy is destroyed before __cxa_end_catch releases the
                // exception, and the destructor call is protected by the pad
                // outside the handler rather than by the copy's own pad.
                current_landing_pad_ = cleanup_enclosing;
                emit_cleanups_to(cleanup_mark);
            } else {
                local_cleanups_.resize(cleanup_mark);
            }
            create_call_instruction(end_catch, {}, void_type, "catch.end");
            builder_.create_br(end);
        } else {
            // The handler body left the handler already: a return destroyed the
            // copy and ended the catch through the exit path, and a throw
            // through the cleanup pads and the handler's exit pad.
            local_cleanups_.resize(cleanup_mark);
        }
        catch_handlers_.pop_back();
        current_landing_pad_ = previous_pad;
        builder_.set_insert_point(next);
    }
    emit_resume(exception);
    builder_.set_insert_point(end);
}

CIRGen::Expression CIRGen::emit_cast(const frontend::AstNode& expression) {    if (expression.children.size() < 2 || !expression.children[0] ||
        !expression.children[1]) {
        return {};
    }
    if (!expression.labels.empty() && expression.labels.front() == "dynamic_cast") {
        return emit_dynamic_cast(expression);
    }
    const auto target_frontend =
        sema_.type_from_type_name_node(*expression.children[0]);
    const auto target = map_type(target_frontend);
    if (target_frontend && target_frontend->is_reference &&
        target_frontend->element) {
        auto address = emit_lvalue(*expression.children[1]);
        if (address.value) {
            // A reference cast in value context reads the referent as a value:
            // scalars are loaded, and a record is loaded as a record value (the
            // same shape a member access or subscript produces), so its
            // conversion operators, by-value calls and returns see a record and
            // not the pointer inside its reference type. Lvalue contexts still
            // go through emit_lvalue and keep the address and its identity.
            const auto element = map_type(target_frontend->element);
            if (element && element->kind != ir::TypeKind::Array) {
                return {builder_.create_load(element, address.value, false, 0,
                                             "reference.load"),
                        element};
            }
            return {address.value, target};
        }
        return {};
    }
    auto operand = emit_expression(*expression.children[1]);
    if (!operand.value || !target) {
        return {};
    }
    if (ir::is_void(target)) {
        return {};
    }
    if (ir::same_type(operand.type, target)) {
        return {operand.value, target};
    }
    if (operand.type->kind == ir::TypeKind::Struct) {
        const auto record = ir_records_.find(operand.type);
        if (record != ir_records_.end() && record->second) {
            if (auto* method =
                    find_conversion_method(record->second->tag, target)) {
                // The operand was already lowered once above; reuse that value
                // instead of evaluating the expression a second time.
                Expression self;
                if (operand.value->type &&
                    operand.value->type->kind == ir::TypeKind::Pointer &&
                    operand.value->type->element &&
                    ir::same_type(operand.value->type->element, operand.type)) {
                    self = {operand.value, operand.type};
                } else {
                    auto* storage = builder_.create_alloca(operand.type, 0,
                                                           "cast.temp");
                    builder_.create_store(operand.value, storage);
                    self = {storage, operand.type};
                }
                if (self.value) {
                    if (self.value->type != method->type->parameters[0]) {
                        self.value = builder_.create(
                            ir::Opcode::BitCast,
                            method->type->parameters[0], {self.value},
                            "cast.this");
                    }
                    auto* call = create_call_instruction(
                        method, {self.value}, method->type->return_type,
                        "cast.conversion");
                    auto* converted = promote(call, method->type->return_type, target);
                    if (converted) {
                        return {converted, target};
                    }
                }
            }
        }
    }
    // C and C++ conversion to bool is a truth test, not a truncation: any
    // nonzero integer, non-null pointer or non-zero float (including NaN) is
    // true. Constant operands fold to a boolean constant; other scalars compare
    // against zero so the backends see the C meaning rather than the low bit of
    // the source word.
    if (ir::is_integer(target) && target->bits == 1 &&
        (ir::is_integer(operand.type) || ir::is_pointer(operand.type) ||
         ir::is_float(operand.type))) {
        auto* converted = convert_to_bool(operand.value, operand.type);
        if (converted != nullptr) {
            return {converted, target};
        }
    }
    // A constant same-width integer cast is the same bits under another
    // signedness, so it needs no `cast` bitcast instruction or frame word.
    if (ir::is_integer(operand.type) && ir::is_integer(target) &&
        operand.type->bits == target->bits) {
        if (const auto* constant =
                dynamic_cast<const ir::ConstantInt*>(operand.value);
            constant != nullptr) {
            return {module_->constant_int(target, constant->value), target};
        }
    }
    ir::Opcode opcode = ir::Opcode::BitCast;
    if (ir::is_integer(operand.type) && ir::is_integer(target)) {
        if (operand.type->bits == target->bits) {
            opcode = ir::Opcode::BitCast;
        } else if (operand.type->bits > target->bits) {
            opcode = ir::Opcode::Trunc;
        } else if (operand.type->is_signed) {
            opcode = ir::Opcode::SExt;
        } else {
            opcode = ir::Opcode::ZExt;
        }
    } else if (ir::is_float(operand.type) && ir::is_float(target)) {
        opcode = operand.type->bits > target->bits ? ir::Opcode::FPTrunc : ir::Opcode::FPExt;
    } else if (ir::is_float(operand.type) && ir::is_integer(target)) {
        opcode = target->is_signed ? ir::Opcode::FPToSI : ir::Opcode::FPToUI;
    } else if (ir::is_integer(operand.type) && ir::is_float(target)) {
        opcode = operand.type->is_signed ? ir::Opcode::SIToFP : ir::Opcode::UIToFP;
    } else if (ir::is_pointer(operand.type) && ir::is_integer(target)) {
        opcode = ir::Opcode::PtrToInt;
    } else if (ir::is_integer(operand.type) && ir::is_pointer(target)) {
        opcode = ir::Opcode::IntToPtr;
    }
    auto* value = builder_.create(opcode, target, {operand.value}, "cast");
    return {value, target};
}

CIRGen::Expression CIRGen::emit_sizeof(const frontend::AstNode& expression) {
    // sizeof...(pack) is the arity the instance folded to, not a type's size.
    if (expression.text == "sizeof...") {
        long long folded = 0;
        if (!sema_.folded_constant(expression, folded)) {
            error(expression.location,
                  "the arity of this parameter pack is not known here");
            return {};
        }
        const auto type = size_type();
        return {module_->constant_int(type, folded), type};
    }

    if (expression.children.empty() || !expression.children.front()) {
        return {};
    }
    const bool is_size = expression.kind == frontend::AstKind::SizeofExpression;
    const std::string operation = is_size ? "sizeof" : "alignof";
    const auto* operand = expression.children.front().get();
    const auto result_type = size_type();
    const auto finish = [&](std::uint64_t result) -> Expression {
        return {module_->constant_int(result_type,
                                      static_cast<std::int64_t>(result)),
                result_type};
    };
    const auto measure = [&](frontend::TypePtr type) -> std::uint64_t {
        return is_size ? sema_.size_of_type(type) : sema_.align_of_type(type);
    };
    if (operand->kind == frontend::AstKind::TypeName) {
        const auto frontend_type = sema_.type_from_type_name_node(*operand);
        if (!frontend_type) {
            error(expression.location,
                  operation + " cannot resolve the named type");
            return finish(0);
        }
        return finish(measure(frontend_type));
    }
    if (operand->kind == frontend::AstKind::Identifier) {
        if (auto* local = lookup_local(operand->text);
            local && local->frontend_type) {
            return finish(measure(local->frontend_type));
        }
        if (const auto global = globals_.find(operand->text);
            global != globals_.end()) {
            // The IR type already carries the computed layout; reporting a
            // hardcoded one reported alignof(global) as 1.
            return finish(is_size ? ir_size_of(global->second->element_type)
                                  : ir_align_of(global->second->element_type));
        }
    } else if (operand->kind == frontend::AstKind::CharLiteral) {
        // A character literal is emitted as an i32 constant and truncated only where it is
        // stored, so measuring the emitted value made `sizeof('a')` four while the same
        // expression folded to one in Sema -- a compile-time `static_assert` passed and the
        // run-time check failed in the same build. Re-analysis is safe for a literal: its
        // type depends on the token and the language mode, not on template bindings.
        const auto literal_type = sema_.expression_type(*operand);
        if (literal_type) {
            return finish(measure(literal_type));
        }
    }
    // sizeof/alignof are unevaluated operands: never lower the expression itself
    // (that would run calls, assignments and increments the language forbids).
    // Resolve its type from Sema's recorded analysis, or from the type-only
    // front-end resolver when no cache entry exists.
    frontend::TypePtr frontend_type;
    if (const auto cached = sema_.cached_expression_type(*operand)) {
        frontend_type = cached;
    }
    if (!frontend_type) {
        frontend_type = expression_frontend_type(*operand);
    }
    if (!frontend_type) {
        error(expression.location,
              "cannot determine the type of the " + operation +
                  " operand without evaluating it");
        return finish(0);
    }
    if (frontend_type->kind == frontend::TypeKind::Function) {
        error(expression.location,
              operation + " cannot be applied to a function type");
        return finish(0);
    }
    return finish(measure(frontend_type));
}

std::uint64_t CIRGen::ir_size_of(ir::TypePtr type) const {
    if (!type) {
        return 0;
    }
    switch (type->kind) {
    case ir::TypeKind::Void:
        return 1;
    case ir::TypeKind::Integer:
    case ir::TypeKind::Float:
        // i1 (bool) occupies one storage byte, not zero: an array of bools
        // needs a nonzero stride and a struct field a byte of space.
        return type->bits == 0 ? 1 : (type->bits + 7) / 8;
    case ir::TypeKind::Pointer:
        return profile_.pointer_bits / 8;
    case ir::TypeKind::Array:
        return ir_size_of(type->element) * type->count;
    case ir::TypeKind::Struct: {
        if (type->has_explicit_layout()) {
            return type->explicit_size;
        }
        // A field is aligned by its own alignment, not by a fixed four bytes. The
        // fixed value is a KR32-shaped guess: it made `struct { char a, b, c; }`
        // twelve bytes when Sema lays it out as three, so `sizeof(<expression>)`
        // disagreed with `sizeof(<type>)` and `is_memory_class_argument` classified
        // a small aggregate as memory class (ADR 0046).
        std::uint64_t size = 0;
        std::uint64_t alignment = 1;
        for (const auto& field : type->fields) {
            const auto field_alignment = ir_align_of(field);
            alignment = std::max(alignment, field_alignment);
            size = (size + field_alignment - 1) / field_alignment * field_alignment;
            size += ir_size_of(field);
        }
        return (size + alignment - 1) / alignment * alignment;
    }
    case ir::TypeKind::Union: {
        std::uint64_t size = 0;
        for (const auto& field : type->fields) {
            size = std::max(size, ir_size_of(field));
        }
        return size;
    }
    case ir::TypeKind::Function:
        return 0;
    }
    return 0;
}

std::uint64_t CIRGen::ir_align_of(ir::TypePtr type) const {
    if (!type) {
        return 1;
    }
    switch (type->kind) {
    case ir::TypeKind::Integer:
    case ir::TypeKind::Float:
        return std::max<std::uint64_t>(1, (type->bits + 7) / 8);
    case ir::TypeKind::Pointer:
        return profile_.pointer_bits / 8;
    case ir::TypeKind::Array:
        return ir_align_of(type->element);
    case ir::TypeKind::Struct: {
        if (type->has_explicit_layout() && type->explicit_alignment != 0) {
            return type->explicit_alignment;
        }
        std::uint64_t alignment = 1;
        for (const auto& field : type->fields) {
            alignment = std::max(alignment, ir_align_of(field));
        }
        return alignment;
    }
    case ir::TypeKind::Union: {
        std::uint64_t alignment = 1;
        for (const auto& field : type->fields) {
            alignment = std::max(alignment, ir_align_of(field));
        }
        return alignment;
    }
    case ir::TypeKind::Void:
    case ir::TypeKind::Function:
        return 1;
    }
    return 1;
}

ir::TypePtr CIRGen::integer_promoted_type(ir::TypePtr type) const {
    if (!type || !ir::is_integer(type)) {
        return type;
    }
    const auto int_bits = static_cast<unsigned>(profile_.int_bits);
    if (type->bits >= int_bits) {
        return type;
    }
    // Every type narrower than int has fewer bits than int, so int represents
    // all of its signed and unsigned values and the promotion is always to int.
    return module_->types().int_type(int_bits, true);
}

ir::TypePtr CIRGen::common_integer_type(ir::TypePtr left,
                                        ir::TypePtr right) const {
    if (!ir::is_integer(left) || !ir::is_integer(right)) {
        return left ? left : right;
    }
    left = integer_promoted_type(left);
    right = integer_promoted_type(right);
    if (left->bits == right->bits) {
        if (left->is_signed == right->is_signed) {
            return left;
        }
        // Equal rank with mixed signedness converts both to the unsigned type.
        return module_->types().int_type(left->bits, false);
    }
    // A wider signed type represents every value of a narrower unsigned type,
    // so the wider type wins whether it is signed or unsigned.
    return left->bits > right->bits ? left : right;
}

ir::Value* CIRGen::convert_to_bool(ir::Value* value, ir::TypePtr from) {
    if (!value || !from ||
        !(ir::is_integer(from) || ir::is_pointer(from) || ir::is_float(from))) {
        return nullptr;
    }
    const auto bool_type = module_->types().bool_type();
    if (const auto* integer = dynamic_cast<const ir::ConstantInt*>(value)) {
        return module_->constant_int(bool_type, integer->value != 0 ? 1 : 0);
    }
    if (value->kind == ir::ValueKind::ConstantNull ||
        value->kind == ir::ValueKind::ConstantUndef) {
        return module_->constant_int(bool_type, 0);
    }
    if (const auto* floating = dynamic_cast<const ir::ConstantFloat*>(value)) {
        return module_->constant_int(bool_type,
                                     floating->value != 0.0 ? 1 : 0);
    }
    if (ir::is_pointer(from)) {
        return builder_.create_icmp(ir::ICmpPredicate::Ne, value,
                                    module_->constant_null(from), "tobool");
    }
    if (ir::is_integer(from)) {
        return builder_.create_icmp(ir::ICmpPredicate::Ne, value,
                                    module_->constant_int(from, 0), "tobool");
    }
    // `one` is true for an unordered comparison, so NaN converts to true as
    // C requires (NaN != 0), while either sign of zero converts to false.
    return builder_.create_fcmp(ir::FCmpPredicate::One, value,
                                module_->constant_float(from, 0.0), "tobool");
}

ir::Value* CIRGen::promote(ir::Value* value, ir::TypePtr from, ir::TypePtr to) {
    if (!value || !from || !to || ir::same_type(from, to)) {
        return value;
    }
    if (ir::is_integer(to) && to->bits == 1) {
        auto* converted = convert_to_bool(value, from);
        if (converted != nullptr) {
            return converted;
        }
    }
    if (ir::is_integer(from) && ir::is_integer(to)) {
        if (from->bits == to->bits) {
            if (from->is_signed == to->is_signed) {
                return value;
            }
            // A same-width signedness change on a constant is the same bits
            // under the other type: the constant carries its type directly
            // instead of a `retype` bitcast that would give it a frame word and
            // a store where the consumer can name it (R0/R1, a compare
            // immediate, or a direct constant store).
            if (const auto* constant = dynamic_cast<const ir::ConstantInt*>(value);
                constant != nullptr) {
                return module_->constant_int(to, constant->value);
            }
            return builder_.create(ir::Opcode::BitCast, to, {value}, "retype");
        }
        if (from->bits > to->bits) {
            return builder_.create(ir::Opcode::Trunc, to, {value}, "trunc");
        }
        return builder_.create(from->is_signed ? ir::Opcode::SExt : ir::Opcode::ZExt, to,
                               {value}, "extend");
    }
    if (ir::is_float(from) && ir::is_float(to)) {
        return builder_.create(from->bits > to->bits ? ir::Opcode::FPTrunc
                                                     : ir::Opcode::FPExt,
                               to, {value}, "fpcast");
    }
    if (ir::is_float(from) && ir::is_integer(to)) {
        return builder_.create(to->is_signed ? ir::Opcode::FPToSI : ir::Opcode::FPToUI,
                               to, {value}, "fptoint");
    }
    if (ir::is_integer(from) && ir::is_float(to)) {
        return builder_.create(from->is_signed ? ir::Opcode::SIToFP : ir::Opcode::UIToFP,
                               to, {value}, "inttofp");
    }
    if (ir::is_pointer(from) && ir::is_pointer(to)) {
        return builder_.create(ir::Opcode::BitCast, to, {value}, "bitcast");
    }
    if (value->kind == ir::ValueKind::Function && ir::is_pointer(to)) {
        return builder_.create(ir::Opcode::BitCast, to, {value}, "function.ptr");
    }
    if (ir::is_integer(from) && ir::is_pointer(to)) {
        if (const auto* integer = dynamic_cast<const ir::ConstantInt*>(value);
            integer && integer->value == 0) {
            return module_->constant_null(to);
        }
        return builder_.create(ir::Opcode::IntToPtr, to, {value}, "inttoptr");
    }
    if (ir::is_pointer(from) && ir::is_integer(to)) {
        return builder_.create(ir::Opcode::PtrToInt, to, {value}, "ptrttoint");
    }
    // A record value travels as its address in several lowering paths, and a
    // hidden-pointer parameter names that same address; an array decays to a
    // pointer to its element. These pairs need no instruction: return the
    // representation that was already emitted rather than treating them as a
    // conversion failure.
    if (from->kind == ir::TypeKind::Struct ||
        from->kind == ir::TypeKind::Union) {
        if (ir::is_pointer(to)) {
            // A record value is already an address in these lowering paths; the
            // target's pointer type names what that address is passed as (the
            // same record, a base/other pointer the surrounding call expects).
            return value;
        }
    }
    if (ir::is_pointer(from) && from->element &&
        ir::same_type(to, from->element)) {
        return value;
    }
    if (from->kind == ir::TypeKind::Array && ir::is_pointer(to) && to->element &&
        from->element && ir::same_type(from->element, to->element)) {
        return value;
    }
    // No conversion rule applies. Returning the value unchanged silently let a
    // caller store one type where another was expected and surfaced only as a
    // verifier failure after the module was built; diagnose the pair and return
    // a placeholder of the target type so the remaining IR stays well-typed.
    error(frontend::SourceLocation{},
          "cannot convert value from " + ir::type_to_string(from) + " to " +
              ir::type_to_string(to));
    if (ir::is_integer(to)) {
        return module_->constant_int(to, 0);
    }
    if (ir::is_float(to)) {
        return module_->constant_float(to, 0.0);
    }
    if (ir::is_pointer(to)) {
        return module_->constant_null(to);
    }
    return value;
}

ir::Value* CIRGen::constant_int(ir::TypePtr type, std::int64_t value) {
    return module_->constant_int(type, value);
}

}  // namespace krc::irgen
