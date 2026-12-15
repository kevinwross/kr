#include <cstdint>
#include <ostream>
#include <string>
#include <unordered_set>
#include <vector>

#include "backend/register_allocator.h"
#include "backend/peephole.h"
#include "doctest.h"
#include "ir/ir.h"

using krc::ir::Function;
using krc::ir::IRBuilder;
using krc::ir::Linkage;
using krc::ir::Module;
using krc::ir::TypeContext;

namespace {

struct Fixture {
    Module module;
    Function* function = nullptr;
    TypeContext* types = nullptr;
    IRBuilder builder;

    Fixture() : types(&module.types()), builder(module.types()) {
        auto* function_type = types->function_type(types->int_type(32),
                                                   {types->int_type(32), types->int_type(32)},
                                                   false);
        function = module.add_function("f", function_type, Linkage::External, false);
        function->add_parameter(types->int_type(32), "a");
        function->add_parameter(types->int_type(32), "b");
        auto* entry = function->add_block("entry");
        builder.set_insert_point(entry);
    }
};

}  // namespace

TEST_CASE("graph-colouring allocator maps a two-colourable function") {
    Fixture fixture;
    auto* left = fixture.function->parameters[0].get();
    auto* right = fixture.function->parameters[1].get();
    auto* sum = fixture.builder.create_add(left, right, "sum");
    auto* total = fixture.builder.create_add(sum, left, "total");
    fixture.builder.create_ret(total);

    krc::backend::RegisterAllocation allocation;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::allocate_registers(*fixture.function, {0, 1}, allocation,
                                                     error),
                    error);
    CHECK(allocation.spilled.empty());
    CHECK(allocation.registers.size() == 4);
    REQUIRE(allocation.registers.count(left) == 1);
    REQUIRE(allocation.registers.count(sum) == 1);
    CHECK(allocation.registers.at(left) != allocation.registers.at(sum));

    for (const auto& [value, reg] : allocation.registers) {
        static_cast<void>(value);
        CHECK(reg <= 1);
    }
}

TEST_CASE("graph-colouring allocator reports spills under pressure") {
    Fixture fixture;
    auto* left = fixture.function->parameters[0].get();
    auto* right = fixture.function->parameters[1].get();
    auto* third = fixture.builder.create_add(left, right, "third");
    auto* first_sum = fixture.builder.create_add(left, third, "first_sum");
    auto* second_sum = fixture.builder.create_add(left, right, "second_sum");
    auto* total = fixture.builder.create_add(first_sum, second_sum, "total");
    fixture.builder.create_ret(total);

    krc::backend::RegisterAllocation allocation;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::allocate_registers(*fixture.function, {0}, allocation, error),
                    error);
    CHECK_FALSE(allocation.spilled.empty());
}

