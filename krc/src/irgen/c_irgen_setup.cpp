#include "irgen/c_irgen_internal.h"

namespace krc::irgen {

CIRGen::CIRGen(frontend::Sema& sema, const frontend::AstNode& translation_unit,
               const target::TargetProfile& profile, frontend::DiagnosticEngine& diagnostics,
               bool exceptions, bool rtti)
    : sema_(sema), unit_(translation_unit), profile_(profile), diagnostics_(diagnostics),
      exceptions_enabled_(exceptions), rtti_enabled_(rtti),
      module_(std::make_unique<ir::Module>(profile.id)), builder_(module_->types()) {}

bool CIRGen::is_aggregate_record(const frontend::RecordInfo& record) const {
    if (record.polymorphic) {
        return false;
    }
    const auto constructors = class_constructors_.find(record.tag);
    if (constructors != class_constructors_.end() &&
        !constructors->second.empty()) {
        return false;
    }
    if (record.base) {
        if (record.base->kind != frontend::TypeKind::Record ||
            !record.base->record ||
            !is_aggregate_record(*record.base->record)) {
            return false;
        }
    }
    return true;
}

bool CIRGen::is_referenced(ir::Function* target) const {
    if (target == nullptr) {
        return false;
    }
    for (const auto& function : module_->functions()) {
        if (!function || function.get() == target) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                for (const auto* operand : instruction->operands) {
                    if (operand == target) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

std::unique_ptr<ir::Module> CIRGen::generate() {
    collect_declarations();
    clone_inherited_methods();
    for (const auto& [function, definition] : method_bodies_) {
        // Constructors and destructors stay eager: an object's lifetime is
        // reached through cleanup and member-destructor helpers that are
        // themselves created while other bodies are being built, so a later
        // reference scan cannot see them. Everything else waits for a caller.
        const bool lifecycle = function->name.find("_ctor_") != std::string::npos ||
                               function->name.find("_dtor") != std::string::npos;
        if (instance_members_.count(function) != 0 && !lifecycle) {
            // Left as a declaration until something refers to it.
            function->declaration = true;
            pending_bodies_.emplace_back(function, definition);
            continue;
        }
        generate_function(*definition, function);
    }
    for (const auto* definition : definitions_) {
        if (definition) {
            // A pattern whose body depends on a value parameter or on a pack is a
            // signature: it has no body Sema could analyse, so the instantiation is
            // the only definition (ADR 0031, ADR 0045). Sema decides this question,
            // and code generation asks it of the same definition -- the two used to
            // hold separate copies of the test, and a pack declared in the template
            // parameter list fell between them.
            if (sema_.is_pattern_signature(*definition)) {
                const auto name = declarator_name(*definition->children[1]);
                const auto found = functions_.find(name);
                if (found != functions_.end() && found->second) {
                    found->second->declaration = true;
                }
                continue;
            }
            generate_function(*definition);
        }
    }
    for (const auto& [type, record] : ir_records_) {
        static_cast<void>(type);
        static_cast<void>(record);
    }
    // A pending body is built once something refers to it, and its own calls may
    // pull in more, so the loop runs to a fixed point. A body nothing reaches
    // stays a declaration (ADR 0039).
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& entry : pending_bodies_) {
            if (!entry.second || !entry.first ||
                generated_pending_.count(entry.first) != 0 ||
                !is_referenced(entry.first)) {
                continue;
            }
            generated_pending_.insert(entry.first);
            entry.first->declaration = false;
            generate_function(*entry.second, entry.first);
            changed = true;
        }
    }
    generate_global_constructors();
    finalize_vtables();
    if (!rtti_enabled_) {
        suppress_rtti_metadata();
    }
    sema_.break_cycles();
    function_ast_types_.clear();
    return std::move(module_);
}

// `-fno-rtti`'s code-generation half. A vtable's word 0 is the reserved RTTI
// word: the vptr points at word 1, so the word stays in place whatever it holds
// (ADR 0025) and is cleared to zero -- the reserved slot is the layout, the
// typeinfo in it is the RTTI. With the word clear, a `_ZTI`/`_ZTS` pair is named
// only by `throw`/`catch` metadata, which still needs it for matching; the pairs
// nothing names are removed rather than emitted as dead weak data.
void CIRGen::suppress_rtti_metadata() {
    const auto is_metadata = [](std::string_view name) {
        return name.starts_with("_ZTI") || name.starts_with("_ZTS");
    };
    const auto zero = module_->constant_int(int_type(), 0);
    for (const auto& global : module_->globals()) {
        if (!global || !global->name.starts_with("_ZTV") || !global->initializer ||
            global->initializer->kind != ir::ValueKind::ConstantAddressArray) {
            continue;
        }
        auto* words = static_cast<ir::ConstantAddressArray*>(global->initializer);
        if (!words->elements.empty()) {
            // Word 0 is the typeinfo address and word 1 starts the virtual
            // slots, so clearing the former does not move the latter.
            words->elements[0] = zero;
        }
    }

    // Decide what survives by reachability, not by a single reference count: a
    // live `_ZTI` names its own `_ZTS` and its base's `_ZTI`, so removing one
    // layer exposes the next and one pass would strand the ones behind it.
    // Roots are every global that is not class metadata plus every global an
    // instruction names (`throw` and `catch` bitcast `_ZTI<T>` into their
    // argument).
    std::unordered_set<const ir::GlobalVariable*> live;
    std::vector<const ir::GlobalVariable*> pending;
    const auto mark = [&](const ir::GlobalVariable* global) {
        if (global && live.insert(global).second) {
            pending.push_back(global);
        }
    };
    for (const auto& global : module_->globals()) {
        if (global && !is_metadata(global->name)) {
            mark(global.get());
        }
    }
    for (const auto& function : module_->functions()) {
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                for (const auto* operand : instruction->operands) {
                    if (operand && operand->kind == ir::ValueKind::Global) {
                        mark(static_cast<const ir::GlobalVariable*>(operand));
                    }
                }
            }
        }
    }
    while (!pending.empty()) {
        const auto* global = pending.back();
        pending.pop_back();
        if (!global->initializer ||
            global->initializer->kind != ir::ValueKind::ConstantAddressArray) {
            continue;
        }
        const auto* words = static_cast<const ir::ConstantAddressArray*>(global->initializer);
        for (const auto* element : words->elements) {
            if (element && element->kind == ir::ValueKind::Global) {
                mark(static_cast<const ir::GlobalVariable*>(element));
            }
        }
    }

    std::vector<ir::GlobalVariable*> dead;
    for (const auto& global : module_->globals()) {
        if (!global || !is_metadata(global->name) || live.count(global.get()) != 0) {
            continue;
        }
        dead.push_back(global.get());
    }
    for (auto* global : dead) {
        // Drop the initializer with the definition: a module-owned constant left
        // behind would keep naming the removed globals, and the verifier reads
        // every constant in the module, not only the reachable ones.
        auto* initializer = global->initializer;
        module_->remove_global(global);
        if (initializer && (initializer->kind == ir::ValueKind::ConstantAddressArray ||
                            initializer->kind == ir::ValueKind::ConstantDataArray)) {
            module_->remove_constant(static_cast<ir::Constant*>(initializer));
        }
    }
}

ir::Function* CIRGen::ensure_default_constructor(
    const frontend::RecordInfo* record) {
    if (!record) {
        return nullptr;
    }
    if (auto* existing = select_constructor(record->tag, 0)) {
        return existing;
    }
    const auto cached = default_constructors_.find(record);
    if (cached != default_constructors_.end()) {
        return cached->second;
    }
    const auto type_entry = record_types_.find(record);
    if (type_entry == record_types_.end() || !type_entry->second) {
        return nullptr;
    }
    ir::Function* base_constructor = nullptr;
    if (record->base && record->base->kind == frontend::TypeKind::Record &&
        record->base->record) {
        base_constructor = ensure_default_constructor(record->base->record.get());
    }
    bool needs_construction = record->polymorphic || base_constructor != nullptr;
    for (const auto& member : record->members) {
        if (member.type && member.type->kind == frontend::TypeKind::Record &&
            member.type->record &&
            ensure_default_constructor(member.type->record.get()) != nullptr) {
            needs_construction = true;
        }
        if (member.type && member.type->kind == frontend::TypeKind::Array &&
            member.type->element && member.type->element->record &&
            ensure_default_constructor(member.type->element->record.get()) !=
                nullptr) {
            needs_construction = true;
        }
        if (member.default_initializer) {
            needs_construction = true;
        }
    }
    if (!needs_construction) {
        default_constructors_[record] = nullptr;
        return nullptr;
    }
    const auto type = type_entry->second;
    auto* function_type = module_->types().function_type(
        module_->types().void_type(),
        {module_->types().pointer_type(type)}, false);
    auto* function = module_->add_function(record->tag + "_ctor_0",
                                           function_type, ir::Linkage::Weak,
                                           false);
    function->debug_name = record->tag + "::" + record->tag;
    function->add_parameter(module_->types().pointer_type(type), "this");
    const auto previous_function = current_function_;
    const auto previous_class = current_class_;
    const auto previous_destructor = in_destructor_;
    const auto previous_constructor = in_constructor_;
    auto* previous_block = builder_.insert_block();
    current_function_ = function;
    current_class_ = record;
    in_destructor_ = false;
    in_constructor_ = true;
    begin_synthesized_body(function);
    auto* entry = function->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(entry);
    auto* self = static_cast<ir::Value*>(function->parameters[0].get());
    if (base_constructor) {
        auto* base_self = self;
        if (base_self->type != base_constructor->type->parameters[0]) {
            base_self = builder_.create(
                ir::Opcode::BitCast, base_constructor->type->parameters[0],
                {base_self}, "implicit.base.this");
        }
        create_call_instruction(base_constructor, {base_self}, nullptr,
                             "implicit.base.ctor");
    }
    std::size_t field_position = 0;
    if (record->base && record->base->kind == frontend::TypeKind::Record &&
        record->base->record) {
        const auto base_type = record_types_.find(record->base->record.get());
        if (base_type != record_types_.end()) {
            field_position = base_type->second->fields.size();
        }
    } else if (record->polymorphic) {
        field_position = 1;
    }
    for (std::size_t member_index = 0;
         member_index < record->members.size(); ++member_index) {
        const auto& member = record->members[member_index];
        auto* constructor =
            member.type && member.type->kind == frontend::TypeKind::Record &&
                    member.type->record
                ? ensure_default_constructor(member.type->record.get())
                : nullptr;
        if (field_position >= type->fields.size()) {
            break;
        }
        auto* zero = module_->constant_int(int_type(), 0);
        auto* field_index = module_->constant_int(
            int_type(), static_cast<std::int64_t>(field_position));
        auto* field = builder_.create_gep(type, self, {zero, field_index}, false,
                                          "implicit.field");
        field->type = module_->types().pointer_type(
            type->fields[field_position]);
        if (member.default_initializer &&
            !member.default_initializer->children.empty() &&
            member.default_initializer->children.front()) {
            emit_member_initializer(
                field, type->fields[field_position], *record, member_index,
                *member.default_initializer->children.front());
        } else if (member.type &&
                   member.type->kind == frontend::TypeKind::Array &&
                   member.type->element && member.type->element->record) {
            auto* element_constructor = ensure_default_constructor(
                member.type->element->record.get());
            if (element_constructor) {
                for (std::uint64_t element_position = 0;
                     element_position < type->fields[field_position]->count;
                     ++element_position) {
                    auto* element_index = module_->constant_int(
                        int_type(),
                        static_cast<std::int64_t>(element_position));
                    auto* element = builder_.create_gep(
                        type->fields[field_position], field,
                        {zero, element_index}, false,
                        "implicit.member.element");
                    element->type = module_->types().pointer_type(
                        type->fields[field_position]->element);
                    auto* member_self = element;
                    if (member_self->type !=
                        element_constructor->type->parameters[0]) {
                        member_self = builder_.create(
                            ir::Opcode::BitCast,
                            element_constructor->type->parameters[0],
                            {member_self}, "implicit.member.this");
                    }
                    create_call_instruction(element_constructor, {member_self},
                                         nullptr, "implicit.member.ctor");
                }
            }
        } else if (constructor) {
            auto* member_self = field;
            if (member_self->type != constructor->type->parameters[0]) {
                member_self = builder_.create(
                    ir::Opcode::BitCast, constructor->type->parameters[0],
                    {member_self}, "implicit.member.this");
            }
            create_call_instruction(constructor, {member_self}, nullptr,
                                 "implicit.member.ctor");
        }
        field_position++;
    }
    if (record->polymorphic) {
        emit_vtable_init(self, type);
    }
    builder_.create_ret(nullptr);
    end_synthesized_body();
    current_function_ = previous_function;
    current_class_ = previous_class;
    in_destructor_ = previous_destructor;
    in_constructor_ = previous_constructor;
    builder_.set_insert_point(previous_block);
    default_constructors_[record] = function;
    return function;
}

ir::Function* CIRGen::ensure_member_destructor(
    const frontend::RecordInfo* record) {
    if (!record) {
        return nullptr;
    }
    const auto cached = member_destructors_.find(record);
    if (cached != member_destructors_.end()) {
        return cached->second;
    }
    auto record_type = record_types_.find(record);
    if (record_type == record_types_.end()) {
        // The record may not have been mapped yet: a template argument names a
        // type without mapping its record, so a class template that owns one
        // and deletes it found nothing here and emitted only the free. Mapping
        // it now is what makes `unique_ptr<T>` call T's destructor.
        static_cast<void>(map_record(*record));
        record_type = record_types_.find(record);
    }
    if (record_type == record_types_.end()) {
        return nullptr;
    }
    struct MemberDestructor {
        std::size_t position = 0;
        ir::Function* function = nullptr;
        std::uint64_t count = 1;
    };
    std::vector<MemberDestructor> member_destructors;
    for (std::size_t member_index = 0;
         member_index < record->members.size(); ++member_index) {
        const auto& member = record->members[member_index];
        const frontend::TypePtr record_type_of_member =
            member.type && member.type->kind == frontend::TypeKind::Array
                ? member.type->element
                : member.type;
        if (!record_type_of_member ||
            record_type_of_member->kind != frontend::TypeKind::Record ||
            !record_type_of_member->record) {
            continue;
        }
        const auto methods =
            class_methods_.find(record_type_of_member->record->tag);
        if (methods == class_methods_.end()) {
            continue;
        }
        const auto found =
            methods->second.find("~" + record_type_of_member->record->tag);
        if (found != methods->second.end()) {
            const std::uint64_t count =
                member.type->kind == frontend::TypeKind::Array
                    ? member.type->array_count
                    : 1;
            member_destructors.push_back({member_index, found->second, count});
        }
    }
    ir::Function* base_destructor = nullptr;
    if (record->base &&
        record->base->kind == frontend::TypeKind::Record &&
        record->base->record) {
        const auto base_methods =
            class_methods_.find(record->base->record->tag);
        if (base_methods != class_methods_.end()) {
            const auto found = base_methods->second.find(
                "~" + record->base->record->tag);
            if (found != base_methods->second.end() &&
                !found->second->declaration &&
                !found->second->blocks.empty()) {
                base_destructor = found->second;
            }
        }
        if (!base_destructor) {
            base_destructor =
                ensure_member_destructor(record->base->record.get());
        }
    }
    ir::Function* own_destructor = nullptr;
    const auto own_methods = class_methods_.find(record->tag);
    if (own_methods != class_methods_.end()) {
        const auto found = own_methods->second.find("~" + record->tag);
        // A destructor whose body has not been generated yet is still the one to
        // call: the call is emitted now and the body follows when its method is
        // generated. Requiring a non-empty body here made a class template's
        // `delete` free its object without destroying it whenever the owned
        // type's destructor came later in the translation unit.
        if (found != own_methods->second.end() &&
            !found->second->declaration) {
            own_destructor = found->second;
        }
    }
    if (member_destructors.empty() && !base_destructor &&
        !own_destructor) {
        return nullptr;
    }
    auto* function_type = module_->types().function_type(
        module_->types().void_type(),
        {module_->types().pointer_type(record_type->second)}, false);
    auto* function = module_->add_function(
        "__krc_member_dtor_" + record->tag, function_type,
        ir::Linkage::Internal, false);
    function->debug_name = record->tag + "::~" + record->tag;
    function->add_parameter(module_->types().pointer_type(record_type->second),
                            "this");
    const auto previous_function = current_function_;
    const auto previous_class = current_class_;
    auto* previous_block = builder_.insert_block();
    const auto previous_scopes = std::move(scopes_);
    scopes_.clear();
    current_function_ = function;
    current_class_ = nullptr;
    begin_synthesized_body(function);
    auto* entry = function->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(entry);
    push_scope();
    const auto type = record_type->second;
    auto* this_argument = function->parameters[0].get();
    if (own_destructor) {
        auto* self = static_cast<ir::Value*>(this_argument);
        if (self->type != own_destructor->type->parameters[0]) {
            self = builder_.create(
                ir::Opcode::BitCast,
                own_destructor->type->parameters[0], {self},
                "own.dtor.this");
        }
        create_call_instruction(own_destructor, {self}, nullptr, "own.dtor");
    }
    const auto field_offset =
        type->fields.size() >= record->members.size()
            ? type->fields.size() - record->members.size()
            : 0;
    // A union has one coverage field and no member subobjects at sequential
    // offsets; its active member's destructor is not tracked through this path.
    for (auto entry_it = member_destructors.rbegin();
         !record->is_union && entry_it != member_destructors.rend(); ++entry_it) {
        const auto position = field_offset + entry_it->position;
        if (position >= type->fields.size()) {
            continue;
        }
        auto* zero = module_->constant_int(int_type(), 0);
        auto* field_index = module_->constant_int(
            int_type(), static_cast<std::int64_t>(position));
        auto* field = builder_.create_gep(
            type, this_argument, {zero, field_index}, false,
            "member.dtor.field");
        field->type = module_->types().pointer_type(type->fields[position]);
        const auto call_member_destructor =
            [&](ir::Value* address) {
                auto* self = address;
                if (self->type !=
                    entry_it->function->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast,
                        entry_it->function->type->parameters[0], {self},
                        "member.dtor.this");
                }
                create_call_instruction(entry_it->function, {self}, nullptr,
                                     "member.dtor");
            };
        if (entry_it->count <= 1) {
            call_member_destructor(field);
            continue;
        }
        auto* index_slot =
            builder_.create_alloca(int_type(), 0, "member.dtor.index");
        builder_.create_store(module_->constant_int(int_type(), 0),
                              index_slot);
        auto* condition = current_function_->add_block("member.dtor.cond");
        auto* body = current_function_->add_block("member.dtor.body");
        auto* done = current_function_->add_block("member.dtor.done");
        emit_branch(condition);
        builder_.set_insert_point(condition);
        auto* index = builder_.create_load(int_type(), index_slot, false, 0,
                                           "member.dtor.index.load");
        auto* limit = module_->constant_int(
            int_type(), static_cast<std::int64_t>(entry_it->count));
        auto* compare = builder_.create_icmp(ir::ICmpPredicate::Ult, index,
                                             limit, "member.dtor.cmp");
        emit_conditional_branch(compare, body, done);
        builder_.set_insert_point(body);
        auto* element = builder_.create_gep(
            type->fields[position], field, {zero, index}, false,
            "member.dtor.element");
        element->type = module_->types().pointer_type(
            type->fields[position]->element);
        call_member_destructor(element);
        auto* next = builder_.create_add(
            index, module_->constant_int(int_type(), 1), "member.dtor.next");
        builder_.create_store(next, index_slot);
        emit_branch(condition);
        builder_.set_insert_point(done);
    }
    if (base_destructor) {
        auto* self = static_cast<ir::Value*>(this_argument);
        if (self->type != base_destructor->type->parameters[0]) {
            self = builder_.create(
                ir::Opcode::BitCast,
                base_destructor->type->parameters[0], {self},
                "base.dtor.this");
        }
        create_call_instruction(base_destructor, {self}, nullptr,
                             "base.dtor");
    }
    builder_.create_ret(nullptr);
    end_synthesized_body();
    scopes_ = std::move(previous_scopes);
    current_function_ = previous_function;
    current_class_ = previous_class;
    builder_.set_insert_point(previous_block);
    member_destructors_.emplace(record, function);
    // A synthesized member destructor is a destructor: a throw from it during
    // unwinding terminates (ADR 0068). It is non-throwing on the normal path
    // only when the record's own destructor is not declared `noexcept(false)`;
    // the implicit rule follows the class's declaration, not a member's.
    destructor_functions_.insert(function);
    const bool declared_potentially_throwing =
        own_destructor != nullptr &&
        destructor_functions_.count(own_destructor) != 0 &&
        noexcept_functions_.count(own_destructor) == 0;
    if (!declared_potentially_throwing) {
        noexcept_functions_.insert(function);
    }
    return function;
}

