#include <doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "asm/kr216_encoder.h"
#include "backend/kr216_backend.h"
#include "ir/ir.h"
#include "krc/target/target.h"

using namespace krc::ir;

// Frame-slot assignment and value-kind handling for kr216 floating point.
//
// A floating-point SSA value is stored in a frame slot like any other scalar,
// but a ConstantFloat is not: it has no defining instruction, so the layout
// gives it no slot and each consumer materialises it where it is used. The
// optimiser forwards a float local's initialiser to its first use, so a
// conversion can reach the backend as `fpext f32 2.5 to f64`; a conversion that
// loads its operand by address instead of through the FP path then diagnoses
// "has no frame slot". These cases pin both halves: the result owns a slot of
// the target's width, and a constant operand is materialised rather than
// looked up.

namespace {

const krc::target::TargetProfile& kr216() {
    return krc::target::get_target(krc::target::TargetId::Kr216);
}

// Emits the module's assembly and returns it; a rejected module fails the test
// with the backend's own sentence, which names the value and the function. The
// level default is the backend's, so the peephole cases that read the text passes
// opt in to -O2 explicitly.
std::string emit_assembly(const Module& module,
                          krc::backend::OptimizationLevel level =
                              krc::backend::OptimizationLevel::O0) {
    const krc::backend::Kr216Backend backend(module, kr216(), level);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly.has_value(), error);
    return *assembly;
}

// What one module emission produced: the assembly, the KDBG records, and the
// frame size of the function under test. The frame-size tests read it all from
// one backend so layout, emission and debug offsets come from the same alias map.
struct Emitted {
    std::string assembly;
    std::string debug_info;
    std::uint32_t frame = 0;
};

Emitted emit_with_frame(const Module& module, const Function& function) {
    const krc::backend::Kr216Backend backend(module, kr216());
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly.has_value(), error);
    return Emitted{*assembly, backend.debug_info(), backend.frame_bytes(function)};
}

// The number of times `needle` occurs in `text`. The compare cases pin both the
// folded form they expect and the materialised copy it replaced, and a bare
// `find` cannot tell one occurrence from two.
std::size_t count_of(const std::string& text, std::string_view needle) {
    std::size_t count = 0;
    for (auto at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE("kr216 gives a 32-bit float value a four-byte frame slot") {
    Module module(krc::target::TargetId::Kr216);
    const auto f32 = module.types().float_type(32);
    auto* function = module.add_function(
        "scaled", module.types().function_type(f32, {f32}), Linkage::External);
    auto* parameter = function->add_parameter(f32, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create(Opcode::FAdd, f32, {parameter, parameter}, "sum");
    builder.create_ret(sum);

    const krc::backend::Kr216Backend backend(module, kr216());
    // The parameter occupies bytes [0, 4) and the f32 result [4, 8): a float is
    // a four-byte value in a two-byte-slot frame, not a two-byte one.
    CHECK(backend.frame_bytes(*function) == 8u);
}

TEST_CASE("kr216 gives a 64-bit float value an eight-byte frame slot") {
    Module module(krc::target::TargetId::Kr216);
    const auto f64 = module.types().float_type(64);
    auto* function = module.add_function(
        "widened", module.types().function_type(f64, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create(Opcode::FAdd, f64,
                               {module.constant_float(f64, 1.5),
                                module.constant_float(f64, 2.5)},
                               "sum");
    builder.create_ret(sum);

    const krc::backend::Kr216Backend backend(module, kr216());
    // Only the fadd result owns a slot; the two constants own none, so the frame
    // is the f64 result's eight bytes.
    CHECK(backend.frame_bytes(*function) == 8u);
}

TEST_CASE("kr216 materialises a float constant operand of a conversion") {
    Module module(krc::target::TargetId::Kr216);
    const auto f32 = module.types().float_type(32);
    const auto f64 = module.types().float_type(64);
    const auto i16 = module.types().int_type(16);

    auto* extended = module.add_function(
        "extended", module.types().function_type(f64, {}), Linkage::External);
    auto* extended_entry = extended->add_block("entry");
    auto* narrowed = module.add_function(
        "narrowed", module.types().function_type(f32, {}), Linkage::External);
    auto* narrowed_entry = narrowed->add_block("entry");
    auto* truncated = module.add_function(
        "truncated", module.types().function_type(i16, {}), Linkage::External);
    auto* truncated_entry = truncated->add_block("entry");

    IRBuilder builder(module.types());
    builder.set_insert_point(extended_entry);
    auto* ext = builder.create(
        Opcode::FPExt, f64, {module.constant_float(f32, 2.5)}, "fpcast");
    builder.create_ret(ext);
    builder.set_insert_point(narrowed_entry);
    auto* narrow = builder.create(
        Opcode::FPTrunc, f32, {module.constant_float(f64, 3.25)}, "narrow");
    builder.create_ret(narrow);
    builder.set_insert_point(truncated_entry);
    auto* trunc = builder.create(
        Opcode::FPToSI, i16, {module.constant_float(f32, 2.5)}, "cast");
    builder.create_ret(trunc);

    const auto assembly = emit_assembly(module);
    // Each conversion pushes the constant's words and loads the value through
    // the FP register; the address-taking path this replaced is what diagnosed
    // the constant as having no slot.
    CHECK(assembly.find("FLDS F0, [R2]") != std::string::npos);
    CHECK(assembly.find("FLD F0, [R2]") != std::string::npos);
    CHECK(assembly.find("F2I R2, F0") != std::string::npos);

    // The constants consume no frame bytes: each conversion's own result is the
    // only slot its function has.
    const krc::backend::Kr216Backend backend(module, kr216());
    CHECK(backend.frame_bytes(*extended) == 8u);
    CHECK(backend.frame_bytes(*narrowed) == 4u);
    CHECK(backend.frame_bytes(*truncated) == 2u);
}

TEST_CASE("kr216 emits a global's declared alignment") {
    Module module(krc::target::TargetId::Kr216);
    const auto f64 = module.types().float_type(64);
    const auto i8 = module.types().int_type(8);
    module.add_global("aligned_double", f64, false, 8);
    module.add_global("plain_char", i8, false, 1);

    const auto assembly = emit_assembly(module);
    // The `.align` value is the declaration's alignment, not a fixed word.
    CHECK(assembly.find("    .align 8\n.global aligned_double") != std::string::npos);
    CHECK(assembly.find("    .align 1\n.global plain_char") != std::string::npos);

    krc::asmkr216::AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
    // Both globals are zero-initialised, so they land in `.bss`, whose recorded
    // alignment is the strictest `.align` emitted in it.
    REQUIRE(program.data_sections.size() == 1);
    CHECK(program.data_sections[0].name == ".bss");
    CHECK(program.data_sections[0].alignment == 8);
}

// Constant-index GEP offsets for the kr216 record layout. A field that follows a
// narrower one starts at the next multiple of its own alignment, so the offset is
// not the sum of the preceding field sizes; the executed fixture proves the same
// contract end to end, and these cases pin the numbers without an emulator.

namespace {

struct GepFixture {
    Module module{krc::target::TargetId::Kr216};
    Function* function = nullptr;
    BasicBlock* entry = nullptr;
    IRBuilder builder;

    GepFixture() : builder(module.types()) {
        function = module.add_function(
            "probe", module.types().function_type(module.types().void_type(), {}),
            Linkage::External);
        entry = function->add_block("entry");
        builder.set_insert_point(entry);
    }

    Instruction* gep(TypePtr source_type, const std::vector<std::int64_t>& indices) {
        auto* base = builder.create_alloca(source_type, 0, "storage");
        std::vector<Value*> operands;
        for (const auto index : indices) {
            operands.push_back(
                module.constant_int(module.types().int_type(16), index));
        }
        return builder.create_gep(source_type, base, operands, false, "address");
    }

    Value* constant_index(std::int64_t value) {
        return module.constant_int(module.types().int_type(16), value);
    }

    // A runtime index: loaded from a slot so the GEP sees a non-constant value.
    Value* dynamic_index(const char* name = "index") {
        auto* slot = builder.create_alloca(module.types().int_type(16), 0,
                                           std::string(name) + ".slot");
        return builder.create_load(module.types().int_type(16), slot, false, 0,
                                   name);
    }

    Instruction* gep_values(TypePtr source_type,
                            const std::vector<Value*>& indices) {
        auto* base = builder.create_alloca(source_type, 0, "storage");
        return builder.create_gep(source_type, base, indices, false, "address");
    }
};

std::uint32_t offset_of(const Instruction& instruction) {
    std::uint32_t offset = 0;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::kr216_gep_offset(instruction, offset, error),
                    error);
    return offset;
}

TypePtr small_record(Module& module) {
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    return module.types().struct_type("Small", {i8, i16}, {"c", "i"});
}

TypePtr nested_record(Module& module) {
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto small = small_record(module);
    return module.types().struct_type("Nested", {i8, small, i16},
                                      {"tag", "inner", "tail"});
}

}  // namespace

TEST_CASE("kr216 GEP puts a padded record field at its aligned offset") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto* address = fixture.gep(record, {0, 1});
    // `i` follows a one-byte `c`, so it is rounded up to two: the offset is 2,
    // not the one byte the preceding field occupies.
    CHECK(offset_of(*address) == 2u);
}

TEST_CASE("kr216 GEP walks nested records with their own padding") {
    GepFixture fixture;
    const auto record = nested_record(fixture.module);
    // tag is one byte, so inner starts at 2; within it c is one byte and i is
    // rounded to 2, for 2 + 2 = 4.
    CHECK(offset_of(*fixture.gep(record, {0, 1, 1})) == 4u);
    // tag (1) rounds inner to 2, inner is four bytes, so tail is at 6.
    CHECK(offset_of(*fixture.gep(record, {0, 2})) == 6u);
}

TEST_CASE("kr216 GEP strides a padded record array by the record size") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto array = fixture.module.types().array_type(record, 3);
    // The record is four bytes, so element 2 starts at 8.
    CHECK(offset_of(*fixture.gep(array, {0, 2})) == 8u);
}

TEST_CASE("kr216 GEP rejects a struct index past the field list") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto* address = fixture.gep(record, {0, 2});
    std::uint32_t offset = 0;
    std::string error;
    CHECK_FALSE(krc::backend::kr216_gep_offset(*address, offset, error));
    CHECK(error == "kr216 GEP struct index is out of range");
}

// `long` is 32 bits here, and Sema's `align_of` caps a scalar at `min(sizeof,
// 8)`, so a 32-bit field is four-byte aligned. The record below is therefore
// eight bytes with `l` at offset 4; treating every wider-than-byte integer as
// two-byte aligned put `l` at 2 and made the record six bytes.
TEST_CASE("kr216 GEP aligns a 32-bit field to its four-byte alignment") {
    GepFixture fixture;
    const auto i8 = fixture.module.types().int_type(8);
    const auto i32 = fixture.module.types().int_type(32);
    const auto record = fixture.module.types().struct_type(
        "PaddedLong", {i8, i32}, {"c", "l"});
    CHECK(offset_of(*fixture.gep(record, {0, 1})) == 4u);
}

TEST_CASE("kr216 GEP strides a record with a 32-bit field by its eight bytes") {
    GepFixture fixture;
    const auto i8 = fixture.module.types().int_type(8);
    const auto i32 = fixture.module.types().int_type(32);
    const auto record = fixture.module.types().struct_type(
        "PaddedLong", {i8, i32}, {"c", "l"});
    const auto array = fixture.module.types().array_type(record, 2);
    CHECK(offset_of(*fixture.gep(array, {0, 1})) == 8u);
}

TEST_CASE("kr216 GEP scales a dynamic array element index by the element") {
    GepFixture fixture;
    const auto i8 = fixture.module.types().int_type(8);
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Pair", {i8, i16}, {"c", "i"});
    const auto array = fixture.module.types().array_type(record, 17);

    // `gep [17 x Pair], base, 0, i`: the leading zero steps over the array and
    // the runtime index selects elements, so the stride is the record's four
    // bytes, not the array's 68.
    const auto* address = fixture.gep_values(
        array, {fixture.constant_index(0), fixture.dynamic_index()});
    krc::backend::Kr216GepAddress lowered;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::kr216_gep_address(*address, lowered, error),
                    error);
    CHECK(lowered.dynamic);
    CHECK(lowered.offset == 0u);
    CHECK(lowered.element_size == 4u);
    CHECK(lowered.dynamic_operand == 2u);
}

TEST_CASE("kr216 GEP scales a dynamic pointer index by the pointee") {
    GepFixture fixture;
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Wide", {i16, i16}, {"a", "b"});
    const auto* address =
        fixture.gep_values(record, {fixture.dynamic_index()});
    krc::backend::Kr216GepAddress lowered;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::kr216_gep_address(*address, lowered, error),
                    error);
    CHECK(lowered.dynamic);
    CHECK(lowered.offset == 0u);
    CHECK(lowered.element_size == 4u);
    CHECK(lowered.dynamic_operand == 1u);
}

TEST_CASE("kr216 GEP scales nested dynamic array indices by each dimension") {
    GepFixture fixture;
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Wide", {i16, i16}, {"a", "b"});
    const auto row = fixture.module.types().array_type(record, 5);
    const auto matrix = fixture.module.types().array_type(row, 3);
    const auto* address = fixture.gep_values(
        matrix, {fixture.constant_index(0),
                 fixture.dynamic_index("outer"),
                 fixture.dynamic_index("inner")});
    krc::backend::Kr216GepAddress lowered;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::kr216_gep_address(*address, lowered, error),
                    error);
    CHECK(lowered.dynamic);
    CHECK(lowered.offset == 0u);
    REQUIRE(lowered.dynamic_indices.size() == 2u);
    CHECK(lowered.dynamic_indices[0].element_size == 20u);
    CHECK(lowered.dynamic_indices[0].operand == 2u);
    CHECK(lowered.dynamic_indices[1].element_size == 4u);
    CHECK(lowered.dynamic_indices[1].operand == 3u);
}

TEST_CASE("kr216 GEP rejects the dynamic shapes it cannot lower") {
    GepFixture fixture;
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Wide", {i16, i16}, {"a", "b"});
    krc::backend::Kr216GepAddress lowered;
    std::string error;

    // A struct field cannot be selected by a runtime index.
    const auto* member_dynamic = fixture.gep_values(
        record, {fixture.constant_index(0), fixture.dynamic_index("member")});
    CHECK_FALSE(
        krc::backend::kr216_gep_address(*member_dynamic, lowered, error));
    CHECK(error == "kr216 dynamic GEP index does not select an array element");
}

TEST_CASE("kr216 emits a dynamic array-element GEP with the element stride") {
    GepFixture fixture;
    const auto i8 = fixture.module.types().int_type(8);
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Pair", {i8, i16}, {"c", "i"});
    const auto array = fixture.module.types().array_type(record, 17);
    auto* element = fixture.gep_values(
        array, {fixture.constant_index(0), fixture.dynamic_index()});
    element->type = fixture.module.types().pointer_type(record);
    fixture.builder.create_ret(nullptr);

    const auto assembly = emit_assembly(fixture.module);
    // The record is four bytes: the runtime index is shifted by two and added
    // to the base, which is the lowering of `gep [17 x Pair], base, 0, i`.
    CHECK(assembly.find("SHL R3, #2") != std::string::npos);
    CHECK(assembly.find("ADD R2, R3") != std::string::npos);
}

