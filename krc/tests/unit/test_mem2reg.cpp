#include "doctest.h"

#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "ir/ir.h"
#include "ir/passes.h"

using namespace krc::ir;

namespace {

// A function `i32 @pick(i32 %flag, i32 %a, i32 %b)` whose body the caller builds.
struct Fixture {
    krc::ir::Module module{krc::target::TargetId::Kr32};
    krc::ir::Function* function = nullptr;
    krc::ir::Parameter* flag = nullptr;
    krc::ir::Parameter* left = nullptr;
    krc::ir::Parameter* right = nullptr;

    Fixture() {
        const auto i32 = module.types().int_type(32);
        const auto type = module.types().function_type(
            i32, std::vector<krc::ir::TypePtr>{i32, i32, i32});
        function = module.add_function("pick", type, krc::ir::Linkage::External);
        flag = function->add_parameter(i32, "flag");
        left = function->add_parameter(i32, "left");
        right = function->add_parameter(i32, "right");
    }

    [[nodiscard]] bool verifies() {
        krc::ir::Verifier verifier;
        std::string error;
        return verifier.verify(module, error);
    }

    [[nodiscard]] std::string print() {
        std::string text;
        std::ostringstream out;
        krc::ir::print_module(module, out);
        return out.str();
    }

    [[nodiscard]] std::size_t count(const std::string& needle) {
        const auto text = print();
        std::size_t total = 0;
        for (auto at = text.find(needle); at != std::string::npos;
             at = text.find(needle, at + 1)) {
            ++total;
        }
        return total;
    }
};

// A slot stored once per arm and read at the join: the diamond that needs a phi.
void build_diamond(Fixture& fixture) {
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* take_left = fixture.function->add_block("take.left");
    auto* take_right = fixture.function->add_block("take.right");
    auto* join = fixture.function->add_block("join");

    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);

    builder.set_insert_point(take_left);
    builder.create_store(fixture.left, slot);
    builder.create_br(join);

    builder.set_insert_point(take_right);
    builder.create_store(fixture.right, slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);
}

}  // namespace

TEST_CASE("Promoting a diamond leaves a phi and no memory traffic") {
    Fixture fixture;
    build_diamond(fixture);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed == 4);  // alloca, two stores, one load

    CHECK(fixture.verifies());

    const auto text = fixture.print();
    CHECK(text.find("phi") != std::string::npos);
    CHECK(text.find("alloca") == std::string::npos);
    CHECK(text.find("= load") == std::string::npos);
    CHECK(text.find("store") == std::string::npos);
    // The two arms' values are what the join carries.
    CHECK(text.find("%left") != std::string::npos);
    CHECK(text.find("%right") != std::string::npos);
}

TEST_CASE("Promoting a loop puts the back edge in the phi") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* header = fixture.function->add_block("loop");
    auto* exit = fixture.function->add_block("exit");

    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.module.constant_int(i32, 0), slot);
    builder.create_br(header);

    builder.set_insert_point(header);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    auto* next = builder.create_add(read, fixture.module.constant_int(i32, 1), "next");
    builder.create_store(next, slot);
    auto* more = builder.create_icmp(krc::ir::ICmpPredicate::Ugt, next,
                                      fixture.module.constant_int(i32, 9), "more");
    builder.create_cond_br(more, exit, header);

    builder.set_insert_point(exit);
    auto* last = builder.create_load(i32, slot, false, 0, "last");
    builder.create_ret(last);

    REQUIRE(fixture.verifies());
    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed >= 5);
    CHECK(fixture.verifies());
    const auto text = fixture.print();
    CHECK(text.find("phi") != std::string::npos);
    CHECK(text.find("alloca") == std::string::npos);
    CHECK(text.find("= load") == std::string::npos);
}