TEST_CASE("allocator ignores values outside the eligible set") {
    Fixture fixture;
    auto* types = fixture.types;
    auto* left = fixture.function->parameters[0].get();
    auto* right = fixture.function->parameters[1].get();

    // Three values the KR32 backend never colours: an alloca whose address is
    // live across the eligible value, a wide integer value, and a phi at a join.
    auto* slot = fixture.builder.create_alloca(types->int_type(32), 0, "x.addr");
    fixture.builder.create_store(left, slot);
    const auto i64 = types->int_type(64);
    auto* wide = fixture.builder.create_add(
        fixture.module.constant_int(i64, 1), fixture.module.constant_int(i64, 2),
        "wide");
    static_cast<void>(fixture.builder.create_add(wide, wide, "wide.use"));
    auto* loaded =
        fixture.builder.create_load(types->int_type(32), slot, false, 0, "loaded");
    auto* loaded_again =
        fixture.builder.create_load(types->int_type(32), slot, false, 0, "loaded.again");
    auto* then_block = fixture.function->add_block("then");
    auto* else_block = fixture.function->add_block("else");
    auto* join = fixture.function->add_block("join");
    fixture.builder.create_cond_br(loaded, then_block, else_block);
    fixture.builder.set_insert_point(then_block);
    auto* then_value = fixture.builder.create_add(loaded, left, "then.value");
    fixture.builder.create_br(join);
    fixture.builder.set_insert_point(else_block);
    auto* else_value = fixture.builder.create_add(loaded, right, "else.value");
    fixture.builder.create_br(join);
    fixture.builder.set_insert_point(join);
    auto* merged = fixture.builder.create_phi(types->int_type(32), "merged");
    merged->incoming.push_back({then_value, then_block});
    merged->incoming.push_back({else_value, else_block});
    auto* total = fixture.builder.create_add(merged, loaded_again, "total");
    fixture.builder.create_ret(total);

    // Without a filter every value is tracked, so the excluded values occupy
    // allocation state alongside the one eligible value.
    krc::backend::RegisterAllocation unfiltered;
    std::string error;
    REQUIRE_MESSAGE(krc::backend::allocate_registers(*fixture.function, {12}, unfiltered,
                                                     error),
                    error);
    CHECK(unfiltered.registers.size() + unfiltered.spilled.size() > 1);
    CHECK((unfiltered.registers.count(slot) != 0 || unfiltered.spilled.count(slot) != 0 ||
           unfiltered.registers.count(wide) != 0 || unfiltered.spilled.count(wide) != 0 ||
           unfiltered.registers.count(merged) != 0 ||
           unfiltered.spilled.count(merged) != 0));

    // With the eligible set naming only `loaded`, the alloca, wide value and phi
    // are invisible: they take no colour and cannot push it to a spill, so the
    // one allowed register goes to the eligible value.
    std::unordered_set<const krc::ir::Value*> eligible{loaded};
    krc::backend::RegisterAllocation filtered;
    REQUIRE_MESSAGE(krc::backend::allocate_registers(*fixture.function, {12}, filtered,
                                                     error, &eligible),
                    error);
    REQUIRE(filtered.registers.size() == 1);
    REQUIRE(filtered.registers.count(loaded) == 1);
    CHECK(filtered.registers.at(loaded) == 12u);
    CHECK(filtered.spilled.empty());
    CHECK(filtered.registers.count(slot) == 0);
    CHECK(filtered.registers.count(wide) == 0);
    CHECK(filtered.registers.count(merged) == 0);
    CHECK(filtered.spilled.count(slot) == 0);
    CHECK(filtered.spilled.count(wide) == 0);
    CHECK(filtered.spilled.count(merged) == 0);
}

TEST_CASE("peephole removes identity and zero-strength operations") {
    const auto input = std::string("        MOV R0, R0\n"
                                   "        ADD R1, R1, #0\n"
                                   "        MUL R2, R2, #1\n"
                                   "        ADD R3, R3, #2\n"
                                   "        SHL R4, R4, #1\n");
    const auto output = krc::backend::peephole(input);
    CHECK(output.find("MOV R0, R0") == std::string::npos);
    CHECK(output.find("ADD R1, R1, #0") == std::string::npos);
    CHECK(output.find("MUL R2, R2, #1") == std::string::npos);
    CHECK(output.find("ADD R3, R3, #2") != std::string::npos);
    CHECK(output.find("SHL R4, R4, #1") != std::string::npos);
}

TEST_CASE("copy propagation removes a redundant move chain") {
    const auto input = std::string("        MOV R0, R13\n"
                                   ".Ldbg.f.0:\n"
                                   "        MOV R13, R0\n"
                                   "        MOV R14, R13\n"
                                   "        MOV R0, R14\n"
                                   "        CALL f\n"
                                   "        MOV R0, R13\n"
                                   "        RET\n");
    const auto output = krc::backend::propagate_copies(input);
    CHECK(output.find("MOV R13, R0") == std::string::npos);
    CHECK(output.find("MOV R0, R14") == std::string::npos);
    std::size_t kept = 0;
    for (auto at = output.find("MOV R0, R13"); at != std::string::npos;
         at = output.find("MOV R0, R13", at + 1)) {
        ++kept;
    }
    CHECK(kept == 2);
}