TEST_CASE("kr216 emits a GEP with two dynamic indices") {
    GepFixture fixture;
    const auto i16 = fixture.module.types().int_type(16);
    const auto record =
        fixture.module.types().struct_type("Wide", {i16, i16}, {"a", "b"});
    const auto row = fixture.module.types().array_type(record, 5);
    const auto matrix = fixture.module.types().array_type(row, 3);
    fixture.gep_values(
        matrix, {fixture.constant_index(0),
                 fixture.dynamic_index("outer"),
                 fixture.dynamic_index("inner")});
    fixture.builder.create_ret(nullptr);

    const krc::backend::Kr216Backend backend(fixture.module, kr216());
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly.has_value(), error);
    // The outer stride is five four-byte records (20) and the inner stride is 4.
    CHECK(assembly->find("LD R4, #20") != std::string::npos);
    CHECK(assembly->find("SHL R3, #2") != std::string::npos);
    std::size_t additions = 0;
    for (std::size_t at = assembly->find("ADD R2, R3");
         at != std::string::npos;
         at = assembly->find("ADD R2, R3", at + 1)) {
        ++additions;
    }
    CHECK(additions >= 2u);
}

// --- Store-only parameter-alloca coalescing --------------------------------
//
// A parameter CIRGen lowers to a `<name>.addr` alloca with one store of that
// parameter has no observable memory of its own; it aliases the ABI parameter
// home the prologue already wrote. Layout, frame size, emission and the debug
// records all read one alias map, so the removed word, the suppressed store and
// the parameter record cannot disagree. Every other shape keeps its slot.

TEST_CASE("kr216 coalesces a store-only parameter alloca onto its ABI home") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "passthrough", module.types().function_type(i16, {ptr}),
        Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(ptr, 0, "p.addr");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // Only the parameter home reserves a word; the alloca alias owns none.
    CHECK(emitted.frame == 2u);
    // The prologue store is the only write; no address is computed for a copy.
    CHECK(emitted.assembly.find("ST [SP+0], R2") != std::string::npos);
    CHECK(emitted.assembly.find("MOV R3, SP") == std::string::npos);
    // The parameter record still names its ABI home: frame_size - slot.
    CHECK(emitted.debug_info.find("V passthrough p 2 ptr<i16> 2") !=
          std::string::npos);
}

TEST_CASE("kr216 keeps a loaded parameter alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "read", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(ptr, 0, "p.addr");
    builder.create_store(parameter, home);
    auto* loaded = builder.create_load(ptr, home, false, 0, "p.load");
    auto* value = builder.create_load(i16, loaded, false, 0, "value");
    builder.create_ret(value);

    const auto emitted = emit_with_frame(module, *function);
    // The parameter word, two loaded words and the alloca's own word.
    CHECK(emitted.frame == 8u);
    CHECK(emitted.debug_info.find("V read p 8 ptr<i16> 2") !=
          std::string::npos);
}

TEST_CASE("kr216 keeps an address-taken parameter alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    const auto void_type = module.types().void_type();
    auto* sink = module.add_function(
        "sink", module.types().function_type(void_type, {ptr}),
        Linkage::External, true);
    auto* function = module.add_function(
        "taken", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(ptr, 0, "p.addr");
    builder.create_store(parameter, home);
    builder.create_call(sink, {home});
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // The address escapes to the call, so the alloca keeps its own word.
    CHECK(emitted.frame == 4u);
}

TEST_CASE("kr216 keeps a parameter alloca with more than one store") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "twice", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "p.addr");
    builder.create_store(parameter, home);
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // Two stores are not one store: the alloca keeps its word.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.assembly.find("ST [R3], R2") != std::string::npos);
}

TEST_CASE("kr216 keeps a parameter alloca that stores another parameter") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "swapped", module.types().function_type(i16, {i16, i16}),
        Linkage::External);
    auto* first = function->add_parameter(i16, "p");
    auto* second = function->add_parameter(i16, "q");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "p.addr");
    builder.create_store(second, home);
    builder.create_ret(first);

    const auto emitted = emit_with_frame(module, *function);
    // The alloca is `p.addr` but the stored value is `q`: no provenance.
    CHECK(emitted.frame == 6u);
}

TEST_CASE("kr216 keeps a parameter alloca that stores a non-parameter value") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "filled", module.types().function_type(i16, {i16}), Linkage::External);
    function->add_parameter(i16, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "p.addr");
    builder.create_store(module.constant_int(i16, 7), home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 4u);
}

TEST_CASE("kr216 keeps a variadic function's parameter alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "variadic",
        module.types().function_type(i16, {i16}, true), Linkage::External);
    auto* parameter = function->add_parameter(i16, "x");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "x.addr");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 4u);
}

TEST_CASE("kr216 keeps a parameter alloca when the function has more than four parameters") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "many", module.types().function_type(i16, {i16, i16, i16, i16, i16}),
        Linkage::External);
    for (const auto* name : {"a", "b", "c", "d", "e"}) {
        function->add_parameter(i16, name);
    }
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "e.addr");
    builder.create_store(function->parameters[4].get(), home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 12u);
}

TEST_CASE("kr216 keeps a floating-point parameter alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto f32 = module.types().float_type(32);
    auto* function = module.add_function(
        "scaled", module.types().function_type(i16, {f32}),
        Linkage::External);
    auto* parameter = function->add_parameter(f32, "x");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(f32, 0, "x.addr");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // A float parameter home is four bytes, and so is its alloca: no coalescing.
    CHECK(emitted.frame == 8u);
}

TEST_CASE("kr216 keeps a two-word parameter alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "wide", module.types().function_type(i16, {i32}), Linkage::External);
    auto* parameter = function->add_parameter(i32, "x");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i32, 0, "x.addr");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 8u);
}

TEST_CASE("kr216 keeps a by-value parameter's indirect home alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto record = module.types().struct_type("S", {i16, i16},
                                                   {"a", "b"});
    const auto record_pointer = module.types().pointer_type(record);
    auto* function = module.add_function(
        "byval", module.types().function_type(i16, {record_pointer}),
        Linkage::External);
    auto* parameter = function->add_parameter(record_pointer, "s");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(record_pointer, 0, "s.indirect");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // The hidden pointer's `.indirect` home is the parameter, not a copy of it.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.debug_info.find("I byval s ") != std::string::npos);
}

TEST_CASE("kr216 keeps a parameter alloca in a function with a hidden return home") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto record = module.types().struct_type("S", {i16, i16},
                                                   {"a", "b"});
    auto* function = module.add_function(
        "byret", module.types().function_type(record, {i16}),
        Linkage::External);
    auto* parameter = function->add_parameter(i16, "x");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "x.addr");
    builder.create_store(parameter, home);
    builder.create_ret();

    const auto emitted = emit_with_frame(module, *function);
    // The aggregate return reserves its hidden destination first; the parameter
    // home and the alloca keep their words.
    CHECK(emitted.frame == 6u);
    CHECK(emitted.debug_info.find("V byret x 4 i16 2") != std::string::npos);
}

// --- Store-only SSA-alloca coalescing --------------------------------------
//
// A recorded `<variable>.addr` alloca whose only use is a store of an SSA value
// defined immediately before it uses that value's frame home instead of a word of
// its own. The alloca word and the copy store disappear, and the variable's
// record names the slot the value already writes. The safety rule is
// free-pinning: the value must be the last owner of its colour in the two-byte
// slot plan. Everything else is refused rather than pinned, because a wrong debug
// offset is worse than a missed optimisation.

TEST_CASE("kr216 coalesces a call result into a never-read SSA local") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* produce = module.add_function(
        "produce", module.types().function_type(i16, {}), Linkage::External);
    produce->declaration = true;
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i16, 0, "status.addr");
    auto* value = builder.create_call(produce, {}, i16, "status");
    builder.create_store(value, status);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // Only the call result reserves a word; the alloca alias owns none.
    CHECK(emitted.frame == 2u);
    CHECK(emitted.assembly.find("ENTER #2, #0") != std::string::npos);
    // The call writes the value's home once and the copy is suppressed.
    CHECK(count_of(emitted.assembly, "ST [SP+0], R2") == 1u);
    CHECK(emitted.assembly.find("MOV R3, SP") == std::string::npos);
    // The record is rewritten with the value slot's offset, never duplicated.
    CHECK(emitted.debug_info.find("V probe status 2 i16 2") != std::string::npos);
    CHECK(count_of(emitted.debug_info, "V probe status ") == 1u);
    CHECK(count_of(emitted.debug_info, "W probe status ") == 1u);
}

TEST_CASE("kr216 coalesces a load result into a never-read SSA local") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "a.addr");
    auto* loaded = builder.create_load(i16, parameter, false, 0, "a");
    builder.create_store(loaded, home);
    builder.create_ret(loaded);

    const auto emitted = emit_with_frame(module, *function);
    // The parameter home and the loaded word; the alloca's word is gone.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.debug_info.find("V probe a 2 i16 2") != std::string::npos);
    CHECK(count_of(emitted.assembly, "ST [SP+2], R2") == 1u);
    CHECK(emitted.assembly.find("MOV R3, SP") == std::string::npos);
}

TEST_CASE("kr216 coalesces a never-read SSA local whose value is also read") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_add(parameter, module.constant_int(i16, 1), "kept");
    builder.create_store(value, home);
    builder.create_ret(value);

    const auto emitted = emit_with_frame(module, *function);
    // The value's slot serves the local and the return load; the alloca is gone.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.debug_info.find("V probe kept 2 i16 2") != std::string::npos);
    CHECK(count_of(emitted.assembly, "ST [SP+2], R2") == 1u);
    CHECK(emitted.assembly.find("MOV R3, SP") == std::string::npos);
}

TEST_CASE("kr216 coalesces two never-read SSA locals in different blocks") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    auto* tail = function->add_block("tail");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* first_home = builder.create_alloca(i16, 0, "first.addr");
    auto* first = builder.create_add(parameter, module.constant_int(i16, 1), "first");
    builder.create_store(first, first_home);
    builder.create_br(tail);
    builder.set_insert_point(tail);
    auto* second_home = builder.create_alloca(i16, 0, "second.addr");
    auto* second = builder.create_add(parameter, module.constant_int(i16, 2), "second");
    builder.create_store(second, second_home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // The parameter word and the two value words; both alloca words are gone and
    // both records move onto their value's slot (frame - slot).
    CHECK(emitted.frame == 6u);
    CHECK(emitted.debug_info.find("V probe first 4 i16 2") != std::string::npos);
    CHECK(emitted.debug_info.find("V probe second 2 i16 2") != std::string::npos);
    CHECK(emitted.assembly.find("MOV R3, SP") == std::string::npos);
}

TEST_CASE("kr216 coalesces a shadowed .addr.<n> SSA local") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "status.addr.4");
    auto* loaded = builder.create_load(i16, parameter, false, 0, "status.4");
    builder.create_store(loaded, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // The distinguishing suffix survives on the record while the marker is
    // removed, exactly as the debug emitter reads the name.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.debug_info.find("V probe status.4 2 i16 2") != std::string::npos);
}

TEST_CASE("kr216 keeps SSA coalescing through the -O2 text passes") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* produce = module.add_function(
        "produce", module.types().function_type(i16, {}), Linkage::External);
    produce->declaration = true;
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* status = builder.create_alloca(i16, 0, "status.addr");
    auto* value = builder.create_call(produce, {}, i16, "status");
    builder.create_store(value, status);
    builder.create_ret(module.constant_int(i16, 0));

    const auto assembly = emit_assembly(module, krc::backend::OptimizationLevel::O2);
    CHECK(assembly.find("ENTER #2, #0") != std::string::npos);
    CHECK(assembly.find("ST [SP+0], R2") != std::string::npos);
    CHECK(assembly.find("ST [R3], R2") == std::string::npos);
}

TEST_CASE("kr216 keeps a loaded store-only SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "a.addr");
    auto* value = builder.create_load(i16, parameter, false, 0, "a");
    builder.create_store(value, home);
    auto* read_back = builder.create_load(i16, home, false, 0, "a.read");
    builder.create_ret(read_back);

    const auto emitted = emit_with_frame(module, *function);
    // The alloca is read back: its home is the program's value, so it stays.
    CHECK(emitted.frame == 6u);
    CHECK(emitted.debug_info.find("V probe a 2 i16 2") != std::string::npos);
}

TEST_CASE("kr216 coalesces an SSA local only when its value is the last owner") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* first_home = builder.create_alloca(i16, 0, "first.addr");
    auto* first = builder.create_add(parameter, module.constant_int(i16, 1), "first");
    builder.create_store(first, first_home);
    auto* second_home = builder.create_alloca(i16, 0, "second.addr");
    auto* second = builder.create_add(parameter, module.constant_int(i16, 2), "second");
    builder.create_store(second, second_home);
    builder.create_ret(second);

    const auto emitted = emit_with_frame(module, *function);
    // The second value reuses the first value's colour later in the same block,
    // so the first alloca keeps its own word; only the last owner is coalesced.
    CHECK(emitted.frame == 6u);
    CHECK(emitted.debug_info.find("V probe first 2 i16 2") != std::string::npos);
    CHECK(emitted.debug_info.find("V probe second 4 i16 2") != std::string::npos);
    // One copy store remains, for the refused `first`; `second`'s is suppressed.
    CHECK(count_of(emitted.assembly, "ST [R3], R2") == 1u);
}

TEST_CASE("kr216 keeps a non-adjacent SSA alloca store") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_add(parameter, module.constant_int(i16, 1), "kept");
    auto* between = builder.create_add(parameter, module.constant_int(i16, 2), "between");
    builder.create_store(value, home);
    builder.create_ret(between);

    const auto emitted = emit_with_frame(module, *function);
    // The store is not adjacent to its value's definition, so the alloca keeps
    // its word and the copy store stays.
    CHECK(emitted.frame == 8u);
    CHECK(emitted.assembly.find("ST [R3], R2") != std::string::npos);
}

TEST_CASE("kr216 keeps an SSA alloca whose stored value is a parameter") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "local.addr");
    builder.create_store(parameter, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // A parameter store is not an SSA value defined before the store.
    CHECK(emitted.frame == 4u);
    CHECK(emitted.debug_info.find("V probe local 2 i16 2") != std::string::npos);
}

TEST_CASE("kr216 keeps an SSA alloca whose stored value is a constant") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "local.addr");
    builder.create_store(module.constant_int(i16, 7), home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 2u);
    CHECK(emitted.debug_info.find("V probe local 2 i16 2") != std::string::npos);
}

TEST_CASE("kr216 keeps a volatile store-only SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_add(parameter, module.constant_int(i16, 1), "kept");
    builder.create_store(value, home, true);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // A volatile store is an observable write, so the alloca keeps its word.
    CHECK(emitted.frame == 6u);
}

TEST_CASE("kr216 keeps an SSA alloca whose address escapes to a call") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    const auto void_type = module.types().void_type();
    auto* sink = module.add_function(
        "sink", module.types().function_type(void_type, {ptr}),
        Linkage::External, true);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_add(parameter, module.constant_int(i16, 1), "kept");
    builder.create_store(value, home);
    builder.create_call(sink, {home});
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 6u);
}

