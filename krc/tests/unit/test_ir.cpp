#include <cstdint>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "doctest.h"
#include "ir/ir.h"
#include "ir/passes.h"
#include "krc/target/target.h"

using namespace krc::ir;

namespace {

struct FunctionFixture {
    Module module;
    Function* function = nullptr;
    Parameter* left = nullptr;
    Parameter* right = nullptr;
    BasicBlock* entry = nullptr;

    explicit FunctionFixture(bool with_parameters = true)
        : module(krc::target::TargetId::Kr32) {
        const auto i32 = module.types().int_type(32);
        const auto type = module.types().function_type(
            i32, with_parameters ? std::vector<TypePtr>{i32, i32} : std::vector<TypePtr>{});
        function = module.add_function("test", type, Linkage::External);
        if (with_parameters) {
            left = function->add_parameter(i32, "left");
            right = function->add_parameter(i32, "right");
        }
        entry = function->add_block("entry");
    }
};

// Folds a constant shift of `type` and returns the folded return operand, or
// nullopt when the pass leaves the shift instruction for the backend.
std::optional<std::int64_t> fold_constant_shift(unsigned bits, bool is_signed,
                                                Opcode opcode,
                                                std::int64_t left_value,
                                                std::int64_t right_value) {
    Module module(krc::target::TargetId::Kr32);
    const auto type = module.types().int_type(bits, is_signed);
    const auto function_type = module.types().function_type(type, {});
    auto* function = module.add_function("fold.shift", function_type, Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    auto* left = module.constant_int(type, left_value);
    auto* right = module.constant_int(type, right_value);
    Instruction* shift = nullptr;
    if (opcode == Opcode::Shl) {
        shift = builder.create_shl(left, right, "shift");
    } else if (opcode == Opcode::LShr) {
        shift = builder.create_lshr(left, right, "shift");
    } else {
        shift = builder.create_ashr(left, right, "shift");
    }
    builder.create_ret(shift);
    static_cast<void>(constant_folding(module));
    const auto& instructions = entry->instructions;
    if (instructions.empty() || !instructions.back() ||
        instructions.back()->opcode != Opcode::Ret) {
        return std::nullopt;
    }
    const auto* result = instructions.back()->operands.empty()
                             ? nullptr
                             : instructions.back()->operands.front();
    if (!result || result->kind != ValueKind::ConstantInt) {
        return std::nullopt;
    }
    return static_cast<const ConstantInt*>(result)->value;
}

}  // namespace

TEST_CASE("IR builder constructs a verifiable function") {
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(fixture.entry);
    auto* sum = builder.create_add(fixture.left, fixture.right, "sum");
    builder.create_ret(sum);

    Verifier verifier;
    std::string error;
    CHECK(verifier.verify(fixture.module, error));
    CHECK(error.empty());

    std::ostringstream out;
    print_module(fixture.module, out);
    const auto text = out.str();
    CHECK(text.find("; target: kr32") != std::string::npos);
    CHECK(text.find("define i32 @test(i32 %left, i32 %right)") != std::string::npos);
    CHECK(text.find("%sum = add i32 %left, %right") != std::string::npos);
    CHECK(text.find("ret i32 %sum") != std::string::npos);
}

TEST_CASE("IR verifier rejects a return of the wrong type") {
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(fixture.entry);
    // A record value returned from a function declared to return an integer is
    // the shape emit_return produced before it diagnosed a missing conversion.
    const auto record = fixture.module.types().struct_type(
        "Plain", {fixture.module.types().int_type(32)});
    auto* value = builder.create_alloca(record, 0, "plain");
    builder.create_ret(builder.create_load(record, value, false, 0, "plain.load"));

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(fixture.module, error));
    CHECK(error.find("return type does not match the function") != std::string::npos);
}