TEST_CASE("copy propagation invalidates an integer conversion destination") {
    const auto input = std::string("        MOV R13, R0\n"
                                   "        FCVT.W.D R0, F0\n"
                                   "        MOV R13, R0\n");
    const auto output = krc::backend::propagate_copies(input);
    std::size_t kept = 0;
    for (auto at = output.find("MOV R13, R0"); at != std::string::npos;
         at = output.find("MOV R13, R0", at + 1)) {
        ++kept;
    }
    CHECK(kept == 2);
}

TEST_CASE("store-to-load forwarding drops a frame reload") {
    const auto input = std::string("        STORE [R7 + 104], R0\n"
                                   ".Ldbg.f.1:\n"
                                   "        LOAD R0, [R7 + 104]\n"
                                   "        STORE [R7 + 108], R1\n"
                                   ".Lf.bb1:\n"
                                   "        LOAD R1, [R7 + 108]\n");
    const auto output = krc::backend::forward_store_loads(input);
    CHECK(output.find("LOAD R0, [R7 + 104]") == std::string::npos);
    CHECK(output.find("LOAD R1, [R7 + 108]") != std::string::npos);
    CHECK(output.find("STORE [R7 + 104], R0") != std::string::npos);
}

TEST_CASE("store-to-load forwarding crosses the IR entry label") {
    const auto input = std::string("        STORE [R7 + 8], R0\n"
                                   ".Lf.entry:\n"
                                   ".Ldbg.f.0:\n"
                                   "        LOAD R0, [R7 + 8]\n"
                                   "        STORE [R7 + 12], R0\n");
    const auto output = krc::backend::forward_store_loads(input);
    CHECK(output.find("LOAD R0, [R7 + 8]") == std::string::npos);
    CHECK(output.find("STORE [R7 + 12], R0") != std::string::npos);
}

TEST_CASE("store-to-load forwarding rewrites a cross-register reload") {
    const auto input = std::string("        STORE [R7 + 104], R0\n"
                                   ".Ldbg.f.1:\n"
                                   "        LOAD R1, [R7 + 104]\n");
    const auto output = krc::backend::forward_store_loads(input);
    CHECK(output.find("LOAD R1, [R7 + 104]") == std::string::npos);
    CHECK(output.find("MOV R1, R0") != std::string::npos);
}

TEST_CASE("store-source coalescing removes a dead move into R0") {
    const auto input = std::string("        MOV R0, R15\n"
                                   "        STORE [R7 + 4], R0\n"
                                   "        MOV R0, #1\n"
                                   "        MOV R0, R14\n"
                                   "        STORE [R7 + 8], R0\n"
                                   "        MOV R1, R0\n");
    const auto output = krc::backend::coalesce_store_sources(input);
    CHECK(output.find("STORE [R7 + 4], R15") != std::string::npos);
    CHECK(output.find("STORE [R7 + 8], R14") == std::string::npos);
    CHECK(output.find("MOV R0, R14") != std::string::npos);
}

TEST_CASE("argument producer coalescing rewrites both call arguments") {
    const auto input = std::string("        MOV R13, R8\n"
                                   ".Ldbg.f.1:\n"
                                   "        LEA R14, [.str]\n"
                                   ".Ldbg.f.2:\n"
                                   "        MOV R0, R13\n"
                                   "        MOV R1, R14\n"
                                   "        CALL Console_line\n");
    const auto output = krc::backend::coalesce_argument_producers(input);
    CHECK(output.find("MOV R0, R8") != std::string::npos);
    CHECK(output.find("LEA R1, [.str]") != std::string::npos);
    CHECK(output.find("MOV R0, R13") == std::string::npos);
    CHECK(output.find("MOV R1, R14") == std::string::npos);
}