TEST_CASE("kr216 keeps a sub-word or two-word SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto i32 = module.types().int_type(32);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i32);
    auto* byte_function = module.add_function(
        "byte_probe", module.types().function_type(i8, {byte_pointer}),
        Linkage::External);
    auto* byte_parameter = byte_function->add_parameter(byte_pointer, "p");
    auto* byte_entry = byte_function->add_block("entry");
    auto* word_function = module.add_function(
        "word_probe", module.types().function_type(i32, {word_pointer}),
        Linkage::External);
    auto* word_parameter = word_function->add_parameter(word_pointer, "p");
    auto* word_entry = word_function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(byte_entry);
    auto* byte_home = builder.create_alloca(i8, 0, "a.addr");
    auto* byte_value = builder.create_load(i8, byte_parameter, false, 0, "a");
    builder.create_store(byte_value, byte_home);
    builder.create_ret(byte_value);
    builder.set_insert_point(word_entry);
    auto* word_home = builder.create_alloca(i32, 0, "b.addr");
    auto* word_value = builder.create_load(i32, word_parameter, false, 0, "b");
    builder.create_store(word_value, word_home);
    builder.create_ret(word_value);

    // A one-byte and a two-word value each occupy more (or less) than the
    // two-byte colour slot the coalescing needs, so both allocas keep their word.
    const auto byte_emitted = emit_with_frame(module, *byte_function);
    CHECK(byte_emitted.frame == 6u);
    CHECK(byte_emitted.debug_info.find("V byte_probe a 2 i8 1") != std::string::npos);
    const auto word_emitted = emit_with_frame(module, *word_function);
    CHECK(word_emitted.frame == 10u);
    CHECK(word_emitted.debug_info.find("V word_probe b 4 i32 4") != std::string::npos);
}

TEST_CASE("kr216 keeps a floating-point or aggregate SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto f32 = module.types().float_type(32);
    const auto i16 = module.types().int_type(16);
    const auto record = module.types().struct_type("S", {i16, i16}, {"a", "b"});
    const auto float_pointer = module.types().pointer_type(f32);
    const auto record_pointer = module.types().pointer_type(record);
    auto* float_function = module.add_function(
        "float_probe", module.types().function_type(f32, {float_pointer}),
        Linkage::External);
    auto* float_parameter = float_function->add_parameter(float_pointer, "p");
    auto* float_entry = float_function->add_block("entry");
    auto* record_function = module.add_function(
        "record_probe", module.types().function_type(record, {record_pointer}),
        Linkage::External);
    auto* record_parameter = record_function->add_parameter(record_pointer, "p");
    auto* record_entry = record_function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(float_entry);
    auto* float_home = builder.create_alloca(f32, 0, "x.addr");
    auto* float_value = builder.create_load(f32, float_parameter, false, 0, "x");
    builder.create_store(float_value, float_home);
    builder.create_ret(float_value);
    builder.set_insert_point(record_entry);
    auto* record_home = builder.create_alloca(record, 0, "s.addr");
    auto* record_value = builder.create_load(record, record_parameter, false, 0, "s");
    builder.create_store(record_value, record_home);
    builder.create_ret(record_value);

    const auto float_emitted = emit_with_frame(module, *float_function);
    CHECK(float_emitted.frame == 10u);
    // The aggregate return reserves a hidden destination word ahead of the
    // parameter and the record's own words.
    const auto record_emitted = emit_with_frame(module, *record_function);
    CHECK(record_emitted.frame == 12u);
}

TEST_CASE("kr216 keeps an SSA alloca without a recorded source name") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto ptr = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* parameter = function->add_parameter(ptr, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // The by-value record spill carries `.indirect`, not `.addr`: it has no
    // source-variable record to move, so it keeps its own word.
    auto* home = builder.create_alloca(ptr, 0, "s.indirect");
    auto* value = builder.create_load(ptr, parameter, false, 0, "s");
    builder.create_store(value, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    CHECK(emitted.frame == 6u);
}

TEST_CASE("kr216 refuses a variadic function's SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}, true), Linkage::External);
    auto* parameter = function->add_parameter(i16, "seed");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_add(parameter, module.constant_int(i16, 1), "kept");
    builder.create_store(value, home);
    builder.create_ret(module.constant_int(i16, 0));

    const auto emitted = emit_with_frame(module, *function);
    // The variadic frame model is not the one-word plan's, so it keeps its word.
    CHECK(emitted.frame == 6u);
}

TEST_CASE("kr216 refuses a landing-pad function's SSA alloca") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* produce = module.add_function(
        "produce", module.types().function_type(i16, {}), Linkage::External);
    produce->declaration = true;
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    auto* pad = function->add_block("pad");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "kept.addr");
    auto* value = builder.create_call(produce, {}, i16, "kept");
    builder.create_store(value, home);
    builder.create_ret(module.constant_int(i16, 0));
    builder.set_insert_point(pad);
    auto* exception = builder.create_landingpad("exception");
    builder.create_resume(exception);

    const auto emitted = emit_with_frame(module, *function);
    // The EH scratch (8 bytes), the call result word, the landing pad's pointer
    // word and the alloca's own word: an EH frame is refused whole rather than
    // trusting the predicted value home.
    CHECK(emitted.frame == 14u);
}

// --- Constant compare operands ---------------------------------------------
//
// R0 reads as 0 and R1 as 1, so a compare against zero, one or null names the
// constant register directly: the two-byte `CMP Rd, Rb` needs no `LD`/`MOV`
// copy first. Any other constant whose 16-bit word fits the signed byte field is
// encoded inline as `CMP Rd, #s8`, which removes the scratch load entirely; a
// constant outside that range and a real register operand still use the scratch
// register, and a wide constant is decided one 16-bit word at a time.

namespace {

enum class CompareOperandType { Int16, Int32, Pointer };

// A function with one parameter whose body is one compare against `right`,
// widened to i16 and returned. Each case supplies the operand under test, so the
// fixture does not hide which constant (or register) the CMP ended up naming.
struct CompareFixture {
    Module module{krc::target::TargetId::Kr216};
    TypePtr i16 = module.types().int_type(16);
    IRBuilder builder{module.types()};
    TypePtr compared_type = i16;
    Function* function = nullptr;
    Value* parameter = nullptr;
    BasicBlock* entry = nullptr;

    explicit CompareFixture(CompareOperandType kind = CompareOperandType::Int16) {
        if (kind == CompareOperandType::Int32) {
            compared_type = module.types().int_type(32);
        } else if (kind == CompareOperandType::Pointer) {
            compared_type =
                module.types().pointer_type(module.types().int_type(8));
        }
        function = module.add_function(
            "probe", module.types().function_type(i16, {compared_type}),
            Linkage::External);
        parameter = function->add_parameter(compared_type, "value");
        entry = function->add_block("entry");
        builder.set_insert_point(entry);
    }

    std::string emit(ICmpPredicate predicate, Value* right) {
        auto* compare = builder.create_icmp(predicate, parameter, right, "cmp");
        auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
        builder.create_ret(widened);
        return emit_assembly(module);
    }
};

}  // namespace

TEST_CASE("kr216 compares against zero through R0") {
    CompareFixture fixture;
    const auto assembly =
        fixture.emit(ICmpPredicate::Eq, fixture.module.constant_int(fixture.i16, 0));
    // One compact compare against the architectural zero, and no copy before it.
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
    CHECK(assembly.find("MOV R3, R0\n    CMP R2, R3") == std::string::npos);
}

TEST_CASE("kr216 compares against one through R1") {
    CompareFixture fixture;
    const auto assembly =
        fixture.emit(ICmpPredicate::Ne, fixture.module.constant_int(fixture.i16, 1));
    CHECK(count_of(assembly, "CMP R2, R1") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
    CHECK(assembly.find("MOV R3, R1\n    CMP R2, R3") == std::string::npos);
}

TEST_CASE("kr216 compares against null through R0") {
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto pointer = module.types().pointer_type(i8);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "null_test", module.types().function_type(i16, {pointer}),
        Linkage::External);
    auto* parameter = function->add_parameter(pointer, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare =
        builder.create_icmp(ICmpPredicate::Eq, parameter, module.constant_null(pointer),
                            "cmp");
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);

    const auto assembly = emit_assembly(module);
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
}

TEST_CASE("kr216 keeps a register as the second compare operand") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "same", module.types().function_type(i16, {i16, i16}), Linkage::External);
    auto* first = function->add_parameter(i16, "a");
    auto* second = function->add_parameter(i16, "b");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare = builder.create_icmp(ICmpPredicate::Eq, first, second, "cmp");
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);

    const auto assembly = emit_assembly(module);
    // The dynamic operand is still loaded into the scratch register the compare
    // names, and no constant register appears.
    CHECK(assembly.find("    LD R3, [SP+2]\n    CMP R2, R3") != std::string::npos);
    CHECK(count_of(assembly, "CMP R2, R0") == 0u);
    CHECK(count_of(assembly, "CMP R2, R1") == 0u);
}

TEST_CASE("kr216 keeps the predicate when a zero or one compare is folded") {
    CompareFixture unsigned_fixture;
    const auto unsigned_assembly = unsigned_fixture.emit(
        ICmpPredicate::Ult,
        unsigned_fixture.module.constant_int(unsigned_fixture.i16, 0));
    CHECK(count_of(unsigned_assembly, "CMP R2, R0") == 1u);
    // Unsigned below keeps its borrow-based condition, not a signed one.
    CHECK(unsigned_assembly.find("    BCC .Lcmp.true.") != std::string::npos);

    CompareFixture signed_fixture;
    const auto signed_assembly = signed_fixture.emit(
        ICmpPredicate::Sgt,
        signed_fixture.module.constant_int(signed_fixture.i16, 1));
    CHECK(count_of(signed_assembly, "CMP R2, R1") == 1u);
    CHECK(signed_assembly.find("    BGT .Lcmp.true.") != std::string::npos);
}

TEST_CASE("kr216 encodes another constant as an s8 compare immediate") {
    CompareFixture fixture;
    const auto assembly =
        fixture.emit(ICmpPredicate::Eq, fixture.module.constant_int(fixture.i16, 5));
    // 5 is neither architectural constant, but it fits the inline signed byte
    // field: the compare names the immediate and no scratch load is emitted.
    CHECK(count_of(assembly, "CMP R2, #5") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
    CHECK(assembly.find("LD R3, #5") == std::string::npos);
}

TEST_CASE("kr216 encodes the signed byte compare boundaries as immediates") {
    CompareFixture high;
    const auto high_assembly =
        high.emit(ICmpPredicate::Eq, high.module.constant_int(high.i16, 127));
    CHECK(count_of(high_assembly, "CMP R2, #127") == 1u);
    CHECK(count_of(high_assembly, "CMP R2, R3") == 0u);

    CompareFixture low;
    const auto low_assembly =
        low.emit(ICmpPredicate::Eq, low.module.constant_int(low.i16, -128));
    CHECK(count_of(low_assembly, "CMP R2, #-128") == 1u);
    CHECK(count_of(low_assembly, "CMP R2, R3") == 0u);
}

TEST_CASE("kr216 loads a constant the signed byte compare form cannot hold") {
    CompareFixture above;
    const auto above_assembly =
        above.emit(ICmpPredicate::Eq, above.module.constant_int(above.i16, 128));
    // 128 is one past the largest positive signed byte, so the scratch load
    // stays and the compare names R3.
    CHECK(count_of(above_assembly, "CMP R2, #128") == 0u);
    CHECK(above_assembly.find("    LD R3, #128\n    CMP R2, R3") != std::string::npos);

    CompareFixture below;
    const auto below_assembly =
        below.emit(ICmpPredicate::Eq, below.module.constant_int(below.i16, -129));
    // -129 is 0xFF7F as a 16-bit word, which the signed byte field cannot carry.
    CHECK(count_of(below_assembly, "CMP R2, #-129") == 0u);
    CHECK(below_assembly.find("    LD R3, #65407\n    CMP R2, R3") !=
          std::string::npos);
}

TEST_CASE("kr216 folds a wide constant compare word by word") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "wide", module.types().function_type(i16, {i32}), Linkage::External);
    auto* parameter = function->add_parameter(i32, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // The low word is 1 (R1) and the high word is 0 (R0).
    auto* compare =
        builder.create_icmp(ICmpPredicate::Eq, parameter,
                            module.constant_int(i32, 1), "cmp");
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);

    const auto assembly = emit_assembly(module);
    CHECK(count_of(assembly, "CMP R2, R1") == 1u);
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
    // The low word (1, R1) is compared before the high word (0, R0).
    CHECK(assembly.find("CMP R2, R1") < assembly.find("CMP R2, R0"));

    Module other(krc::target::TargetId::Kr216);
    const auto other_i32 = other.types().int_type(32);
    const auto other_i16 = other.types().int_type(16);
    auto* other_function = other.add_function(
        "wide_other", other.types().function_type(other_i16, {other_i32}),
        Linkage::External);
    auto* other_parameter = other_function->add_parameter(other_i32, "value");
    auto* other_entry = other_function->add_block("entry");
    IRBuilder other_builder(other.types());
    other_builder.set_insert_point(other_entry);
    auto* other_compare =
        other_builder.create_icmp(ICmpPredicate::Eq, other_parameter,
                                  other.constant_int(other_i32, 0x10000), "cmp");
    auto* other_widened =
        other_builder.create(Opcode::ZExt, other_i16, {other_compare}, "widened");
    other_builder.create_ret(other_widened);

    const auto other_assembly = emit_assembly(other);
    // 0x10000 is word 1 = 1 (R1) and word 0 = 0 (R0): the fold selects the
    // register per word, not per value, so R0 is compared first here.
    CHECK(count_of(other_assembly, "CMP R2, R1") == 1u);
    CHECK(count_of(other_assembly, "CMP R2, R0") == 1u);
    CHECK(count_of(other_assembly, "CMP R2, R3") == 0u);
    CHECK(other_assembly.find("CMP R2, R0") < other_assembly.find("CMP R2, R1"));
}

TEST_CASE("kr216 folds a wide constant's words into signed byte immediates") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "wide_negative", module.types().function_type(i16, {i32}), Linkage::External);
    auto* parameter = function->add_parameter(i32, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // -100 as i32 is low word 0xFF9C (-100 as a word) and high word 0xFFFF
    // (-1): both fit the byte field, so neither word loads a scratch register.
    auto* compare = builder.create_icmp(ICmpPredicate::Eq, parameter,
                                        module.constant_int(i32, -100), "cmp");
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);

    const auto assembly = emit_assembly(module);
    CHECK(count_of(assembly, "CMP R2, #-100\n") == 1u);
    CHECK(count_of(assembly, "CMP R2, #-1\n") == 1u);
    CHECK(count_of(assembly, "CMP R2, R3") == 0u);
}

TEST_CASE("kr216 loads a wide constant word the signed byte form cannot hold") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "wide_mixed", module.types().function_type(i16, {i32}), Linkage::External);
    auto* parameter = function->add_parameter(i32, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // 0x00000100: the low word 256 does not fit; the high word 0 is R0.
    auto* compare = builder.create_icmp(ICmpPredicate::Eq, parameter,
                                        module.constant_int(i32, 0x100), "cmp");
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);

    const auto assembly = emit_assembly(module);
    CHECK(assembly.find("    LD R3, #256\n    CMP R2, R3") != std::string::npos);
    CHECK(count_of(assembly, "CMP R2, R3") == 1u);
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
}