void CIRGen::generate_global_constructors() {
    if (global_ctors_.empty() && global_initializers_.empty() &&
        global_arrays_.empty() && static_local_cleanups_.empty()) {
        return;
    }
    // A translation unit that does not define `main` cannot rely on the main
    // wrapper to reach its initializer. Its per-TU init/destroy functions join
    // the linker-rooted `.init_array`/`.fini_array` walked by startup, in object
    // link order. The `main` unit keeps the wrapper path (its init runs after
    // those arrays and its destroy before the `.fini_array` walk), preserving
    // the existing single-TU ordering and wrapper behavior.
    const bool defines_main = functions_.find("main") != functions_.end();
    const bool has_constructor_globals =
        !global_ctors_.empty() || !global_arrays_.empty() ||
        !static_local_cleanups_.empty();
    const auto void_type = module_->types().void_type();
    const auto void_function =
        module_->types().function_type(void_type, {}, false);
    std::vector<ir::Function*> constructors;
    std::vector<ir::Function*> ctor_functions(global_ctors_.size(), nullptr);
    std::size_t constructor_index = 0;
    for (std::size_t info_index = 0;
         info_index < global_ctors_.size(); ++info_index) {
        const auto& info = global_ctors_[info_index];
        if (!info.global || !info.record) {
            continue;
        }
        if (info.copy_construct && !info.arguments.empty() &&
            info.arguments.front()) {
            // Copy-initialisation from a same-type lvalue: the copy
            // constructor (or the implicit member-wise copy) runs with the
            // source object's address, never a constructor picked by arity.
            auto* function = module_->add_function(
                "__krc_global_ctor_" + std::to_string(constructor_index++),
                void_function, ir::Linkage::Internal, false);
            const auto previous_function = current_function_;
            const auto previous_class = current_class_;
            auto* previous_block = builder_.insert_block();
            const auto previous_scopes = std::move(scopes_);
            scopes_.clear();
            current_function_ = function;
            current_class_ = nullptr;
            begin_synthesized_body(function);
            auto* entry = function->add_block("entry");
            builder_.reset_value_names();
            builder_.set_insert_point(entry);
            push_scope();
            auto source = emit_lvalue(*info.arguments.front());
            if (source.value && source.type) {
                emit_copy_construct(info.global, source.value,
                                    info.global->element_type);
            } else {
                error(info.arguments.front()->location,
                      "global copy initializer is not an lvalue");
            }
            builder_.create_ret(nullptr);
            end_synthesized_body();
            scopes_ = std::move(previous_scopes);
            current_function_ = previous_function;
            current_class_ = previous_class;
            builder_.set_insert_point(previous_block);
            constructors.push_back(function);
            ctor_functions[info_index] = function;
            continue;
        }
        auto* constructor =
            select_constructor(info.record->tag, info.arguments);
        if (!constructor && info.aggregate_initializer != nullptr) {
            // An aggregate record with default member initializers but no
            // user constructor: write the explicit brace elements at run time
            // and fill the omitted members from their defaults. Falling into
            // the default-construct path here would discard the explicit
            // element and leave only the DMI value.
            auto* function = module_->add_function(
                "__krc_global_ctor_" + std::to_string(constructor_index++),
                void_function, ir::Linkage::Internal, false);
            const auto previous_function = current_function_;
            const auto previous_class = current_class_;
            auto* previous_block = builder_.insert_block();
            const auto previous_scopes = std::move(scopes_);
            scopes_.clear();
            current_function_ = function;
            current_class_ = nullptr;
            begin_synthesized_body(function);
            auto* entry = function->add_block("entry");
            builder_.reset_value_names();
            builder_.set_insert_point(entry);
            push_scope();
            emit_initializer(*info.aggregate_initializer, info.global,
                             info.global->element_type);
            builder_.create_ret(nullptr);
            end_synthesized_body();
            scopes_ = std::move(previous_scopes);
            current_function_ = previous_function;
            current_class_ = previous_class;
            builder_.set_insert_point(previous_block);
            constructors.push_back(function);
            ctor_functions[info_index] = function;
            continue;
        }
        if (!constructor && info.default_construct) {
            auto* function = module_->add_function(
                "__krc_global_ctor_" + std::to_string(constructor_index++),
                void_function, ir::Linkage::Internal, false);
            const auto previous_function = current_function_;
            const auto previous_class = current_class_;
            auto* previous_block = builder_.insert_block();
            const auto previous_scopes = std::move(scopes_);
            scopes_.clear();
            current_function_ = function;
            current_class_ = nullptr;
            begin_synthesized_body(function);
            auto* entry = function->add_block("entry");
            builder_.reset_value_names();
            builder_.set_insert_point(entry);
            push_scope();
            const auto type = info.global->element_type;
            if (info.record->base &&
                info.record->base->kind == frontend::TypeKind::Record &&
                info.record->base->record) {
                auto* base_constructor = select_constructor(
                    info.record->base->record->tag, 0);
                if (base_constructor) {
                    auto* self = static_cast<ir::Value*>(info.global);
                    if (self->type !=
                        base_constructor->type->parameters[0]) {
                        self = builder_.create(
                            ir::Opcode::BitCast,
                            base_constructor->type->parameters[0], {self},
                            "global.base.ctor.this");
                    }
                    create_call_instruction(base_constructor, {self}, nullptr,
                                         "global.base.ctor");
                }
            }
            const auto field_offset =
                type->fields.size() >= info.record->members.size()
                    ? type->fields.size() - info.record->members.size()
                    : 0;
            for (std::size_t member_index = 0;
                 !info.record->is_union &&
                 member_index < info.record->members.size() &&
                 member_index < type->fields.size();
                 ++member_index) {
                const auto& member = info.record->members[member_index];
                const auto position = field_offset + member_index;
                if (position >= type->fields.size()) {
                    continue;
                }
                auto* zero = module_->constant_int(int_type(), 0);
                auto* field_index = module_->constant_int(
                    int_type(), static_cast<std::int64_t>(position));
                auto* field = builder_.create_gep(
                    type, info.global, {zero, field_index}, false,
                    "global.default.field");
                field->type = module_->types().pointer_type(
                    type->fields[position]);
                if (member.default_initializer &&
                    !member.default_initializer->children.empty() &&
                    member.default_initializer->children.front()) {
                    emit_member_initializer(
                        field, type->fields[position], *info.record,
                        member_index,
                        *member.default_initializer->children.front());
                    continue;
                }
                if (member.type &&
                    member.type->kind == frontend::TypeKind::Array &&
                    member.type->element && member.type->element->record) {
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
                                auto* element_index = module_->constant_int(
                                    int_type(),
                                    static_cast<std::int64_t>(
                                        element_position));
                                auto* element = builder_.create_gep(
                                    type->fields[position], field,
                                    {zero, element_index}, false,
                                    "global.member.ctor.element");
                                element->type =
                                    module_->types().pointer_type(
                                        type->fields[position]->element);
                                auto* self = element;
                                if (self->type !=
                                    element_constructor->type
                                        ->parameters[0]) {
                                    self = builder_.create(
                                        ir::Opcode::BitCast,
                                        element_constructor->type
                                            ->parameters[0],
                                        {self}, "global.member.ctor.this");
                                }
                                create_call_instruction(
                                    element_constructor, {self}, nullptr,
                                    "global.member.ctor");
                            }
                        }
                    }
                    continue;
                }
                if (!member.type ||
                    member.type->kind != frontend::TypeKind::Record ||
                    !member.type->record) {
                    continue;
                }
                auto* member_constructor = select_constructor(
                    member.type->record->tag, 0);
                if (!member_constructor) {
                    continue;
                }
                auto* self = field;
                if (self->type !=
                    member_constructor->type->parameters[0]) {
                    self = builder_.create(
                        ir::Opcode::BitCast,
                        member_constructor->type->parameters[0], {self},
                        "global.member.this");
                }
                create_call_instruction(member_constructor, {self}, nullptr,
                                     "global.member.ctor");
            }
            builder_.create_ret(nullptr);
            end_synthesized_body();
            scopes_ = std::move(previous_scopes);
            current_function_ = previous_function;
            current_class_ = previous_class;
            builder_.set_insert_point(previous_block);
            constructors.push_back(function);
            ctor_functions[info_index] = function;
            continue;
        }
        if (!constructor) {
            continue;
        }
        auto* function = module_->add_function(
            "__krc_global_ctor_" + std::to_string(constructor_index++),
            void_function, ir::Linkage::Internal, false);
        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        begin_synthesized_body(function);
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        auto* self = static_cast<ir::Value*>(info.global);
        if (self->type != constructor->type->parameters[0]) {
            self = builder_.create(ir::Opcode::BitCast,
                                   constructor->type->parameters[0], {self},
                                   "global.this");
        }
        std::vector<ir::Value*> arguments{self};
        for (std::size_t index = 0; index < info.arguments.size(); ++index) {
            if (!info.arguments[index]) {
                continue;
            }
            auto argument = emit_expression(*info.arguments[index]);
            if (!argument.value) {
                continue;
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
                             "global.ctor");
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_scopes);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);
        constructors.push_back(function);
        ctor_functions[info_index] = function;
    }
    // A bare array of class records with a default constructor needs each
    // flattened leaf element constructed at run time; one loop serves any
    // element count, so a long or nested array does not multiply the image.
    std::vector<ir::Function*> array_ctor_functions(global_arrays_.size(),
                                                    nullptr);
    std::size_t array_constructor_index = 0;
    for (std::size_t info_index = 0;
         info_index < global_arrays_.size(); ++info_index) {
        const auto& info = global_arrays_[info_index];
        if (!info.global || !info.default_constructor || !info.element ||
            info.count == 0 ||
            info.default_constructor->type->parameters.empty()) {
            continue;
        }
        auto* function = module_->add_function(
            "__krc_global_array_ctor_" +
                std::to_string(array_constructor_index++),
            void_function, ir::Linkage::Internal, false);
        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        begin_synthesized_body(function);
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        emit_array_constructors(
            info.global, info.global->element_type, info.element, info.count,
            info.default_constructor, "global.array.ctor");
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_scopes);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);
        constructors.push_back(function);
        array_ctor_functions[info_index] = function;
    }
    std::vector<ir::Function*> destructors;
    std::vector<ir::Function*> global_ctor_dtors(global_ctors_.size(), nullptr);
    std::vector<ir::Function*> global_array_dtors(global_arrays_.size(),
                                                  nullptr);
    std::vector<std::pair<std::uint64_t, ir::Function*>>
        ordered_global_destructors;
    std::size_t destructor_index = 0;
    for (std::size_t info_index = 0;
         info_index < global_ctors_.size(); ++info_index) {
        const auto& info = global_ctors_[info_index];
        if (!info.global || !info.record) {
            continue;
        }
        ir::Function* destructor = nullptr;
        for (auto* current = info.record; current != nullptr;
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
        ir::Function* base_destructor = nullptr;
        if (info.record->base &&
            info.record->base->kind == frontend::TypeKind::Record &&
            info.record->base->record) {
            const auto base_methods =
                class_methods_.find(info.record->base->record->tag);
            if (base_methods != class_methods_.end()) {
                const auto found = base_methods->second.find(
                    "~" + info.record->base->record->tag);
                if (found != base_methods->second.end()) {
                    base_destructor = found->second;
                }
            }
            if (!base_destructor) {
                base_destructor = ensure_member_destructor(
                    info.record->base->record.get());
            }
        }
        if (!destructor) {
            bool has_member_destructor = false;
            for (const auto& member : info.record->members) {
                if (member.type &&
                    member.type->kind == frontend::TypeKind::Array &&
                    member.type->element && member.type->element->record) {
                    const auto element_methods = class_methods_.find(
                        member.type->element->record->tag);
                    if (element_methods != class_methods_.end() &&
                        element_methods->second.find(
                            "~" + member.type->element->record->tag) !=
                            element_methods->second.end()) {
                        has_member_destructor = true;
                    }
                    continue;
                }
                if (!member.type ||
                    member.type->kind != frontend::TypeKind::Record ||
                    !member.type->record) {
                    continue;
                }
                const auto member_methods =
                    class_methods_.find(member.type->record->tag);
                if (member_methods != class_methods_.end() &&
                    member_methods->second.find(
                        "~" + member.type->record->tag) !=
                        member_methods->second.end()) {
                    has_member_destructor = true;
                }
            }
            if (!has_member_destructor && !base_destructor) {
                continue;
            }
        }
        auto* function = module_->add_function(
            "__krc_global_dtor_" + std::to_string(destructor_index++),
            void_function, ir::Linkage::Internal, false);
        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        begin_synthesized_body(function);
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        auto* self = static_cast<ir::Value*>(info.global);
        if (destructor) {
            if (self->type != destructor->type->parameters[0]) {
                self = builder_.create(ir::Opcode::BitCast,
                                       destructor->type->parameters[0],
                                       {self}, "global.dtor.this");
            }
            create_call_instruction(destructor, {self}, nullptr, "global.dtor");
        }
        const auto type = info.global->element_type;
        const auto field_offset =
            type->fields.size() >= info.record->members.size()
                ? type->fields.size() - info.record->members.size()
                : 0;
        for (std::size_t member_index = info.record->members.size();
             !info.record->is_union && member_index > 0; --member_index) {
            const auto& member = info.record->members[member_index - 1];
            if (member.type &&
                member.type->kind == frontend::TypeKind::Array &&
                member.type->element && member.type->element->record) {
                const auto position = field_offset + member_index - 1;
                if (position >= type->fields.size()) {
                    continue;
                }
                const auto element_methods = class_methods_.find(
                    member.type->element->record->tag);
                if (element_methods == class_methods_.end()) {
                    continue;
                }
                const auto found = element_methods->second.find(
                    "~" + member.type->element->record->tag);
                if (found == element_methods->second.end()) {
                    continue;
                }
                auto* zero = module_->constant_int(int_type(), 0);
                auto* field_index = module_->constant_int(
                    int_type(), static_cast<std::int64_t>(position));
                auto* field = builder_.create_gep(
                    type, info.global, {zero, field_index}, false,
                    "global.member.dtor.field");
                field->type = module_->types().pointer_type(
                    type->fields[position]);
                auto* index_slot = builder_.create_alloca(
                    int_type(), 0, "global.member.dtor.index");
                builder_.create_store(
                    module_->constant_int(int_type(), 0), index_slot);
                auto* condition = current_function_->add_block(
                    "global.member.dtor.cond");
                auto* body = current_function_->add_block(
                    "global.member.dtor.body");
                auto* done = current_function_->add_block(
                    "global.member.dtor.done");
                emit_branch(condition);
                builder_.set_insert_point(condition);
                auto* index = builder_.create_load(
                    int_type(), index_slot, false, 0,
                    "global.member.dtor.index.load");
                auto* limit = module_->constant_int(
                    int_type(),
                    static_cast<std::int64_t>(type->fields[position]->count));
                auto* compare = builder_.create_icmp(
                    ir::ICmpPredicate::Ult, index, limit,
                    "global.member.dtor.cmp");
                emit_conditional_branch(compare, body, done);
                builder_.set_insert_point(body);
                auto* element = builder_.create_gep(
                    type->fields[position], field, {zero, index}, false,
                    "global.member.dtor.element");
                element->type = module_->types().pointer_type(
                    type->fields[position]->element);
                auto* member_self = element;
                if (member_self->type !=
                    found->second->type->parameters[0]) {
                    member_self = builder_.create(
                        ir::Opcode::BitCast,
                        found->second->type->parameters[0], {member_self},
                        "global.member.dtor.this");
                }
                create_call_instruction(found->second, {member_self}, nullptr,
                                     "global.member.dtor");
                auto* next = builder_.create_add(
                    index, module_->constant_int(int_type(), 1),
                    "global.member.dtor.next");
                builder_.create_store(next, index_slot);
                emit_branch(condition);
                builder_.set_insert_point(done);
                continue;
            }
            if (!member.type ||
                member.type->kind != frontend::TypeKind::Record ||
                !member.type->record) {
                continue;
            }
            const auto member_methods =
                class_methods_.find(member.type->record->tag);
            if (member_methods == class_methods_.end()) {
                continue;
            }
            const auto found = member_methods->second.find(
                "~" + member.type->record->tag);
            if (found == member_methods->second.end()) {
                continue;
            }
            const auto position = field_offset + member_index - 1;
            if (position >= type->fields.size()) {
                continue;
            }
            auto* zero = module_->constant_int(int_type(), 0);
            auto* field_index = module_->constant_int(
                int_type(), static_cast<std::int64_t>(position));
            auto* field = builder_.create_gep(
                type, info.global, {zero, field_index}, false,
                "global.member.dtor.field");
            field->type = module_->types().pointer_type(
                type->fields[position]);
            auto* member_self = field;
            if (member_self->type !=
                found->second->type->parameters[0]) {
                member_self = builder_.create(
                    ir::Opcode::BitCast,
                    found->second->type->parameters[0], {member_self},
                    "global.member.dtor.this");
            }
            create_call_instruction(found->second, {member_self}, nullptr,
                                 "global.member.dtor");
        }
        if (base_destructor) {
            auto* base_self = static_cast<ir::Value*>(info.global);
            if (base_self->type !=
                base_destructor->type->parameters[0]) {
                base_self = builder_.create(
                    ir::Opcode::BitCast,
                    base_destructor->type->parameters[0], {base_self},
                    "global.base.dtor.this");
            }
            create_call_instruction(base_destructor, {base_self}, nullptr,
                                 "global.base.dtor");
        }
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_scopes);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);
        ordered_global_destructors.push_back({info.order, function});
        global_ctor_dtors[info_index] = function;
    }
    // A file-scope array of class records is destroyed after `main` returns;
    // its entry joins the same construction-order sort as single globals.
    for (std::size_t info_index = 0;
         info_index < global_arrays_.size(); ++info_index) {
        const auto& info = global_arrays_[info_index];
        if (!info.global || !info.destructor || !info.element ||
            info.count == 0) {
            continue;
        }
        auto* function = module_->add_function(
            "__krc_global_array_dtor_" + std::to_string(destructor_index++),
            void_function, ir::Linkage::Internal, false);
        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        begin_synthesized_body(function);
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        emit_cleanup_sequence(
            {LocalCleanup{info.global, info.destructor, info.count,
                          info.element}});
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_scopes);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);
        ordered_global_destructors.push_back({info.order, function});
        global_array_dtors[info_index] = function;
    }
    // Fill the placeholder wrappers created when a block-scope static
    // declaration was lowered. Registration happens at that declaration's guard,
    // so only constructed statics enter the runtime reverse-order list.
    for (const auto& info : static_local_cleanups_) {
        if (!info.wrapper || !info.global || !info.destructor ||
            !info.element || info.count == 0) {
            continue;
        }
        auto* function = info.wrapper;
        const auto previous_function = current_function_;
        const auto previous_class = current_class_;
        auto* previous_block = builder_.insert_block();
        const auto previous_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = function;
        current_class_ = nullptr;
        begin_synthesized_body(function);
        auto* entry = function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(entry);
        push_scope();
        emit_cleanup_sequence(
            {LocalCleanup{info.global, info.destructor, info.count,
                          info.element}});
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_scopes);
        current_function_ = previous_function;
        current_class_ = previous_class;
        builder_.set_insert_point(previous_block);
    }
    // Destruction is the exact reverse of the dynamic initialization order.
    std::stable_sort(
        ordered_global_destructors.begin(),
        ordered_global_destructors.end(),
        [](const auto& left, const auto& right) {
            return left.first < right.first;
        });
    for (const auto& entry : ordered_global_destructors) {
        destructors.push_back(entry.second);
    }

    auto* init_function = module_->add_function(
        "__krc_init_globals", void_function, ir::Linkage::Internal, false);
    const auto previous_function = current_function_;
    const auto previous_class = current_class_;
    auto* previous_block = builder_.insert_block();
    const auto previous_scopes = std::move(scopes_);
    scopes_.clear();
    current_function_ = init_function;
    current_class_ = nullptr;
    begin_synthesized_body(init_function);
    auto* entry = init_function->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(entry);
    push_scope();
    // One action list in declaration order: single-object constructors, array
    // constructor loops and run-time aggregate/scalar initializers all join the
    // same ordering, so destruction (the reverse list) is exact.
    struct GlobalInitAction {
        std::uint64_t order = 0;
        int kind = 0;  // 0 = single ctor, 1 = array ctor, 2 = initializer
        std::size_t index = 0;
    };
    std::vector<GlobalInitAction> init_actions;
    for (std::size_t index = 0; index < global_ctors_.size(); ++index) {
        if (ctor_functions[index] != nullptr) {
            init_actions.push_back(
                {global_ctors_[index].order, 0, index});
        }
    }
    for (std::size_t index = 0; index < global_arrays_.size(); ++index) {
        if (array_ctor_functions[index] != nullptr) {
            init_actions.push_back(
                {global_arrays_[index].order, 1, index});
        }
    }
    for (std::size_t index = 0; index < global_initializers_.size(); ++index) {
        if (global_initializers_[index].global &&
            global_initializers_[index].expression) {
            init_actions.push_back(
                {global_initializers_[index].order, 2, index});
        }
    }
    std::stable_sort(
        init_actions.begin(), init_actions.end(),
        [](const GlobalInitAction& left, const GlobalInitAction& right) {
            return left.order < right.order;
        });
    for (const auto& action : init_actions) {
        if (action.kind == 0) {
            create_call_instruction(ctor_functions[action.index], {},
                                    nullptr, "init.global");
            continue;
        }
        if (action.kind == 1) {
            create_call_instruction(array_ctor_functions[action.index], {},
                                    nullptr, "init.array");
            continue;
        }
        const auto& info = global_initializers_[action.index];
        if (info.expression->kind == frontend::AstKind::InitializerList ||
            (info.expression->kind == frontend::AstKind::ExpressionStatement &&
             info.global->element_type &&
             (info.global->element_type->kind == ir::TypeKind::Struct ||
              info.global->element_type->kind == ir::TypeKind::Union ||
              info.global->element_type->kind == ir::TypeKind::Array))) {
            if (emit_constant_global_initializer(*info.expression,
                                                 info.global)) {
                continue;
            }
            emit_initializer(*info.expression, info.global,
                             info.global->element_type);
            continue;
        }
        long long constant = 0;
        if (info.global->element_type &&
            ir::is_integer(info.global->element_type) &&
            sema_.evaluate_constant_expression(*info.expression, constant)) {
            info.global->initializer =
                module_->constant_int(info.global->element_type, constant);
            continue;
        }
        // A pointer to a string literal is a constant address, so it belongs in
        // the object's data, not in a run-time store. The store lived in this
        // translation unit's own `__krc_init_globals`, and only the TU that
        // defines `main` gets that function called: a `static const char*` in any
        // other file was left null and the first strcpy through it faulted.
        if (info.global->element_type &&
            info.global->element_type->kind == ir::TypeKind::Pointer &&
            info.expression->kind == frontend::AstKind::StringLiteral) {
            auto text = decode_string(info.expression->text);
            text.push_back(0);
            const auto string_type = module_->types().array_type(
                module_->types().int_type(8, true), text.size());
            auto* string_global = module_->add_global(
                ".str." + std::to_string(string_counter_++), string_type, true,
                1);
            string_global->initializer = module_->constant_data_array(
                string_type,
                std::vector<std::uint8_t>(text.begin(), text.end()));
            info.global->initializer = module_->constant_address_array(
                info.global->element_type, {string_global});
            continue;
        }
        auto value = emit_expression(*info.expression);
        if (!value.value) {
            continue;
        }
        builder_.create_store(
            promote(value.value, value.type, info.global->element_type),
            info.global);
    }
    builder_.create_ret(nullptr);
    end_synthesized_body();
    scopes_ = std::move(previous_scopes);
    current_function_ = previous_function;
    current_class_ = previous_class;
    builder_.set_insert_point(previous_block);

    ir::Function* destroy_function = nullptr;
    if (!destructors.empty() || !static_local_cleanups_.empty()) {
        destroy_function = module_->add_function(
            "__krc_destroy_globals", void_function, ir::Linkage::Internal,
            false);
        const auto previous_destroy_function = current_function_;
        const auto previous_destroy_class = current_class_;
        auto* previous_destroy_block = builder_.insert_block();
        const auto previous_destroy_scopes = std::move(scopes_);
        scopes_.clear();
        current_function_ = destroy_function;
        current_class_ = nullptr;
        begin_synthesized_body(destroy_function);
        auto* destroy_entry = destroy_function->add_block("entry");
        builder_.reset_value_names();
        builder_.set_insert_point(destroy_entry);
        push_scope();
        if (static_cleanup_head_) {
            const auto byte_type = module_->types().int_type(8, false);
            const auto byte_pointer =
                module_->types().pointer_type(byte_type);
            const auto node_type =
                module_->types().array_type(byte_pointer, 2);
            auto* cursor = builder_.create_alloca(
                byte_pointer, 0, "static.cleanup.cursor");
            auto* initial = builder_.create_load(
                byte_pointer, static_cleanup_head_, false, 0,
                "static.cleanup.start");
            builder_.create_store(initial, cursor);
            auto* condition = destroy_function->add_block(
                "static.cleanup.cond");
            auto* body = destroy_function->add_block("static.cleanup.body");
            auto* done = destroy_function->add_block("static.cleanup.done");
            emit_branch(condition);
            builder_.set_insert_point(condition);
            auto* current = builder_.create_load(
                byte_pointer, cursor, false, 0, "static.cleanup.current");
            auto* null = module_->constant_null(byte_pointer);
            auto* compare = builder_.create_icmp(
                ir::ICmpPredicate::Ne, current, null, "static.cleanup.cmp");
            emit_conditional_branch(compare, body, done);
            builder_.set_insert_point(body);
            auto* node = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(node_type), {current},
                "static.cleanup.node");
            const auto zero = module_->constant_int(int_type(), 0);
            const auto one = module_->constant_int(int_type(), 1);
            auto* function_slot = builder_.create_gep(
                node_type, node, {zero, zero}, false,
                "static.cleanup.fn.slot");
            function_slot->type =
                module_->types().pointer_type(byte_pointer);
            auto* function_bytes = builder_.create_load(
                byte_pointer, function_slot, false, 0,
                "static.cleanup.fn");
            auto* function = builder_.create(
                ir::Opcode::BitCast,
                module_->types().pointer_type(void_function),
                {function_bytes}, "static.cleanup.fn.ptr");
            create_call_instruction(function, {}, nullptr,
                                    "static.cleanup.call");
            auto* next_slot = builder_.create_gep(
                node_type, node, {zero, one}, false,
                "static.cleanup.next.slot");
            next_slot->type = module_->types().pointer_type(byte_pointer);
            auto* next = builder_.create_load(
                byte_pointer, next_slot, false, 0, "static.cleanup.next");
            builder_.create_store(next, cursor);
            emit_branch(condition);
            builder_.set_insert_point(done);
        }
        for (auto destructor = destructors.rbegin();
             destructor != destructors.rend(); ++destructor) {
            create_call_instruction(*destructor, {}, nullptr, "destroy.global");
        }
        builder_.create_ret(nullptr);
        end_synthesized_body();
        scopes_ = std::move(previous_destroy_scopes);
        current_function_ = previous_destroy_function;
        current_class_ = previous_destroy_class;
        builder_.set_insert_point(previous_destroy_block);
    }

    if (!defines_main && has_constructor_globals) {
        const auto entry_type = module_->types().array_type(int_type(), 1);
        const auto entry_alignment =
            static_cast<std::uint32_t>(profile_.pointer_bits / 8);
        const auto add_entry = [&](const std::string& name,
                                   ir::Function* target,
                                   ir::GlobalSection section) {
            auto* entry = module_->add_global(name, entry_type, true,
                                              entry_alignment);
            entry->internal = true;
            entry->section = section;
            entry->initializer = module_->constant_address_array(
                entry_type, {target});
        };
        add_entry("__krc_init_array_entry", init_function,
                  ir::GlobalSection::InitArray);
        if (destroy_function) {
            add_entry("__krc_fini_array_entry", destroy_function,
                      ir::GlobalSection::FiniArray);
        }
    }

    const auto main_entry = functions_.find("main");
    if (main_entry == functions_.end()) {
        return;
    }
    auto* user_main = main_entry->second;
    user_main->name = "__krc_user_main";
    functions_.erase(main_entry);
    functions_["__krc_user_main"] = user_main;
    auto* wrapper =
        module_->add_function("main", user_main->type,
                              ir::Linkage::External, false);
    for (const auto& parameter : user_main->parameters) {
        wrapper->add_parameter(parameter->type, parameter->name);
    }
    const auto previous_block2 = builder_.insert_block();
    const auto previous_function2 = current_function_;
    const auto previous_class2 = current_class_;
    const auto previous_scopes2 = std::move(scopes_);
    scopes_.clear();
    current_function_ = wrapper;
    current_class_ = nullptr;
    auto* wrapper_entry = wrapper->add_block("entry");
    builder_.reset_value_names();
    builder_.set_insert_point(wrapper_entry);
    push_scope();
    create_call_instruction(init_function, {}, nullptr, "init.globals");
    std::vector<ir::Value*> arguments;
    for (const auto& parameter : wrapper->parameters) {
        arguments.push_back(parameter.get());
    }
    auto* call = create_call_instruction(user_main, std::move(arguments),
                                      user_main->type->return_type,
                                      "user.main");
    if (destroy_function) {
        create_call_instruction(destroy_function, {}, nullptr,
                             "destroy.globals");
    }
    if (ir::is_void(user_main->type->return_type)) {
        builder_.create_ret(nullptr);
    } else {
        builder_.create_ret(call);
    }
    scopes_ = std::move(previous_scopes2);
    current_function_ = previous_function2;
    current_class_ = previous_class2;
    builder_.set_insert_point(previous_block2);
}