TEST_CASE("store-source coalescing handles subword stores") {
    const auto input = std::string("        MOV R0, R15\n"
                                   "        STORE8 [R7 + 4], R0\n"
                                   "        MOV R0, #1\n");
    const auto output = krc::backend::coalesce_store_sources(input);
    CHECK(output.find("STORE8 [R7 + 4], R15") != std::string::npos);
    CHECK(output.find("MOV R0, R15") == std::string::npos);
}

TEST_CASE("global dead-move removal keeps call argument setup") {
    const auto input = std::string("        MOV R4, R1\n"
                                   "        MOV R5, R2\n"
                                   "        CALL target\n"
                                   "        MOV R0, #0\n"
                                   "        RET\n");
    const auto output = krc::backend::remove_dead_moves_across_blocks(input);
    CHECK(output.find("MOV R4, R1") != std::string::npos);
    CHECK(output.find("MOV R5, R2") != std::string::npos);
}

TEST_CASE("global dead-move removal drops a dead block-local move") {
    const auto input = std::string("        MOV R2, R3\n"
                                   "        MOV R0, #0\n"
                                   "        RET\n");
    const auto output = krc::backend::remove_dead_moves_across_blocks(input);
    CHECK(output.find("MOV R2, R3") == std::string::npos);
}

TEST_CASE("move-arithmetic combining folds the two-address form") {
    const auto input = std::string("        MOV R0, R8\n"
                                   ".Ldbg.f.1:\n"
                                   "        ADD R0, R0, #12\n"
                                   "        MOV R1, R9\n"
                                   "        ADD R2, R2, R1\n");
    const auto output = krc::backend::combine_move_arithmetic(input);
    CHECK(output.find("MOV R0, R8") == std::string::npos);
    CHECK(output.find("ADD R0, R8, #12") != std::string::npos);
    CHECK(output.find("MOV R1, R9") != std::string::npos);
}

TEST_CASE("move-arithmetic combining rewrites a repeated destination operand") {
    const auto input = std::string("        MOV R0, R8\n"
                                   "        ADD R0, R0, R0\n");
    const auto output = krc::backend::combine_move_arithmetic(input);
    CHECK(output.find("ADD R0, R8, R8") != std::string::npos);
}