TEST_CASE("IR verifier rejects a void function returning a value") {
    Module module(krc::target::TargetId::Kr32);
    const auto void_type = module.types().void_type();
    auto* function = module.add_function(
        "test", module.types().function_type(void_type, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_ret(module.constant_int(module.types().int_type(32), 1));

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(module, error));
    CHECK(error.find("void function returns a value") != std::string::npos);
}
TEST_CASE("IR verifier rejects mismatched binary types") {
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(fixture.entry);
    const auto i64 = fixture.module.types().int_type(64);
    auto* bad = builder.create_add(fixture.left, fixture.module.constant_int(i64, 1), "bad");
    builder.create_ret(bad);

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(fixture.module, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("IR verifier rejects a missing terminator") {
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(fixture.entry);
    builder.create_add(fixture.left, fixture.right, "sum");

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(fixture.module, error));
    CHECK(error.find("terminator") != std::string::npos);
}

TEST_CASE("IR verifier checks phi predecessors and dominance") {
    Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto function_type = module.types().function_type(i32, {i32});
    auto* function = module.add_function("loop", function_type, Linkage::External);
    auto* parameter = function->add_parameter(i32, "start");
    auto* entry = function->add_block("entry");
    auto* loop = function->add_block("loop");
    auto* exit = function->add_block("exit");

    IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    builder.create_br(loop);

    builder.set_insert_point(loop);
    auto* phi = builder.create_phi(i32, "value");
    auto* next = builder.create_add(phi, module.constant_int(i32, 1), "next");
    auto* condition = builder.create_icmp(ICmpPredicate::Slt, phi,
                                          module.constant_int(i32, 10), "condition");
    phi->incoming.push_back({parameter, entry});
    phi->incoming.push_back({next, loop});
    builder.create_cond_br(condition, loop, exit);

    builder.set_insert_point(exit);
    builder.create_ret(phi);

    Verifier verifier;
    std::string error;
    CHECK(verifier.verify(module, error));
    CHECK(error.empty());
}

TEST_CASE("IR verifies an invoke with a landing pad and resume") {
    Module module(krc::target::TargetId::Kr32);
    TypeContext& types = module.types();
    const auto i32 = types.int_type(32);
    const auto void_type = types.void_type();
    auto* callee = module.add_function("callee", types.function_type(void_type, {}),
                                       Linkage::External, true);
    auto* caller = module.add_function("caller", types.function_type(i32, {}),
                                      Linkage::External);
    auto* entry = caller->add_block("entry");
    auto* normal = caller->add_block("normal");
    auto* pad = caller->add_block("pad");

    IRBuilder builder(types);
    builder.set_insert_point(entry);
    builder.create_invoke(callee, {}, void_type, normal, pad);
    builder.set_insert_point(normal);
    builder.create_ret(module.constant_int(i32, 7));
    builder.set_insert_point(pad);
    auto* landing = builder.create_landingpad("exception");
    builder.create_resume(landing);

    Verifier verifier;
    std::string error;
    CHECK(verifier.verify(module, error));
    CHECK(error.empty());

    std::ostringstream out;
    print_module(module, out);
    CHECK(out.str().find("invoke void @callee() to label %normal unwind label %pad") !=
          std::string::npos);
    CHECK(out.str().find("landingpad ptr<i8>") != std::string::npos);
    CHECK(out.str().find("resume %exception") != std::string::npos);
}

TEST_CASE("IR printer is deterministic") {
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    builder.set_insert_point(fixture.entry);
    auto* sum = builder.create_add(fixture.left, fixture.right, "sum");
    builder.create_ret(sum);

    std::ostringstream first;
    std::ostringstream second;
    print_module(fixture.module, first);
    print_module(fixture.module, second);
    CHECK(first.str() == second.str());
}

TEST_CASE("IR types and constants print structurally") {
    Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto pointer = module.types().pointer_type(i32);
    const auto array = module.types().array_type(i32, 3);
    CHECK(type_to_string(i32) == "i32");
    CHECK(type_to_string(pointer) == "ptr<i32>");
    CHECK(type_to_string(array) == "[3 x i32]");
    CHECK(type_to_string(module.types().bool_type()) == "i1");
    CHECK(type_to_string(module.constant_int(i32, 7)->type) == "i32");
}

TEST_CASE("A function type records its declared noexcept specification") {
    // The specification is part of the function type, so a pointer to a
    // non-throwing function and a pointer to a potentially throwing one are
    // different IR types and a conversion between them is explicit (ADR 0068
    // amendment 2026-12-01). The printer exposes the difference.
    Module module(krc::target::TargetId::Kr32);
    const auto i32 = module.types().int_type(32);
    const auto throwing = module.types().function_type(i32, {});
    const auto non_throwing =
        module.types().function_type(i32, {}, false, false, true);
    CHECK_FALSE(throwing->is_noexcept);
    CHECK(non_throwing->is_noexcept);
    CHECK_FALSE(same_type(throwing, non_throwing));
    CHECK(same_type(non_throwing,
                    module.types().function_type(i32, {}, false, false, true)));
    CHECK(type_to_string(throwing) == "fn() -> i32");
    CHECK(type_to_string(non_throwing) == "fn() noexcept -> i32");
}

TEST_CASE("IR accepts a typed byte image and rejects a malformed one") {
    // A ConstantDataArray is the data-section image of its own type (ADR 0072),
    // not only an i8 array: a floating scalar or a record whose constants are
    // data has to be representable, and the verifier has to reject a wrong
    // length or a pointer that would need a relocation.
    {
        Module module(krc::target::TargetId::Kr32);
        const auto f64 = module.types().float_type(64);
        auto* global = module.add_global("image", f64, false, 1);
        global->initializer = module.constant_data_array(
            f64, {0, 0, 0, 0, 0, 0, 0x12, 0x40});
        Verifier verifier;
        std::string error;
        CHECK(verifier.verify(module, error));
        CHECK(error.empty());
    }
    {
        Module module(krc::target::TargetId::Kr32);
        const auto f32 = module.types().float_type(32);
        const auto f64 = module.types().float_type(64);
        const auto record =
            module.types().struct_type("Image", {f32, f64});
        auto* global = module.add_global("image", record, false, 1);
        global->initializer = module.constant_data_array(
            record, {0, 0, 0x20, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x40});
        Verifier verifier;
        std::string error;
        CHECK(verifier.verify(module, error));
        CHECK(error.empty());
    }
    {
        // Four bytes cannot fill an f64.
        Module module(krc::target::TargetId::Kr32);
        const auto f64 = module.types().float_type(64);
        auto* global = module.add_global("image", f64, false, 1);
        global->initializer = module.constant_data_array(f64, {0, 0, 0x20, 0x40});
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("data-array constant") != std::string::npos);
    }
    {
        // A record with a pointer field is not a byte image: the word needs a
        // relocation the data-array form cannot carry.
        Module module(krc::target::TargetId::Kr32);
        const auto i32 = module.types().int_type(32);
        const auto record = module.types().struct_type(
            "PointerImage", {module.types().pointer_type(i32)});
        auto* global = module.add_global("image", record, false, 1);
        global->initializer = module.constant_data_array(record, {0, 0, 0, 0});
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("data-array constant") != std::string::npos);
    }
}