namespace {

std::string_view trim_view(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

std::vector<std::string> assembly_lines(const std::string& assembly) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (true) {
        const auto end = assembly.find('\n', start);
        if (end == std::string::npos) break;
        lines.push_back(assembly.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

// The index of the next line the kr216 text passes treat as an instruction: blank
// lines, comments and `.Ldbg.` line labels are skipped, and a real label ends the
// search at itself.
std::size_t next_instruction_line(const std::vector<std::string>& lines,
                                  std::size_t start) {
    std::size_t at = start;
    while (at < lines.size()) {
        const auto candidate = trim_view(lines[at]);
        if (candidate.empty() || candidate.front() == ';' ||
            (candidate.back() == ':' && candidate.rfind(".Ldbg.", 0) == 0)) {
            ++at;
            continue;
        }
        break;
    }
    return at;
}

// The number of `ST [SP+k], Rx` / `LD Rx, [SP+k]` pairs in `assembly`. This is the
// sequence the redundant-frame-load pass removes; `.Ldbg.` labels between the pair
// are looked through exactly as the pass looks through them, and a real label,
// call or instruction between the pair means the pair is not counted.
std::size_t frame_round_trips(const std::string& assembly) {
    const auto lines = assembly_lines(assembly);
    std::size_t pairs = 0;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto store = trim_view(lines[index]);
        const auto space = store.find_first_of(" \t");
        if (space == std::string_view::npos || store.substr(0, space) != "ST") {
            continue;
        }
        const auto comma = store.find(',');
        if (comma == std::string_view::npos) continue;
        const auto address = trim_view(store.substr(space, comma - space));
        if (address.rfind("[SP+", 0) != 0) continue;
        const auto value = trim_view(store.substr(comma + 1));
        const auto load = next_instruction_line(lines, index + 1);
        if (load >= lines.size()) continue;
        const auto load_text = trim_view(lines[load]);
        const auto load_space = load_text.find_first_of(" \t");
        if (load_space == std::string_view::npos ||
            load_text.substr(0, load_space) != "LD") {
            continue;
        }
        const auto load_comma = load_text.find(',');
        if (load_comma == std::string_view::npos) continue;
        if (trim_view(load_text.substr(load_space, load_comma - load_space)) !=
            value) {
            continue;
        }
        if (trim_view(load_text.substr(load_comma + 1)) != address) continue;
        ++pairs;
    }
    return pairs;
}

// The `[SP+k]` address of the first store the function body emits. The parameter
// prologue stores precede the `.entry:` label, so this is the first value store.
std::string first_body_store_address(const std::string& assembly) {
    const auto lines = assembly_lines(assembly);
    std::size_t at = 0;
    for (; at < lines.size(); ++at) {
        const auto text = trim_view(lines[at]);
        if (text.size() >= 6 && text.substr(text.size() - 6) == "entry:") break;
    }
    for (++at; at < lines.size(); ++at) {
        const auto text = trim_view(lines[at]);
        if (text.rfind("ST [", 0) != 0) continue;
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) return {};
        return std::string(trim_view(text.substr(3, comma - 3)));
    }
    return {};
}

// A chain of two adds: the first Add stores its result to its frame slot, and the
// second Add loads that word back into the same register as its first operand.
// With a debug location on every instruction, the emitted pair is separated by a
// `.Ldbg.` line, as it is in real lowered code.
void build_chained_adds(Module& module) {
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "chain", module.types().function_type(i16, {i16, i16, i16}),
        Linkage::External);
    auto* x = function->add_parameter(i16, "x");
    auto* y = function->add_parameter(i16, "y");
    auto* z = function->add_parameter(i16, "z");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.set_debug_location({"chain.c", 1, 1});
    auto* first = builder.create_add(x, y, "a");
    builder.set_debug_location({"chain.c", 2, 1});
    auto* second = builder.create_add(first, z, "b");
    builder.set_debug_location({"chain.c", 3, 1});
    builder.create_ret(second);
}

}  // namespace

TEST_CASE("kr216 removes the reload that repeats its adjacent frame store") {
    Module unoptimized_module(krc::target::TargetId::Kr216);
    build_chained_adds(unoptimized_module);
    const auto unoptimized = emit_assembly(unoptimized_module);
    // -O0 keeps the frame-per-value form: the second Add reloads the first Add's
    // frame word, and the return reloads the second Add's, even though each store
    // just left the value in R2.
    CHECK(frame_round_trips(unoptimized) == 2u);

    Module optimized_module(krc::target::TargetId::Kr216);
    build_chained_adds(optimized_module);
    const auto optimized =
        emit_assembly(optimized_module, krc::backend::OptimizationLevel::O2);
    CHECK(frame_round_trips(optimized) == 0u);
    // The reloads are the only thing removed: the parameter homes and both value
    // stores remain, so a later load through the frame still observes them.
    CHECK(count_of(optimized, "ST [SP+") == count_of(unoptimized, "ST [SP+"));
    CHECK(count_of(optimized, "ST [SP+") == 5u);
}

TEST_CASE("kr216 keeps the reload when an instruction writes the register first") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto pointer = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "interrupted", module.types().function_type(i16, {i16, i16, pointer}),
        Linkage::External);
    auto* x = function->add_parameter(i16, "x");
    auto* y = function->add_parameter(i16, "y");
    auto* address = function->add_parameter(pointer, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create_add(x, y, "sum");
    // The load into R2 sits between the store of `sum` and the reload of `sum`, so
    // the store no longer leaves the value in the register the reload needs.
    auto* fetched = builder.create_load(i16, address, false, 0, "fetched");
    auto* total = builder.create_add(sum, fetched, "total");
    builder.create_ret(total);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    const auto address_text = first_body_store_address(assembly);
    REQUIRE_FALSE(address_text.empty());
    // The first body store is `sum`; the reload that reads it back is still there.
    CHECK(assembly.find("LD R2, " + address_text) != std::string::npos);
}

TEST_CASE("kr216 forwards a frame value across a single-predecessor label") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "split", module.types().function_type(i16, {i16, i16}),
        Linkage::External);
    auto* x = function->add_parameter(i16, "x");
    auto* y = function->add_parameter(i16, "y");
    auto* entry = function->add_block("entry");
    auto* tail = function->add_block("tail");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create_add(x, y, "sum");
    builder.create_br(tail);
    builder.set_insert_point(tail);
    auto* doubled = builder.create_add(sum, sum, "doubled");
    builder.create_ret(doubled);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    const auto address_text = first_body_store_address(assembly);
    REQUIRE_FALSE(address_text.empty());
    CHECK(assembly.find(".Lsplit.tail:") != std::string::npos);
    // `entry` is the only predecessor of `tail`: the value stays in R2 across
    // the label, so the reload into R2 is gone. The second operand still needs
    // R3 loaded because `ADD R2, R3` clobbered the R3 copy of the sum.
    INFO(assembly);
    CHECK(assembly.find("LD R2, " + address_text) == std::string::npos);
    CHECK(assembly.find("LD R3, " + address_text) != std::string::npos);
}

TEST_CASE("kr216 materializes a boolean comparison that has a second reader") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "value");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("then");
    auto* when_false = function->add_block("else");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare =
        builder.create_icmp(ICmpPredicate::Ne, parameter,
                            module.constant_int(i16, 0), "cmp");
    builder.create_cond_br(compare, when_true, when_false);
    builder.set_insert_point(when_true);
    // A second reader keeps the comparison materialized in its frame slot, so the
    // branch cannot compare the operands itself.
    auto* widened = builder.create(Opcode::ZExt, i16, {compare}, "widened");
    builder.create_ret(widened);
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i16, 2));

    const auto assembly = emit_assembly(module);
    // The comparison still writes its 0/1 result (the diamond's two moves) and the
    // branch reloads and tests it: both compares name R0, nothing encodes an
    // immediate `#0` compare.
    CHECK(count_of(assembly, "CMP R2, R0") == 2u);
    CHECK(count_of(assembly, "MOV R2, R0") == 1u);
    CHECK(count_of(assembly, "MOV R2, R1") == 1u);
    CHECK(count_of(assembly, "CMP R2, #0") == 0u);
    // The CondBr still branches to the false successor on a zero test and jumps to
    // the true successor otherwise, so the polarity and both successors survive.
    CHECK(assembly.find("BEQ .Lcond.false.probe.") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.then") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.else") != std::string::npos);
}

TEST_CASE("kr216 compares a multiply's sign words against R0") {
    Module module(krc::target::TargetId::Kr216);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "scaled", module.types().function_type(i32, {i32, i32}),
        Linkage::External);
    auto* left = function->add_parameter(i32, "a");
    auto* right = function->add_parameter(i32, "b");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* product = builder.create_mul(left, right, "product");
    builder.create_ret(product);

    const auto assembly = emit_assembly(module);
    // The 32-bit multiply's sign correction tests both partial products against
    // zero; the compact register form replaces both immediate compares.
    CHECK(count_of(assembly, "CMP R5, R0") == 1u);
    CHECK(count_of(assembly, "CMP R4, R0") == 1u);
    CHECK(count_of(assembly, "CMP R5, #0") == 0u);
    CHECK(count_of(assembly, "CMP R4, #0") == 0u);
}

// --- Comparison fusion into a conditional branch ---------------------------
//
// A comparison whose only reader is a conditional branch is compared in the
// branch itself: the branch loads the operands and tests them with the same
// condition the materialized compare used, the inverse of the predicate names the
// false label so the true successor is still first, and the ICmp's 0/1 frame
// store, reload and true/false move diamond disappear. A comparison with another
// reader, and a wide comparison, keep the materialized boolean.

namespace {

// One parameter, one comparison against a constant, and a two-way branch into
// blocks that return distinct constants. `compared_bits` selects the compared
// width, `true_block_first` the block layout order, and `reverse` swaps the
// branch's successors, so a test can pin the true/false successor order
// independently of the layout.
struct FusionProbe {
    Module module{krc::target::TargetId::Kr216};
    TypePtr i16 = module.types().int_type(16);
    TypePtr compared = module.types().int_type(16);
    IRBuilder builder{module.types()};
    Function* function = nullptr;
    Value* parameter = nullptr;
    BasicBlock* entry = nullptr;
    BasicBlock* when_true = nullptr;
    BasicBlock* when_false = nullptr;

    explicit FusionProbe(unsigned compared_bits = 16,
                         bool true_block_first = true)
        : compared(module.types().int_type(compared_bits)) {
        function = module.add_function(
            "probe", module.types().function_type(i16, {compared}),
            Linkage::External);
        parameter = function->add_parameter(compared, "value");
        entry = function->add_block("entry");
        if (true_block_first) {
            when_true = function->add_block("then");
            when_false = function->add_block("else");
        } else {
            when_false = function->add_block("else");
            when_true = function->add_block("then");
        }
    }

    Value* constant(std::int64_t value) {
        return module.constant_int(compared, value);
    }

    std::string emit(ICmpPredicate predicate, Value* right,
                     bool reverse = false,
                     krc::backend::OptimizationLevel level =
                         krc::backend::OptimizationLevel::O0) {
        builder.set_insert_point(entry);
        auto* compare = builder.create_icmp(predicate, parameter, right, "cmp");
        builder.create_cond_br(compare,
                               reverse ? when_false : when_true,
                               reverse ? when_true : when_false);
        builder.set_insert_point(when_true);
        builder.create_ret(module.constant_int(i16, 7));
        builder.set_insert_point(when_false);
        builder.create_ret(module.constant_int(i16, 9));
        return emit_assembly(module, level);
    }
};

}  // namespace

TEST_CASE("kr216 fuses a single-reader comparison into the conditional branch") {
    FusionProbe probe;
    const auto assembly = probe.emit(ICmpPredicate::Ne, probe.constant(0));
    // The ICmp materialization is gone: no compare diamond labels, no frame store
    // of a boolean (the parameter home is the only store), and no 0/1 move.
    CHECK(assembly.find(".Lcmp.") == std::string::npos);
    CHECK(count_of(assembly, "ST [") == 1u);
    CHECK(count_of(assembly, "MOV R2, R0") == 0u);
    CHECK(count_of(assembly, "MOV R2, R1") == 0u);
    // The branch compares the parameter itself against the zero register...
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
    // ...and Ne is false when equal: the inverse BEQ names the false label while
    // the true successor is still the first jump.
    CHECK(assembly.find("BEQ .Lcond.false.probe.") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.then") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.else") != std::string::npos);
}

TEST_CASE("kr216 keeps the conditional branch successor order when fusing") {
    FusionProbe direct;
    const auto direct_assembly = direct.emit(ICmpPredicate::Eq, direct.constant(0));
    // The true successor is the first successor, so its jump is emitted first.
    const auto direct_true = direct_assembly.find("BRA .Lprobe.then");
    const auto direct_false = direct_assembly.find("BRA .Lprobe.else");
    REQUIRE(direct_true != std::string::npos);
    REQUIRE(direct_false != std::string::npos);
    CHECK(direct_true < direct_false);
    // Eq is false when unequal: BNE names the false label.
    CHECK(direct_assembly.find("BNE .Lcond.false.probe.") != std::string::npos);

    FusionProbe reversed;
    const auto reversed_assembly =
        reversed.emit(ICmpPredicate::Eq, reversed.constant(0), true);
    // Swapping the successors swaps the two jumps and nothing else: the block that
    // was the false successor is now the first jump.
    const auto reversed_else = reversed_assembly.find("BRA .Lprobe.else");
    const auto reversed_then = reversed_assembly.find("BRA .Lprobe.then");
    REQUIRE(reversed_else != std::string::npos);
    REQUIRE(reversed_then != std::string::npos);
    CHECK(reversed_else < reversed_then);
    CHECK(reversed_assembly.find("BNE .Lcond.false.probe.") != std::string::npos);
}

TEST_CASE("kr216 fuses signed and unsigned predicates against their own condition") {
    struct FusionCase {
        ICmpPredicate predicate;
        std::string_view expected;
        std::string_view opposite;
    };
    const FusionCase cases[] = {
        {ICmpPredicate::Slt, "BGE .Lcond.false.probe.", "BCS .Lcond.false.probe."},
        {ICmpPredicate::Sge, "BLT .Lcond.false.probe.", "BCC .Lcond.false.probe."},
        {ICmpPredicate::Ult, "BCS .Lcond.false.probe.", "BGE .Lcond.false.probe."},
        {ICmpPredicate::Ule, "BHI .Lcond.false.probe.", "BLE .Lcond.false.probe."},
    };
    for (const auto& test : cases) {
        FusionProbe probe;
        const auto assembly = probe.emit(test.predicate, probe.constant(0));
        // Signed predicates keep the signed conditions and unsigned ones the
        // borrow/carry conditions; the inverse condition is what names the false
        // label.
        CHECK(assembly.find(test.expected) != std::string::npos);
        CHECK(assembly.find(test.opposite) == std::string::npos);
        CHECK(assembly.find(".Lcmp.") == std::string::npos);
    }
}

TEST_CASE("kr216 keeps a wide comparison materialized in the conditional branch") {
    FusionProbe probe{32};
    const auto assembly = probe.emit(ICmpPredicate::Eq, probe.constant(0x10000));
    // A wide comparison is not fused: its multi-word ordering would have to move
    // into the branch, so it keeps the materialized boolean and the branch reloads
    // and tests that boolean against zero.
    CHECK(assembly.find(".Lcmp.branch.probe.") != std::string::npos);
    CHECK(assembly.find(".Lcmp.done.probe.") != std::string::npos);
    CHECK(count_of(assembly, "MOV R2, R0") == 1u);
    CHECK(count_of(assembly, "MOV R2, R1") == 1u);
    // The word order is unchanged: the low word is 0 and is compared against R0
    // before the high word, which is 1 and names R1.
    const auto low = assembly.find("CMP R2, R0");
    const auto high = assembly.find("CMP R2, R1");
    REQUIRE(low != std::string::npos);
    REQUIRE(high != std::string::npos);
    CHECK(low < high);
}