void CIRGen::error(const frontend::SourceLocation& location, std::string message) {
    had_error_ = true;
    diagnostics_.report(frontend::Severity::Error, location, std::move(message));
}

ir::TypePtr CIRGen::map_type(frontend::TypePtr type) {
    if (!type) {
        return module_->types().int_type(static_cast<unsigned>(profile_.int_bits), true);
    }

    ir::TypePtr result = nullptr;
    switch (type->kind) {
    case frontend::TypeKind::Void:
        result = module_->types().void_type();
        break;
    case frontend::TypeKind::Bool:
        result = module_->types().bool_type();
        break;
    case frontend::TypeKind::Char:
        result = module_->types().int_type(8, !type->is_unsigned);
        break;
    case frontend::TypeKind::Short:
        result = module_->types().int_type(profile_.short_bits, !type->is_unsigned);
        break;
    case frontend::TypeKind::Int:
        result = module_->types().int_type(profile_.int_bits, !type->is_unsigned);
        break;
    case frontend::TypeKind::Long:
        result = module_->types().int_type(profile_.long_bits, !type->is_unsigned);
        break;
    case frontend::TypeKind::LongLong:
        result = module_->types().int_type(profile_.long_long_bits, !type->is_unsigned);
        break;
    case frontend::TypeKind::Float:
        result = module_->types().float_type(profile_.float_bits == 0 ? 32
                                                                      : profile_.float_bits);
        break;
    case frontend::TypeKind::Double:
        result = module_->types().float_type(profile_.double_bits == 0 ? 64
                                                                       : profile_.double_bits);
        break;
    case frontend::TypeKind::LongDouble:
        result = module_->types().float_type(profile_.long_double_bits == 0
                                                 ? 64
                                                 : profile_.long_double_bits);
        break;
    case frontend::TypeKind::Pointer:
        result = module_->types().pointer_type(map_type(type->element));
        break;
    case frontend::TypeKind::Array:
        result = module_->types().array_type(
            map_type(type->element), type->array_has_count ? type->array_count : 0);
        break;
    case frontend::TypeKind::Enum:
        // Sema decides the underlying signedness of an enum (currently signed
        // int); map that choice instead of hardcoding signed, so an unsigned
        // enum in the front end cannot silently acquire signed comparisons.
        result = module_->types().int_type(profile_.int_bits, !type->is_unsigned);
        break;
    case frontend::TypeKind::Function:
        result = map_function_type(type);
        break;
    case frontend::TypeKind::Record:
        result = type->record ? map_record(*type->record)
                              : module_->types().int_type(profile_.int_bits);
        break;
    }

    return result;
}