TEST_CASE("i1 occupies one storage byte in a data image") {
    // A bool is a one-byte object (ADR 0082): a data image may be an i1 scalar,
    // an i1 array, a record with a bool field or a union containing a bool, and
    // the verifier counts one byte for each i1. Before this rule the data-section
    // size of i1 was zero, so every bool-containing image was rejected.
    {
        Module module(krc::target::TargetId::Kr32);
        auto& types = module.types();
        const auto bool_type = types.bool_type();
        const auto i32 = types.int_type(32);
        const auto i64 = types.int_type(64);
        const auto u8 = types.int_type(8, false);
        const auto bool_array = types.array_type(bool_type, 3);
        const auto pair = types.struct_type("BoolPair", {bool_type, i32});
        const auto triple =
            types.struct_type("BoolTriple", {bool_type, bool_type, u8});
        const auto wide_union =
            types.union_type("BoolWord", {bool_type, i64});

        auto* scalar = module.add_global("scalar", bool_type, false, 1);
        scalar->initializer =
            module.constant_data_array(bool_type, {1});
        auto* array = module.add_global("array", bool_array, false, 1);
        array->initializer =
            module.constant_data_array(bool_array, {1, 0, 1});
        auto* record = module.add_global("record", pair, false, 4);
        record->initializer = module.constant_data_array(
            pair, {1, 0, 0, 0, 2, 0, 0, 0});
        auto* triple_global = module.add_global("triple", triple, false, 1);
        triple_global->initializer =
            module.constant_data_array(triple, {1, 0, 0x5A});
        auto* union_global = module.add_global("word", wide_union, false, 8);
        union_global->initializer = module.constant_data_array(
            wide_union, {1, 0, 0, 0, 0, 0, 0, 0});

        Verifier verifier;
        std::string error;
        CHECK(verifier.verify(module, error));
        CHECK(error.empty());
    }
    {
        // A zero-byte bool, or a bool array one byte short, cannot fill its
        // type's storage.
        Module module(krc::target::TargetId::Kr32);
        auto& types = module.types();
        const auto bool_type = types.bool_type();
        auto* scalar = module.add_global("scalar", bool_type, false, 1);
        scalar->initializer =
            module.constant_data_array(bool_type, {});
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("data-array constant") != std::string::npos);
    }
    {
        Module module(krc::target::TargetId::Kr32);
        auto& types = module.types();
        const auto bool_type = types.bool_type();
        const auto bool_array = types.array_type(bool_type, 3);
        auto* global = module.add_global("array", bool_array, false, 1);
        global->initializer =
            module.constant_data_array(bool_array, {1, 0});
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("data-array constant") != std::string::npos);
    }
    {
        // `struct { i1, i32 }` lays the i32 at offset four: the eight-byte image
        // needs the bool byte and its three padding bytes.
        Module module(krc::target::TargetId::Kr32);
        auto& types = module.types();
        const auto bool_type = types.bool_type();
        const auto i32 = types.int_type(32);
        const auto pair = types.struct_type("BoolPair", {bool_type, i32});
        auto* global = module.add_global("record", pair, false, 4);
        global->initializer = module.constant_data_array(
            pair, {1, 0, 0, 0, 2, 0, 0});
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("data-array constant") != std::string::npos);
    }
}