TEST_CASE("kr216 fuses a comparison defined in another block into the branch") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "probe", module.types().function_type(i16, {i16, i16}), Linkage::External);
    auto* left = function->add_parameter(i16, "a");
    auto* right = function->add_parameter(i16, "b");
    auto* entry = function->add_block("entry");
    auto* decide = function->add_block("decide");
    auto* when_true = function->add_block("then");
    auto* when_false = function->add_block("else");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare = builder.create_icmp(ICmpPredicate::Slt, left, right, "cmp");
    builder.create_br(decide);
    builder.set_insert_point(decide);
    builder.create_cond_br(compare, when_true, when_false);
    builder.set_insert_point(when_true);
    builder.create_ret(module.constant_int(i16, 7));
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i16, 9));

    const auto assembly = emit_assembly(module);
    // The comparison is emitted where its only reader is, not where the ICmp
    // stood: the entry block only jumps to `decide` and no boolean is materialized.
    CHECK(assembly.find(".Lcmp.") == std::string::npos);
    CHECK(count_of(assembly, "MOV R2, R0") == 0u);
    CHECK(count_of(assembly, "MOV R2, R1") == 0u);
    // Slt is false when a >= b: BGE names the false label.
    CHECK(assembly.find("BGE .Lcond.false.probe.") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.then") != std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.else") != std::string::npos);
}

TEST_CASE("kr216 keeps the fused comparison through the -O2 text passes") {
    FusionProbe probe;
    const auto assembly = probe.emit(
        ICmpPredicate::Ne, probe.constant(0), false,
        krc::backend::OptimizationLevel::O2);
    // The peephole passes run over the fused text and must not reintroduce the
    // boolean: still one compare, no materialized compare labels and no 0/1 move.
    CHECK(assembly.find(".Lcmp.") == std::string::npos);
    CHECK(count_of(assembly, "CMP R2, R0") == 1u);
    CHECK(count_of(assembly, "MOV R2, R0") == 0u);
    CHECK(count_of(assembly, "MOV R2, R1") == 0u);
    // Ne is false when equal, so the folded branch names the false successor and
    // the true block follows it; the synthetic false label and both
    // unconditional jumps are gone.
    CHECK(assembly.find("CMP R2, R0\n    BEQ .Lprobe.else\n.Lprobe.then:") !=
          std::string::npos);
    CHECK(assembly.find(".Lcond.false.") == std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.") == std::string::npos);
}

TEST_CASE("kr216 folds a fused branch over its dead false label in one pass") {
    for (const auto level : {krc::backend::OptimizationLevel::O1,
                             krc::backend::OptimizationLevel::O2}) {
        FusionProbe probe;
        const auto assembly =
            probe.emit(ICmpPredicate::Slt, probe.constant(0), false, level);
        // The emitter's first fold leaves the synthetic false label between the
        // conditional and the jump over the false block. Once the label's only
        // reader is rewritten it is dead, and the residual
        // `Bcc body; BRA else; body:` folds to one branch (`BGE .Lprobe.else`
        // here: Slt is false when the compared value is not below zero).
        CHECK(count_of(assembly, "CMP R2, R0") == 1u);
        CHECK(assembly.find("BGE .Lprobe.else\n.Lprobe.then:") !=
              std::string::npos);
        CHECK(assembly.find(".Lcond.false.") == std::string::npos);
        CHECK(assembly.find("BRA .Lprobe.") == std::string::npos);
        CHECK(assembly.find(".Lprobe.then:") != std::string::npos);
        CHECK(assembly.find(".Lprobe.else:") != std::string::npos);
    }
    // False-first layout: the false block follows the conditional, so the first
    // fold plus the redundant-jump removal yields one branch to the true block,
    // and the dead synthetic label is still removed.
    FusionProbe false_first{16, false};
    const auto false_first_assembly = false_first.emit(
        ICmpPredicate::Eq, false_first.constant(0), false,
        krc::backend::OptimizationLevel::O2);
    CHECK(false_first_assembly.find(".Lcond.false.") == std::string::npos);
    CHECK(false_first_assembly.find("BEQ .Lprobe.then\n.Lprobe.else:") !=
          std::string::npos);
    CHECK(false_first_assembly.find("BRA .Lprobe.") == std::string::npos);
}

TEST_CASE("kr216 folds a materialized-boolean diamond over its dead false label") {
    FusionProbe probe{32};
    const auto assembly = probe.emit(
        ICmpPredicate::Eq, probe.constant(0x10000), false,
        krc::backend::OptimizationLevel::O2);
    // A wide comparison keeps its materialized boolean, so the branch tests the
    // boolean against zero instead of comparing the operands itself; the same
    // diamond fold applies to that path.
    CHECK(assembly.find(".Lcmp.") != std::string::npos);
    CHECK(assembly.find(".Lcond.false.") == std::string::npos);
    CHECK(assembly.find("BRA .Lprobe.") == std::string::npos);
    CHECK(assembly.find("BEQ .Lprobe.else\n.Lprobe.then:") !=
          std::string::npos);
}

// --- Unconditional branches -------------------------------------------------
//
// The emitter spells a branch to a label `BRA`, the two-byte rel9 form: the
// assembler relaxes a site whose target is out of range to an absolute JMP (see
// test_kr216_encoder.cpp), so the backend never has to know the distance.

TEST_CASE("kr216 emits an unconditional label branch as BRA") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "jump", module.types().function_type(i16, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    auto* target = function->add_block("target");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_br(target);
    builder.set_insert_point(target);
    builder.create_ret(module.constant_int(i16, 3));

    const auto assembly = emit_assembly(module);
    CHECK(assembly.find("    BRA .Ljump.target") != std::string::npos);
    // No absolute spelling reaches the text for a local target.
    CHECK(assembly.find("JMP ") == std::string::npos);
}

TEST_CASE("kr216 keeps an unfolded branch compact through the -O2 text passes") {
    // Block order is entry, gap, then, else, so neither successor of the
    // conditional is printed next. The first fold removes the jump over the
    // false label and leaves `BNE .Llayout.then; BRA .Llayout.else`; the second
    // fold cannot fire because `.Lgap` sits between the jump and `.Lthen`. The
    // remaining jumps must stay the compact BRA spelling, not an absolute JMP.
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "layout", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "value");
    auto* entry = function->add_block("entry");
    auto* gap = function->add_block("gap");
    auto* when_true = function->add_block("then");
    auto* when_false = function->add_block("else");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare = builder.create_icmp(ICmpPredicate::Ne, parameter,
                                        module.constant_int(i16, 0), "cmp");
    builder.create_cond_br(compare, when_true, when_false);
    builder.set_insert_point(gap);
    builder.create_ret(module.constant_int(i16, 5));
    builder.set_insert_point(when_true);
    builder.create_br(gap);
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i16, 9));

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    CHECK(assembly.find("CMP R2, R0\n    BNE .Llayout.then\n"
                        "    BRA .Llayout.else") != std::string::npos);
    CHECK(assembly.find(".Lcond.false.") == std::string::npos);
    CHECK(count_of(assembly, "JMP ") == 0u);
}

TEST_CASE("kr216 relaxes the folded branch when its false block is out of range") {
    // Folding can turn a conditional that reached a nearby synthetic label into
    // one that reaches the false block across the true block. The assembler must
    // widen that site rather than truncate the disp9 field; the folded branch
    // names the false successor directly and still assembles.
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "far", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "value");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("then");
    auto* when_false = function->add_block("else");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* compare = builder.create_icmp(ICmpPredicate::Eq, parameter,
                                        module.constant_int(i16, 0), "cmp");
    builder.create_cond_br(compare, when_true, when_false);
    builder.set_insert_point(when_true);
    Value* shifted = parameter;
    for (int step = 0; step < 200; ++step) {
        shifted =
            builder.create_add(shifted, module.constant_int(i16, 1),
                               "step" + std::to_string(step));
    }
    builder.create_ret(shifted);
    builder.set_insert_point(when_false);
    builder.create_ret(module.constant_int(i16, 9));

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    // Eq is false when unequal: the one folded branch names the false block,
    // which now follows the long true block.
    CHECK(assembly.find("BNE .Lfar.else") != std::string::npos);
    CHECK(assembly.find(".Lcond.false.") == std::string::npos);
    krc::asmkr216::AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
    // Out of disp9 range, the encoder emits the inverted branch over an absolute
    // JMP (`0xA0 | ((condition ^ 1) << 1), disp 3, 0xCF`). A truncated two-byte
    // branch would produce no such site. The function's code lives in its
    // `.text.far` section, so its bytes are a text data section, not `bytes`.
    const auto has_relaxed_site = [](const std::vector<std::uint8_t>& bytes) {
        for (std::size_t at = 0; at + 2 < bytes.size(); ++at) {
            if (bytes[at] == 0xA0 && bytes[at + 1] == 3 &&
                bytes[at + 2] == 0xCF) {
                return true;
            }
        }
        return false;
    };
    bool relaxed = has_relaxed_site(program.bytes);
    for (const auto& section : program.data_sections) {
        if (section.type == 1) {
            relaxed = relaxed || has_relaxed_site(section.bytes);
        }
    }
    CHECK(relaxed);
}

// --- Register-indirect frame-address folding ---------------------------------
//
// A local's address is materialised into a scratch register and consumed by one
// memory access. `fold_frame_addresses` respells the access as a direct frame
// operand, which is both smaller and the spelling the debugger's frame-variable
// resolver recognises, and deletes the setup when its registers and flags are
// dead. The negative cases pin the refusals: a live address register, a live
// scratch register, a live flag consumer, an intervening label or stack change,
// and a store that names its own address register.

namespace {

std::string fold_frame_addresses_text(std::string_view assembly) {
    return krc::backend::fold_frame_addresses(assembly);
}

}  // namespace

TEST_CASE("kr216 folds a short frame address into a direct SP operand") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    MOV R3, SP\n"
        "    ADD R3, #94\n"
        "    ST [R3], R2\n"
        "    RET\n");
    CHECK(folded.find("    ST [SP+94], R2\n") != std::string::npos);
    CHECK(folded.find("MOV R3, SP") == std::string::npos);
    CHECK(folded.find("ADD R3, #94") == std::string::npos);
}

TEST_CASE("kr216 folds a zero-offset frame address with the displacement spelling") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    MOV R3, SP\n"
        "    LD R2, [R3]\n"
        "    RET\n");
    // `[SP]` would be the compact two-byte indirect form, which the debugger
    // cannot resolve to a frame slot; the fold keeps the displacement spelling.
    CHECK(folded.find("    LD R2, [SP+0]\n") != std::string::npos);
    CHECK(folded.find("MOV R3, SP") == std::string::npos);
    CHECK(folded.find("[SP]") == std::string::npos);
}

TEST_CASE("kr216 folds a long frame address to one LEA") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    MOV R7, SP\n"
        "    LD R6, #200\n"
        "    ADD R7, R6\n"
        "    LD R2, [R7]\n"
        "    RET\n");
    // A load's displacement is a signed byte, so 200 cannot be a direct
    // operand; the three-instruction form becomes one four-byte LEA.
    CHECK(folded.find("    LEA R7, [SP+200]\n") != std::string::npos);
    CHECK(folded.find("    LD R2, [R7]\n") != std::string::npos);
    CHECK(folded.find("LD R6, #200") == std::string::npos);
    CHECK(folded.find("MOV R7, SP") == std::string::npos);
    CHECK(folded.find("ADD R7, R6") == std::string::npos);
}

TEST_CASE("kr216 folds the store-side long frame address to one LEA") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    LD R7, #160\n"
        "    ADD R7, SP\n"
        "    ST [R7], R2\n"
        "    RET\n");
    CHECK(folded.find("    LEA R7, [SP+160]\n") != std::string::npos);
    CHECK(folded.find("    ST [R7], R2\n") != std::string::npos);
    CHECK(folded.find("LD R7, #160") == std::string::npos);
    CHECK(folded.find("ADD R7, SP") == std::string::npos);
}

TEST_CASE("kr216 folds an LEA and its accesses into direct frame operands") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    LEA R6, [SP+8]\n"
        "    LD R2, [R6+0]\n"
        "    ST [SP+20], R2\n"
        "    LD R2, [R6+2]\n"
        "    ST [SP+22], R2\n"
        "    RET\n");
    // Both accesses through the address register are folded, and the LEA goes
    // once the register is dead after the last one.
    CHECK(folded.find("    LD R2, [SP+8]\n") != std::string::npos);
    CHECK(folded.find("    LD R2, [SP+10]\n") != std::string::npos);
    CHECK(folded.find("LEA R6") == std::string::npos);
    CHECK(folded.find("[R6+") == std::string::npos);
}

TEST_CASE("kr216 folds a frame address based on FP") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    MOV R7, FP\n"
        "    ADD R7, #4\n"
        "    FLD F2, [R7]\n"
        "    RET\n");
    CHECK(folded.find("    FLD F2, [FP+4]\n") != std::string::npos);
    CHECK(folded.find("MOV R7, FP") == std::string::npos);
    CHECK(folded.find("ADD R7, #4") == std::string::npos);
}

TEST_CASE("kr216 combines a chained frame displacement into one LEA") {
    const auto folded = fold_frame_addresses_text(
        ".text.probe\n"
        "probe:\n"
        "    LEA R2, [SP+86]\n"
        "    ADD R2, #2\n"
        "    ST [SP+8], R2\n"
        "    RET\n");
    CHECK(folded.find("    LEA R2, [SP+88]\n") != std::string::npos);
    CHECK(folded.find("ADD R2, #2") == std::string::npos);
}

TEST_CASE("kr216 keeps a frame address whose register is read again") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    LEA R3, [SP+20]\n"
        "    ST [R3], R2\n"
        "    ADD R3, #4\n"
        "    RET\n";
    // R3 is read-modify-written after the access, so its value is still live.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 keeps a frame address separated from its access by a label") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    LEA R3, [SP+20]\n"
        ".Lbranch:\n"
        "    ST [R3], R2\n"
        "    RET\n";
    // Another path can enter at the label, so the setup cannot be moved away.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 keeps a frame address whose access changes the stack pointer") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    LEA R3, [SP+20]\n"
        "    ADD SP, #4\n"
        "    ST [R3], R2\n"
        "    RET\n";
    // The direct operand would name a different SP than the computed address.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 keeps a store that names its own address register") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    LEA R2, [SP+8]\n"
        "    ST [R2], R2\n"
        "    RET\n";
    // The store's value is the computed address; a direct operand would store
    // whatever R2 held before the setup instead.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 keeps a frame address whose flags are still live") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    MOV R3, SP\n"
        "    ADD R3, #8\n"
        "    ST [R3], R2\n"
        "    BNE .Lother\n"
        ".Lother:\n"
        "    RET\n";
    // The branch reads the flags the setup's ADD sets before anything rewrites
    // them, so deleting the ADD would change which path is taken.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 keeps the long scratch load when the scratch register is live") {
    const auto input =
        ".text.probe\n"
        "probe:\n"
        "    MOV R2, SP\n"
        "    LD R7, #200\n"
        "    ADD R2, R7\n"
        "    ST [SP+4], R2\n"
        "    ADD R7, #2\n"
        "    RET\n";
    // R7 still holds the displacement after the setup, so the LD cannot go.
    CHECK(fold_frame_addresses_text(input) == input);
}

