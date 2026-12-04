// Focused tests for the kr232 backend's store-only SSA-alloca coalescing.
//
// A recorded `<variable>.addr` alloca whose only use is a store of an SSA value
// defined immediately before it uses that value's frame home instead of a word of
// its own. The alloca word and the copy store disappear, and the variable's
// `.debug_var` record names the slot the value already writes. The safety rule is
// free-pinning: the value must be the last owner of its colour in the one-word
// slot plan. Everything else is refused rather than pinned, because a wrong debug
// offset is worse than a missed optimisation.
//
// The cases build IR directly, so each predicate clause can be violated in
// isolation. The assembly assertions are the observable contract: emitted ENTER
// bytes, the `.debug_var` offset and the presence or absence of the copy store.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "backend/kr232_backend.h"
#include "doctest.h"
#include "ir/ir.h"
#include "krc/target/target.h"

namespace {

using krc::ir::BasicBlock;
using krc::ir::Function;
using krc::ir::IRBuilder;
using krc::ir::Linkage;
using krc::ir::Module;
using krc::ir::TypePtr;

const krc::target::TargetProfile& kr232_profile() {
    return krc::target::get_target(krc::target::TargetId::Kr232);
}

struct Emitted {
    std::string text;
    bool ok = false;
    std::string error;
};

Emitted emit_assembly(const Module& module,
                      krc::backend::OptimizationLevel level =
                          krc::backend::OptimizationLevel::O2) {
    krc::backend::Kr232Backend backend(module, kr232_profile(), level);
    std::string error;
    const std::optional<std::string> text = backend.emit(error);
    Emitted result;
    result.error = std::move(error);
    if (text) {
        result.text = *text;
        result.ok = true;
    }
    return result;
}

std::uint32_t frame_bytes_of(const Module& module, const Function& function) {
    const krc::backend::Kr232Backend backend(module, kr232_profile());
    return backend.frame_bytes(function);
}

std::size_t count_occurrences(std::string_view text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

// A never-read one-word local initialised from an adjacent value instruction
// coalesces: the frame loses one word, the copy store disappears, the value's own
// store remains, and the debug record names the value's slot.
TEST_CASE("KR232 coalesces a store-only SSA local onto the value home") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, status);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    // One parameter word and one value word: the alloca's word is gone.
    CHECK(emitted.text.find("enter #8, #0") != std::string::npos);
    CHECK(frame_bytes_of(module, *function) == 8u);
    // The variable's home is the value's slot at -8, not the removed -12.
    CHECK(emitted.text.find(".debug_var probe status -8 ") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") == std::string::npos);
    // The value's own store writes the home once; the copy is suppressed.
    CHECK(count_occurrences(emitted.text, "st [r13-8], r6") == 1u);
    CHECK(emitted.text.find("st [r13-12]") == std::string::npos);
    // The record is rewritten, never duplicated.
    CHECK(count_occurrences(emitted.text, ".debug_var probe status ") == 1u);
    CHECK(count_occurrences(emitted.text, ".debug_varinfo probe status ") == 1u);
}

// The plan's exact shape: a call result stored into a never-read local.
TEST_CASE("KR232 coalesces a call result into a never-read local") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* produce =
        module.add_function("produce", types.function_type(i32, {}),
                            Linkage::External);
    produce->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {}), Linkage::External);
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_call(produce, {}, i32, "status");
    builder.create_store(value, status);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #4, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -4 ") != std::string::npos);
    CHECK(count_occurrences(emitted.text, "st [r13-4], r6") == 1u);
    CHECK(emitted.text.find("call produce") != std::string::npos);
}

// A shadowed declaration's `<variable>.addr.<n>` name is coalesced the same way
// and the record keeps the distinguishing suffix.
TEST_CASE("KR232 coalesces a shadowed .addr.<n> SSA local") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* shadowed = builder.create_alloca(i32, 0, "status.addr.4");
    auto* value = builder.create_add(seed, module.constant_int(i32, 2), "status.4");
    builder.create_store(value, shadowed);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #8, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status.4 -8 ") != std::string::npos);
}

// The alloca is read back: the copy is the program's value, so it must stay.
TEST_CASE("KR232 keeps a loaded store-only SSA alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, status);
    auto* loaded = builder.create_load(i32, status, false, 0, "status.load");
    builder.create_ret(loaded);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") != std::string::npos);
}