TEST_CASE("an unsigned integer type is canonical by width") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    for (const auto bits : {8u, 16u, 32u, 64u}) {
        CHECK(types.int_type(bits, false) == types.int_type(bits, false));
        CHECK(types.int_type(bits, true) == types.int_type(bits, true));
        CHECK(types.int_type(bits, false) != types.int_type(bits, true));
    }
    CHECK(types.int_type(16, false) != types.int_type(32, false));
    // The one-bit unsigned integer is the boolean type, not a second type.
    CHECK(types.int_type(1, false) == types.bool_type());
}

TEST_CASE("load forwarding reads two unsigned integer types as the same type") {
    // A store whose value is a fresh `unsigned i32` (the result of an arithmetic
    // instruction) into a local whose alloca was typed by another `int_type`
    // call is forwarded only when the two unsigned type pointers are the same.
    // Before the type context interned unsigned widths the pass refused it and
    // the load survived as a frame round trip.
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto u32 = types.int_type(32, false);
    const auto other_u32 = types.int_type(32, false);
    REQUIRE(u32 == other_u32);
    auto* function = module.add_function(
        "read", types.function_type(u32, {u32}), Linkage::External);
    auto* value = function->add_parameter(u32, "value");
    auto* entry = function->add_block("entry");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* home = builder.create_alloca(other_u32, 0, "x.addr");
    auto* sum = builder.create_add(value, module.constant_int(u32, 1), "sum");
    builder.create_store(sum, home);
    auto* load = builder.create_load(other_u32, home, false, 0, "reload");
    builder.create_ret(load);

    const auto change = eliminate_redundant_loads(module);
    CHECK(change.instructions_removed >= 1);
    std::ostringstream out;
    print_module(module, out);
    CHECK(out.str().find("load i32") == std::string::npos);
    CHECK(out.str().find("ret i32 %sum") != std::string::npos);
}

