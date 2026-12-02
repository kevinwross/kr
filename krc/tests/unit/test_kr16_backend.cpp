#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "backend/kr16_backend.h"
#include "ir/ir.h"
#include "krc/target/target.h"

using namespace krc::ir;

// Constant-index GEP offsets, and the scale of a GEP with a run-time index, for
// the KR16 record layout. A field that follows a narrower one starts at the next
// multiple of its own alignment, so the offset is not the sum of the preceding
// field sizes. The executed fixture proves the same contract end to end; these
// cases pin the numbers without a VM.

namespace {

struct GepFixture {
    Module module{krc::target::TargetId::Kr16};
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

    // A GEP over an alloca of `source_type` with the given literal indices.
    Instruction* gep(TypePtr source_type, const std::vector<std::int64_t>& indices) {
        auto* base = builder.create_alloca(source_type, 0, "storage");
        std::vector<Value*> operands;
        for (const auto index : indices) {
            operands.push_back(
                module.constant_int(module.types().int_type(16), index));
        }
        return builder.create_gep(source_type, base, operands, false, "address");
    }

    // A GEP whose last index is a run-time parameter: the shape a loop over an
    // array element produces (`base[index]`).
    Instruction* gep_with_runtime_index(TypePtr source_type,
                                        const std::vector<std::int64_t>& leading) {
        auto* base = builder.create_alloca(source_type, 0, "storage");
        auto* index = function->add_parameter(module.types().int_type(16), "index");
        std::vector<Value*> operands;
        for (const auto constant : leading) {
            operands.push_back(
                module.constant_int(module.types().int_type(16), constant));
        }
        operands.push_back(index);
        return builder.create_gep(source_type, base, operands, false, "address");
    }
};

std::uint32_t offset_of(const Instruction& instruction) {
    std::uint32_t offset = 0;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::kr16_gep_offset(instruction, offset, error),
                    error);
    return offset;
}

TypePtr small_record(Module& module) {
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    return module.types().struct_type("Small", {i8, i16}, {"c", "s"});
}

TypePtr nested_record(Module& module) {
    const auto i8 = module.types().int_type(8);
    const auto i16 = module.types().int_type(16);
    const auto small = small_record(module);
    return module.types().struct_type("Nested", {i8, small, i16},
                                      {"tag", "inner", "tail"});
}

}  // namespace

TEST_CASE("KR16 GEP puts a padded record field at its aligned offset") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto* address = fixture.gep(record, {0, 1});
    // `s` follows a one-byte `c`, so it is rounded up to two: the offset is 2,
    // not the one byte the preceding field occupies.
    CHECK(offset_of(*address) == 2u);
}

TEST_CASE("KR16 GEP walks nested records with their own padding") {
    GepFixture fixture;
    const auto record = nested_record(fixture.module);
    // tag is one byte, so inner starts at 2; within it c is one byte and s is
    // rounded to 2, for 2 + 2 = 4.
    CHECK(offset_of(*fixture.gep(record, {0, 1, 1})) == 4u);
    // tag (1) rounds inner to 2, inner is four bytes, so tail is at 6.
    CHECK(offset_of(*fixture.gep(record, {0, 2})) == 6u);
}

TEST_CASE("KR16 GEP strides a padded record array by the record size") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto array = fixture.module.types().array_type(record, 3);
    // The record is four bytes, so element 2 starts at 8.
    CHECK(offset_of(*fixture.gep(array, {0, 2})) == 8u);
}

TEST_CASE("KR16 GEP rejects a struct index past the field list") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto* address = fixture.gep(record, {0, 2});
    std::uint32_t offset = 0;
    std::string error;
    CHECK_FALSE(krc::backend::kr16_gep_offset(*address, offset, error));
    CHECK(error == "KR16 GEP struct index is out of range");
}

TEST_CASE("KR16 dynamic GEP scales a padded record element by its size") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto* address = fixture.gep_with_runtime_index(record, {});
    std::uint32_t offset = 0;
    std::uint32_t scale = 0;
    std::string error;
    REQUIRE_MESSAGE(
        krc::backend::kr16_dynamic_gep_scale(*address, offset, scale, error),
        error);
    // base[index] advances by sizeof(Small) = 4.
    CHECK(offset == 0u);
    CHECK(scale == 4u);
}

TEST_CASE("KR16 dynamic GEP keeps the constant prefix before a runtime index") {
    GepFixture fixture;
    const auto record = small_record(fixture.module);
    const auto array = fixture.module.types().array_type(record, 3);
    // `array[index]`: the leading zero steps over nothing, and the scale is the
    // four-byte element.
    const auto* address = fixture.gep_with_runtime_index(array, {0});
    std::uint32_t offset = 0;
    std::uint32_t scale = 0;
    std::string error;
    REQUIRE_MESSAGE(
        krc::backend::kr16_dynamic_gep_scale(*address, offset, scale, error),
        error);
    CHECK(offset == 0u);
    CHECK(scale == 4u);
}
