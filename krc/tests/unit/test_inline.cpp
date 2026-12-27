#include "doctest.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ir/ir.h"
#include "ir/passes.h"
#include "krc/target/target.h"

using namespace krc::ir;

namespace {

struct Fixture {
    Module module{krc::target::TargetId::Kr32};
    Function* callee = nullptr;
    Function* caller = nullptr;
    Instruction* call = nullptr;

    Fixture() {
        const auto i32 = module.types().int_type(32);
        const auto callee_type = module.types().function_type(i32, {i32});
        callee = module.add_function("inc", callee_type, Linkage::Internal);
        auto* parameter = callee->add_parameter(i32, "value");
        auto* callee_entry = callee->add_block("entry");
        IRBuilder builder(module.types());
        builder.set_insert_point(callee_entry);
        auto* sum = builder.create_add(parameter, module.constant_int(i32, 1), "sum");
        builder.create_ret(sum);

        const auto caller_type = module.types().function_type(i32, {});
        caller = module.add_function("caller", caller_type, Linkage::External);
        auto* caller_entry = caller->add_block("entry");
        builder.set_insert_point(caller_entry);
        call = builder.create_call(callee, {module.constant_int(i32, 41)}, i32, "result");
        builder.create_ret(call);
    }
};

}  // namespace

TEST_CASE("A single-call leaf function is inlined") {
    Fixture fixture;
    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 1);
    REQUIRE(fixture.caller->blocks.size() == 1);
    const auto& instructions = fixture.caller->blocks.front()->instructions;
    REQUIRE(instructions.size() == 2);
    CHECK(instructions.front()->opcode == Opcode::Add);
    CHECK(instructions.back()->opcode == Opcode::Ret);
    CHECK(instructions.back()->operands.front() == instructions.front().get());
    std::string error;
    CHECK(Verifier().verify(fixture.module, error));
}

TEST_CASE("A second call site prevents inlining") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    auto* entry = fixture.caller->blocks.front().get();
    entry->instructions.pop_back();
    builder.set_insert_point(entry);
    auto* second = builder.create_call(fixture.callee,
                                       {fixture.module.constant_int(i32, 1)}, i32,
                                       "second");
    builder.create_ret(second);
    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 0);
}

TEST_CASE("The size policy inlines a second call site that fits its budget") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    auto* entry = fixture.caller->blocks.front().get();
    entry->instructions.pop_back();
    builder.set_insert_point(entry);
    auto* second = builder.create_call(fixture.callee,
                                       {fixture.module.constant_int(i32, 1)}, i32,
                                       "second");
    builder.create_ret(second);
    const auto change =
        inline_small_functions(fixture.module, InlinePolicy::Size);
    CHECK(change.functions_inlined == 2);
    CHECK(fixture.callee->declaration);
    CHECK(fixture.caller->blocks.front()->instructions.size() == 3);
    std::string error;
    CHECK(Verifier().verify(fixture.module, error));
}

TEST_CASE("The size policy inlines a single-call site the budget cannot price") {
    // A 64-bit operation is refused for a multi-call-site inline because the
    // budget cannot bound its expansion, but one call site cannot grow the text:
    // the body moves and the frame goes, so it is still inlined.
    Module module{krc::target::TargetId::Kr32};
    const auto i64 = module.types().int_type(64);
    auto* callee = module.add_function(
        "wide", module.types().function_type(i64, {i64, i64}), Linkage::Internal);
    auto* left = callee->add_parameter(i64, "left");
    auto* right = callee->add_parameter(i64, "right");
    auto* callee_entry = callee->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(callee_entry);
    auto* sum = builder.create_add(left, right, "sum");
    builder.create_ret(sum);

    auto* caller = module.add_function(
        "caller", module.types().function_type(i64, {}), Linkage::External);
    auto* caller_entry = caller->add_block("entry");
    builder.set_insert_point(caller_entry);
    auto* call = builder.create_call(
        callee, {module.constant_int(i64, 1), module.constant_int(i64, 2)}, i64,
        "result");
    builder.create_ret(call);

    const auto change =
        inline_small_functions(module, InlinePolicy::Size);
    CHECK(change.functions_inlined == 1);
    CHECK(callee->declaration);
    std::string error;
    CHECK(Verifier().verify(module, error));
}

TEST_CASE("A clone keeps a source-qualified name") {
    Fixture fixture;
    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 1);
    const auto& instructions = fixture.caller->blocks.front()->instructions;
    REQUIRE(!instructions.empty());
    // The callee's one value was `%sum`; the clone names where it came from and
    // that it is an inlined copy, so the dump prints a name rather than a bare
    // `%`.
    CHECK(instructions.front()->name == "inc.sum.inline.0");
}