TEST_CASE("A recorded variable is never promoted") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    // IRGen's name for a source variable: the backend writes a V record for it.
    auto* slot = builder.create_alloca(i32, 0, "named.addr");
    builder.create_store(fixture.left, slot);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);

    REQUIRE(fixture.verifies());
    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.print().find("alloca") != std::string::npos);
    CHECK(fixture.verifies());
}

TEST_CASE("An escaping address is never promoted") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* element = builder.create_gep(i32, slot, {fixture.module.constant_int(i32, 0)},
                                       false, "element");
    auto* read = builder.create_load(i32, element, false, 0, "read");
    builder.create_ret(read);

    REQUIRE(fixture.verifies());
    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
}

TEST_CASE("A load no store reaches is never promoted") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* other = fixture.function->add_block("other");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_br(other);

    builder.set_insert_point(other);
    builder.create_store(fixture.left, slot);
    auto* second = builder.create_load(i32, slot, false, 0, "second");
    builder.create_ret(second);
    static_cast<void>(read);

    REQUIRE(fixture.verifies());
    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    // The first block reads a slot nothing has written, so the promotion is
    // refused and the function is left exactly as it was.
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.print().find("alloca") != std::string::npos);
    CHECK(fixture.verifies());
}

TEST_CASE("A critical edge is split before its phi is written") {
    // `then` has two successors and `join` has three predecessors, so the edge
    // then->join is critical: the phi copy has nowhere of its own to go until the
    // edge gets a block. This is the order the pipeline uses.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* else_block = fixture.function->add_block("else");
    auto* other = fixture.function->add_block("other");
    auto* join = fixture.function->add_block("join");

    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* first = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                       fixture.module.constant_int(i32, 0), "first");
    builder.create_cond_br(first, then_block, else_block);

    builder.set_insert_point(then_block);
    builder.create_store(fixture.left, slot);
    auto* second = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                        fixture.module.constant_int(i32, 1), "second");
    builder.create_cond_br(second, join, other);

    builder.set_insert_point(else_block);
    builder.create_store(fixture.right, slot);
    builder.create_br(join);

    builder.set_insert_point(other);
    builder.create_store(fixture.right, slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);

    REQUIRE(fixture.verifies());
    const auto split = krc::ir::split_critical_edges(fixture.module);
    CHECK(split.edges_split >= 1);
    CHECK(fixture.verifies());
    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed >= 4);
    CHECK(fixture.verifies());
    CHECK(fixture.print().find("alloca") == std::string::npos);
}

TEST_CASE("Redundant load elimination removes an unused load and keeps the used one") {
    // Two reads of one slot. The slot is written on two paths, so two stores
    // reach the join and neither read is forwarded; one read feeds the return and
    // the other nothing does, so only the second is dead. A second run must find
    // nothing left to remove.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* take_left = fixture.function->add_block("take.left");
    auto* take_right = fixture.function->add_block("take.right");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);

    builder.set_insert_point(take_left);
    builder.create_store(fixture.left, slot);
    builder.create_br(join);

    builder.set_insert_point(take_right);
    builder.create_store(fixture.right, slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* used = builder.create_load(i32, slot, false, 0, "used");
    static_cast<void>(builder.create_load(i32, slot, false, 0, "unused"));
    builder.create_ret(used);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 1);
    CHECK(fixture.verifies());
    CHECK(fixture.count("= load") == 1);
    CHECK(fixture.print().find("%used") != std::string::npos);
    CHECK(fixture.print().find("%unused") == std::string::npos);

    const auto again = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(again.instructions_removed == 0);
}