TEST_CASE("IR constant folding right-shifts unsigned words logically") {
    const auto expect_fold = [](unsigned bits, bool is_signed, Opcode opcode,
                                std::int64_t left, std::int64_t right,
                                std::int64_t expected) {
        const auto folded =
            fold_constant_shift(bits, is_signed, opcode, left, right);
        REQUIRE(folded.has_value());
        CHECK(*folded == expected);
    };

    // i32 unsigned 0xFEDCBA98: 4275878552 or its negative 64-bit representation
    // -19088744 both name the same low 32 bits; the shift zero-extends them.
    expect_fold(32, false, Opcode::LShr, 0xFEDCBA98ll, 13, 521957);
    expect_fold(32, false, Opcode::LShr, -19088744, 13, 521957);
    expect_fold(32, false, Opcode::LShr, 0xFEDCBA98ll, 19, 8155);
    expect_fold(32, false, Opcode::LShr, 0xFEDCBA98ll, 1, 0x7F6E5D4Cll);
    expect_fold(32, false, Opcode::LShr, 0xFEDCBA98ll, 31, 1);
    expect_fold(32, false, Opcode::LShr, 0xFFFFFFFFll, 31, 1);
    expect_fold(32, false, Opcode::LShr, 0x80000000ll, 31, 1);

    // i64 unsigned: the 64-bit path was already unsigned; keep it pinned.
    expect_fold(64, false, Opcode::LShr,
                static_cast<std::int64_t>(0xFEDCBA9876543210ull), 32,
                0xFEDCBA98ll);
    expect_fold(64, false, Opcode::LShr, -1, 63, 1);
    expect_fold(64, false, Opcode::LShr,
                std::numeric_limits<std::int64_t>::min(), 63, 1);
}

TEST_CASE("IR constant folding right-shifts signed words arithmetically") {
    const auto expect_fold = [](unsigned bits, Opcode opcode,
                                std::int64_t left, std::int64_t right,
                                std::int64_t expected) {
        const auto folded = fold_constant_shift(bits, true, opcode, left, right);
        REQUIRE(folded.has_value());
        CHECK(*folded == expected);
    };

    // i32 signed: -1985229329 is 0x89ABCDEF; shifts fill with the sign bit.
    expect_fold(32, Opcode::AShr, -1985229329, 13, -242338);
    expect_fold(32, Opcode::AShr, -1985229329, 19, -3787);
    expect_fold(32, Opcode::AShr, -8, 1, -4);
    expect_fold(32, Opcode::AShr, std::numeric_limits<std::int32_t>::min(), 31, -1);

    // i64 signed.
    expect_fold(64, Opcode::AShr, -8, 1, -4);
    expect_fold(64, Opcode::AShr, std::numeric_limits<std::int64_t>::min(), 63, -1);

    // The pass folds only 32/64-bit integer instructions; i8/i16 constant
    // shifts stay in IR for the backend, so the shifted value must not be
    // replaced by a wrongly sign-extended 32/64-bit constant here.
    CHECK_FALSE(fold_constant_shift(8, true, Opcode::AShr, -128, 1).has_value());
    CHECK_FALSE(fold_constant_shift(16, true, Opcode::AShr, -32768, 1).has_value());
    CHECK_FALSE(fold_constant_shift(8, false, Opcode::LShr, 0x80, 1).has_value());
    CHECK_FALSE(fold_constant_shift(16, false, Opcode::LShr, 0x8000, 1).has_value());
    CHECK_FALSE(fold_constant_shift(8, false, Opcode::Shl, 1, 7).has_value());
    CHECK_FALSE(fold_constant_shift(16, false, Opcode::Shl, 1, 15).has_value());
}

TEST_CASE("IR constant folding left-shifts keep only their width") {
    const auto folded32 =
        fold_constant_shift(32, true, Opcode::Shl, 1, 31);
    REQUIRE(folded32.has_value());
    CHECK(*folded32 == std::numeric_limits<std::int32_t>::min());

    const auto folded_unsigned =
        fold_constant_shift(32, false, Opcode::Shl, 0xFEDCBA98ll, 1);
    REQUIRE(folded_unsigned.has_value());
    CHECK((static_cast<std::uint64_t>(*folded_unsigned) & 0xFFFFFFFFull) ==
          0xFDB97530ull);

    const auto folded64 = fold_constant_shift(64, false, Opcode::Shl, 1, 63);
    REQUIRE(folded64.has_value());
    CHECK(*folded64 == std::numeric_limits<std::int64_t>::min());
}