ir::TypePtr CIRGen::map_record(const frontend::RecordInfo& record) {
    const auto cached = record_types_.find(&record);
    if (cached != record_types_.end()) {
        return cached->second;
    }
    const auto name = record.tag.empty()
                          ? "anon." + std::to_string(record_counter_++)
                          : record.tag;
    const auto forward = module_->types().struct_forward(name);
    record_types_.emplace(&record, forward);
    ir_records_[forward] = &record;
    record_order_.push_back(&record);

    std::vector<ir::TypePtr> fields;
    std::vector<std::string> field_names;
    if (record.is_union && !record.base && !record.polymorphic) {
        // A union's IR type is one coverage field spanning the union's true size
        // with its strictest alignment. Member access addresses a member through
        // Sema's byte offset into the object, so the IR layout only has to carry
        // the object's bytes -- and a member may be the whole object, not a
        // field at a sequential offset. Keeping the size and alignment exact also
        // keeps an enclosing struct's layout in step with Sema.
        std::uint64_t size = 0;
        std::uint64_t alignment = 1;
        for (const auto& member : record.members) {
            if (!member.type) {
                continue;
            }
            const auto mapped = map_type(member.type);
            size = std::max(size, ir_size_of(mapped));
            alignment = std::max(alignment, ir_align_of(mapped));
            alignment = std::max<std::uint64_t>(alignment, member.alignment);
        }
        if (alignment == 0) {
            alignment = 1;
        }
        if (size == 0) {
            size = alignment;
        }
        size = (size + alignment - 1) / alignment * alignment;
        // Integer array elements carry 1, 2, 4 or 8 bytes; a stricter alignment
        // keeps its rounded size but the coverage array's element alignment is
        // capped at eight bytes (the widest scalar the backend lays out).
        const auto element_alignment =
            alignment == 1 || alignment == 2 || alignment == 4 || alignment == 8
                ? alignment
                : 8;
        size = (size + element_alignment - 1) / element_alignment * element_alignment;
        const auto element = module_->types().int_type(
            static_cast<unsigned>(element_alignment * 8), false);
        const auto count = std::max<std::uint64_t>(1, size / element_alignment);
        fields.push_back(module_->types().array_type(element, count));
        field_names.push_back("bytes");
        if (!module_->types().complete_struct(forward, std::move(fields),
                                              std::move(field_names), false)) {
            error(frontend::SourceLocation{}, "cannot complete union type '" + name + "'");
        }
        return forward;
    }
    // A bit-field record's IR layout must follow Sema's packed layout: the
    // sequential field layout below would give every bit-field a whole word,
    // so `sizeof(array)` and by-value ABI sizes disagreed with `sizeof(type)`,
    // and an initializer written through the IR field index landed at a
    // different byte than a member read through Sema's offsets. A plain
    // integer/pointer-free aggregate with bit-fields is represented as one byte
    // coverage array of Sema's size and alignment, like a union; every member
    // is then addressed through Sema's byte offsets. Records with bases,
    // virtual dispatch, user constructors/destructors, default member
    // initializers, pointers or atomics keep the old field layout: those shapes
    // have other field-index consumers (constructors, GC descriptors, virtual
    // bases) that a coverage field would hide.
    const bool record_has_bit_field = std::any_of(
        record.members.begin(), record.members.end(),
        [](const frontend::RecordMember& member) { return member.bit_field; });
    // Ordinary member functions are fine: they reach members through Sema's
    // byte offsets. A user constructor or destructor keeps the old layout,
    // because its member-initializer and destruction loops walk IR fields.
    const bool has_special_member = std::any_of(
        record.methods.begin(), record.methods.end(),
        [&](const frontend::RecordMethod& method) {
            return method.name.starts_with("~") || method.name == record.tag ||
                   method.name.starts_with(record.tag + "#");
        });
    if (record_has_bit_field && !record.base && !record.polymorphic &&
        !has_special_member) {
        const auto round_up = [](std::uint64_t value, std::uint64_t alignment) {
            return alignment == 0 ? value
                                  : (value + alignment - 1) / alignment * alignment;
        };
        const auto contains_pointer = [&](const frontend::TypePtr& type,
                                          auto&& self) -> bool {
            if (!type) {
                return false;
            }
            switch (type->kind) {
            case frontend::TypeKind::Pointer:
                return true;
            case frontend::TypeKind::Array:
                return self(type->element, self);
            case frontend::TypeKind::Record: {
                if (!type->record) {
                    return false;
                }
                for (const auto& member : type->record->members) {
                    if (self(member.type, self)) {
                        return true;
                    }
                }
                return false;
            }
            default:
                return false;
            }
        };
        std::uint64_t alignment = 1;
        std::uint64_t size = 0;
        bool eligible = true;
        for (const auto& member : record.members) {
            if (!member.type) {
                continue;
            }
            if (member.default_initializer ||
                contains_pointer(member.type, contains_pointer) ||
                member.type->is_atomic || member.alignment > 0) {
                eligible = false;
                break;
            }
            const auto mapped = map_type(member.type);
            if (!mapped ||
                ir_size_of(mapped) != sema_.size_of_type(member.type) ||
                ir_align_of(mapped) != sema_.align_of_type(member.type)) {
                eligible = false;
                break;
            }
            alignment = std::max(alignment, sema_.align_of_type(member.type));
        }
        if (eligible) {
            const auto offsets = sema_.record_member_offsets(record);
            for (std::size_t index = 0; index < record.members.size(); ++index) {
                if (record.members[index].type) {
                    size = std::max(size,
                                    offsets[index] +
                                        sema_.size_of_type(record.members[index].type));
                }
            }
            alignment = std::max<std::uint64_t>(1, alignment);
            size = round_up(size, alignment);
            const bool power_of_two =
                (alignment & (alignment - 1)) == 0 && alignment <= 8;
            if (size > 0 && power_of_two) {
                const auto element = module_->types().int_type(
                    static_cast<unsigned>(alignment * 8), false);
                const auto count = std::max<std::uint64_t>(1, size / alignment);
                fields.push_back(module_->types().array_type(element, count));
                field_names.push_back("bytes");
                if (!module_->types().complete_struct(
                        forward, std::move(fields), std::move(field_names), false)) {
                    error(frontend::SourceLocation{},
                          "cannot complete struct type '" + name + "'");
                }
                return forward;
            }
        }
    }
    const bool base_polymorphic =
        record.base && record.base->kind == frontend::TypeKind::Record &&
        record.base->record && record.base->record->polymorphic;
    if (record.polymorphic && !base_polymorphic) {
        fields.push_back(module_->types().pointer_type(module_->types().int_type(8)));
        field_names.push_back("vptr");
    }
    std::string base_name;
    ir::TypePtr base_ir_type = nullptr;
    if (record.base && record.base->kind == frontend::TypeKind::Record &&
        record.base->record) {
        const auto base_type = map_record(*record.base->record);
        if (base_type) {
            base_name = base_type->name;
            base_ir_type = base_type;
        }
        for (std::size_t index = 0; base_type && index < base_type->fields.size(); ++index) {
            fields.push_back(base_type->fields[index]);
            field_names.push_back(index < base_type->field_names.size()
                                      ? "base." + base_type->field_names[index]
                                      : "base." + std::to_string(index));
        }
    }
    for (const auto& member : record.members) {
        if (!member.type) {
            continue;
        }
        fields.push_back(map_type(member.type));
        field_names.push_back(member.name);
    }
    // A legacy bit-field record (base, virtual dispatch, user constructor or
    // destructor, pointer/atomic members, explicit member alignment, default
    // member initializer) cannot use the one-coverage-field form -- pointers
    // must stay visible and constructors/destructors walk fields by member
    // index. Keep the one-field-per-member layout but install Sema's exact
    // field offsets, object size and alignment: the backends lay out and GEP
    // through those offsets, so IR size/ABI/array stride match Sema while the
    // field order and pointer fields stay intact.
    const bool base_explicit =
        base_ir_type != nullptr && base_ir_type->has_explicit_layout();
    const bool zero_width_bitfield = std::any_of(
        record.members.begin(), record.members.end(),
        [](const frontend::RecordMember& member) {
            return member.bit_field && member.bit_width == 0;
        });
    const bool polymorphic_with_nonpoly_base =
        record.polymorphic && record.base && base_ir_type &&
        !base_polymorphic;
    const bool explicit_member_alignment = std::any_of(
        record.members.begin(), record.members.end(),
        [](const frontend::RecordMember& member) {
            return member.alignment > 0;
        });
    const bool needs_explicit =
        (record_has_bit_field || base_explicit || explicit_member_alignment) &&
        !zero_width_bitfield && !polymorphic_with_nonpoly_base;
    std::vector<std::uint32_t> explicit_offsets;
    std::uint64_t explicit_size = 0;
    std::uint64_t explicit_alignment = 0;
    bool explicit_valid = false;
    if (needs_explicit) {
        const auto round_up = [](std::uint64_t value, std::uint64_t alignment) {
            return alignment == 0 ? value
                                  : (value + alignment - 1) / alignment * alignment;
        };
        const auto natural_offsets = [&](ir::TypePtr type) {
            std::vector<std::uint32_t> offsets;
            if (type->has_explicit_layout()) {
                offsets = type->field_offsets;
                return offsets;
            }
            std::uint64_t position = 0;
            for (const auto& field : type->fields) {
                const auto alignment = ir_align_of(field);
                position = round_up(position, alignment);
                offsets.push_back(static_cast<std::uint32_t>(position));
                position += ir_size_of(field);
            }
            return offsets;
        };
        const auto member_offsets = sema_.record_member_offsets(record);
        std::size_t cursor = 0;
        const auto append = [&](std::uint32_t offset) {
            explicit_offsets.push_back(offset);
            ++cursor;
        };
        if (record.polymorphic && !base_polymorphic) {
            append(0);
        }
        if (base_ir_type) {
            for (const auto offset : natural_offsets(base_ir_type)) {
                append(offset);
            }
        }
        for (std::size_t index = 0; index < record.members.size(); ++index) {
            if (!record.members[index].type) {
                continue;
            }
            append(static_cast<std::uint32_t>(member_offsets[index]));
        }
        explicit_alignment = record.base
                                 ? sema_.align_of_type(record.base)
                                 : 1;
        if (!record.base && record.polymorphic) {
            explicit_alignment =
                std::max<std::uint64_t>(explicit_alignment,
                                        profile_.pointer_bits / 8);
        }
        for (const auto& member : record.members) {
            if (!member.type) {
                continue;
            }
            explicit_alignment =
                std::max(explicit_alignment, sema_.align_of_type(member.type));
            explicit_alignment =
                std::max<std::uint64_t>(explicit_alignment, member.alignment);
        }
        std::uint64_t end = record.base ? sema_.size_of_type(record.base) : 0;
        if (!record.base && record.polymorphic) {
            end = std::max<std::uint64_t>(end, profile_.pointer_bits / 8);
        }
        for (std::size_t index = 0; index < record.members.size(); ++index) {
            if (record.members[index].type) {
                end = std::max(
                    end, member_offsets[index] +
                             sema_.size_of_type(record.members[index].type));
            }
        }
        explicit_size = round_up(end, explicit_alignment);
        explicit_valid = cursor == fields.size() && explicit_size > 0 &&
                         explicit_size <= 0xFFFFFFFFull &&
                         explicit_alignment <= 0xFFFFFFFFull;
    }
    if (!module_->types().complete_struct(forward, std::move(fields), std::move(field_names),
                                          false, std::move(base_name), base_ir_type)) {
        error(frontend::SourceLocation{}, "cannot complete struct type '" + name + "'");
        return forward;
    }
    if (explicit_valid &&
        !module_->types().set_explicit_layout(
            forward, std::move(explicit_offsets),
            static_cast<std::uint32_t>(explicit_size),
            static_cast<std::uint32_t>(explicit_alignment))) {
        error(frontend::SourceLocation{},
              "cannot install the explicit layout of struct type '" + name + "'");
    }
    return forward;
}

ir::TypePtr CIRGen::map_function_type(frontend::TypePtr type) {
    if (!type || type->kind != frontend::TypeKind::Function || !type->return_type) {
        return nullptr;
    }
    std::vector<ir::TypePtr> parameters;
    parameters.reserve(type->parameters.size());
    for (const auto& parameter : type->parameters) {
        const auto mapped = map_type(parameter);
        // A memory-class aggregate parameter is a hidden pointer to the parameter
        // object the caller builds; the callee owns that object and destroys it
        // (ADR 0066).
        parameters.push_back(is_memory_class_argument(mapped)
                                 ? module_->types().pointer_type(mapped)
                                 : mapped);
    }
    return module_->types().function_type(map_type(type->return_type), std::move(parameters),
                                         type->variadic, !type->has_prototype,
                                         type->is_noexcept);
}

bool CIRGen::is_memory_class_argument(ir::TypePtr type) const {
    if (!type || (type->kind != ir::TypeKind::Struct && type->kind != ir::TypeKind::Union)) {
        return false;
    }
    // A type that a call boundary must copy-construct or destroy is passed by
    // invisible reference whatever its size, because a register or a value store
    // would bypass that constructor and destructor (ADR 0066). The check precedes
    // the target's size classification: on KR32 a four-byte record with a copy
    // constructor is not a "trivial aggregate of 8 bytes or less" (docs/abi.md).
    const auto record = ir_records_.find(type);
    if (record != ir_records_.end() && record->second &&
        record_is_nontrivial_for_calls(*record->second)) {
        return true;
    }
    // A target without a register path for aggregates passes every one of them as
    // a hidden pointer (schema's `aggregate_rules`). Deciding this from a size
    // threshold would make a by-value aggregate stop compiling on such a target
    // the moment its layout got smaller.
    if (profile_.aggregate_rules == target::AggregateRules::MemoryOnly) {
        return true;
    }
    const auto size = ir_size_of(type);
    if (size > 16) {
        return true;
    }
    if (size <= 8) {
        return false;
    }
    // Whether the aggregate is FP-only decides between two FPRs and memory.
    bool fp_only = !type->fields.empty();
    for (const auto& field : type->fields) {
        if (!field || field->kind != ir::TypeKind::Float) {
            fp_only = false;
            break;
        }
    }
    return !fp_only;
}

ir::TypePtr CIRGen::parameter_ir_type(ir::TypePtr mapped) const {
    if (is_memory_class_argument(mapped)) {
        return module_->types().pointer_type(mapped);
    }
    return mapped;
}

namespace {

// Whether the method names the one-argument constructor of `tag`.
//
// Sema records a constructor *declaration* under the arity key it was declared
// with (`<tag>#1`, with `:explicit` appended for an explicit one), but an
// in-class constructor *definition* under the bare class name, because only the
// declaration parser records the arity label. Both name the one-argument
// constructor, so both forms are accepted; the arity is checked on the recorded
// type, which keeps the bare form unambiguous against a constructor of another
// arity and against a method whose name merely starts with the tag.
bool is_one_argument_constructor(const frontend::RecordMethod& method,
                                 std::string_view tag) {
    if (!method.type || method.type->kind != frontend::TypeKind::Function ||
        method.type->parameters.size() != 1 || !method.name.starts_with(tag)) {
        return false;
    }
    const auto suffix = std::string_view(method.name).substr(tag.size());
    return suffix.empty() || suffix == "#1" || suffix == "#1:explicit";
}

bool declares_destructor(const frontend::RecordInfo& record) {
    return std::any_of(record.methods.begin(), record.methods.end(),
                       [&](const frontend::RecordMethod& method) {
                           return !method.is_deleted &&
                                  method.name == "~" + record.tag;
                       });
}

}  // namespace

bool CIRGen::record_has_user_copy_constructor(
    const frontend::RecordInfo& record) const {
    for (const auto& method : record.methods) {
        if (method.is_deleted || !is_one_argument_constructor(method, record.tag)) {
            continue;
        }
        const auto& parameter = method.type->parameters.front();
        // The copy or move constructor takes a reference to this very class. A
        // one-argument constructor from another type is converting and does not
        // decide the call convention.
        if (parameter && parameter->is_reference && parameter->element &&
            parameter->element->kind == frontend::TypeKind::Record &&
            parameter->element->record.get() == &record) {
            return true;
        }
    }
    // `emit_copy_construct` recurses into a base and into member subobjects, so
    // a copy constructor the record does not declare itself still makes the
    // implicit copy non-trivial.
    if (record.base && record.base->kind == frontend::TypeKind::Record &&
        record.base->record &&
        record_has_user_copy_constructor(*record.base->record)) {
        return true;
    }
    for (const auto& member : record.members) {
        frontend::TypePtr type = member.type;
        if (type && type->kind == frontend::TypeKind::Array) {
            type = type->element;
        }
        if (type && type->kind == frontend::TypeKind::Record && type->record &&
            record_has_user_copy_constructor(*type->record)) {
            return true;
        }
    }
    return false;
}