TEST_CASE("A load a phi incoming value uses is not dead") {
    // The result is read on the edge into a phi, which is a use of a kind: a
    // plain operand count that ignored `incoming` would delete the load and
    // leave the phi pointing at an erased value. Two paths write the slot, so the
    // reaching store is ambiguous and the forwarding half leaves the load too.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* take_left = fixture.function->add_block("take.left");
    auto* take_right = fixture.function->add_block("take.right");
    auto* join = fixture.function->add_block("join");
    auto* final = fixture.function->add_block("final");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, take_left, take_right);

    builder.set_insert_point(take_left);
    builder.create_store(fixture.left, slot);
    builder.create_br(join);

    builder.set_insert_point(take_right);
    builder.create_store(fixture.right, slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* loaded = builder.create_load(i32, slot, false, 0, "loaded");
    builder.create_br(final);

    builder.set_insert_point(final);
    auto* merged = builder.create_phi(i32, "merged");
    merged->incoming.push_back({loaded, join});
    builder.create_ret(merged);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.print().find("%loaded") != std::string::npos);
}

TEST_CASE("Redundant load elimination keeps every access a volatile access shares a slot with") {
    // A volatile read must survive, and so must any other access to the slot it
    // names: §8.4 keeps volatile accesses in order and count, so the pass takes
    // the whole slot out of its candidate set rather than reasoning about which
    // access it may delete.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* observed = builder.create_load(i32, slot, true, 0, "observed");
    static_cast<void>(builder.create_load(i32, slot, false, 0, "unused"));
    builder.create_ret(observed);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.print().find("volatile") != std::string::npos);
}

TEST_CASE("Redundant load elimination never removes a load from an escaping address") {
    // The alloca's address is stored into another slot, so the program can read
    // the object through a pointer this pass cannot follow. §8.4 forbids the
    // aliasing assumption that would be needed to call the load dead.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto pointer = fixture.module.types().pointer_type(i32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* address = builder.create_alloca(pointer, 0, "address");
    builder.create_store(fixture.left, slot);
    builder.create_store(slot, address);
    static_cast<void>(builder.create_load(i32, slot, false, 0, "unused"));
    builder.create_ret(fixture.right);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
}

TEST_CASE("Redundant load elimination never removes a load through a pointer parameter") {
    // Only a local alloca is known to point at a frame object; a parameter may
    // name memory-mapped state, so an unread load through it is left alone.
    krc::ir::Module module{krc::target::TargetId::Kr32};
    const auto i32 = module.types().int_type(32);
    const auto pointer = module.types().pointer_type(i32);
    const auto type = module.types().function_type(
        i32, std::vector<krc::ir::TypePtr>{pointer});
    auto* function = module.add_function("deref", type, krc::ir::Linkage::External);
    auto* address = function->add_parameter(pointer, "address");
    auto* entry = function->add_block("entry");
    krc::ir::IRBuilder builder(module.types());
    builder.set_insert_point(entry);
    static_cast<void>(builder.create_load(i32, address, false, 0, "unused"));
    builder.create_ret(module.constant_int(i32, 0));

    krc::ir::Verifier verifier;
    std::string error;
    REQUIRE(verifier.verify(module, error));
    const auto change = krc::ir::eliminate_redundant_loads(module);
    CHECK(change.instructions_removed == 0);
    CHECK(verifier.verify(module, error));
}

TEST_CASE("A temporary whose last load is dead loses its stores and its alloca") {
    // The pass runs directly before the dead-store pass in the pipeline, so an
    // unrecorded temporary that just lost its only reader becomes dead memory:
    // the store goes, then the alloca. A recorded `<variable>.addr` keeps its
    // slot, which `is_recorded_variable` decides.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    static_cast<void>(builder.create_load(i32, slot, false, 0, "unused"));
    builder.create_ret(fixture.right);
    REQUIRE(fixture.verifies());

    const auto loads = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(loads.instructions_removed == 1);
    const auto memory = krc::ir::eliminate_dead_alloca_stores(fixture.module);
    CHECK(memory.instructions_removed == 2);
    CHECK(fixture.verifies());
    CHECK(fixture.print().find("alloca") == std::string::npos);
    CHECK(fixture.print().find("store") == std::string::npos);
}