TEST_CASE("Each cloned instruction keeps a distinct name") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    auto* entry = fixture.caller->blocks.front().get();
    entry->instructions.pop_back();
    builder.set_insert_point(entry);
    auto* second = builder.create_call(fixture.callee,
                                       {fixture.module.constant_int(i32, 1)}, i32,
                                       "second");
    builder.create_ret(second);
    const auto change = inline_small_functions(fixture.module, InlinePolicy::Size);
    CHECK(change.functions_inlined == 2);
    std::vector<std::string> clones;
    for (const auto& instruction : entry->instructions) {
        if (instruction->name.find(".inline.") != std::string::npos) {
            clones.push_back(instruction->name);
        }
    }
    REQUIRE(clones.size() == 2);
    CHECK(clones[0] != clones[1]);
}

TEST_CASE("A global initializer reference prevents speed inlining") {
    // The vtable-shaped case: a global writes the callee's address into the
    // module's data, so clearing the definition after inlining would leave the
    // initializer naming a symbol with no body.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto words = fixture.module.types().array_type(i32, 1);
    auto* table = fixture.module.add_global("table", words, true, 4);
    table->initializer =
        fixture.module.constant_address_array(words, {fixture.callee});
    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 0);
    CHECK_FALSE(fixture.callee->declaration);
    std::string error;
    CHECK(Verifier().verify(fixture.module, error));
}

TEST_CASE("The size policy refuses copies that would outgrow the calls") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    // Three operations in the body: at two call sites one extra copy costs more
    // than the two CALL instructions and the removed frame.
    auto* callee_entry = fixture.callee->blocks.front().get();
    callee_entry->instructions.pop_back();
    builder.set_insert_point(callee_entry);
    auto* first = builder.create_add(fixture.callee->parameters.front().get(),
                                     fixture.module.constant_int(i32, 1), "first");
    auto* second = builder.create_add(first, fixture.module.constant_int(i32, 1),
                                      "second");
    auto* third = builder.create_add(second, fixture.module.constant_int(i32, 1),
                                     "third");
    builder.create_ret(third);

    auto* caller_entry = fixture.caller->blocks.front().get();
    caller_entry->instructions.pop_back();
    builder.set_insert_point(caller_entry);
    auto* a = builder.create_call(fixture.callee,
                                  {fixture.module.constant_int(i32, 1)}, i32, "a");
    auto* b = builder.create_call(fixture.callee,
                                  {fixture.module.constant_int(i32, 2)}, i32, "b");
    auto* sum = builder.create_add(a, b, "sum");
    builder.create_ret(sum);

    const auto change =
        inline_small_functions(fixture.module, InlinePolicy::Size);
    CHECK(change.functions_inlined == 0);
    CHECK_FALSE(fixture.callee->declaration);
}

TEST_CASE("The size policy accepts a multi-site inline whose frames stay direct") {
    // The same two-call-site body as above, but the budget can now price the
    // frame: the caller's frame stays inside the direct range after both copies
    // spill one slot, so the inline cannot widen an access.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    auto* caller_entry = fixture.caller->blocks.front().get();
    caller_entry->instructions.pop_back();
    builder.set_insert_point(caller_entry);
    auto* second = builder.create_call(fixture.callee,
                                       {fixture.module.constant_int(i32, 1)}, i32,
                                       "second");
    builder.create_ret(second);

    SizeInlineFrameModel model;
    model.slot_bytes = [](const Instruction&) { return std::size_t{4}; };
    model.direct_frame_limit = 127;
    model.frame_bytes = [](const Function& function) {
        return std::string_view{function.name} == "caller" ? std::size_t{8}
                                                           : std::size_t{0};
    };
    const auto change =
        inline_small_functions(fixture.module, InlinePolicy::Size, model);
    CHECK(change.functions_inlined == 2);
    CHECK(fixture.callee->declaration);
}