bool CIRGen::record_needs_destructor(const frontend::RecordInfo& record) const {
    // This mirrors `ensure_member_destructor`, so `true` means the callee has a
    // destructor function to call for the parameter object: the record declares
    // one, its base needs one, or a direct member record declares one.
    if (declares_destructor(record)) {
        return true;
    }
    if (record.base && record.base->kind == frontend::TypeKind::Record &&
        record.base->record && record_needs_destructor(*record.base->record)) {
        return true;
    }
    for (const auto& member : record.members) {
        frontend::TypePtr type = member.type;
        if (type && type->kind == frontend::TypeKind::Array) {
            type = type->element;
        }
        if (type && type->kind == frontend::TypeKind::Record && type->record &&
            declares_destructor(*type->record)) {
            return true;
        }
    }
    return false;
}

bool CIRGen::record_is_nontrivial_for_calls(
    const frontend::RecordInfo& record) const {
    // "Trivial for the purposes of calls" in C++ requires a trivial copy/move
    // constructor and a trivial destructor; a record whose implicit copy
    // recurses into a user copy constructor, or whose destructor the compiler has
    // to run, is passed by invisible reference instead (ADR 0066).
    return record_has_user_copy_constructor(record) ||
           record_needs_destructor(record);
}

frontend::TypePtr CIRGen::frontend_parameter_type(ir::Function* callee,
                                                  std::size_t index) const {
    if (!callee) {
        return nullptr;
    }
    const auto found = function_ast_types_.find(callee);
    if (found == function_ast_types_.end() || !found->second ||
        found->second->kind != frontend::TypeKind::Function ||
        index >= found->second->parameters.size()) {
        return nullptr;
    }
    return found->second->parameters[index];
}

ir::TypePtr CIRGen::call_signature(ir::Value* callee) const {
    if (!callee || !callee->type) {
        return nullptr;
    }
    if (callee->type->kind == ir::TypeKind::Function) {
        return callee->type;
    }
    if (callee->type->kind == ir::TypeKind::Pointer && callee->type->element &&
        callee->type->element->kind == ir::TypeKind::Function) {
        return callee->type->element;
    }
    return nullptr;
}

bool CIRGen::has_label(const frontend::AstNode& specifiers, std::string_view label) const {
    for (const auto& entry : specifiers.labels) {
        if (entry == label) {
            return true;
        }
    }
    return false;
}

std::string CIRGen::declarator_name(const frontend::AstNode& declarator) const {
    if (declarator.kind == frontend::AstKind::Declarator) {
        return declarator.text;
    }
    if (declarator.children.empty()) {
        return {};
    }
    return declarator_name(*declarator.children.front());
}

const frontend::AstNode* CIRGen::find_function_declarator(
    const frontend::AstNode& declarator) const {
    const frontend::AstNode* current = &declarator;
    while (current) {
        if (is_function_type(*current)) {
            return current;
        }
        if (current->children.empty()) {
            return nullptr;
        }
        current = current->children.front().get();
    }
    return nullptr;
}

std::string CIRGen::parameter_name(const frontend::AstNode& parameter,
                                   std::size_t index) const {
    if (parameter.children.size() > 1 && parameter.children[1]) {
        const auto name = declarator_name(*parameter.children[1]);
        if (!name.empty()) {
            return name;
        }
    }
    return "arg" + std::to_string(index);
}

void CIRGen::collect_declarations() {
    // Template instantiations are analyzed outside the translation unit's
    // children, so they are registered before the definitions are generated
    // (ADR 0031).
    // An instantiated class's method bodies live in the clone, not in the
    // translation unit's children (ADR 0032).
    for (const auto* specifiers : sema_.class_instantiations()) {
        if (specifiers) {
            collect_class_methods(*specifiers);
        }
    }
    for (const auto* definition : sema_.instantiations()) {
        if (!definition || definition->children.size() < 3 ||
            !definition->children[0] || !definition->children[1] ||
            !definition->children[2]) {
            continue;
        }
        collect_function(*definition->children[0], *definition->children[1], true,
                         definition->children[2].get());
        definitions_.push_back(definition);
    }
    for (const auto& child : unit_.children) {
        if (!child) {
            continue;
        }
        if (child->kind == frontend::AstKind::FunctionDefinition ||
            child->kind == frontend::AstKind::Declaration) {
            if (!child->children.empty() && child->children[0]) {
                collect_class_methods(*child->children[0]);
            }
        }
        if (child->kind == frontend::AstKind::FunctionDefinition) {
            if (child->text.find("::") != std::string::npos) {
                collect_out_of_line_method(*child);
                continue;
            }
            if (child->children.size() < 3) {
                continue;
            }
            collect_function(*child->children[0], *child->children[1], true,
                             child->children[2].get());
            // A template's definition is emitted weak even when it is the
            // pattern: two translation units that instantiate the same all-int
            // case both define it, and a strong symbol in each is a duplicate.
            const bool template_definition =
                std::any_of(child->labels.begin(), child->labels.end(),
                            [](const std::string& label) {
                                return label.rfind("template-param:", 0) == 0 ||
                                       label.rfind("template-value-param:", 0) == 0;
                            });
            if (template_definition) {
                const auto defined = functions_.find(
                    declarator_name(*child->children[1]));
                if (defined != functions_.end() && defined->second) {
                    defined->second->linkage = ir::Linkage::Weak;
                }
            }
            definitions_.push_back(child.get());
        } else if (child->kind == frontend::AstKind::Declaration) {
            if (child->children.empty()) {
                continue;
            }
            for (std::size_t index = 1; index < child->children.size(); ++index) {
                const auto* init = child->children[index].get();
                if (!init || init->kind != frontend::AstKind::InitDeclarator ||
                    init->children.empty()) {
                    continue;
                }
                const auto* declarator = init->children.front().get();
                if (!declarator) {
                    continue;
                }
                const auto type = sema_.declaration_type(*child->children[0], declarator);
                if (!type) {
                    continue;
                }
                if (type->kind == frontend::TypeKind::Function) {
                    collect_function(*child->children[0], *declarator, false, nullptr);
                } else if (!has_label(*child->children[0], "typedef")) {
                    collect_global(*child->children[0], *declarator,
                                   init->children.size() > 1 ? init->children[1].get()
                                                             : nullptr);
                }
            }
        }
    }
}

void CIRGen::collect_out_of_line_method(const frontend::AstNode& definition) {
    if (definition.children.size() < 3 || !definition.children[0] ||
        !definition.children[1]) {
        return;
    }
    const auto separator = definition.text.rfind("::");
    if (separator == std::string::npos) {
        return;
    }
    const auto class_name = definition.text.substr(0, separator);
    const auto method_name = definition.text.substr(separator + 2);
    const auto record_separator = class_name.rfind("::");
    const auto record_name =
        record_separator == std::string::npos
            ? class_name
            : class_name.substr(record_separator + 2);
    const auto record_type = sema_.type_named(record_name);
    if (!record_type || record_type->kind != frontend::TypeKind::Record ||
        !record_type->record) {
        return;
    }
    auto frontend_type =
        sema_.declaration_type(*definition.children[0],
                               definition.children[1].get());
    if (!frontend_type || frontend_type->kind != frontend::TypeKind::Function) {
        return;
    }
    if (method_name.starts_with("operator ")) {
        const auto conversion = sema_.type_from_spelling(method_name.substr(9));
        if (conversion) {
            auto adjusted = std::make_shared<frontend::Type>(*frontend_type);
            adjusted->return_type = conversion;
            frontend_type = adjusted;
        }
    }
    auto* class_type = map_record(*record_type->record);
    std::vector<ir::TypePtr> parameters;
    parameters.push_back(module_->types().pointer_type(class_type));
    for (const auto& parameter : frontend_type->parameters) {
        parameters.push_back(parameter_ir_type(map_type(parameter)));
    }
    const auto ir_type = module_->types().function_type(
        map_type(frontend_type->return_type), std::move(parameters),
        frontend_type->variadic, false, frontend_type->is_noexcept);
    const bool is_constructor = method_name == class_name;
    const bool is_assignment = method_name == "operator=";
    const auto parameter_count = frontend_type->parameters.size();
    const bool is_incdec = method_name == "operator++" ||
                           method_name == "operator--";
    // Only a const-overload pair splits by constness, and only a true overload
    // set adds the parameter signature; both must match the class-body
    // declaration's key so an out-of-line definition reuses it.
    const bool method_is_const =
        !is_constructor && !is_assignment && !is_incdec &&
        method_name_is_declared_twice(*record_type->record, method_name) &&
        declarator_is_const(*definition.children[1]);
    const std::string assignment_kind = reference_kind_of(
        frontend_type->parameters.empty() ? nullptr
                                          : frontend_type->parameters.front());
    const bool constructor_overloaded =
        is_constructor &&
        constructor_needs_signature(*record_type->record, frontend_type,
                                    false);
    const std::string constructor_signature =
        constructor_overloaded ? overload_signature_key(frontend_type)
                               : std::string();
    const auto method_key =
        is_constructor
            ? method_name + "#" + std::to_string(parameter_count) + "#value" +
                  (constructor_overloaded ? "#" + constructor_signature
                                          : std::string())
            : is_assignment
                  ? method_name + "#" + assignment_kind
                  : method_registration_key(*record_type->record,
                                            method_name, method_is_const,
                                            frontend_type);
    auto& method_map = class_methods_[record_name];
    const auto existing = method_map.find(method_key);
    const bool reused_declaration =
        existing != method_map.end() && existing->second &&
        existing->second->declaration;
    ir::Function* function = nullptr;
    if (reused_declaration) {
        // The header declared this method for a caller in this translation
        // unit; the out-of-line definition now supplies its body.
        function = existing->second;
        function->declaration = false;
        function->linkage = ir::Linkage::Weak;
    } else {
        const std::string mangled =
            is_constructor
                ? record_name + "_ctor_" + std::to_string(parameter_count) +
                      "_value" +
                      (constructor_overloaded ? "__" + constructor_signature
                                              : std::string())
                : is_assignment
                      ? record_name + "_op_eq_" + assignment_kind
                      : method_registration_symbol(
                            *record_type->record, method_name,
                            method_is_const, frontend_type);
        function = module_->add_function(mangled, ir_type, ir::Linkage::Weak, false);
        function->debug_name =
            is_constructor ? record_name + "::" + class_name
                           : record_name + "::" + method_name;
        function->add_parameter(module_->types().pointer_type(class_type), "this");
        const auto* function_declarator =
            find_function_declarator(*definition.children[1]);
        std::size_t parameter_index = 0;
        if (function_declarator) {
            for (std::size_t index = 1; index < function_declarator->children.size();
                 ++index) {
                const auto* parameter = function_declarator->children[index].get();
                if (!parameter ||
                    parameter->kind != frontend::AstKind::ParameterDeclaration ||
                    parameter_index >= frontend_type->parameters.size()) {
                    continue;
                }
                function->add_parameter(
                    parameter_ir_type(map_type(frontend_type->parameters[parameter_index])),
                    parameter_name(*parameter, parameter_index));
                parameter_index++;
            }
        }
        method_map[method_key] = function;
    }
    if (!is_constructor && !is_assignment) {
        register_method_overload(*record_type->record, method_name,
                                 method_is_const, frontend_type, function);
    }
    if (has_label(*definition.children[0], "static")) {
        static_methods_.insert(function);
    }
    if (is_constructor) {
        auto& constructors = class_constructors_[record_name];
        if (std::find(constructors.begin(), constructors.end(), function) ==
            constructors.end()) {
            constructors.push_back(function);
        }
    } else if (is_assignment) {
        // An out-of-line `S& S::operator=(...)` definition supplies the body of
        // the assignment selected by `a = b`; without this the class's own
        // operator was invisible to the assignment path and the record was
        // copied field by field.
        auto& assignments = class_assignments_[record_name];
        if (std::find(assignments.begin(), assignments.end(), function) ==
            assignments.end()) {
            assignments.push_back(function);
        }
    } else if (is_incdec) {
        class_incdec_[record_name].push_back(function);
    }
    function_ast_types_[function] = frontend_type;
    function_source_names_[function] = method_name;
    function_classes_[function] = record_type->record.get();
    note_exception_specification(function, method_name, record_type->record.get(),
                                 frontend_type, definition.children[1].get());
    method_bodies_.push_back({function, &definition});
}

bool CIRGen::method_name_has_distinct_signatures(
    const frontend::RecordInfo& record, std::string_view name) const {
    std::unordered_set<std::string> signatures;
    for (const auto& method : record.methods) {
        if (method.name != name || !method.type ||
            method.type->kind != frontend::TypeKind::Function) {
            continue;
        }
        signatures.insert(overload_signature_key(method.type));
        if (signatures.size() > 1) {
            return true;
        }
    }
    return false;
}

bool CIRGen::method_name_is_declared_twice(
    const frontend::RecordInfo& record, std::string_view name) const {
    std::size_t count = 0;
    for (const auto& method : record.methods) {
        if (method.name == name && method.type) {
            ++count;
            if (count > 1) {
                return true;
            }
        }
    }
    return false;
}

bool CIRGen::constructor_needs_signature(
    const frontend::RecordInfo& record,
    const frontend::TypePtr& function_type,
    bool vary_by_reference_kind) const {
    if (!function_type ||
        function_type->kind != frontend::TypeKind::Function) {
        return false;
    }
    const auto parameter_count = function_type->parameters.size();
    const auto kind_of = [&](const frontend::TypePtr& type) {
        if (!vary_by_reference_kind) {
            return std::string("value");
        }
        if (!type || type->parameters.empty() ||
            !type->parameters.front()) {
            return std::string("value");
        }
        return reference_kind_of(type->parameters.front());
    };
    const auto own_kind = kind_of(function_type);
    std::unordered_set<std::string> signatures;
    for (const auto& method : record.methods) {
        if (!method.type ||
            method.type->kind != frontend::TypeKind::Function ||
            method.type->parameters.size() != parameter_count) {
            continue;
        }
        const bool is_constructor =
            method.name == record.tag ||
            method.name.rfind(record.tag + "#", 0) == 0;
        if (!is_constructor || kind_of(method.type) != own_kind) {
            continue;
        }
        signatures.insert(overload_signature_key(method.type));
        if (signatures.size() > 1) {
            return true;
        }
    }
    return false;
}

std::string CIRGen::method_registration_key(
    const frontend::RecordInfo& record, std::string_view name, bool is_const,
    const frontend::TypePtr& function_type) const {
    auto key = method_key_of(name, is_const);
    if (method_name_has_distinct_signatures(record, name)) {
        key += "#";
        key += overload_signature_key(function_type);
    }
    return key;
}

std::string CIRGen::method_registration_symbol(
    const frontend::RecordInfo& record, std::string_view name, bool is_const,
    const frontend::TypePtr& function_type) const {
    auto symbol = method_symbol(record.tag, name, is_const);
    if (method_name_has_distinct_signatures(record, name)) {
        symbol += "__";
        symbol += overload_signature_key(function_type);
    }
    return symbol;
}

void CIRGen::register_method_overload(const frontend::RecordInfo& record,
                                      std::string_view name, bool is_const,
                                      const frontend::TypePtr& function_type,
                                      ir::Function* function) {
    if (!function || !function_type ||
        function_type->kind != frontend::TypeKind::Function) {
        return;
    }
    auto key = method_key_of(name, is_const);
    key += "#";
    key += overload_signature_key(function_type);
    class_method_signatures_[record.tag][key] = function;
}