TEST_CASE("A loop body's second read of a recorded local reuses the first") {
    // G-215: a named loop counter keeps its frame home (the store and the alloca
    // survive, because the debugger reads the slot), but the loop body reads it
    // twice with no store between, and the second read is the first one's result.
    // The header's read is a different block and a different iteration's value, so
    // it stays: this is the same-block half of the round trip, not the whole one,
    // which needs a register-location record to remove.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* header = fixture.function->add_block("loop.header");
    auto* body = fixture.function->add_block("loop.body");
    auto* exit = fixture.function->add_block("loop.exit");

    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "index.addr");
    builder.create_store(fixture.module.constant_int(i32, 0), slot);
    builder.create_br(header);

    builder.set_insert_point(header);
    auto* current = builder.create_load(i32, slot, false, 0, "current");
    auto* more = builder.create_icmp(krc::ir::ICmpPredicate::Ult, current,
                                      fixture.module.constant_int(i32, 16), "more");
    builder.create_cond_br(more, body, exit);

    builder.set_insert_point(body);
    auto* first = builder.create_load(i32, slot, false, 0, "first");
    auto* second = builder.create_load(i32, slot, false, 0, "second");
    auto* updated = builder.create_add(first, second, "updated");
    builder.create_store(updated, slot);
    builder.create_br(header);

    builder.set_insert_point(exit);
    builder.create_ret(fixture.module.constant_int(i32, 0));
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(
        fixture.module, krc::ir::LoadForwardingPolicy::RegisterLocalValues);
    CHECK(change.instructions_removed == 1);
    CHECK(fixture.verifies());

    // One read in the header, one in the body: the debug home (the alloca and its
    // two stores) survives the forwarding unchanged.
    CHECK(fixture.count("= load") == 2);
    CHECK(fixture.print().find("%index.addr = alloca") != std::string::npos);
    CHECK(fixture.count("store") == 2);
    CHECK(fixture.print().find("%first") != std::string::npos);
    CHECK(fixture.print().find("%second") == std::string::npos);

    // The repeated load is gone for good: a second round finds nothing.
    const auto again = krc::ir::eliminate_redundant_loads(
        fixture.module, krc::ir::LoadForwardingPolicy::RegisterLocalValues);
    CHECK(again.instructions_removed == 0);
}

TEST_CASE("Load forwarding consults definite initialization at a join") {
    // `if (flag) slot = left; return slot;`: only one store can reach the load,
    // but the other arm never stores at all. Forwarding to `left` would name a
    // value on a path that never wrote the slot, so the must-initialized fact
    // (not just the reaching-store may analysis) has to gate the rewrite.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* stored = fixture.function->add_block("stored");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, stored, join);

    builder.set_insert_point(stored);
    builder.create_store(fixture.left, slot);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.count("= load") == 1);
    CHECK(fixture.print().find("%read = load i32, %slot") != std::string::npos);
}

TEST_CASE("Load forwarding keeps a store that dominates a join") {
    // The positive control for the case above: the store executes in the entry
    // block, so it reaches the join on every path and remains the single
    // reaching store. The must analysis must still permit the forwarding.
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, then_block, join);

    builder.set_insert_point(then_block);
    builder.create_br(join);

    builder.set_insert_point(join);
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed >= 1);
    CHECK(fixture.verifies());
    CHECK(fixture.count("= load") == 0);
    CHECK(fixture.print().find("ret i32 %left") != std::string::npos);
}