TEST_CASE("The verifier rejects integer casts whose width direction is wrong") {
    const auto verify_cast = [](Opcode opcode, unsigned from_bits,
                                unsigned to_bits) {
        Module module(krc::target::TargetId::Kr32);
        auto& types = module.types();
        const auto from = types.int_type(from_bits);
        const auto to = types.int_type(to_bits);
        auto* function = module.add_function(
            "cast", types.function_type(to, {from}), Linkage::External);
        auto* input = function->add_parameter(from, "input");
        auto* entry = function->add_block("entry");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* cast = builder.create(opcode, to, {input}, "cast");
        builder.create_ret(cast);
        Verifier verifier;
        std::string error;
        return verifier.verify(module, error) ? std::string{} : error;
    };
    // A zext/sext must widen and a trunc must narrow; the old check only
    // required integer types on both sides.
    const auto narrow_zext = verify_cast(Opcode::ZExt, 64, 32);
    CHECK(narrow_zext.find("zext") != std::string::npos);
    const auto narrow_sext = verify_cast(Opcode::SExt, 64, 32);
    CHECK(narrow_sext.find("sext") != std::string::npos);
    const auto wide_trunc = verify_cast(Opcode::Trunc, 32, 64);
    CHECK(wide_trunc.find("trunc") != std::string::npos);
    CHECK_FALSE(verify_cast(Opcode::ZExt, 32, 32).empty());
    CHECK_FALSE(verify_cast(Opcode::SExt, 32, 32).empty());
    CHECK_FALSE(verify_cast(Opcode::Trunc, 32, 32).empty());
    CHECK(verify_cast(Opcode::ZExt, 32, 64).empty());
    CHECK(verify_cast(Opcode::SExt, 32, 64).empty());
    CHECK(verify_cast(Opcode::Trunc, 64, 32).empty());
}

TEST_CASE("fold_identity_casts resolves a chain before erasing the casts") {
    // A phi at the top of the block names the tail of a three-cast chain. The
    // single-level rewrite turned that incoming value into the middle cast,
    // then erased all three and left the phi pointing at a removed instruction.
    FunctionFixture fixture;
    IRBuilder builder(fixture.module.types());
    const auto i32 = fixture.module.types().int_type(32);
    auto* loop = fixture.function->add_block("loop");
    auto* exit = fixture.function->add_block("exit");
    builder.set_insert_point(fixture.entry);
    builder.create_br(loop);
    builder.set_insert_point(loop);
    auto* value = builder.create_phi(i32, "value");
    auto* next = builder.create_add(value, fixture.module.constant_int(i32, 1), "next");
    auto* first = builder.create(Opcode::BitCast, i32, {next}, "id1");
    auto* second = builder.create(Opcode::BitCast, i32, {first}, "id2");
    auto* third = builder.create(Opcode::BitCast, i32, {second}, "id3");
    auto* condition = builder.create_icmp(ICmpPredicate::Slt, third,
                                          fixture.module.constant_int(i32, 10),
                                          "condition");
    value->incoming.push_back({fixture.left, fixture.entry});
    value->incoming.push_back({third, loop});
    builder.create_cond_br(condition, loop, exit);
    builder.set_insert_point(exit);
    builder.create_ret(value);

    Verifier verifier;
    std::string error;
    REQUIRE(verifier.verify(fixture.module, error));
    const auto change = fold_identity_casts(fixture.module);
    CHECK(change.instructions_removed == 3);
    CHECK(verifier.verify(fixture.module, error));
    std::ostringstream out;
    print_module(fixture.module, out);
    const auto text = out.str();
    CHECK(text.find("bitcast") == std::string::npos);
    CHECK(text.find("%next") != std::string::npos);
}

TEST_CASE("The verifier rejects a phi incoming from a non-predecessor block") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    auto* function = module.add_function(
        "choose", types.function_type(i32, {i32}), Linkage::External);
    auto* flag = function->add_parameter(i32, "flag");
    auto* entry = function->add_block("entry");
    auto* left = function->add_block("left");
    auto* right = function->add_block("right");
    auto* join = function->add_block("join");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* condition = builder.create_icmp(ICmpPredicate::Ne, flag,
                                          module.constant_int(i32, 0), "condition");
    builder.create_cond_br(condition, left, right);
    builder.set_insert_point(left);
    builder.create_br(join);
    builder.set_insert_point(right);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* merged = builder.create_phi(i32, "merged");
    // `entry` is not a predecessor of join; right is missing from the edges.
    merged->incoming.push_back({module.constant_int(i32, 1), left});
    merged->incoming.push_back({module.constant_int(i32, 2), entry});
    builder.create_ret(merged);

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(module, error));
    CHECK(error.find("predecessor") != std::string::npos);
}