TEST_CASE("The size policy refuses a multi-site inline that could widen the frame") {
    // The same body, but the caller's frame is close enough to the direct limit
    // that the copies' slots could push an access past it. The instruction budget
    // fits; the frame model refuses.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    IRBuilder builder(fixture.module.types());
    auto* caller_entry = fixture.caller->blocks.front().get();
    caller_entry->instructions.pop_back();
    builder.set_insert_point(caller_entry);
    auto* second = builder.create_call(fixture.callee,
                                       {fixture.module.constant_int(i32, 1)}, i32,
                                       "second");
    builder.create_ret(second);

    SizeInlineFrameModel model;
    model.slot_bytes = [](const Instruction&) { return std::size_t{4}; };
    model.direct_frame_limit = 127;
    model.frame_bytes = [](const Function& function) {
        return std::string_view{function.name} == "caller" ? std::size_t{120}
                                                           : std::size_t{0};
    };
    const auto change =
        inline_small_functions(fixture.module, InlinePolicy::Size, model);
    CHECK(change.functions_inlined == 0);
    CHECK_FALSE(fixture.callee->declaration);
}

TEST_CASE("The size policy keeps -O2's single-site decision when the frame could widen") {
    // A body `-O2` also inlines keeps that decision even in a caller whose frame
    // is past the direct limit: refusing it could make `-Os` larger than `-O2`
    // wherever the `-O2` inline was the smaller form.
    Fixture fixture;
    SizeInlineFrameModel model;
    model.slot_bytes = [](const Instruction&) { return std::size_t{4}; };
    model.direct_frame_limit = 127;
    model.frame_bytes = [](const Function&) { return std::size_t{4000}; };
    const auto change =
        inline_small_functions(fixture.module, InlinePolicy::Size, model);
    CHECK(change.functions_inlined == 1);
    CHECK(fixture.callee->declaration);
}

TEST_CASE("The size policy prices a larger single-site body's frame growth") {
    // A body too large for `-O2`'s cap but inside `-Os`'s is inlined only when the
    // caller's frame stays direct: the body relocates, so the only way it can grow
    // the text is a widened access.
    const auto build = [](Fixture& fixture) {
        const auto i32 = fixture.module.types().int_type(32);
        IRBuilder builder(fixture.module.types());
        auto* callee_entry = fixture.callee->blocks.front().get();
        callee_entry->instructions.pop_back();
        builder.set_insert_point(callee_entry);
        Value* value = fixture.callee->parameters.front().get();
        for (int step = 0; step < 13; ++step) {
            value = builder.create_add(value, fixture.module.constant_int(i32, 1),
                                       "step");
        }
        builder.create_ret(value);
    };

    SizeInlineFrameModel model;
    model.slot_bytes = [](const Instruction&) { return std::size_t{2}; };
    model.direct_frame_limit = 127;

    {
        Fixture fixture;
        build(fixture);
        model.frame_bytes = [](const Function&) { return std::size_t{8}; };
        const auto change =
            inline_small_functions(fixture.module, InlinePolicy::Size, model);
        CHECK(change.functions_inlined == 1);
        CHECK(fixture.callee->declaration);
    }
    {
        Fixture fixture;
        build(fixture);
        model.frame_bytes = [](const Function&) { return std::size_t{120}; };
        const auto change =
            inline_small_functions(fixture.module, InlinePolicy::Size, model);
        CHECK(change.functions_inlined == 0);
        CHECK_FALSE(fixture.callee->declaration);
    }
}

TEST_CASE("A body containing an alloca is not inlined") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* callee_entry = fixture.callee->blocks.front().get();
    callee_entry->instructions.clear();
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(callee_entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* parameter = fixture.callee->parameters.front().get();
    builder.create_store(parameter, slot);
    auto* loaded = builder.create_load(i32, slot, false, 0, "loaded");
    auto* sum = builder.create_add(loaded, fixture.module.constant_int(i32, 1), "sum");
    builder.create_ret(sum);
    std::string error;
    REQUIRE(Verifier().verify(fixture.module, error));

    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 0);
    CHECK_FALSE(fixture.callee->declaration);
    CHECK(Verifier().verify(fixture.module, error));
}

TEST_CASE("A function address routed through an integer global prevents inlining") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto fn_pointer = fixture.module.types().pointer_type(fixture.callee->type);
    auto* address = fixture.module.add_global("address", i32, false, 4);
    auto* init = fixture.module.add_function(
        "init", fixture.module.types().function_type(
                    fixture.module.types().void_type(), {}),
        Linkage::Internal);
    auto* entry = init->add_block("entry");
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* cast = builder.create(Opcode::BitCast, fn_pointer,
                                {fixture.callee}, "function.ptr");
    auto* integer = builder.create(Opcode::PtrToInt, i32, {cast}, "cast");
    builder.create_store(integer, address);
    builder.create_ret(nullptr);
    std::string error;
    REQUIRE(Verifier().verify(fixture.module, error));

    const auto change = inline_small_functions(fixture.module);
    CHECK(change.functions_inlined == 0);
    CHECK_FALSE(fixture.callee->declaration);
}