TEST_CASE("A call between two reads keeps the second load for a register target") {
    // Forwarding a same-block read is only free while the earlier load stays in a
    // register. A call between the two would force it out of the register, so the
    // register-local policy keeps the second load; a frame-per-value target reads
    // a slot either way and may forward. The slot is written on both arms so the
    // reaching-store half of the pass has nothing to forward and this case
    // isolates the repeated-load half.
    const auto build = [](Fixture& fixture) {
        const auto i32 = fixture.module.types().int_type(32);
        const auto callee_type =
            fixture.module.types().function_type(i32, std::vector<krc::ir::TypePtr>{i32});
        auto* callee =
            fixture.module.add_function("ext", callee_type, krc::ir::Linkage::External,
                                        true);
        static_cast<void>(callee->add_parameter(i32, "value"));
        auto* entry = fixture.function->add_block("entry");
        auto* take_left = fixture.function->add_block("take.left");
        auto* take_right = fixture.function->add_block("take.right");
        auto* join = fixture.function->add_block("join");
        krc::ir::IRBuilder builder(fixture.module.types());
        builder.set_insert_point(entry);
        auto* slot = builder.create_alloca(i32, 0, "named.addr");
        auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                              fixture.module.constant_int(i32, 0), "cond");
        builder.create_cond_br(condition, take_left, take_right);

        builder.set_insert_point(take_left);
        builder.create_store(fixture.left, slot);
        builder.create_br(join);

        builder.set_insert_point(take_right);
        builder.create_store(fixture.right, slot);
        builder.create_br(join);

        builder.set_insert_point(join);
        auto* first = builder.create_load(i32, slot, false, 0, "first");
        auto* called = builder.create_call(callee, {first}, i32, "called");
        auto* second = builder.create_load(i32, slot, false, 0, "second");
        builder.create_ret(builder.create_add(called, second, "sum"));
    };

    Fixture register_fixture;
    build(register_fixture);
    REQUIRE(register_fixture.verifies());
    const auto kept = krc::ir::eliminate_redundant_loads(
        register_fixture.module, krc::ir::LoadForwardingPolicy::RegisterLocalValues);
    CHECK(kept.instructions_removed == 0);
    CHECK(register_fixture.verifies());
    CHECK(register_fixture.count("= load") == 2);

    Fixture frame_fixture;
    build(frame_fixture);
    REQUIRE(frame_fixture.verifies());
    const auto forwarded = krc::ir::eliminate_redundant_loads(
        frame_fixture.module, krc::ir::LoadForwardingPolicy::All);
    CHECK(forwarded.instructions_removed == 1);
    CHECK(frame_fixture.verifies());
    CHECK(frame_fixture.count("= load") == 1);
}

TEST_CASE("A phi address use keeps a slot out of load forwarding") {
    // The alloca's address is an incoming value of a phi, so the pass cannot
    // see every use of the slot through direct load/store operands; forwarding
    // a direct load would assume the address alone (IR-02 M-21).
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto pointer = fixture.module.types().pointer_type(i32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, then_block, join);
    builder.set_insert_point(then_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* address = builder.create_phi(pointer, "address");
    address->incoming.push_back({slot, entry});
    address->incoming.push_back({slot, then_block});
    auto* read = builder.create_load(i32, slot, false, 0, "read");
    builder.create_ret(read);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_redundant_loads(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.count("= load") == 1);
    CHECK(fixture.print().find("%read = load i32, %slot") != std::string::npos);
}

TEST_CASE("A phi address use keeps a slot from same-block promotion") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto pointer = fixture.module.types().pointer_type(i32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* loaded = builder.create_load(i32, slot, false, 0, "loaded");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, then_block, join);
    builder.set_insert_point(then_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* address = builder.create_phi(pointer, "address");
    address->incoming.push_back({slot, entry});
    address->incoming.push_back({slot, then_block});
    builder.create_ret(builder.create_add(loaded, fixture.right, "sum"));
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::alloca_promotion(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.count("alloca") == 1);
    CHECK(fixture.count("= load") == 1);
}

TEST_CASE("A phi address use keeps a slot from dead-store elimination") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto pointer = fixture.module.types().pointer_type(i32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, then_block, join);
    builder.set_insert_point(then_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* address = builder.create_phi(pointer, "address");
    address->incoming.push_back({slot, entry});
    address->incoming.push_back({slot, then_block});
    builder.create_ret(fixture.right);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::eliminate_dead_alloca_stores(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.count("alloca") == 1);
    CHECK(fixture.count("store") == 1);
}

TEST_CASE("A phi address use prevents cross-block promotion in mem2reg") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    const auto pointer = fixture.module.types().pointer_type(i32);
    auto* entry = fixture.function->add_block("entry");
    auto* then_block = fixture.function->add_block("then");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, then_block, join);
    builder.set_insert_point(then_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* address = builder.create_phi(pointer, "address");
    address->incoming.push_back({slot, entry});
    address->incoming.push_back({slot, then_block});
    builder.create_ret(fixture.right);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed == 0);
    CHECK(fixture.verifies());
    CHECK(fixture.count("alloca") == 1);
    CHECK(fixture.count("= load") == 0);
}