TEST_CASE("The verifier validates switch successors, defaults and duplicate cases") {
    const auto build = [](Module& module, bool duplicate_cases,
                          bool extra_successor) -> Instruction* {
        auto& types = module.types();
        const auto i32 = types.int_type(32);
        auto* function = module.add_function(
            "pick", types.function_type(i32, {i32}), Linkage::External);
        auto* flag = function->add_parameter(i32, "flag");
        auto* entry = function->add_block("entry");
        auto* default_block = function->add_block("default");
        auto* case_block = function->add_block("case");
        IRBuilder builder(types);
        builder.set_insert_point(entry);
        auto* sw = builder.create_switch(flag, default_block);
        sw->switch_cases.push_back({module.constant_int(i32, 1), case_block});
        if (duplicate_cases) {
            sw->switch_cases.push_back({module.constant_int(i32, 1), case_block});
        }
        if (extra_successor) {
            sw->successors.push_back(case_block);
        }
        builder.set_insert_point(default_block);
        builder.create_ret(module.constant_int(i32, 0));
        builder.set_insert_point(case_block);
        builder.create_ret(module.constant_int(i32, 1));
        return sw;
    };
    {
        Module module(krc::target::TargetId::Kr32);
        static_cast<void>(build(module, false, false));
        Verifier verifier;
        std::string error;
        CHECK(verifier.verify(module, error));
        CHECK(error.empty());
    }
    {
        Module module(krc::target::TargetId::Kr32);
        static_cast<void>(build(module, false, true));
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("switch") != std::string::npos);
    }
    {
        Module module(krc::target::TargetId::Kr32);
        static_cast<void>(build(module, true, false));
        Verifier verifier;
        std::string error;
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("duplicate") != std::string::npos);
    }
    {
        Module module(krc::target::TargetId::Kr32);
        auto* sw = build(module, false, false);
        Verifier verifier;
        std::string error;
        auto* pick = sw->parent->parent;
        REQUIRE(pick != nullptr);
        // A successor that is not the switch's default is not a valid shape.
        sw->successors.front() = pick->blocks.back().get();
        CHECK_FALSE(verifier.verify(module, error));
        CHECK(error.find("switch") != std::string::npos);
    }
}

TEST_CASE("empty block elimination rewrites switch targets before erasing blocks") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    auto* function = module.add_function(
        "dispatch", types.function_type(i32, {i32}), Linkage::External);
    auto* flag = function->add_parameter(i32, "flag");
    auto* entry = function->add_block("entry");
    auto* default_empty = function->add_block("default.empty");
    auto* case_empty = function->add_block("case.empty");
    auto* join = function->add_block("join");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* sw = builder.create_switch(flag, default_empty);
    sw->switch_cases.push_back({module.constant_int(i32, 1), case_empty});
    builder.set_insert_point(default_empty);
    builder.create_br(join);
    builder.set_insert_point(case_empty);
    builder.create_br(join);
    builder.set_insert_point(join);
    builder.create_ret(module.constant_int(i32, 7));

    Verifier verifier;
    std::string error;
    REQUIRE(verifier.verify(module, error));
    const auto change = empty_block_elimination(module);
    CHECK(change.instructions_removed == 2);
    CHECK(verifier.verify(module, error));
    REQUIRE(sw->default_successor == join);
    REQUIRE(sw->switch_cases.size() == 1);
    CHECK(sw->switch_cases.front().second == join);
    CHECK(function->blocks.size() == 2);
}

TEST_CASE("The verifier rejects an entry block with a predecessor") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    auto* function = module.add_function(
        "loop", types.function_type(i32, {}), Linkage::External);
    auto* entry = function->add_block("entry");
    auto* body = function->add_block("body");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    builder.create_br(body);
    builder.set_insert_point(body);
    builder.create_br(entry);

    Verifier verifier;
    std::string error;
    CHECK_FALSE(verifier.verify(module, error));
    CHECK(error.find("entry block") != std::string::npos);
}