TEST_CASE("kr216 folds a local alloca's access through the -O2 text passes") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "local", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "value.addr");
    builder.create_store(parameter, home);
    auto* load = builder.create_load(i16, home, false, 0, "reload");
    builder.create_ret(load);
    const auto assembly = emit_assembly(module, krc::backend::OptimizationLevel::O2);
    // The alloca address no longer lives in a scratch register between
    // instructions: the store names the frame slot directly. The parameter
    // value also stays in R2 from the prologue through that store and the
    // alloca read, so no frame load is needed at all.
    CHECK(assembly.find("MOV R3, SP") == std::string::npos);
    CHECK(assembly.find("MOV R2, SP") == std::string::npos);
    CHECK(assembly.find("[R3]") == std::string::npos);
    CHECK(assembly.find("    ST [SP+4], R2\n") != std::string::npos);
    CHECK(assembly.find("    LD R2, [SP+0]\n") == std::string::npos);
    CHECK(assembly.find("    LD R2, [SP+4]\n") == std::string::npos);
}

TEST_CASE("kr216 leaves the -O0 frame address in a register") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    auto* function = module.add_function(
        "local", module.types().function_type(i16, {i16}), Linkage::External);
    auto* parameter = function->add_parameter(i16, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(i16, 0, "value.addr");
    builder.create_store(parameter, home);
    auto* load = builder.create_load(i16, home, false, 0, "reload");
    builder.create_ret(load);
    // The fold is an optimiser pass: -O0 keeps the straightforward lowering, so
    // the debugger fixtures' images stay byte-identical.
    const auto assembly = emit_assembly(module);
    CHECK(assembly.find("    MOV R3, SP\n") != std::string::npos);
    CHECK(assembly.find("    LD R2, [R3]\n") != std::string::npos);
}

TEST_CASE("kr216 names R0 and R1 directly for constant ALU and store operands") {
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto u16 = module.types().int_type(16, false);
    const auto ptr = module.types().pointer_type(i16);
    IRBuilder builder(module.types());

    auto* bump = module.add_function(
        "bump", module.types().function_type(u16, {u16}), Linkage::External);
    auto* bump_value = bump->add_parameter(u16, "value");
    auto* bump_entry = bump->add_block("entry");
    builder.set_insert_point(bump_entry);
    builder.create_ret(
        builder.create_add(bump_value, module.constant_int(u16, 1), "sum"));

    auto* clear = module.add_function(
        "clear", module.types().function_type(u16, {u16}), Linkage::External);
    auto* clear_value = clear->add_parameter(u16, "value");
    auto* clear_entry = clear->add_block("entry");
    builder.set_insert_point(clear_entry);
    builder.create_ret(
        builder.create_and(clear_value, module.constant_int(u16, 0), "masked"));

    auto* store_one = module.add_function(
        "store_one", module.types().function_type(i16, {ptr}), Linkage::External);
    auto* one_pointer = store_one->add_parameter(ptr, "pointer");
    auto* one_entry = store_one->add_block("entry");
    builder.set_insert_point(one_entry);
    builder.create_store(module.constant_int(i16, 1), one_pointer);
    builder.create_ret(module.constant_int(i16, 0));

    auto* store_zero = module.add_function(
        "store_zero", module.types().function_type(i16, {ptr}),
        Linkage::External);
    auto* zero_pointer = store_zero->add_parameter(ptr, "pointer");
    auto* zero_entry = store_zero->add_block("entry");
    builder.set_insert_point(zero_entry);
    builder.create_store(module.constant_int(i16, 0), zero_pointer);
    builder.create_ret(module.constant_int(i16, 0));

    const auto assembly = emit_assembly(module);
    // The ALU source is the architectural constant register, not a copied R3.
    CHECK(assembly.find("    ADD R2, R1\n") != std::string::npos);
    CHECK(assembly.find("    AND R2, R0\n") != std::string::npos);
    // The store value reaches the memory operand as R1/R0 directly.
    CHECK(assembly.find("    ST [R3], R1\n") != std::string::npos);
    CHECK(assembly.find("    ST [R3], R0\n") != std::string::npos);
    // No constant was materialised into a scratch register first.
    CHECK(count_of(assembly, "MOV R3, R0") == 0u);
    CHECK(count_of(assembly, "MOV R3, R1") == 0u);
    CHECK(count_of(assembly, "LD R3, #0") == 0u);
    CHECK(count_of(assembly, "LD R3, #1") == 0u);
}

TEST_CASE("kr216 elides a same-width integer bitcast and keeps its operand live") {
    // The cast version is the plain computation with `%a` read through a
    // same-width signedness cast later. Eliding the cast must leave both the
    // frame and the code identical to the plain form: the cast owns no slot, and
    // `%a`'s live range reaches the consumer, not the cast site.
    const auto build = [](bool with_cast) {
        Module module(krc::target::TargetId::Kr216);
        const auto i16 = module.types().int_type(16);
        const auto u16 = module.types().int_type(16, false);
        auto* function = module.add_function(
            "f",
            module.types().function_type(with_cast ? u16 : i16, {i16, i16}),
            Linkage::External);
        auto* x = function->add_parameter(i16, "x");
        auto* y = function->add_parameter(i16, "y");
        auto* entry = function->add_block("entry");
        IRBuilder builder(module.types());
        builder.set_insert_point(entry);
        auto* a = builder.create_add(x, y, "a");
        Value* later = a;
        if (with_cast) {
            later = builder.create(Opcode::BitCast, u16, {a}, "retype");
        }
        auto* p = builder.create_add(x, module.constant_int(i16, 1), "p");
        auto* q = builder.create_add(y, module.constant_int(i16, 1), "q");
        auto* r = builder.create_add(p, q, "r");
        auto* sum = builder.create_add(later, r, "sum");
        builder.create_ret(sum);
        return emit_with_frame(module, *function);
    };
    const auto plain = build(false);
    const auto cast = build(true);
    CHECK(plain.frame == cast.frame);
    CHECK(plain.assembly == cast.assembly);
}

TEST_CASE("kr216 elides pointer casts and zero-offset GEPs around a constructed object") {
    // Mirrors `TreeNode* created = new TreeNode; created->data = data;
    // created->left = 0; created->right = 0; created->height = 1; return created;`:
    // a call result cast to the record pointer, stored to the recorded `created`
    // home, then four byte-GEP stores. The call-result home and the `created`
    // debug home are one word; no cast or GEP owns a home; the folded stores
    // reuse R2 (the call result) as their base instead of reloading it.
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto node_pointer = module.types().pointer_type(i16);
    auto* alloc = module.add_function(
        "alloc", module.types().function_type(byte_pointer, {i16}),
        Linkage::External);
    alloc->declaration = true;
    auto* function = module.add_function(
        "make", module.types().function_type(node_pointer, {byte_pointer}),
        Linkage::External);
    auto* data = function->add_parameter(byte_pointer, "data");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* created = builder.create_alloca(node_pointer, 0, "created.addr");
    auto* raw = builder.create_call(alloc, {module.constant_int(i16, 8)},
                                    byte_pointer, "raw");
    auto* node = builder.create(Opcode::BitCast, node_pointer, {raw}, "node");
    builder.create_store(node, created);
    auto* bytes = builder.create(Opcode::BitCast, byte_pointer, {node}, "bytes");
    auto* member0 = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 0)}, false, "member0");
    builder.create_store(data, member0);
    auto* member2 = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 2)}, false, "member2");
    builder.create_store(module.constant_int(i16, 0), member2);
    auto* member4 = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 4)}, false, "member4");
    builder.create_store(module.constant_int(i16, 0), member4);
    auto* member6 = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 6)}, false, "member6");
    builder.create_store(module.constant_int(i16, 1), member6);
    builder.create_ret(node);

    const krc::backend::Kr216Backend backend(
        module, kr216(), krc::backend::OptimizationLevel::O2);
    std::string error;
    const auto assembly = backend.emit(error);
    REQUIRE_MESSAGE(assembly, error);
    // One parameter word (data) and one call-result/created word.
    CHECK(backend.frame_bytes(*function) == 4u);
    CHECK(assembly->find("ENTER #4, #0") != std::string::npos);
    // The call result is stored once, reused as the folded-store base in R3,
    // and the parameter load goes to R2 after the move.
    CHECK(assembly->find("    CALL alloc\n"
                         "    ST [SP+2], R2\n"
                         "    MOV R3, R2\n"
                         "    LD R2, [SP+0]\n"
                         "    ST [R3], R2\n") != std::string::npos);
    CHECK(assembly->find("    ST [R3+2], R0\n") != std::string::npos);
    CHECK(assembly->find("    ST [R3+4], R0\n") != std::string::npos);
    CHECK(assembly->find("    ST [R3+6], R1\n") != std::string::npos);
    CHECK(assembly->find("    LD R3, [SP+2]") == std::string::npos);
    // The named variable keeps one debug home on the call-result word.
    const auto debug = backend.debug_info();
    CHECK(debug.find("V make created 2 ptr<i16> 2") != std::string::npos);
    CHECK(count_of(debug, "V make created ") == 1u);
}

TEST_CASE("kr216 folds a constant-offset byte GEP into a load") {
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "read", module.types().function_type(word_pointer, {word_pointer}),
        Linkage::External);
    auto* pointer = function->add_parameter(word_pointer, "pointer");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* bytes = builder.create(Opcode::BitCast, byte_pointer, {pointer}, "bytes");
    auto* slot = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 2)}, false, "slot");
    auto* value = builder.create_load(word_pointer, slot, false, 0, "value");
    builder.create_ret(value);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    // The base pointer stays in R3 and the GEP is the displacement `+2`; the
    // cast and GEP own no frame words and no ADD materialises the address.
    CHECK(assembly.find("    LD R3, [SP+0]\n") != std::string::npos);
    CHECK(assembly.find("    LD R2, [R3+2]\n") != std::string::npos);
    CHECK(assembly.find("ADD R2, #2") == std::string::npos);
}

TEST_CASE("kr216 folds a zero-offset byte GEP into a load") {
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "first", module.types().function_type(word_pointer, {word_pointer}),
        Linkage::External);
    auto* pointer = function->add_parameter(word_pointer, "pointer");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* bytes = builder.create(Opcode::BitCast, byte_pointer, {pointer}, "bytes");
    auto* slot = builder.create_gep(
        i8, bytes, {module.constant_int(i16, 0)}, false, "slot");
    auto* value = builder.create_load(word_pointer, slot, false, 0, "value");
    builder.create_ret(value);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    CHECK(assembly.find("    LD R3, [SP+0]\n") != std::string::npos);
    CHECK(assembly.find("    LD R2, [R3]\n") != std::string::npos);
    CHECK(assembly.find("ADD R2, #0") == std::string::npos);
}

TEST_CASE("kr216 keeps a negative-offset byte GEP materialized") {
    // The assembler's `[Rb+d8]` spelling for LD/LDB is non-negative, so a
    // negative GEP offset must not become `[R3-2]`; the address is computed and
    // loaded through the pointer instead.
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "before", module.types().function_type(word_pointer, {word_pointer}),
        Linkage::External);
    auto* pointer = function->add_parameter(word_pointer, "pointer");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* bytes = builder.create(Opcode::BitCast, byte_pointer, {pointer}, "bytes");
    auto* slot = builder.create_gep(
        i8, bytes, {module.constant_int(i16, -2)}, false, "slot");
    auto* value = builder.create_load(word_pointer, slot, false, 0, "value");
    builder.create_ret(value);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    CHECK(assembly.find("[R3-2]") == std::string::npos);

    krc::asmkr216::AssembledProgram program;
    std::string error;
    REQUIRE_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
}

namespace {

std::string block_text(const std::string& assembly, std::string_view from,
                       std::string_view to) {
    const auto begin = assembly.find(from);
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = assembly.find(to, begin + from.size());
    if (end == std::string::npos) {
        return {};
    }
    return assembly.substr(begin, end - begin);
}

}  // namespace

TEST_CASE("kr216 forwards join values across a diamond and fixes one differing register") {
    // The shape of `KRList::push_back`'s join: `node` is in R2 on both paths,
    // while R3 is `tail_` on the taken path and `this` on the fallthrough. The
    // join's R3 load is moved onto the one predecessor that lacks `this`, so the
    // join and the later `count_` update stop reloading R3 and R2.
    Module module(krc::target::TargetId::Kr216);
    const auto void_type = module.types().void_type();
    const auto i16 = module.types().int_type(16);
    const auto i8 = module.types().int_type(8);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* alloc = module.add_function(
        "alloc", module.types().function_type(word_pointer, {i16}),
        Linkage::External);
    alloc->declaration = true;
    auto* function = module.add_function(
        "join", module.types().function_type(void_type, {word_pointer}),
        Linkage::External);
    auto* this_pointer = function->add_parameter(word_pointer, "this");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("if.then");
    auto* when_false = function->add_block("if.else");
    auto* join = function->add_block("if.end");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* node = builder.create_call(
        alloc, {module.constant_int(i16, 6)}, word_pointer, "node");
    auto* this_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {this_pointer}, "this.byte");
    auto* root = builder.create_load(word_pointer, this_pointer, false, 0, "root");
    auto* compare = builder.create_icmp(
        ICmpPredicate::Eq, root, module.constant_null(word_pointer), "cmp");
    builder.create_cond_br(compare, when_true, when_false);

    builder.set_insert_point(when_true);
    auto* tail_slot = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 4)}, false, "tail.slot");
    auto* tail = builder.create_load(word_pointer, tail_slot, false, 0, "tail");
    auto* tail_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {tail}, "tail.byte");
    auto* tail_next = builder.create_gep(
        i8, tail_bytes, {module.constant_int(i16, 2)}, false, "tail.next");
    builder.create_store(node, tail_next);
    builder.create_br(join);

    builder.set_insert_point(when_false);
    auto* head_slot = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 2)}, false, "head.slot");
    builder.create_store(node, head_slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* tail_store = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 4)}, false, "tail.store");
    builder.create_store(node, tail_store);
    auto* count_slot = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 6)}, false, "count.slot");
    auto* count = builder.create_load(i16, count_slot, false, 0, "count");
    auto* next = builder.create_add(
        count, module.constant_int(i16, 1), "next");
    auto* count_out = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 6)}, false, "count.out");
    builder.create_store(next, count_out);
    builder.create_ret();

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    const auto then_block =
        block_text(assembly, ".Ljoin.if.then:", ".Ljoin.if.else:");
    CHECK(then_block.find("    LD R3, [SP+0]\n    BRA .Ljoin.if.end\n") !=
          std::string::npos);
    const auto else_block =
        block_text(assembly, ".Ljoin.if.else:", ".Ljoin.if.end:");
    CHECK(else_block.find("    LD R3, [SP+0]\n") == std::string::npos);

    const auto join_at = assembly.find(".Ljoin.if.end:");
    REQUIRE(join_at != std::string::npos);
    const auto join_store =
        assembly.find("    ST [R3+4], R2\n", join_at);
    REQUIRE(join_store != std::string::npos);
    const auto join_prefix =
        assembly.substr(join_at, join_store - join_at);
    CHECK(join_prefix.find("    LD ") == std::string::npos);
    const auto tail_region = assembly.substr(join_store);
    const auto leave_at = tail_region.find("    LEAVE #0\n");
    REQUIRE(leave_at != std::string::npos);
    const auto tail_before_leave = tail_region.substr(0, leave_at);
    CHECK(tail_before_leave.find("    LD R3, [SP+0]\n") == std::string::npos);
    CHECK(tail_before_leave.find("    LD R2, [SP+") == std::string::npos);
}