TEST_CASE("Constant folding rewrites phi incoming values before erasing the fold") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* left_block = fixture.function->add_block("left");
    auto* right_block = fixture.function->add_block("right");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* sum = builder.create_add(fixture.module.constant_int(i32, 1),
                                    fixture.module.constant_int(i32, 2), "sum");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 3), "cond");
    builder.create_cond_br(condition, left_block, right_block);
    builder.set_insert_point(left_block);
    builder.create_br(join);
    builder.set_insert_point(right_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* merged = builder.create_phi(i32, "merged");
    merged->incoming.push_back({sum, left_block});
    merged->incoming.push_back({sum, right_block});
    builder.create_ret(merged);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::constant_folding(fixture.module);
    CHECK(change.instructions_removed >= 1);
    CHECK(fixture.verifies());
    CHECK(fixture.count("add") == 0);
    CHECK(fixture.print().find("phi i32") != std::string::npos);
}

TEST_CASE("Same-block alloca promotion rewrites phi incoming values") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* left_block = fixture.function->add_block("left");
    auto* right_block = fixture.function->add_block("right");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* loaded = builder.create_load(i32, slot, false, 0, "loaded");
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, left_block, right_block);
    builder.set_insert_point(left_block);
    builder.create_br(join);
    builder.set_insert_point(right_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* merged = builder.create_phi(i32, "merged");
    merged->incoming.push_back({loaded, left_block});
    merged->incoming.push_back({loaded, right_block});
    builder.create_ret(merged);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::alloca_promotion(fixture.module);
    CHECK(change.instructions_removed >= 3);
    CHECK(fixture.verifies());
    CHECK(fixture.count("alloca") == 0);
    CHECK(fixture.count("= load") == 0);
    CHECK(fixture.print().find("phi i32") != std::string::npos);
}

TEST_CASE("split_critical_edges does not split duplicate successor edges") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    auto* left = fixture.function->add_block("left");
    auto* right = fixture.function->add_block("right");
    auto* join = fixture.function->add_block("join");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* condition = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                           fixture.module.constant_int(i32, 0), "cond");
    builder.create_cond_br(condition, left, right);
    builder.set_insert_point(left);
    auto* second = builder.create_icmp(krc::ir::ICmpPredicate::Ne, fixture.flag,
                                        fixture.module.constant_int(i32, 1), "second");
    // Both edges of this branch name join; it is one successor, not two.
    builder.create_cond_br(second, join, join);
    builder.set_insert_point(right);
    builder.create_br(join);
    builder.set_insert_point(join);
    builder.create_ret(fixture.left);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::split_critical_edges(fixture.module);
    CHECK(change.edges_split == 0);
    CHECK(fixture.verifies());
}