TEST_CASE("address coalescing forwards into a load") {
    const auto input = std::string("        MOV R1, R14\n"
                                   "        LOAD R0, [R1 + 4]\n"
                                   "        MOV R2, R15\n"
                                   "        LOAD R3, [R2]\n"
                                   "        ADD R4, R2, #0\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_store_addresses(input);
    CHECK(output.find("LOAD R0, [R14 + 4]") != std::string::npos);
    CHECK(output.find("MOV R1, R14") == std::string::npos);
    CHECK(output.find("MOV R2, R15") != std::string::npos);
    CHECK(output.find("LOAD R3, [R15]") != std::string::npos);
}

TEST_CASE("address arithmetic folds into the store when the base survives") {
    const auto input = std::string("        ADD R13, R12, #4\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R13], R0\n"
                                   "        ADD R13, R12, #8\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R13], R0\n"
                                   "        RET\n");
    const auto output = krc::backend::fold_address_arithmetic(input);
    CHECK(output.find("        STORE [R12 + 4], R0") != std::string::npos);
    CHECK(output.find("STORE [R12 + 8], R0") != std::string::npos);
    CHECK(output.find("ADD R13, R12, #4") == std::string::npos);
    CHECK(output.find("ADD R13, R12, #8") == std::string::npos);
}

TEST_CASE("address arithmetic folds across a function epilogue label") {
    const auto input = std::string("        ADD R13, R12, #8\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R13], R0\n"
                                   ".Lf.ret:\n"
                                   "        RET\n");
    const auto output = krc::backend::fold_address_arithmetic(input);
    CHECK(output.find("STORE [R12 + 8], R0") != std::string::npos);
    CHECK(output.find("ADD R13, R12, #8") == std::string::npos);
}

TEST_CASE("address fold moves a clobbering value to a dead scratch register") {
    const auto input = std::string("        MOV R13, R0\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R13 + 4], R0\n"
                                   "        RET\n");
    const auto output = krc::backend::fold_address_arithmetic(input);
    CHECK(output.find("[R13 + 4]") == std::string::npos);
    CHECK(output.find("[R0 + 4]") != std::string::npos);
}

TEST_CASE("a repeated constant move is dropped while the register keeps it") {
    const auto input = std::string("        MOV R0, #0\n"
                                   "        STORE [R12], R0\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R12 + 4], R0\n"
                                   "        RET\n");
    const auto output = krc::backend::reuse_constant_registers(input);
    CHECK(output.find("MOV R0, #0") != std::string::npos);
    CHECK(output.find("STORE [R12], R0") != std::string::npos);
    CHECK(output.find("STORE [R12 + 4], R0") != std::string::npos);
    CHECK(output.find("MOV R0, #0\n        STORE [R12 + 4], R0") ==
          std::string::npos);
}

TEST_CASE("address arithmetic stays when the value clobbers the base") {
    const auto input = std::string("        ADD R13, R0, #4\n"
                                   "        MOV R0, #0\n"
                                   "        STORE [R13], R0\n");
    const auto output = krc::backend::fold_address_arithmetic(input);
    CHECK(output.find("ADD R13, R0, #4") != std::string::npos);
    CHECK(output.find("STORE [R13], R0") != std::string::npos);
}

TEST_CASE("address arithmetic stays when a later instruction also reads the base") {
    const auto load_rmw = std::string("        MOV R13, R0\n"
                                      "        LOAD R12, [R13]\n"
                                      "        LOAD R13, [R13 + 4]\n"
                                      "        RET\n");
    const auto load_out = krc::backend::fold_address_arithmetic(load_rmw);
    CHECK(load_out.find("MOV R13, R0") != std::string::npos);
    CHECK(load_out.find("LOAD R12, [R13]") != std::string::npos);
    CHECK(load_out.find("LOAD R13, [R13 + 4]") != std::string::npos);

    const auto alu_rmw = std::string("        MOV R13, R0\n"
                                     "        LOAD R12, [R13]\n"
                                     "        ADD R13, R13, #4\n"
                                     "        RET\n");
    const auto alu_out = krc::backend::fold_address_arithmetic(alu_rmw);
    CHECK(alu_out.find("MOV R13, R0") != std::string::npos);
    CHECK(alu_out.find("LOAD R12, [R13]") != std::string::npos);
    CHECK(alu_out.find("ADD R13, R13, #4") != std::string::npos);

    const auto store_rmw = std::string("        MOV R13, R0\n"
                                       "        STORE [R13], R0\n"
                                       "        LOAD R13, [R13 + 4]\n"
                                       "        RET\n");
    const auto store_out = krc::backend::fold_address_arithmetic(store_rmw);
    CHECK(store_out.find("MOV R13, R0") != std::string::npos);
    CHECK(store_out.find("STORE [R13], R0") != std::string::npos);

    // A pure overwrite still makes the copy dead and folds the access.
    const auto overwrite = std::string("        MOV R13, R0\n"
                                       "        LOAD R12, [R13]\n"
                                       "        MOV R13, #0\n"
                                       "        RET\n");
    const auto overwrite_out = krc::backend::fold_address_arithmetic(overwrite);
    CHECK(overwrite_out.find("MOV R13, R0") == std::string::npos);
    CHECK(overwrite_out.find("LOAD R12, [R0]") != std::string::npos);
}

TEST_CASE("load coalescing loads directly into a dead move destination") {
    const auto input = std::string("        LOAD R12, [R7 + 8]\n"
                                   "        MOV R8, R12\n"
                                   "        LOAD R1, [R7 + 12]\n"
                                   "        MOV R9, R1\n"
                                   "        CMP R1, #0\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_load_moves(input);
    CHECK(output.find("LOAD R8, [R7 + 8]") != std::string::npos);
    CHECK(output.find("LOAD R9, [R7 + 12]") == std::string::npos);
    CHECK(output.find("MOV R9, R1") != std::string::npos);
}

TEST_CASE("load coalescing includes address materialisation") {
    const auto input = std::string("        LEA R10, [R7 + 4]\n"
                                   "        MOV R11, R10\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_load_moves(input);
    CHECK(output.find("LEA R11, [R7 + 4]") != std::string::npos);
    CHECK(output.find("MOV R11, R10") == std::string::npos);
}

TEST_CASE("size coalescing folds a producer into a return move") {
    const auto input = std::string(".Lf.entry:\n"
                                   ".Ldbg.f.0:\n"
                                   "        LOAD R0, [R7 + 8]\n"
                                   "        LOAD R1, [R7 + 12]\n"
                                   "        ADD R12, R0, R1\n"
                                   ".Ldbg.f.1:\n"
                                   "        MOV R0, R12\n"
                                   ".Lf.ret:\n"
                                   "        ADJSP #24\n"
                                   "        POP R7\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_producer_moves(input);
    CHECK(output.find("ADD R0, R0, R1") != std::string::npos);
    CHECK(output.find("MOV R0, R12") == std::string::npos);
}

TEST_CASE("size coalescing keeps a producer read after the move") {
    const auto input = std::string("        ADD R12, R0, R1\n"
                                   "        MOV R2, R12\n"
                                   "        STORE [R7 + 8], R12\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_producer_moves(input);
    CHECK(output.find("ADD R12, R0, R1") != std::string::npos);
    CHECK(output.find("MOV R2, R12") != std::string::npos);
}

TEST_CASE("size coalescing keeps a move whose destination is read between") {
    const auto input = std::string("        ADD R12, R0, R1\n"
                                   "        LOAD R1, [R0]\n"
                                   "        MOV R0, R12\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_producer_moves(input);
    CHECK(output.find("ADD R12, R0, R1") != std::string::npos);
    CHECK(output.find("MOV R0, R12") != std::string::npos);
}

TEST_CASE("load coalescing includes arithmetic results") {
    const auto input = std::string("        ADD R10, R11, #4\n"
                                   "        MOV R12, R10\n"
                                   "        ADD R13, R11, #8\n"
                                   "        MOV R14, R13\n"
                                   "        CMP R13, #0\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_load_moves(input);
    CHECK(output.find("ADD R12, R11, #4") != std::string::npos);
    CHECK(output.find("MOV R12, R10") == std::string::npos);
    CHECK(output.find("MOV R14, R13") != std::string::npos);
}

TEST_CASE("address coalescing covers sized stores") {
    const auto input = std::string("        MOV R1, R14\n"
                                   "        STORE8 [R1], R0\n"
                                   "        RET\n");
    const auto output = krc::backend::coalesce_store_addresses(input);
    CHECK(output.find("STORE8 [R14], R0") != std::string::npos);
    CHECK(output.find("MOV R1, R14") == std::string::npos);
}

TEST_CASE("dead move removal sees an overwrite before any read") {
    const auto input = std::string("        MOV R13, R0\n"
                                   "        ADD R13, R8, #4\n"
                                   "        MOV R14, R0\n"
                                   "        ADD R15, R14, #4\n"
                                   "        RET\n");
    const auto output = krc::backend::remove_dead_moves(input);
    CHECK(output.find("MOV R13, R0") == std::string::npos);
    CHECK(output.find("MOV R14, R0") != std::string::npos);
}