TEST_CASE("kr216 keeps a join load when neither predecessor holds the value") {
    // Both paths clobber R3 with a heap pointer and both leave `node` in R2.
    // The join's R2 load goes; its R3 load must stay because no predecessor
    // establishes R3 on the edge and there is no single missing predecessor to
    // fix. This is the do-not-delete-without-proof guard.
    Module module(krc::target::TargetId::Kr216);
    const auto void_type = module.types().void_type();
    const auto i16 = module.types().int_type(16);
    const auto i8 = module.types().int_type(8);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* function = module.add_function(
        "keep", module.types().function_type(
                    void_type, {word_pointer, word_pointer}),
        Linkage::External);
    auto* this_pointer = function->add_parameter(word_pointer, "this");
    auto* node = function->add_parameter(word_pointer, "node");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("if.then");
    auto* when_false = function->add_block("if.else");
    auto* join = function->add_block("if.end");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* this_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {this_pointer}, "this.byte");
    builder.create_br(when_true);

    builder.set_insert_point(when_true);
    auto* head = builder.create_load(
        word_pointer,
        builder.create_gep(i8, this_bytes, {module.constant_int(i16, 2)}, false,
                           "head.slot"),
        false, 0, "head");
    auto* head_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {head}, "head.byte");
    builder.create_store(
        node, builder.create_gep(i8, head_bytes,
                                 {module.constant_int(i16, 2)}, false,
                                 "head.next"));
    builder.create_br(join);

    builder.set_insert_point(when_false);
    auto* tail = builder.create_load(
        word_pointer,
        builder.create_gep(i8, this_bytes, {module.constant_int(i16, 4)}, false,
                           "tail.slot"),
        false, 0, "tail");
    auto* tail_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {tail}, "tail.byte");
    builder.create_store(
        node, builder.create_gep(i8, tail_bytes,
                                 {module.constant_int(i16, 2)}, false,
                                 "tail.next"));
    builder.create_br(join);

    builder.set_insert_point(join);
    builder.create_store(
        node, builder.create_gep(i8, this_bytes,
                                 {module.constant_int(i16, 4)}, false,
                                 "tail.store"));
    builder.create_ret();

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    // The join keeps its R3 load, and no edge got an R3 fixup load.
    CHECK(assembly.find("    LD R3, [SP+0]\n    BRA .Lkeep.if.end\n") ==
          std::string::npos);
    const auto join_at = assembly.find(".Lkeep.if.end:");
    REQUIRE(join_at != std::string::npos);
    const auto join_store =
        assembly.find("    ST [R3+4], R2\n", join_at);
    REQUIRE(join_store != std::string::npos);
    const auto join_prefix =
        assembly.substr(join_at, join_store - join_at);
    CHECK(join_prefix.find("    LD R3, [SP+0]\n") != std::string::npos);
    CHECK(join_prefix.find("    LD R2, [SP+") == std::string::npos);
}

TEST_CASE("kr216 forgets caller-saved register facts across a call") {
    Module module(krc::target::TargetId::Kr216);
    const auto void_type = module.types().void_type();
    const auto i16 = module.types().int_type(16);
    auto* sink = module.add_function(
        "sink", module.types().function_type(void_type, {}),
        Linkage::External);
    sink->declaration = true;
    auto* function = module.add_function(
        "after_call", module.types().function_type(i16, {i16, i16}),
        Linkage::External);
    auto* x = function->add_parameter(i16, "x");
    auto* y = function->add_parameter(i16, "y");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create_add(x, y, "sum");
    builder.create_call(sink, {});
    auto* total = builder.create_add(
        sum, module.constant_int(i16, 1), "total");
    builder.create_ret(total);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    const auto call = assembly.find("    CALL sink\n");
    REQUIRE(call != std::string::npos);
    const auto after_call = assembly.substr(call);
    // R2 holds `sum` before the call, but the callee owns R2 and may clobber
    // it, so the sum must be reloaded before the addition.
    CHECK(after_call.find("    LD R2, [SP+4]\n") != std::string::npos);
}

TEST_CASE("kr216 places an edge fixup on a fallthrough predecessor") {
    // Here the taken path already leaves `this` in R3; the fallthrough path
    // clobbers R3 with the head pointer. The join's R3 load moves to the end of
    // the fallthrough block instead of the taken block.
    Module module(krc::target::TargetId::Kr216);
    const auto void_type = module.types().void_type();
    const auto i16 = module.types().int_type(16);
    const auto i8 = module.types().int_type(8);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* alloc = module.add_function(
        "alloc", module.types().function_type(word_pointer, {i16}),
        Linkage::External);
    alloc->declaration = true;
    auto* function = module.add_function(
        "fall", module.types().function_type(void_type, {word_pointer}),
        Linkage::External);
    auto* this_pointer = function->add_parameter(word_pointer, "this");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("if.then");
    auto* when_false = function->add_block("if.else");
    auto* join = function->add_block("if.end");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* node = builder.create_call(
        alloc, {module.constant_int(i16, 6)}, word_pointer, "node");
    auto* this_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {this_pointer}, "this.byte");
    auto* root = builder.create_load(word_pointer, this_pointer, false, 0, "root");
    auto* compare = builder.create_icmp(
        ICmpPredicate::Eq, root, module.constant_null(word_pointer), "cmp");
    builder.create_cond_br(compare, when_true, when_false);

    builder.set_insert_point(when_true);
    auto* tail_store = builder.create_gep(
        i8, this_bytes, {module.constant_int(i16, 4)}, false, "tail.store");
    builder.create_store(node, tail_store);
    builder.create_br(join);

    builder.set_insert_point(when_false);
    auto* head = builder.create_load(
        word_pointer,
        builder.create_gep(i8, this_bytes, {module.constant_int(i16, 2)}, false,
                           "head.slot"),
        false, 0, "head");
    auto* head_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {head}, "head.byte");
    builder.create_store(
        node, builder.create_gep(i8, head_bytes,
                                 {module.constant_int(i16, 2)}, false,
                                 "head.next"));
    builder.create_br(join);

    builder.set_insert_point(join);
    builder.create_store(
        node, builder.create_gep(i8, this_bytes,
                                 {module.constant_int(i16, 4)}, false,
                                 "tail.store.join"));
    builder.create_ret();

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    const auto then_block =
        block_text(assembly, ".Lfall.if.then:", ".Lfall.if.else:");
    CHECK(then_block.find("    LD R3, [SP+0]\n    BRA .Lfall.if.end\n") ==
          std::string::npos);
    const auto else_block =
        block_text(assembly, ".Lfall.if.else:", ".Lfall.if.end:");
    CHECK(count_of(else_block, "    LD R3, [SP+0]\n") == 1u);
    const auto last_store = else_block.rfind("    ST [R3+2], R2\n");
    REQUIRE(last_store != std::string::npos);
    CHECK(else_block.substr(last_store).find("    LD R3, [SP+0]\n") !=
          std::string::npos);

    const auto join_at = assembly.find(".Lfall.if.end:");
    REQUIRE(join_at != std::string::npos);
    const auto join_store =
        assembly.find("    ST [R3+4], R2\n", join_at);
    REQUIRE(join_store != std::string::npos);
    CHECK(assembly.substr(join_at, join_store - join_at).find("    LD ") ==
          std::string::npos);
}

TEST_CASE("kr216 does not insert an edge fixup on a conditional predecessor") {
    // The entry branch reaches the join directly (and also reaches the then
    // block), so a load inserted at the end of the entry block would run on the
    // other outgoing edge too. The join must keep both loads.
    Module module(krc::target::TargetId::Kr216);
    const auto void_type = module.types().void_type();
    const auto i16 = module.types().int_type(16);
    const auto i8 = module.types().int_type(8);
    const auto byte_pointer = module.types().pointer_type(i8);
    const auto word_pointer = module.types().pointer_type(i16);
    auto* alloc = module.add_function(
        "alloc", module.types().function_type(word_pointer, {i16}),
        Linkage::External);
    alloc->declaration = true;
    auto* function = module.add_function(
        "cond", module.types().function_type(void_type, {word_pointer}),
        Linkage::External);
    auto* this_pointer = function->add_parameter(word_pointer, "this");
    auto* entry = function->add_block("entry");
    auto* when_true = function->add_block("if.then");
    auto* join = function->add_block("if.end");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* node = builder.create_call(
        alloc, {module.constant_int(i16, 6)}, word_pointer, "node");
    auto* this_bytes = builder.create(
        Opcode::BitCast, byte_pointer, {this_pointer}, "this.byte");
    auto* head = builder.create_load(
        word_pointer,
        builder.create_gep(i8, this_bytes, {module.constant_int(i16, 2)}, false,
                           "head.slot"),
        false, 0, "head");
    auto* tail = builder.create_load(
        word_pointer,
        builder.create_gep(i8, this_bytes, {module.constant_int(i16, 4)}, false,
                           "tail.slot"),
        false, 0, "tail");
    auto* compare = builder.create_icmp(
        ICmpPredicate::Eq, head, tail, "cmp");
    builder.create_cond_br(compare, when_true, join);

    builder.set_insert_point(when_true);
    builder.create_store(
        node, builder.create_gep(i8, this_bytes,
                                 {module.constant_int(i16, 4)}, false,
                                 "then.store"));
    builder.create_br(join);

    builder.set_insert_point(join);
    builder.create_store(
        node, builder.create_gep(i8, this_bytes,
                                 {module.constant_int(i16, 4)}, false,
                                 "join.store"));
    builder.create_ret();

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    CHECK(assembly.find("    LD R3, [SP+0]\n    BRA .Lcond.if.end\n") ==
          std::string::npos);
    const auto join_at = assembly.find(".Lcond.if.end:");
    REQUIRE(join_at != std::string::npos);
    const auto join_store =
        assembly.find("    ST [R3+4], R2\n", join_at);
    REQUIRE(join_store != std::string::npos);
    const auto join_prefix =
        assembly.substr(join_at, join_store - join_at);
    CHECK(join_prefix.find("    LD R3, [SP+0]\n") != std::string::npos);
    CHECK(join_prefix.find("    LD R2, [SP+2]\n") != std::string::npos);
}

// --- Far frame addressing: reuse and flag preservation ----------------------
//
// A slot past byte 127 is reached through a scratch register. Outside a wide
// carry chain the emitter uses the MOV/LD/ADD spelling, which the reuse pass
// shares across consecutive accesses; inside a multi-word add/sub the carry in C
// must survive between words, so those accesses use LEA and the incoming-borrow
// path uses the a + ~b form. These cases pin both halves.

TEST_CASE("kr216 reuses a far frame base across consecutive far loads") {
    const auto reused = krc::backend::reuse_frame_addresses(
        ".text.probe\n"
        "probe:\n"
        "    MOV R7, SP\n"
        "    LD R6, #160\n"
        "    ADD R7, R6\n"
        "    LD R2, [R7]\n"
        "    MOV R7, SP\n"
        "    LD R6, #162\n"
        "    ADD R7, R6\n"
        "    LD R3, [R7]\n"
        "    RET\n");
    // The second setup becomes a delta on the first base, so the far run pays
    // one four-byte LEA-equivalent setup plus a three-byte add instead of a full
    // LEA per access.
    CHECK(reused.find("    ADD R7, #2\n") != std::string::npos);
    CHECK(reused.find("LD R6, #162") == std::string::npos);
    CHECK(reused.find("    LD R2, [R7]\n") != std::string::npos);
    CHECK(reused.find("    LD R3, [R7]\n") != std::string::npos);
}

TEST_CASE("kr216 keeps a wide subtraction's carry across far frame slots") {
    Module module(krc::target::TargetId::Kr216);
    const auto i64 = module.types().int_type(64);
    auto* function = module.add_function(
        "far_sub", module.types().function_type(i64, {i64}), Linkage::External);
    auto* x = function->add_parameter(i64, "x");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    Value* chained = x;
    for (int step = 0; step < 16; ++step) {
        chained = builder.create_add(
            chained, module.constant_int(i64, 1), "step" + std::to_string(step));
    }
    auto* difference = builder.create_sub(chained, x, "difference");
    builder.create_ret(difference);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    // The 16 wide adds push the subtraction's four result words past byte 127.
    // The low-word store sits between the SUB that sets C and the borrow branch
    // that reads it, so it must be flag-preserving LEA, never MOV/LD/ADD.
    const auto borrow_branch = assembly.find("    BCC .Lsub.borrow.");
    REQUIRE(borrow_branch != std::string::npos);
    const auto low_sub = assembly.rfind("    SUB R2,", borrow_branch);
    REQUIRE(low_sub != std::string::npos);
    const auto gap = assembly.substr(low_sub, borrow_branch - low_sub);
    CHECK(gap.find("    LEA R7, [SP+") != std::string::npos);
    CHECK(gap.find("ADD R7") == std::string::npos);
    CHECK(gap.find("LD R7, #") == std::string::npos);
    // Incoming borrow: a - b - 1 is a + ~b, whose ADD leaves C = (a > b), the
    // no-borrow bit the next word reads.
    const auto borrow_label = assembly.find("\n.Lsub.borrow.");
    REQUIRE(borrow_label != std::string::npos);
    const auto borrow_done = assembly.find("\n.Lsub.done.", borrow_label);
    REQUIRE(borrow_done != std::string::npos);
    const auto borrow_body =
        assembly.substr(borrow_label, borrow_done + 1 - borrow_label);
    CHECK(borrow_body.find("    NOT R3\n    ADD R2, R3\n") != std::string::npos);
    // The return reads the far result outside the carry chain, so the reuse
    // base now advances through the compact post-increment loads rather than
    // separate ADD R7, #2 instructions.
    CHECK(assembly.find("    LD R2, [R7]+\n") != std::string::npos);
    CHECK(assembly.find("    LD R3, [R7]+\n") != std::string::npos);
    CHECK(assembly.find("    ADD R7, #2\n") == std::string::npos);
}

TEST_CASE("kr216 reuses a far frame base across consecutive far stores") {
    const auto reused = krc::backend::reuse_frame_addresses(
        ".text.probe\n"
        "probe:\n"
        "    MOV R7, SP\n"
        "    LD R6, #160\n"
        "    ADD R7, R6\n"
        "    ST [R7], R2\n"
        "    MOV R7, SP\n"
        "    LD R6, #162\n"
        "    ADD R7, R6\n"
        "    ST [R7], R3\n"
        "    RET\n");
    CHECK(reused.find("    ADD R7, #2\n") != std::string::npos);
    CHECK(reused.find("LD R6, #162") == std::string::npos);
    CHECK(reused.find("    ST [R7], R2\n") != std::string::npos);
    CHECK(reused.find("    ST [R7], R3\n") != std::string::npos);
}