void CIRGen::collect_class_methods(const frontend::AstNode& specifiers) {
    for (const auto& child : specifiers.children) {
        if (!child || child->kind != frontend::AstKind::StructSpecifier ||
            child->text.empty()) {
            continue;
        }
        const auto record_type = sema_.type_named(child->text);
        if (!record_type || record_type->kind != frontend::TypeKind::Record ||
            !record_type->record) {
            continue;
        }
        const auto* record = record_type->record.get();
        auto* class_type = map_record(*record);
        auto& methods = class_methods_[child->text];
        // A name declared twice is a real overload pair, and only those pay for
        // the constness suffix. A single-method class keeps its plain key, so a
        // const conversion operator or a lone size() is untouched.
        std::unordered_map<std::string, int> name_counts;
        for (const auto& recorded : record->methods) {
            ++name_counts[recorded.name];
        }
        std::unordered_set<std::string> overloaded_names;
        for (const auto& entry : name_counts) {
            if (entry.second > 1) {
                overloaded_names.insert(entry.first);
            }
        }
        for (const auto& member : child->children) {
            if (member && member->kind == frontend::AstKind::MemberDeclaration &&
                member->children.size() >= 2 && member->children[0] &&
                member->children[1] &&
                has_label(*member->children[0], "static") &&
                member->children.size() >= 3 && member->children[2] &&
                !member->children[2]->children.empty() &&
                member->children[2]->children.front()) {
                frontend::AstNode declarator;
                declarator.kind = frontend::AstKind::Declarator;
                declarator.location = member->children[1]->location;
                declarator.text =
                    child->text + "::" +
                    declarator_name(*member->children[1]);
                collect_global(*member->children[0], declarator,
                               member->children[2]->children.front().get());
            }
            // A member function declared without a body still has to exist as
            // an external IR function: its definition may live in another
            // translation unit, and a caller here must be able to call it.
            if (member && member->kind == frontend::AstKind::MemberDeclaration &&
                member->children.size() >= 2 && member->children[0] &&
                member->children[1] &&
                find_function_declarator(*member->children[1]) != nullptr) {
                const auto declared_name = declarator_name(*member->children[1]);
                const bool is_pure =
                    std::find(member->labels.begin(), member->labels.end(), "pure") !=
                    member->labels.end();
                const bool is_constructor = declared_name == record->tag;
                auto declared_type = sema_.declaration_type(
                    *member->children[0], member->children[1].get());
                const auto declared_parameters =
                    declared_type && declared_type->kind == frontend::TypeKind::Function
                        ? declared_type->parameters.size()
                        : 0;
                // The value category is part of an assignment operator's identity:
                // a copy and a move assignment are two overloads, not one name.
                const std::string declared_assignment_kind = reference_kind_of(
                    declared_type &&
                            declared_type->kind == frontend::TypeKind::Function &&
                            !declared_type->parameters.empty()
                        ? declared_type->parameters.front()
                        : nullptr);
                // A const-overload pair makes constness part of the key; a true
                // overload set adds the parameter signature as well.
                const bool declared_is_const =
                    declarator_is_const(*member->children[1]);
                const bool key_is_const =
                    !is_constructor && declared_name != "operator=" &&
                    method_name_is_declared_twice(*record, declared_name) &&
                    declared_is_const;
                const bool declared_constructor_overloaded =
                    is_constructor && declared_type &&
                    declared_type->kind == frontend::TypeKind::Function &&
                    constructor_needs_signature(*record, declared_type, false);
                const std::string declared_constructor_signature =
                    declared_constructor_overloaded
                        ? overload_signature_key(declared_type)
                        : std::string();
                const std::string declared_key =
                    is_constructor
                        ? declared_name + "#" +
                              std::to_string(declared_parameters) + "#value" +
                              (declared_constructor_overloaded
                                   ? "#" + declared_constructor_signature
                                   : std::string())
                        : declared_name == "operator="
                              ? declared_name + "#" + declared_assignment_kind
                              : method_registration_key(*record, declared_name,
                                                        key_is_const, declared_type);
                const bool already_registered =
                    (is_constructor || declared_name == "operator=")
                        ? methods.find(declared_key) != methods.end()
                        : class_method_signatures_[record->tag].contains(
                              method_key_of(declared_name, key_is_const) + "#" +
                              overload_signature_key(declared_type));
                const bool defaulted_or_deleted =
                    std::find(member->labels.begin(), member->labels.end(),
                              "defaulted") != member->labels.end() ||
                    std::find(member->labels.begin(), member->labels.end(),
                              "deleted") != member->labels.end();
                if (!declared_name.empty() && !declared_name.starts_with("~") &&
                    !is_pure &&
                    !((is_constructor || declared_name == "operator=") &&
                      defaulted_or_deleted) &&
                    !already_registered) {
                    if (declared_type && declared_type->kind == frontend::TypeKind::Function) {
                        std::vector<ir::TypePtr> parameters;
                        parameters.push_back(module_->types().pointer_type(class_type));
                        for (const auto& parameter : declared_type->parameters) {
                            parameters.push_back(
                                parameter_ir_type(map_type(parameter)));
                        }
                        const auto ir_type = module_->types().function_type(
                            map_type(declared_type->return_type), std::move(parameters),
                            declared_type->variadic, false, declared_type->is_noexcept);
                        const std::string mangled =
                            is_constructor
                                ? record->tag + "_ctor_" +
                                      std::to_string(declared_parameters) +
                                      "_value" +
                                      (declared_constructor_overloaded
                                           ? "__" +
                                                 declared_constructor_signature
                                           : std::string())
                                : declared_name == "operator="
                                      ? record->tag + "_op_eq_" +
                                            declared_assignment_kind
                                      : method_registration_symbol(
                                            *record, declared_name, key_is_const,
                                            declared_type);
                        auto* declaration = module_->add_function(
                            mangled, ir_type, ir::Linkage::External, true);
                        declaration->debug_name = record->tag + "::" + declared_name;
                        if (has_label(*member->children[0], "static")) {
                            static_methods_.insert(declaration);
                        }
                        declaration->add_parameter(
                            module_->types().pointer_type(class_type), "this");
                        const auto* declared_declarator =
                            find_function_declarator(*member->children[1]);
                        std::size_t declared_parameter = 0;
                        if (declared_declarator) {
                            for (std::size_t index = 1;
                                 index < declared_declarator->children.size(); ++index) {
                                const auto* parameter =
                                    declared_declarator->children[index].get();
                                if (!parameter ||
                                    parameter->kind !=
                                        frontend::AstKind::ParameterDeclaration ||
                                    declared_parameter >= declared_type->parameters.size()) {
                                    continue;
                                }
                                declaration->add_parameter(
                                    parameter_ir_type(map_type(
                                        declared_type->parameters[declared_parameter])),
                                    parameter_name(*parameter, declared_parameter));
                                declared_parameter++;
                            }
                        }
                        class_methods_[record->tag][declared_key] = declaration;
                        register_method_overload(*record, declared_name,
                                                 key_is_const, declared_type,
                                                 declaration);
                        if (is_constructor) {
                            class_constructors_[record->tag].push_back(declaration);
                        } else if (declared_name == "operator=") {
                            // A class-body declaration whose definition lives in
                            // another translation unit must still be selectable by
                            // `a = b`; the call resolves through the symbol.
                            auto& assignments = class_assignments_[record->tag];
                            if (std::find(assignments.begin(), assignments.end(),
                                          declaration) == assignments.end()) {
                                assignments.push_back(declaration);
                            }
                        }
                        function_ast_types_[declaration] = declared_type;
                        function_source_names_[declaration] = declared_name;
                        function_classes_[declaration] = record;
                        note_exception_specification(declaration, declared_name,
                                                     record, declared_type,
                                                     member->children[1].get());
                    }
                }
            }
            if (!member || member->kind != frontend::AstKind::FunctionDefinition ||
                member->children.size() < 3 || !member->children[0] ||
                !member->children[1]) {
                continue;
            }
            const auto method_name = declarator_name(*member->children[1]);
            const bool is_constructor = method_name == record->tag;
            const bool is_assignment = method_name == "operator=";
            const bool is_incdec = method_name == "operator++" ||
                                   method_name == "operator--";
            // Only a genuine overload pair is split by constness; every other
            // method keeps the plain key it has always had.
            const bool pair_split = overloaded_names.contains(method_name);
            const bool method_is_const =
                pair_split && declarator_is_const(*member->children[1]);
            // The record's method type was resolved when the class was
            // analysed, which is the only time a template instance's bindings
            // are active; Sema records that type on the declaration so reading
            // it back here does not resolve T to the pattern's stub (ADR 0035).
            auto frontend_type = sema_.declaration_type(*member->children[0],
                                                        member->children[1].get());
            if (frontend_type && frontend_type->kind == frontend::TypeKind::Function &&
                sema_.is_class_instance(record->tag)) {
                // Confirm the reading against the record: an instance can record
                // several methods under one name, and arity and reference
                // category do not separate a same-arity pair such as `f(int)` and
                // `f(double)`. Taking the first recorded type for both gave them
                // one symbol, so the second overload was never emitted and a call
                // to it lowered to nothing.
                const auto declared_key = overload_type_key(frontend_type);
                for (const auto& recorded : record->methods) {
                    if (recorded.name != method_name || !recorded.type ||
                        recorded.type->kind != frontend::TypeKind::Function) {
                        continue;
                    }
                    if (overload_type_key(recorded.type) == declared_key) {
                        frontend_type = recorded.type;
                        break;
                    }
                }
            }
            if (!frontend_type || frontend_type->kind != frontend::TypeKind::Function) {
                continue;
            }
            if (method_name.starts_with("operator ")) {
                const auto conversion =
                    sema_.type_from_spelling(method_name.substr(9));
                if (conversion) {
                    auto adjusted =
                        std::make_shared<frontend::Type>(*frontend_type);
                    adjusted->return_type = conversion;
                    frontend_type = adjusted;
                }
            }
            // A lone method keeps the plain key it has always had; a true
            // overload set is keyed by its parameter signature, so every
            // overload is its own function and symbol.
            if (method_name.empty()) {
                continue;
            }
            if (!is_constructor && !is_assignment &&
                methods.contains(method_registration_key(
                    *record, method_name, method_is_const, frontend_type))) {
                continue;
            }
            const auto parameter_count = frontend_type->parameters.size();
            const auto first_parameter =
                frontend_type->parameters.empty() ? nullptr
                                                  : frontend_type->parameters.front();
            const std::string constructor_kind =
                first_parameter && first_parameter->is_reference
                    ? (first_parameter->is_rvalue_reference ? "rvalue" : "lvalue")
                    : "value";
            const std::string assignment_kind =
                first_parameter && first_parameter->is_reference
                    ? (first_parameter->is_rvalue_reference ? "rvalue" : "lvalue")
                    : "value";
            const bool constructor_overloaded =
                is_constructor &&
                constructor_needs_signature(*record, frontend_type, true);
            const std::string constructor_signature =
                constructor_overloaded ? overload_signature_key(frontend_type)
                                       : std::string();
            std::vector<ir::TypePtr> parameters;
            parameters.push_back(module_->types().pointer_type(class_type));
            for (const auto& parameter : frontend_type->parameters) {
                parameters.push_back(parameter_ir_type(map_type(parameter)));
            }
            const auto ir_type = module_->types().function_type(
                map_type(frontend_type->return_type), std::move(parameters),
                frontend_type->variadic, false, frontend_type->is_noexcept);
            const auto mangled =
                is_constructor
                    ? record->tag + "_ctor_" + std::to_string(parameter_count) +
                          "_" + constructor_kind +
                          (constructor_overloaded
                               ? "__" + constructor_signature
                               : std::string())
                    : is_assignment
                          ? record->tag + "_op_eq_" + assignment_kind
                          : method_registration_symbol(*record, method_name,
                                                       method_is_const,
                                                       frontend_type);
            auto* function =
                module_->add_function(mangled, ir_type, ir::Linkage::Weak, false);
            function->debug_name =
                is_constructor ? record->tag + "::" + record->tag
                               : record->tag + "::" + method_name;
            if (has_label(*member->children[0], "static")) {
                static_methods_.insert(function);
            }
            function->add_parameter(module_->types().pointer_type(class_type), "this");
            const auto* function_declarator =
                find_function_declarator(*member->children[1]);
            std::size_t parameter_index = 0;
            if (function_declarator) {
                for (std::size_t index = 1; index < function_declarator->children.size();
                     ++index) {
                    const auto* parameter = function_declarator->children[index].get();
                    if (!parameter ||
                        parameter->kind != frontend::AstKind::ParameterDeclaration ||
                        parameter_index >= frontend_type->parameters.size()) {
                        continue;
                    }
                    function->add_parameter(
                        parameter_ir_type(map_type(frontend_type->parameters[parameter_index])),
                        parameter_name(*parameter, parameter_index));
                    parameter_index++;
                }
            }
            const auto method_key =
                is_constructor
                    ? method_name + "#" + std::to_string(parameter_count) + "#" +
                          constructor_kind +
                          (constructor_overloaded
                               ? "#" + constructor_signature
                               : std::string())
                    : is_assignment
                          ? method_name + "#" + assignment_kind
                          : method_registration_key(*record, method_name,
                                                    method_is_const,
                                                    frontend_type);
            methods.emplace(method_key, function);
            register_method_overload(*record, method_name, method_is_const,
                                     frontend_type, function);
            if (is_constructor) {
                class_constructors_[record->tag].push_back(function);
            } else if (is_assignment) {
                class_assignments_[record->tag].push_back(function);
            } else if (is_incdec) {
                class_incdec_[record->tag].push_back(function);
            }
            record_defaults(function, *member->children[1]);
            function_ast_types_[function] = frontend_type;
            function_source_names_[function] = method_name;
            function_classes_[function] = record;
            note_exception_specification(function, method_name, record,
                                         frontend_type,
                                         member->children[1].get());
            if (sema_.is_class_instance(child->text)) {
                instance_members_.insert(function);
            } else {
                // A class template's own record is the unparameterised spelling,
                // so its bodies are written for stub types and cannot be built.
                // Only the instance's copies are (ADR 0032).
                const bool pattern_member = std::any_of(
                    child->labels.begin(), child->labels.end(),
                    [](const std::string& label) {
                        return label.rfind("template-param:", 0) == 0 ||
                               label.rfind("template-value-param:", 0) == 0;
                    });
                if (pattern_member) {
                    function->declaration = true;
                    continue;
                }
            }
            method_bodies_.push_back({function, member.get()});
        }
        for (const auto& method : record->methods) {
            if (!method.is_pure || method.name.starts_with("~") ||
                methods.contains(method.name)) {
                continue;
            }
            std::vector<ir::TypePtr> parameters{
                module_->types().pointer_type(class_type)};
            for (const auto& parameter : method.type->parameters) {
                parameters.push_back(parameter_ir_type(map_type(parameter)));
            }
            const auto ir_type = module_->types().function_type(
                map_type(method.type->return_type), std::move(parameters),
                method.type->variadic, false, method.type->is_noexcept);
            auto* function = module_->add_function(
                mangle_method(record->tag, method.name), ir_type,
                ir::Linkage::Weak, false);
            function->declaration = true;
            function->add_parameter(module_->types().pointer_type(class_type),
                                    "this");
            for (std::size_t index = 0;
                 index < method.type->parameters.size(); ++index) {
                function->add_parameter(
                    parameter_ir_type(map_type(method.type->parameters[index])),
                    "parameter" + std::to_string(index));
            }
            function_ast_types_[function] = method.type;
            function_source_names_[function] = method.name;
            methods.emplace(method.name, function);
        }
    }
}

void CIRGen::clone_inherited_methods() {
    std::unordered_map<const ir::Function*, const frontend::AstNode*> bodies;
    for (const auto& [function, definition] : method_bodies_) {
        bodies[function] = definition;
    }
    std::vector<std::pair<ir::Function*, const frontend::AstNode*>> additions;
    std::vector<std::pair<ir::Function*, const frontend::RecordInfo*>> class_additions;
    for (const auto* record : record_order_) {
        if (!record || !record->base || record->base->kind != frontend::TypeKind::Record ||
            !record->base->record) {
            continue;
        }
        const auto base_methods = class_methods_.find(record->base->record->tag);
        if (base_methods == class_methods_.end()) {
            continue;
        }
        const auto base_methods_copy = base_methods->second;
        auto& derived_methods = class_methods_[record->tag];
        for (const auto& [name, base_function] : base_methods_copy) {
            if (name == record->base->record->tag ||
                name.starts_with(record->base->record->tag + "#") ||
                name.starts_with("~") ||
                derived_methods.contains(name)) {
                // A destructor is not an inherited method. `mangle_method` names
                // every destructor after its class, so cloning `~Base` into
                // `Derived` claimed the name `Derived_dtor` and emitted a second
                // definition of it beside the derived class's own destructor.
                // The class's destructor -- its own or the synthesized
                // `__krc_member_dtor_<Class>` -- is what the vtable slot and the
                // `delete` lowering name; the clone was never the right target,
                // and on a target whose linker resolves a duplicate weak symbol
                // to the last definition it replaced the real body instead.
                continue;
            }
            const auto body = bodies.find(base_function);
            if (body == bodies.end()) {
                continue;
            }
            auto* clone = module_->add_function(
                mangle_method(record->tag, name), base_function->type,
                ir::Linkage::Weak, false);
            for (const auto& parameter : base_function->parameters) {
                clone->add_parameter(parameter->type, parameter->name);
            }
            clone->debug_name = base_function->debug_name;
            derived_methods.emplace(name, clone);
            function_source_names_[clone] = name;
            functions_[clone->name] = clone;
            // The clone answers the same call the base declaration does, so it
            // carries the base's declaration type and joins the derived class's
            // signature table. Without the type a virtual call through an
            // inherited member could not name its vtable slot and fell back to a
            // static call, which skipped a further-derived override; without the
            // signature entry a ranked call to an inherited overload found no
            // function. The key encodes the constness only for a true overload
            // set; a lone method, const or not, keeps the plain spelling.
            if (const auto ast_type = function_ast_types_.find(base_function);
                ast_type != function_ast_types_.end() && ast_type->second) {
                function_ast_types_[clone] = ast_type->second;
                auto source_name = name;
                if (const auto separator = source_name.find('#');
                    separator != std::string::npos) {
                    source_name.resize(separator);
                }
                register_method_overload(
                    *record, source_name,
                    name.find("#const") != std::string::npos, ast_type->second,
                    clone);
            }
            additions.push_back({clone, body->second});
            class_additions.push_back({clone, record});
        }
    }
    for (const auto& [function, definition] : additions) {
        method_bodies_.push_back({function, definition});
    }
    for (const auto& [function, record] : class_additions) {
        function_classes_[function] = record;
    }
}