// Two stores: the variable changes after its initializer, so it keeps its home.
TEST_CASE("KR232 keeps a twice-written SSA alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, status);
    builder.create_store(seed, status);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") != std::string::npos);
}

// An instruction sits between the value's definition and its store, so the
// adjacency clause refuses the candidate.
TEST_CASE("KR232 keeps a non-adjacent SSA alloca store") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    auto* between = builder.create_mul(seed, module.constant_int(i32, 2), "between");
    builder.create_store(value, status);
    builder.create_ret(between);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #16, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -16 ") != std::string::npos);
}

// The value is defined in another block; only same-block adjacency proves the
// home write happens on every path out of the defining block.
TEST_CASE("KR232 keeps an SSA alloca store whose value is in another block") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    BasicBlock* tail = function->add_block("tail");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_br(tail);
    builder.set_insert_point(tail);
    builder.create_store(value, status);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") != std::string::npos);
}

// A later interval in the same block reuses the value's colour, so the value is
// not the last owner: coalescing would let the later write clobber the variable's
// debug home. It must be refused, not pinned.
TEST_CASE("KR232 refuses an SSA alloca whose colour is reused later") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, status);
    auto* later = builder.create_mul(seed, module.constant_int(i32, 2), "later");
    builder.create_ret(later);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") != std::string::npos);
}

// A sub-word (i8) local is out of scope: one kr232 word only.
TEST_CASE("KR232 keeps a sub-word SSA alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr i8 = types.int_type(8);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* flag = builder.create_alloca(i8, 0, "flag.addr");
    // `trunc i32 %seed to i8` -- the value type is one byte, so the type clause
    // refuses the candidate.
    auto* value = builder.create(krc::ir::Opcode::Trunc, i8, {seed}, "narrow");
    builder.create_store(value, flag);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe flag -12 ") != std::string::npos);
}

// The stored value is a parameter, not an SSA instruction: the parameter phase's
// shape, not this one.
TEST_CASE("KR232 refuses an SSA alloca whose stored value is a parameter") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    builder.create_store(seed, status);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    // The parameter detector coalesces this shape before this phase sees it, so
    // the alloca word is removed once, not twice, and the copy is stored only
    // once into the ABI home.
    CHECK(emitted.text.find("enter #4, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -4 ") != std::string::npos);
}

// `.indirect` is a compiler-private parameter slot, never a recorded variable.
TEST_CASE("KR232 keeps a store-only .indirect alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* indirect = builder.create_alloca(i32, 0, "p.indirect");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, indirect);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe p.indirect") == std::string::npos);
}

// A volatile store is an observable access; the variable keeps its home.
TEST_CASE("KR232 keeps a volatile store-only SSA alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    Function* function = module.add_function(
        "probe", types.function_type(i32, {i32}), Linkage::External);
    auto* seed = function->add_parameter(i32, "seed");
    BasicBlock* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i32, 0, "status.addr");
    auto* value = builder.create_add(seed, module.constant_int(i32, 1), "status");
    builder.create_store(value, status, true);
    builder.create_ret(seed);

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #12, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe status -12 ") != std::string::npos);
}

// An eight-byte local is not one kr232 word; a two-slot value shares no region
// with the one-word colour plan.
TEST_CASE("KR232 keeps a wide SSA alloca") {
    Module module(krc::target::TargetId::Kr232);
    auto& types = module.types();
    const TypePtr i32 = types.int_type(32);
    const TypePtr f64 = types.float_type(64);
    Function* produce = module.add_function(
        "produce", types.function_type(f64, {}), Linkage::External);
    produce->declaration = true;
    Function* probe = module.add_function(
        "probe", types.function_type(i32, {}), Linkage::External);
    BasicBlock* entry = probe->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* wide = builder.create_alloca(f64, 0, "wide.addr");
    auto* value = builder.create_call(produce, {}, f64, "wide");
    builder.create_store(value, wide);
    builder.create_ret(module.constant_int(i32, 0));

    const Emitted emitted = emit_assembly(module);
    REQUIRE_MESSAGE(emitted.ok, emitted.error);
    CHECK(emitted.text.find("enter #24, #0") != std::string::npos);
    CHECK(emitted.text.find(".debug_var probe wide -24 f64 8") != std::string::npos);
}