TEST_CASE("kr216 stores a far 32-bit multiply high word without clobbering R7") {
    Module module(krc::target::TargetId::Kr216);
    const auto i64 = module.types().int_type(64);
    const auto i32 = module.types().int_type(32);
    auto* function = module.add_function(
        "far_mul",
        module.types().function_type(i32, {i64, i32, i32}), Linkage::External);
    auto* x = function->add_parameter(i64, "x");
    auto* left = function->add_parameter(i32, "left");
    auto* right = function->add_parameter(i32, "right");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    Value* chained = x;
    for (int step = 0; step < 16; ++step) {
        chained = builder.create_add(
            chained, module.constant_int(i64, 1), "step" + std::to_string(step));
    }
    auto* product = builder.create_mul(left, right, "product");
    builder.create_ret(product);

    const auto assembly =
        emit_assembly(module, krc::backend::OptimizationLevel::O2);
    INFO(assembly);
    // The product slot is past byte 127. Its high word lives in R7, so the far
    // store must address the slot through R6 and store R7's value; a store that
    // used R7 as its own address scratch would write the address instead.
    CHECK(assembly.find("    LEA R6, [SP+") != std::string::npos);
    CHECK(assembly.find("    ST [R6], R7\n") != std::string::npos);
}

TEST_CASE("KR216 folds safe base updates into auto-increment addressing") {
    const auto folds = [](std::string_view input) {
        return krc::backend::fold_kr216_auto_increment_addresses(input);
    };

    const auto post_load = folds(
        "    LD R2, [R7]\n"
        "    ADD R7, #2\n"
        "    ADD R5, #1\n"
        "    RET\n");
    CHECK(post_load.find("    LD R2, [R7]+\n") != std::string::npos);
    CHECK(post_load.find("ADD R7, #2") == std::string::npos);
    CHECK(post_load.find("ADD R5, #1") != std::string::npos);

    const auto post_store = folds(
        "    ST [R7], R2\n"
        "    ADD R7, #2\n"
        "    ADD R5, #1\n");
    CHECK(post_store.find("    ST [R7]+, R2\n") != std::string::npos);

    const auto post_byte_load = folds(
        "    LDBU R2, [R4]\n"
        "    ADD R4, #1\n"
        "    ADD R5, #1\n");
    CHECK(post_byte_load.find("    LDBU R2, [R4]+\n") != std::string::npos);
    const auto post_byte_store = folds(
        "    STB [R4], R2\n"
        "    ADD R4, #1\n"
        "    ADD R5, #1\n");
    CHECK(post_byte_store.find("    STB [R4]+, R2\n") != std::string::npos);

    const auto post_fp_load = folds(
        "    FLD F0, [R7]\n"
        "    ADD R7, #8\n"
        "    ADD R5, #1\n");
    CHECK(post_fp_load.find("    FLD F0, [R7]+\n") != std::string::npos);
    const auto post_fp_store = folds(
        "    FST F0, [R7]\n"
        "    ADD R7, #8\n"
        "    ADD R5, #1\n");
    CHECK(post_fp_store.find("    FST F0, [R7]+\n") != std::string::npos);
    const auto post_short_fp = folds(
        "    FLDS F1, [R7]\n"
        "    ADD R7, #4\n"
        "    ADD R5, #1\n");
    CHECK(post_short_fp.find("    FLDS F1, [R7]+\n") != std::string::npos);

    const auto pre_word_load = folds(
        "    SUB R7, #2\n"
        "    LD R2, [R7]\n"
        "    ADD R5, #1\n");
    CHECK(pre_word_load.find("    LD R2, -[R7]\n") != std::string::npos);
    CHECK(pre_word_load.find("SUB R7, #2") == std::string::npos);
    const auto pre_word_store = folds(
        "    SUB R7, #2\n"
        "    ST [R7], R2\n"
        "    ADD R5, #1\n");
    CHECK(pre_word_store.find("    ST -[R7], R2\n") != std::string::npos);
    const auto pre_byte_load = folds(
        "    SUB R4, #1\n"
        "    LDBU R2, [R4]\n"
        "    ADD R5, #1\n");
    CHECK(pre_byte_load.find("    LDBU R2, -[R4]\n") != std::string::npos);
    const auto pre_fp_store = folds(
        "    SUB R7, #8\n"
        "    FST F0, [R7]\n"
        "    ADD R5, #1\n");
    CHECK(pre_fp_store.find("    FST F0, -[R7]\n") != std::string::npos);
    // A pre-decrement access must not be matched again as a post-increment
    // access: the later ADD is a separate update of the same base.
    const auto pre_then_post_base = folds(
        "    SUB R7, #2\n"
        "    LD R2, [R7]\n"
        "    ADD R7, #2\n"
        "    LD R3, [R7]\n"
        "    CMP R2, R3\n");
    CHECK(pre_then_post_base.find("    LD R2, -[R7]\n") != std::string::npos);
    CHECK(pre_then_post_base.find("    ADD R7, #2\n") != std::string::npos);
    CHECK(pre_then_post_base.find("    LD R3, [R7]\n") != std::string::npos);
    CHECK(pre_then_post_base.find("    LD R2, [R7]+\n") == std::string::npos);

    // KR216 word step is 2, not 4; a byte step of 2 (far byte slot) is not
    // an auto-increment match.
    CHECK(folds("    LD R7, [R4]\n    ADD R4, #4\n    ADD R5, #1\n")
              .find("LD R7, [R4]") != std::string::npos);
    CHECK(folds("    LDBU R2, [R7]\n    ADD R7, #2\n    ADD R5, #1\n")
              .find("LDBU R2, [R7]") != std::string::npos);
    // Same-register, displaced and non-general bases are refused.
    CHECK(folds("    LD R2, [R2]\n    ADD R2, #2\n    ADD R5, #1\n")
              .find("ADD R2, #2") != std::string::npos);
    CHECK(folds("    ST [R2], R2\n    ADD R2, #2\n    ADD R5, #1\n")
              .find("ADD R2, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R7+2]\n    ADD R7, #2\n    ADD R5, #1\n")
              .find("ADD R7, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R1]\n    ADD R1, #2\n    ADD R5, #1\n")
              .find("ADD R1, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R11]\n    ADD R11, #2\n    ADD R5, #1\n")
              .find("ADD R11, #2") != std::string::npos);
    // Labels, including per-instruction .Ldbg labels, are barriers.
    CHECK(folds("    LD R2, [R7]\n.Ldbg.x.1:\n    ADD R7, #2\n    ADD R5, #1\n")
              .find("ADD R7, #2") != std::string::npos);
    CHECK(folds("    SUB R7, #2\n.Lblock:\n    LD R2, [R7]\n    ADD R5, #1\n")
              .find("SUB R7, #2") != std::string::npos);
    // Live flags after the update make the fold unsafe.
    CHECK(folds("    LD R2, [R7]\n    ADD R7, #2\n    BNE .Lnext\n")
              .find("ADD R7, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R7]\n    ADD R7, #2\n    SETEQ R2\n")
              .find("ADD R7, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R7]\n    ADD R7, #2\n    ADDC R2, R3\n")
              .find("ADD R7, #2") != std::string::npos);
    // An intervening instruction or a register-source update is not adjacent.
    CHECK(folds("    LD R2, [R7]\n    MOV R3, R4\n    ADD R7, #2\n    ADD R5, #1\n")
              .find("ADD R7, #2") != std::string::npos);
    CHECK(folds("    LD R2, [R7]\n    ADD R7, R4\n    ADD R5, #1\n")
              .find("ADD R7, R4") != std::string::npos);
    // R7 is expressly allowed for the far-frame reuse sequences.
    CHECK(folds("    LD R2, [R7]\n    ADD R7, #2\n    ADD R5, #1\n")
              .find("LD R2, [R7]+") != std::string::npos);
}

TEST_CASE("kr216 loads a far indirect aggregate-return target before setting R6") {
    // R6 carries the aggregate-return destination into the call, but the indirect
    // target load uses R6 as its address scratch when the callee's slot is past
    // the 127-byte direct range. Setting the destination first let the target
    // load overwrite it, so the callee wrote the aggregate to a garbage address.
    Module module(krc::target::TargetId::Kr216);
    const auto i16 = module.types().int_type(16);
    const auto record = module.types().struct_type(
        "Ten", {i16, i16, i16, i16, i16}, {"a", "b", "c", "d", "e"});
    const auto maker_type = module.types().function_type(record, {});
    const auto maker_pointer = module.types().pointer_type(maker_type);
    auto* function = module.add_function(
        "call", module.types().function_type(record, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    // The hidden return pointer is at 0, the aggregate result slot at 2 (10
    // bytes), then the 140-byte pad, so the callee pointer's alloca lands at
    // byte 152: past the 127-byte direct range.
    auto* pad = builder.create_alloca(module.types().array_type(i16, 70), 0, "pad");
    auto* maker = builder.create_alloca(maker_pointer, 0, "maker");
    auto* call = builder.create_call(maker, {}, record, "res");
    builder.create_ret(call);
    static_cast<void>(pad);

    const auto assembly = emit_assembly(module);
    const auto call_at = assembly.find("    CALL R7\n");
    REQUIRE(call_at != std::string::npos);
    const auto dest_at = assembly.rfind("    MOV R6, SP\n", call_at);
    REQUIRE(dest_at != std::string::npos);
    // The far target load (MOV R7, SP; LD R6, #152; ADD R7, R6) comes first:
    // its R6 scratch write must precede the destination setup, and nothing
    // between that setup and the call may write R6 again.
    const auto target_load_at = assembly.find("    LD R6, #152\n");
    REQUIRE(target_load_at != std::string::npos);
    CHECK(target_load_at < dest_at);
    CHECK(assembly.find("    MOV R7, SP\n", target_load_at - 40) < target_load_at);
    CHECK(assembly.substr(dest_at, call_at - dest_at) ==
          "    MOV R6, SP\n    ADD R6, #2\n");
}

TEST_CASE("kr216 copies an odd explicit-layout aggregate return tail byte-exactly") {
    // Load/Store already use the one-byte tail for an odd explicit-layout record;
    // Return still copied 2-byte words up to `size`, so a 3-byte record's last
    // word read and wrote one byte past the object (DGX Low / Q9 follow-up).
    Module module(krc::target::TargetId::Kr216);
    const auto i8 = module.types().int_type(8);
    const auto record =
        module.types().struct_type("Three", {i8, i8, i8}, {"a", "b", "c"});
    REQUIRE(module.types().set_explicit_layout(record, {0, 1, 2}, 3, 1));
    const auto pointer = module.types().pointer_type(record);
    auto* function = module.add_function(
        "oddret", module.types().function_type(record, {pointer}), Linkage::External);
    auto* parameter = function->add_parameter(pointer, "p");
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* value = builder.create_load(record, parameter, false, 0, "value");
    builder.create_ret(value);

    const auto assembly = emit_assembly(module);
    // The first word is still a 2-byte copy; the final byte is LDBU/STB.
    CHECK(assembly.find("    STB [R7+2], R6\n") != std::string::npos);
    CHECK(assembly.find("    LDBU R6, [SP+") != std::string::npos);
    // The old word tail wrote 2 bytes at offset 2.
    CHECK(assembly.find("    ST [R7+2], R6\n") == std::string::npos);
}

TEST_CASE("kr216 guards far FP argument and frame-slot loads against the disp7 range") {
    // A wide fixed parameter list puts the incoming stack arguments past FP+127,
    // and enough parameters push an aggregate value's frame slot past SP+127.
    // Direct `[FP+N]` / `[SP+N]` text would then be rejected by the assembler.
    {
        Module module(krc::target::TargetId::Kr216);
        const auto word = module.types().int_type(16);
        std::vector<TypePtr> types(70, word);
        auto* function = module.add_function(
            "many", module.types().function_type(word, types), Linkage::External);
        for (std::size_t index = 0; index < types.size(); ++index) {
            function->add_parameter(word, "p" + std::to_string(index));
        }
        auto* entry = function->add_block("entry");
        IRBuilder builder(module.types());
        builder.set_insert_point(entry);
        builder.create_ret(module.constant_int(word, 0));

        const auto assembly = emit_assembly(module);
        INFO(assembly);
        CHECK(assembly.find("    LD R7, #") != std::string::npos);
        CHECK(assembly.find("    ADD R7, FP\n") != std::string::npos);
        krc::asmkr216::AssembledProgram program;
        std::string error;
        CHECK_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
    }
    {
        Module module(krc::target::TargetId::Kr216);
        const auto i32 = module.types().int_type(32);
        const auto record = module.types().struct_type(
            "Ten", {module.types().int_type(16), module.types().int_type(16),
                    module.types().int_type(16), module.types().int_type(16),
                    module.types().int_type(16)},
            {"a", "b", "c", "d", "e"});
        const auto pointer = module.types().pointer_type(record);
        std::vector<TypePtr> parameters(40, i32);
        parameters.push_back(pointer);
        auto* function = module.add_function(
            "far_return", module.types().function_type(record, parameters),
            Linkage::External);
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            function->add_parameter(parameters[index],
                                    index + 1 == parameters.size() ? "p"
                                                                   : "x" + std::to_string(index));
        }
        auto* entry = function->add_block("entry");
        IRBuilder builder(module.types());
        builder.set_insert_point(entry);
        auto* value = builder.create_load(record, function->parameters.back().get(),
                                          false, 0, "value");
        builder.create_ret(value);

        const auto assembly = emit_assembly(module);
        INFO(assembly);
        // The aggregate load result sits past SP+127; Ret's source reads must
        // address it through R6 itself without clobbering the R7 destination.
        CHECK(assembly.find("    LD R6, #") != std::string::npos);
        CHECK(assembly.find("    ADD R6, SP\n") != std::string::npos);
        krc::asmkr216::AssembledProgram program;
        std::string error;
        CHECK_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
    }
    {
        Module module(krc::target::TargetId::Kr216);
        const auto i32 = module.types().int_type(32);
        const auto record = module.types().struct_type(
            "Ten", {module.types().int_type(16), module.types().int_type(16),
                    module.types().int_type(16), module.types().int_type(16),
                    module.types().int_type(16)},
            {"a", "b", "c", "d", "e"});
        const auto pointer = module.types().pointer_type(record);
        std::vector<TypePtr> parameters(40, i32);
        parameters.push_back(pointer);
        parameters.push_back(pointer);
        auto* function = module.add_function(
            "far_store", module.types().function_type(module.types().void_type(),
                                                      parameters),
            Linkage::External);
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            function->add_parameter(
                parameters[index],
                index + 2 >= parameters.size()
                    ? (index + 2 == parameters.size() ? "src" : "dst")
                    : "x" + std::to_string(index));
        }
        auto* entry = function->add_block("entry");
        IRBuilder builder(module.types());
        builder.set_insert_point(entry);
        auto* value = builder.create_load(
            record, function->parameters[function->parameters.size() - 2].get(), false,
            0, "value");
        builder.create_store(value, function->parameters.back().get());
        builder.create_ret();

        const auto assembly = emit_assembly(module);
        INFO(assembly);
        CHECK(assembly.find("    LD R6, #") != std::string::npos);
        CHECK(assembly.find("    ADD R6, SP\n") != std::string::npos);
        krc::asmkr216::AssembledProgram program;
        std::string error;
        CHECK_MESSAGE(krc::asmkr216::assemble_text(assembly, program, error), error);
    }
}