void CIRGen::record_defaults(ir::Function* function,
                             const frontend::AstNode& declarator) {
    const auto* function_declarator = find_function_declarator(declarator);
    if (!function_declarator) {
        return;
    }
    std::vector<const frontend::AstNode*> defaults;
    for (std::size_t index = 1; index < function_declarator->children.size(); ++index) {
        const auto* parameter = function_declarator->children[index].get();
        if (!parameter || parameter->kind != frontend::AstKind::ParameterDeclaration) {
            continue;
        }
        defaults.push_back(parameter->children.size() > 2 && parameter->children[2]
                               ? parameter->children[2].get()
                               : nullptr);
    }
    if (std::any_of(defaults.begin(), defaults.end(),
                    [](const frontend::AstNode* value) { return value != nullptr; })) {
        function_defaults_[function] = std::move(defaults);
    }
}

std::vector<const frontend::AstNode*> CIRGen::call_defaults(
    ir::Function* function) const {
    if (!function || !function->type) {
        return {};
    }
    const auto ast_type = function_ast_types_.find(function);
    const auto recorded = function_defaults_.find(function);
    if (ast_type == function_ast_types_.end() || !ast_type->second ||
        ast_type->second->kind != frontend::TypeKind::Function) {
        return recorded == function_defaults_.end()
                   ? std::vector<const frontend::AstNode*>{}
                   : recorded->second;
    }
    const auto& explicit_parameters = ast_type->second->parameters;
    std::vector<const frontend::AstNode*> defaults(explicit_parameters.size(),
                                                   nullptr);
    if (recorded != function_defaults_.end()) {
        for (std::size_t index = 0;
             index < defaults.size() && index < recorded->second.size();
             ++index) {
            defaults[index] = recorded->second[index];
        }
    }
    // A default argument may be written only on the class declaration, while
    // the body is an out-of-line definition that cannot repeat it. Sema keeps
    // the declaration defaults on the RecordMethod; fill any gap from there.
    const auto owner = function_classes_.find(function);
    const auto source_name = function_source_names_.find(function);
    if (owner != function_classes_.end() && owner->second &&
        source_name != function_source_names_.end()) {
        const frontend::RecordInfo& record = *owner->second;
        const bool constructor = source_name->second == record.tag;
        const std::string constructor_prefix = record.tag + "#";
        const std::string signature = overload_signature_key(ast_type->second);
        for (const auto& method : record.methods) {
            if (!method.type ||
                method.type->kind != frontend::TypeKind::Function ||
                method.type->parameters.size() != explicit_parameters.size()) {
                continue;
            }
            const bool name_matches =
                constructor
                    ? method.name == record.tag ||
                          method.name.rfind(constructor_prefix, 0) == 0
                    : method.name == source_name->second;
            if (!name_matches ||
                overload_signature_key(method.type) != signature) {
                continue;
            }
            for (std::size_t index = 0;
                 index < defaults.size() && index < method.default_arguments.size();
                 ++index) {
                if (defaults[index] == nullptr) {
                    defaults[index] = method.default_arguments[index];
                }
            }
            break;
        }
    }
    return defaults;
}

ir::Function* CIRGen::select_constructor(
    const std::string& tag, std::size_t argument_count, int reference_mode,
    const std::vector<const frontend::AstNode*>* arguments) const {
    const auto found = class_constructors_.find(tag);
    if (found == class_constructors_.end()) {
        return nullptr;
    }
    // The front end already ranks same-arity constructor overloads by argument
    // type and value category. When it resolved one, match it to the emitted
    // function by parameter signature; arity alone cannot tell a same-arity
    // `T(int)` from `T(double)`. Defaults and unresolved argument types fall
    // through to the arity-based selection below.
    if (arguments != nullptr) {
        const auto record_type = sema_.type_named(tag);
        if (record_type &&
            record_type->kind == frontend::TypeKind::Record &&
            record_type->record) {
            const auto choice =
                sema_.choose_constructor(*record_type->record, *arguments);
            if (choice.resolved && choice.method && choice.method->type) {
                // A caller that says its argument is an lvalue/rvalue reference
                // has already ruled out constructors whose first parameter is
                // not that kind of reference. Sema may still resolve a
                // converting constructor (for a class without a declared copy
                // constructor, an implicit copy is not a candidate); accepting
                // it here would pass a record to `T(int)` and fail the verifier.
                // Fall through to the reference-aware arity scan instead.
                bool reference_compatible = true;
                if (reference_mode == 1 || reference_mode == 2) {
                    const auto& parameters = choice.method->type->parameters;
                    reference_compatible =
                        !parameters.empty() && parameters.front() &&
                        parameters.front()->is_reference &&
                        (reference_mode == 2
                             ? parameters.front()->is_rvalue_reference
                             : !parameters.front()->is_rvalue_reference);
                }
                if (reference_compatible) {
                    const auto signature =
                        overload_signature_key(choice.method->type);
                    for (auto* function : found->second) {
                        const auto ast_type = function_ast_types_.find(function);
                        if (ast_type != function_ast_types_.end() &&
                            ast_type->second &&
                            overload_signature_key(ast_type->second) ==
                                signature) {
                            return function;
                        }
                    }
                }
            }
        }
    }
    ir::Function* ranged = nullptr;
    ir::Function* fallback = nullptr;
    for (auto* function : found->second) {
        if (!function || !function->type ||
            function->type->parameters.empty()) {
            continue;
        }
        const auto total = function->type->parameters.size() - 1;
        std::size_t defaults = 0;
        const auto ast_type = function_ast_types_.find(function);
        const auto declared_defaults = call_defaults(function);
        if (declared_defaults.size() == total) {
            // Count the trailing defaults available at the call site, not only
            // the ones spelled on this declarator: an out-of-line definition
            // cannot repeat the class declaration's defaults.
            for (std::size_t index = total; index > 0; --index) {
                if (declared_defaults[index - 1] == nullptr) {
                    break;
                }
                ++defaults;
            }
        } else if (ast_type != function_ast_types_.end() && ast_type->second) {
            defaults = ast_type->second->default_argument_count;
        }
        const auto required = total >= defaults ? total - defaults : 0;
        const bool reference_parameter =
            ast_type != function_ast_types_.end() && ast_type->second &&
            !ast_type->second->parameters.empty() &&
            ast_type->second->parameters.front() &&
            ast_type->second->parameters.front()->is_reference;
        const bool rvalue_parameter =
            reference_parameter &&
            ast_type->second->parameters.front()->is_rvalue_reference;
        if (argument_count == total) {
            if (reference_mode == 0 && !reference_parameter) {
                return function;
            }
            if (reference_mode == 1 && reference_parameter && !rvalue_parameter) {
                return function;
            }
            if (reference_mode == 2 && rvalue_parameter) {
                return function;
            }
            // A mode of 1 or 2 says the argument *is* a reference, so a parameter that
            // is not one is not a candidate at all. Recording it as a fallback anyway
            // made `Counter copy(original)` select `explicit Counter(int)` and pass the
            // record where an int belonged -- the `call argument type mismatch` the IR
            // verifier reported. Only an unconstrained request keeps a fallback.
            if (!fallback && reference_mode == 0) {
                fallback = function;
            }
        }
        // `ranged` is the default-argument match, and it too honours the mode: a
        // caller that says the argument is a reference has already ruled out every
        // constructor whose parameter is not one. This is what lets a copy
        // constructor with an additional defaulted parameter be selected for
        // `T copy(original)`.
        if (argument_count >= required && argument_count <= total) {
            if (reference_mode == 0 ||
                (reference_mode == 1 && reference_parameter &&
                 !rvalue_parameter) ||
                (reference_mode == 2 && rvalue_parameter)) {
                ranged = function;
            }
        }
    }
    if (fallback) {
        return fallback;
    }
    return ranged;
}

ir::Function* CIRGen::select_constructor(
    const std::string& tag,
    const std::vector<const frontend::AstNode*>& arguments,
    int reference_mode) const {
    return select_constructor(tag, arguments.size(), reference_mode,
                              &arguments);
}

ir::Function* CIRGen::select_copy_constructor(
    const frontend::RecordInfo& record) const {
    const auto constructors = class_constructors_.find(record.tag);
    if (constructors == class_constructors_.end()) {
        return nullptr;
    }
    for (auto* candidate : constructors->second) {
        if (!candidate || !candidate->type ||
            candidate->type->kind != ir::TypeKind::Function ||
            candidate->type->parameters.size() != 2) {
            continue;
        }
        const auto declared = function_ast_types_.find(candidate);
        if (declared == function_ast_types_.end() || !declared->second ||
            declared->second->parameters.empty() ||
            !declared->second->parameters.front()) {
            continue;
        }
        const auto& parameter = *declared->second->parameters.front();
        // The copy constructor takes an lvalue reference to this very class.
        if (!parameter.is_reference || parameter.is_rvalue_reference ||
            !parameter.element ||
            parameter.element->kind != frontend::TypeKind::Record ||
            parameter.element->record.get() != &record) {
            continue;
        }
        return candidate;
    }
    return nullptr;
}

ir::Function* CIRGen::select_assignment(const std::string& tag,
                                        int reference_mode) const {
    const auto found = class_assignments_.find(tag);
    if (found == class_assignments_.end()) {
        return nullptr;
    }
    for (auto* function : found->second) {
        if (!function || !function->type) {
            continue;
        }
        const auto ast_type = function_ast_types_.find(function);
        if (ast_type == function_ast_types_.end() || !ast_type->second ||
            ast_type->second->parameters.empty() ||
            !ast_type->second->parameters.front()) {
            continue;
        }
        const auto& parameter = *ast_type->second->parameters.front();
        if (reference_mode == 2 && parameter.is_rvalue_reference) {
            return function;
        }
        if (reference_mode == 1 && parameter.is_reference &&
            !parameter.is_rvalue_reference) {
            return function;
        }
        // A by-value assignment operator takes this very record, so the record
        // argument travels through the ADR 0066 parameter-object boundary. An
        // operator=(int) or operator=(const char*) is not a copy assignment and
        // must not be selected for a record argument.
        if (reference_mode == 0 && !parameter.is_reference &&
            parameter.kind == frontend::TypeKind::Record &&
            parameter.record && parameter.record->tag == tag) {
            return function;
        }
    }
    return nullptr;
}

bool CIRGen::assignment_is_deleted(const frontend::RecordInfo& record,
                                   int reference_mode) const {
    for (const auto& method : record.methods) {
        if (method.name != "operator=" || !method.is_deleted || !method.type ||
            method.type->kind != frontend::TypeKind::Function ||
            method.type->parameters.empty() || !method.type->parameters.front()) {
            continue;
        }
        const auto& parameter = *method.type->parameters.front();
        if (reference_mode == 2 && parameter.is_rvalue_reference) {
            return true;
        }
        if (reference_mode == 0 && !parameter.is_reference &&
            parameter.kind == frontend::TypeKind::Record &&
            parameter.record && parameter.record->tag == record.tag) {
            return true;
        }
        if (reference_mode != 2 && parameter.is_reference &&
            !parameter.is_rvalue_reference) {
            return true;
        }
    }
    return false;
}

bool CIRGen::record_declares_reference_assignment(
    const frontend::RecordInfo& record, bool rvalue) const {
    return std::any_of(
        record.methods.begin(), record.methods.end(),
        [rvalue](const frontend::RecordMethod& method) {
            return method.name == "operator=" && method.type &&
                   method.type->kind == frontend::TypeKind::Function &&
                   !method.type->parameters.empty() &&
                   method.type->parameters.front() &&
                   method.type->parameters.front()->is_reference &&
                   method.type->parameters.front()->is_rvalue_reference == rvalue;
        });
}

bool CIRGen::record_declares_move_constructor(
    const frontend::RecordInfo& record) const {
    return std::any_of(
        record.methods.begin(), record.methods.end(),
        [&record](const frontend::RecordMethod& method) {
            return method.name == record.tag && method.type &&
                   method.type->kind == frontend::TypeKind::Function &&
                   method.type->parameters.size() == 1 &&
                   method.type->parameters.front() &&
                   method.type->parameters.front()->is_reference &&
                   method.type->parameters.front()->is_rvalue_reference;
        });
}

bool CIRGen::record_declares_defaulted_copy_assignment(
    const frontend::RecordInfo& record) const {
    for (const auto& method : record.methods) {
        if (method.name != "operator=" || !method.is_defaulted || !method.type ||
            method.type->kind != frontend::TypeKind::Function ||
            method.type->parameters.size() != 1) {
            continue;
        }
        const auto& parameter = *method.type->parameters.front();
        // A copy assignment's parameter is this class by value or by reference;
        // an `operator=(int) = default` is not a copy assignment.
        if (parameter.kind == frontend::TypeKind::Record && parameter.record &&
            parameter.record.get() == &record) {
            return true;
        }
        if (parameter.is_reference && parameter.element &&
            parameter.element->kind == frontend::TypeKind::Record &&
            parameter.element->record.get() == &record) {
            return true;
        }
    }
    return false;
}

void CIRGen::collect_function(const frontend::AstNode& specifiers,
                              const frontend::AstNode& declarator, bool definition,
                              const frontend::AstNode* body) {
    const auto name = declarator_name(declarator);
    if (name.empty()) {
        error(declarator.location, "function has no name");
        return;
    }
    // An overloaded constexpr function's later signatures get a distinct link
    // name; its primary signature keeps the source name. Calls already resolve
    // to that name through Sema, so the IR function must be keyed the same way.
    const auto mapped_link_name = sema_.function_link_name(declarator);
    const auto link_name = mapped_link_name.empty() ? name : mapped_link_name;
    auto frontend_type = sema_.declaration_type(specifiers, &declarator);
    if (!frontend_type || frontend_type->kind != frontend::TypeKind::Function) {
        error(declarator.location, "invalid function type");
        return;
    }
    if (link_name == name) {
        if (const auto symbol = sema_.global_symbol(name);
            symbol && symbol->kind == frontend::Sema::GlobalSymbol::Kind::Function &&
            symbol->type && symbol->type->kind == frontend::TypeKind::Function) {
            frontend_type = symbol->type;
        }
    }
    const auto ir_type = map_function_type(frontend_type);
    if (!ir_type) {
        error(declarator.location, "cannot map function type to IR");
        return;
    }

    ir::Function* function = nullptr;
    const auto existing = functions_.find(link_name);
    if (existing != functions_.end()) {
        function = existing->second;
        if (definition && !function->declaration && !function->blocks.empty()) {
            error(declarator.location, "redefinition of function '" + name + "'");
            return;
        }
        if (definition) {
            function->declaration = false;
        }
    } else {
        const bool internal = has_label(specifiers, "static");
        const bool weak = has_label(specifiers, "inline") ||
                          has_label(specifiers, "constexpr");
        function = module_->add_function(
            name.starts_with("operator") ? mangle_method("", name) : link_name,
            ir_type,
            weak ? ir::Linkage::Weak
                 : internal ? ir::Linkage::Internal : ir::Linkage::External,
            !definition);
        function->debug_name = name;
        functions_.emplace(link_name, function);
    }

    const auto* function_declarator = find_function_declarator(declarator);
    std::size_t parameter_index = 0;
    record_defaults(function, declarator);
    function_ast_types_[function] = frontend_type;
    function_source_names_[function] = name;
    // A free function's explicit `noexcept` is a contract an indirect call can
    // enforce when the pointer value is statically known (ADR 0068 amendment).
    note_exception_specification(function, name, nullptr, frontend_type,
                                 &declarator);
    if (function_declarator) {
        for (std::size_t index = 1; index < function_declarator->children.size(); ++index) {
            const auto* parameter = function_declarator->children[index].get();
            if (!parameter || parameter->kind != frontend::AstKind::ParameterDeclaration) {
                continue;
            }
            if (parameter_index >= frontend_type->parameters.size()) {
                break;
            }
            const auto parameter_type =
                parameter_ir_type(map_type(frontend_type->parameters[parameter_index]));
            const auto parameter_text = parameter_name(*parameter, parameter_index);
            if (parameter_index < function->parameters.size()) {
                function->parameters[parameter_index]->name = parameter_text;
                function->parameters[parameter_index]->type = parameter_type;
            } else if (parameter_index < frontend_type->parameters.size()) {
                function->add_parameter(parameter_type, parameter_text);
            }
            ++parameter_index;
        }
    }
    for (; parameter_index < frontend_type->parameters.size(); ++parameter_index) {
        if (parameter_index >= function->parameters.size()) {
            function->add_parameter(parameter_ir_type(map_type(frontend_type->parameters[parameter_index])),
                                    "arg" + std::to_string(parameter_index));
        }
    }
    static_cast<void>(body);
}

ir::Function* CIRGen::declaration_for_function(std::string_view name,
                                               frontend::TypePtr type) {
    if (name.empty() || !type || type->kind != frontend::TypeKind::Function) {
        return nullptr;
    }
    if (auto* existing = lookup_function(name)) {
        return existing;
    }
    const auto ir_type = map_type(type);
    if (!ir_type || ir_type->kind != ir::TypeKind::Function) {
        return nullptr;
    }
    auto* declaration = module_->add_function(
        std::string(name), ir_type, ir::Linkage::External, true);
    declaration->declaration = true;
    for (std::size_t index = 0; index < ir_type->parameters.size(); ++index) {
        declaration->add_parameter(ir_type->parameters[index],
                                   "parameter" + std::to_string(index));
    }
    functions_[std::string(name)] = declaration;
    function_ast_types_[declaration] = type;
    return declaration;
}