TEST_CASE("split_critical_edges follows switch case edges") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    auto* function = module.add_function(
        "dispatch", types.function_type(i32, {i32, i32}), Linkage::External);
    auto* flag = function->add_parameter(i32, "flag");
    auto* value = function->add_parameter(i32, "value");
    auto* entry = function->add_block("entry");
    auto* default_block = function->add_block("default");
    auto* join = function->add_block("join");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* sw = builder.create_switch(flag, default_block);
    sw->switch_cases.push_back({module.constant_int(i32, 1), join});
    builder.set_insert_point(default_block);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* merged = builder.create_phi(i32, "merged");
    merged->incoming.push_back({value, entry});
    merged->incoming.push_back({value, default_block});
    builder.create_ret(merged);

    Verifier verifier;
    std::string error;
    REQUIRE(verifier.verify(module, error));
    const auto change = krc::ir::split_critical_edges(module);
    CHECK(change.edges_split == 1);
    CHECK(verifier.verify(module, error));
    REQUIRE(sw->switch_cases.size() == 1);
    auto* split = sw->switch_cases.front().second;
    CHECK(split != join);
    CHECK(split != nullptr);
    REQUIRE(merged->incoming.size() == 2);
    bool renamed = false;
    for (const auto& incoming : merged->incoming) {
        if (incoming.second == split) {
            renamed = true;
        }
        CHECK(incoming.second != entry);
    }
    CHECK(renamed);
}

TEST_CASE("mem2reg follows switch case edges when promoting a slot") {
    Module module(krc::target::TargetId::Kr32);
    auto& types = module.types();
    const auto i32 = types.int_type(32);
    auto* function = module.add_function(
        "pick", types.function_type(i32, {i32, i32, i32}), Linkage::External);
    auto* flag = function->add_parameter(i32, "flag");
    auto* left_value = function->add_parameter(i32, "left");
    auto* right_value = function->add_parameter(i32, "right");
    auto* entry = function->add_block("entry");
    auto* left = function->add_block("left");
    auto* right = function->add_block("right");
    auto* join = function->add_block("join");
    IRBuilder builder(types);
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    auto* sw = builder.create_switch(flag, right);
    sw->switch_cases.push_back({module.constant_int(i32, 1), left});
    builder.set_insert_point(left);
    builder.create_store(left_value, slot);
    builder.create_br(join);
    builder.set_insert_point(right);
    builder.create_store(right_value, slot);
    builder.create_br(join);
    builder.set_insert_point(join);
    auto* loaded = builder.create_load(i32, slot, false, 0, "loaded");
    builder.create_ret(loaded);

    Verifier verifier;
    std::string error;
    REQUIRE(verifier.verify(module, error));
    const auto change = krc::ir::promote_cross_block_allocas(module);
    CHECK(change.instructions_removed >= 4);
    CHECK(verifier.verify(module, error));
    std::ostringstream out;
    krc::ir::print_module(module, out);
    const auto text = out.str();
    CHECK(text.find("phi i32") != std::string::npos);
    CHECK(text.find("alloca") == std::string::npos);
}

TEST_CASE("mem2reg resolves a load chain longer than the old 16-link guard") {
    Fixture fixture;
    const auto i32 = fixture.module.types().int_type(32);
    auto* entry = fixture.function->add_block("entry");
    krc::ir::IRBuilder builder(fixture.module.types());
    builder.set_insert_point(entry);
    auto* slot = builder.create_alloca(i32, 0, "slot");
    builder.create_store(fixture.left, slot);
    auto* previous = static_cast<krc::ir::Value*>(fixture.left);
    for (int index = 0; index < 20; ++index) {
        auto* loaded = builder.create_load(i32, slot, false, 0,
                                           "chain" + std::to_string(index));
        builder.create_store(loaded, slot);
        previous = loaded;
    }
    auto* final_load = builder.create_load(i32, slot, false, 0, "final");
    static_cast<void>(previous);
    builder.create_ret(final_load);
    REQUIRE(fixture.verifies());

    const auto change = krc::ir::promote_cross_block_allocas(fixture.module);
    CHECK(change.instructions_removed >= 40);
    CHECK(fixture.verifies());
    CHECK(fixture.print().find("ret i32 %left") != std::string::npos);
    CHECK(fixture.count("alloca") == 0);
}