ir::Value* CIRGen::constant_function_address(
    const frontend::AstNode& expression) {
    const frontend::AstNode* node = &expression;
    // A cast to a function-pointer type and `&function` both name the same
    // address, so unwrap the wrappers that do not change it.
    bool unwrapped = true;
    while (unwrapped && node != nullptr) {
        if (const auto target = sema_.function_address_target(*node);
            !target.empty()) {
            if (auto* function = lookup_function(target)) {
                return function;
            }
            if (auto* function = declaration_for_function(
                    target, sema_.function_overload_type(target))) {
                return function;
            }
        }
        unwrapped = false;
        if (node->kind == frontend::AstKind::CastExpression &&
            node->children.size() > 1 && node->children[1]) {
            node = node->children[1].get();
            unwrapped = true;
            continue;
        }
        if (node->kind == frontend::AstKind::UnaryExpression &&
            node->text == "&" && !node->children.empty() &&
            node->children.front()) {
            node = node->children.front().get();
            unwrapped = true;
        }
    }
    if (node == nullptr || node->kind != frontend::AstKind::Identifier) {
        return nullptr;
    }
    const auto found = functions_.find(node->text);
    return found == functions_.end() ? nullptr : found->second;
}

void CIRGen::collect_global(const frontend::AstNode& specifiers,
                            const frontend::AstNode& declarator,
                            const frontend::AstNode* initializer) {
    const auto name = declarator_name(declarator);
    if (name.empty()) {
        return;
    }
    const bool external = has_label(specifiers, "extern") && initializer == nullptr;
    auto existing = globals_.find(name);
    if (existing != globals_.end()) {
        if (!existing->second->external || external) {
            return;
        }
        existing->second->external = false;
    }
    auto frontend_type = sema_.declaration_type(specifiers, &declarator);
    if (!frontend_type) {
        return;
    }
    if (frontend_type->kind == frontend::TypeKind::Array &&
        !frontend_type->array_has_count && initializer &&
        initializer->kind == frontend::AstKind::StringLiteral) {
        const auto bytes = decode_string(initializer->text);
        auto inferred = std::make_shared<frontend::Type>(*frontend_type);
        inferred->array_count = bytes.size() + 1;
        inferred->array_has_count = true;
        frontend_type = inferred;
    } else if (frontend_type->kind == frontend::TypeKind::Array &&
               !frontend_type->array_has_count && initializer &&
               initializer->kind == frontend::AstKind::InitializerList) {
        auto inferred = std::make_shared<frontend::Type>(*frontend_type);
        inferred->array_count = initializer->children.size();
        inferred->array_has_count = true;
        frontend_type = inferred;
    }
    const auto type = map_type(frontend_type);
    const auto alignment = alignment_of(specifiers, frontend_type);
    std::string symbol_name = name;
    for (std::size_t separator = symbol_name.find("::");
         separator != std::string::npos;
         separator = symbol_name.find("::", separator)) {
        symbol_name.replace(separator, 2, "__");
    }
    auto* global = existing != globals_.end()
                       ? existing->second
                       : module_->add_global(symbol_name, type,
                                             has_label(specifiers, "const"),
                                             alignment);
    if (existing == globals_.end()) {
        globals_.emplace(name, global);
    }
    global->external = external;
    global->internal = has_label(specifiers, "static") &&
                       name.find("::") == std::string::npos;
    global_frontend_types_[global] = frontend_type;
    if (frontend_type->is_volatile) {
        volatile_globals_.insert(global);
    }
    if (external) {
        return;
    }
    const auto global_order = next_global_order_++;
    // C++ value/list-initialisation of a scalar or pointer arrives as an empty
    // or one-element brace list: `T x{}` and `T x = {}` are zero, `T x{v}` and
    // `T x = {v}` initialise from the single element. Records, unions and arrays
    // keep their aggregate/constructor handling below.
    if (initializer != nullptr &&
        (initializer->kind == frontend::AstKind::InitializerList ||
         initializer->kind == frontend::AstKind::ExpressionStatement) &&
        type->kind != ir::TypeKind::Struct &&
        type->kind != ir::TypeKind::Union &&
        type->kind != ir::TypeKind::Array) {
        if (initializer->children.empty()) {
            return;
        }
        if (initializer->children.size() == 1 &&
            initializer->children.front()) {
            initializer = initializer->children.front().get();
        } else {
            error(initializer->location,
                  "scalar initializer takes at most one value");
            return;
        }
    }
    // A pointer-free aggregate with a constant brace list, or a record whose
    // default member initializers are all constant, is a data image. It must not
    // wait for `__krc_init_globals`, which only the translation unit defining
    // `main` runs, so it is initialized in every translation unit.
    if (try_emit_record_data_image(initializer, global, frontend_type)) {
        // Record a marker so the generated main wrapper and
        // `__krc_init_globals` still exist for a TU with an aggregate global, as
        // they did when the image was folded from `global_initializers_`. The
        // initializer itself is already static data and the marker emits no
        // store.
        global_initializers_.push_back({global, nullptr, global_order});
        return;
    }
    // A file-scope array of class records is constructed and destroyed at run
    // time when its elements have a constructor or destructor; the record
    // branches below only see a single object. A pointer-free array whose
    // elements need neither already became a data image above, and elements
    // that are constructed from an initializer are lowered by
    // `global_initializers_`; this registration supplies the default-element
    // construction of a bare declaration and the exit-time destruction in every
    // case.
    if (type->kind == ir::TypeKind::Array) {
        ir::TypePtr element;
        std::uint64_t count = 0;
        if (flatten_record_array(type, element, count)) {
            const auto record = ir_records_.find(element);
            if (record != ir_records_.end() && record->second) {
                ir::Function* constructor = nullptr;
                if (initializer == nullptr) {
                    constructor =
                        ensure_default_constructor(record->second);
                }
                ir::Function* destructor =
                    ensure_member_destructor(record->second);
                if (constructor != nullptr || destructor != nullptr) {
                    GlobalArrayInfo info;
                    info.global = global;
                    info.default_constructor = constructor;
                    info.destructor = destructor;
                    info.element = element;
                    info.count = count;
                    info.order = global_order;
                    global_arrays_.push_back(std::move(info));
                }
            }
        }
    }
    // `S copy(source);` at file scope is direct-initialisation from an lvalue of
    // the same record type, so it runs the copy constructor. Left to the
    // implicit-initialisation branch below, a class with a default constructor
    // registered a default construction and ignored the initialiser, so `copy`
    // came out default-constructed instead of copied. The argument's type is
    // read from Sema, which analysed the initialiser's argument list; the body is
    // built later, when the copy constructor is selected.
    if (type->kind == ir::TypeKind::Struct && frontend_type->record &&
        initializer &&
        initializer->kind == frontend::AstKind::ExpressionStatement &&
        initializer->children.size() == 1 && initializer->children.front() &&
        !is_move_call(*initializer->children.front())) {
        // The argument's type comes from Sema when it recorded one, otherwise
        // from the global this translation unit already declared under that
        // name. IRGen's global table is the reliable source here: the front end
        // does not cache every analysed expression's type.
        const frontend::AstNode* argument = initializer->children.front().get();
        frontend::TypePtr argument_type =
            sema_.cached_expression_type(*argument);
        if (!argument_type &&
            argument->kind == frontend::AstKind::Identifier) {
            const auto found = globals_.find(argument->text);
            if (found != globals_.end()) {
                const auto frontend = global_frontend_types_.find(found->second);
                if (frontend != global_frontend_types_.end()) {
                    argument_type = frontend->second;
                }
            }
        }
        if (argument_type &&
            argument_type->kind == frontend::TypeKind::Record &&
            argument_type->record.get() == frontend_type->record.get()) {
            GlobalCtorInfo info;
            info.global = global;
            info.record = frontend_type->record.get();
            info.arguments.push_back(argument);
            info.copy_construct = true;
            info.order = global_order;
            global_ctors_.push_back(std::move(info));
            return;
        }
    }
    // A file-scope direct-initialisation with an argument list — `S valued(5);`
    // or `S valued{5};` — selects the constructor that matches those arguments,
    // exactly as a block-scope declaration does. The default-construction branch
    // below caught every class with any constructor and ignored the initialiser,
    // so a class with both a default and a value constructor default-constructed
    // the global instead of calling the value one. The argument nodes are kept
    // and lowered later, when the selected constructor's parameter types are
    // known.
    if (type->kind == ir::TypeKind::Struct && frontend_type->record &&
        initializer &&
        initializer->kind == frontend::AstKind::ExpressionStatement) {
        GlobalCtorInfo info;
        info.global = global;
        info.record = frontend_type->record.get();
        for (const auto& argument : initializer->children) {
            info.arguments.push_back(argument.get());
        }
        if (select_constructor(info.record->tag, info.arguments)) {
            info.order = global_order;
            global_ctors_.push_back(std::move(info));
            return;
        }
    }
    if (type->kind == ir::TypeKind::Struct && frontend_type->record) {
        bool has_destructor = false;
        for (auto* current = frontend_type->record.get(); current != nullptr;
             current = current->base && current->base->record
                           ? current->base->record.get()
                           : nullptr) {
            const auto methods = class_methods_.find(current->tag);
            if (methods == class_methods_.end()) {
                continue;
            }
            has_destructor =
                methods->second.find("~" + current->tag) !=
                methods->second.end();
            if (has_destructor) {
                break;
            }
        }
        const bool has_constructor =
            select_constructor(frontend_type->record->tag, 0) != nullptr;
        bool has_member_initialization = false;
        for (const auto& member : frontend_type->record->members) {
            if (member.default_initializer) {
                has_member_initialization = true;
            }
            if (member.type &&
                member.type->kind == frontend::TypeKind::Record &&
                member.type->record &&
                select_constructor(member.type->record->tag, 0)) {
                has_member_initialization = true;
            }
            if (member.type &&
                member.type->kind == frontend::TypeKind::Array &&
                member.type->element && member.type->element->record &&
                select_constructor(member.type->element->record->tag, 0)) {
                has_member_initialization = true;
            }
        }
        const bool has_base_initialization =
            frontend_type->record->base &&
            frontend_type->record->base->kind ==
                frontend::TypeKind::Record &&
            frontend_type->record->base->record &&
            select_constructor(
                frontend_type->record->base->record->tag, 0) != nullptr;
        if (has_constructor || has_destructor ||
            has_member_initialization || has_base_initialization) {
            GlobalCtorInfo info;
            info.global = global;
            info.record = frontend_type->record.get();
            info.default_construct = !has_constructor;
            if (!has_constructor &&
                is_aggregate_record(*frontend_type->record) && initializer &&
                (initializer->kind == frontend::AstKind::InitializerList ||
                 initializer->kind == frontend::AstKind::ExpressionStatement)) {
                info.aggregate_initializer = initializer;
            }
            info.order = global_order;
            global_ctors_.push_back(std::move(info));
            return;
        }
    }
    if (type->kind == ir::TypeKind::Struct && frontend_type->record &&
        initializer &&
        initializer->kind == frontend::AstKind::ExpressionStatement) {
        GlobalCtorInfo info;
        info.global = global;
        info.record = frontend_type->record.get();
        for (const auto& argument : initializer->children) {
            info.arguments.push_back(argument.get());
        }
        if (select_constructor(info.record->tag, info.arguments)) {
            info.order = global_order;
            global_ctors_.push_back(std::move(info));
            return;
        }
    }
    if (!initializer) {
        return;
    }
    if (type->kind == ir::TypeKind::Array && type->element &&
        ir::is_integer(type->element) && type->element->bits == 8 &&
        initializer->kind == frontend::AstKind::StringLiteral) {
        const auto bytes = decode_string(initializer->text);
        std::vector<std::uint8_t> data(type->count, 0);
        for (std::size_t index = 0; index < data.size() &&
                                    index < bytes.size();
             ++index) {
            data[index] = static_cast<std::uint8_t>(bytes[index]);
        }
        global->initializer =
            module_->constant_data_array(type, std::move(data));
        return;
    }
    if (type->kind == ir::TypeKind::Struct && initializer &&
        initializer->kind == frontend::AstKind::InitializerList) {
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    if (type->kind == ir::TypeKind::Array && initializer &&
        initializer->kind == frontend::AstKind::InitializerList) {
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    // A record or array brace initializer that did not fold (a non-constant
    // element or pointer member) is a run-time aggregate initializer. The
    // parser represents C++ brace initialization without `=` as an
    // ExpressionStatement rather than an InitializerList.
    if (initializer &&
        initializer->kind == frontend::AstKind::ExpressionStatement &&
        (type->kind == ir::TypeKind::Struct ||
         type->kind == ir::TypeKind::Union ||
         type->kind == ir::TypeKind::Array)) {
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    // A floating-point scalar global is data, not a zero fill plus a run-time
    // store: the object carries the target-width IEEE bit pattern (ADR 0072).
    // The value may be a literal, a signed or unsigned literal, an integer
    // constant converted to the type, or a cast of one. A non-constant
    // initializer keeps the run-time store in `__krc_init_globals`, and a
    // non-constant block-scope static keeps its guarded store.
    if (initializer && ir::is_float(type)) {
        std::vector<std::uint8_t> image(ir_size_of(type), 0);
        if (fold_constant_initializer(*initializer, type, 0, image)) {
            global->initializer =
                module_->constant_data_array(type, std::move(image));
            return;
        }
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    // A scalar constant of a different arithmetic type converts when the object
    // is initialised: `int x = 1.5;` is 1, not a zero fill, and an integer
    // initialiser is narrowed to the object's width (C11 6.3.1.3-4). The fold
    // covers literals, unary signs and casts the front end can evaluate; a value
    // it cannot fold keeps the run-time store, as a non-constant initialiser
    // always did. Out-of-range *literal* diagnostics belong to Sema and are
    // unchanged.
    if (ir::is_integer(type)) {
        std::int64_t integer_value = 0;
        if (fold_scalar_to_integer(*initializer, type, integer_value)) {
            global->initializer = module_->constant_int(type, integer_value);
            return;
        }
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    // A file-scope pointer initialised with a constant function address is
    // link-time data, not a run-time store: emit its target as the
    // one-element address array that already represents a scalar pointer
    // with one constant address. The store it replaces lived only in the
    // translation unit that defines `main`, so a function pointer in any
    // other file stayed null until something ran. Recording the global as
    // constant also makes a load from it name one function, which is the
    // callee the noexcept contract is enforced against (ADR 0068).
    if (ir::is_pointer(global->element_type)) {
        if (auto* function = constant_function_address(*initializer)) {
            global->initializer = module_->constant_address_array(
                global->element_type, {function});
            global->constant = true;
            return;
        }
        // Any other pointer initializer (a null literal, an integer cast, a
        // non-constant address) is a run-time store. Previously the literal
        // cases fell through and left `int* p = 5;` silently zero-initialised.
        global_initializers_.push_back({global, initializer, global_order});
        return;
    }
    // Anything left here is an initializer shape the data-image and run-time
    // paths above do not understand; diagnose it with the actual type and
    // expression kind instead of leaving a silent zero fill or a generic note.
    error(initializer->location,
          "unsupported global initializer: " +
              std::string(frontend::ast_kind_name(initializer->kind)) +
              " for type " + ir::type_to_string(type));
}

void CIRGen::push_scope() { scopes_.emplace_back(); }

void CIRGen::pop_scope() {
    if (!scopes_.empty()) {
        scopes_.pop_back();
    }
}

CIRGen::LocalBinding* CIRGen::lookup_local(std::string_view name) {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        const auto found = scope->find(std::string(name));
        if (found != scope->end()) {
            return &found->second;
        }
    }
    const auto separator = name.rfind("::");
    if (separator != std::string_view::npos) {
        return lookup_local(name.substr(separator + 2));
    }
    return nullptr;
}

ir::Function* CIRGen::lookup_function(std::string_view name) const {
    const auto found = functions_.find(std::string(name));
    if (found != functions_.end()) {
        return found->second;
    }
    const auto separator = name.rfind("::");
    if (separator != std::string_view::npos) {
        return lookup_function(name.substr(separator + 2));
    }
    return nullptr;
}

ir::GlobalVariable* CIRGen::lookup_global(std::string_view name) const {
    const auto found = globals_.find(std::string(name));
    if (found != globals_.end()) {
        return found->second;
    }
    const auto separator = name.rfind("::");
    if (separator != std::string_view::npos) {
        return lookup_global(name.substr(separator + 2));
    }
    return nullptr;
}

void CIRGen::declare_local(std::string name, LocalBinding binding) {
    scopes_.back()[std::move(name)] = std::move(binding);
}

std::uint32_t CIRGen::alignment_of(frontend::TypePtr type) const {
    return type ? static_cast<std::uint32_t>(sema_.align_of_type(type)) : 1;
}

std::uint32_t CIRGen::alignment_of(const frontend::AstNode& specifiers,
                                   frontend::TypePtr type) const {
    auto alignment = alignment_of(type);
    for (const auto& child : specifiers.children) {
        if (!child || child->kind != frontend::AstKind::AlignasSpecifier ||
            child->children.empty() || !child->children.front()) {
            continue;
        }
        long long value = 0;
        if (sema_.evaluate_constant_expression(*child->children.front(), value) &&
            value > 0) {
            alignment = std::max(alignment, static_cast<std::uint32_t>(value));
        }
    }
    return alignment;
}

ir::TypePtr CIRGen::size_type() const {
    return module_->types().int_type(profile_.size_t_bits, false);
}

ir::TypePtr CIRGen::int_type() const {
    return module_->types().int_type(profile_.int_bits, true);
}


}  // namespace krc::irgen
